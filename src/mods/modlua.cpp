/*
 * The Lua runtime of the modding API (see modmgr.cpp's comment for what a mod looks like and what the API is).
 *
 * No game headers here: sdw_classes.h forward-declares `struct FILE`, which no system header (stdio.h, pulled in by
 * SDL and Lua) tolerates in the same translation unit. Game objects are opaque void * reached through the ModsGameApi
 * table modmgr.cpp hands over.
 */
#include "modlua.h"
#include "modmenu.h"
#include "modmgr.h"

#include <algorithm>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <string>
#include <utility>
#include <vector>

#include <SDL3/SDL.h>

extern "C" {
#include <lua.h>
#include <lauxlib.h>
#include <lualib.h>
}

/* platform.h's declaration (its include pulls sdk/crt.h, no better than sdw_classes.h here) */
extern void Platform_Log(const char *fmt, ...);

/* ---- the class and property tables (generated from scenaric_props.h) ---- */

struct ModPropInfo {
    const char *name; /* as in Scenaric_Classes.h (the .WAR designer property) */
    u16 offset;       /* in the property block at record + 0x14 */
};

struct ModClassInfo {
    const char *name; /* the designer class name ("Wolf", "Sheep", ...) */
    u16 classId;      /* CLASSID_* */
    u16 propSize;     /* the property block's size in bytes */
    const ModPropInfo *props;
    u32 propCount;
};

#include "mod_props.inc"

/* ---- state ---- */

static const ModsGameApi *s_game;
static lua_State *s_L;
static std::string s_gameDir;
static std::vector<std::pair<std::string, int>> s_mods; /* folder name -> the environment's registry ref */
static u32 s_generation;                                /* bumps on every level load: invalidates object handles */
static bool s_reloadKeyHeld;
static bool s_reloadPending; /* set from inside a script (sdw.reload()): closing the running state is deferred to the
                                next ModsLua_FireUpdate */
static bool s_keysNow[SDL_SCANCODE_COUNT];  /* the keyboard snapshot of this frame (for sdw.keyDown/keyPressed) */
static bool s_keysPrev[SDL_SCANCODE_COUNT]; /* ... and of the previous one */

/* ------------------------------------------------------------------------------------------------ small helpers */

static void Mods_Log(const char *fmt, ...)
{
    char buf[1024];
    va_list ap;

    va_start(ap, fmt);
    vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    Platform_Log("[mods] %s", buf);
}

static bool Mods_NameEq(const char *a, const char *b)
{
    while (*a && *b) {
        char ca = *a, cb = *b;
        if (ca >= 'a' && ca <= 'z')
            ca -= 'a' - 'A';
        if (cb >= 'a' && cb <= 'z')
            cb -= 'a' - 'A';
        if (ca != cb)
            return false;
        a++;
        b++;
    }
    return *a == *b;
}

/* the class' table entry, or 0 for an unknown id. */
static const ModClassInfo *Mods_FindClass(u32 classId)
{
    u32 i;

    for (i = 0; i < s_modClassCount; i++)
        if (s_modClasses[i].classId == classId)
            return &s_modClasses[i];
    return 0;
}

/* the class' property, by name (any letter case), or 0. */
static const ModPropInfo *Mods_FindProp(const ModClassInfo *cls, const char *name)
{
    u32 i;

    if (cls == 0)
        return 0;
    for (i = 0; i < cls->propCount; i++)
        if (Mods_NameEq(cls->props[i].name, name))
            return &cls->props[i];
    return 0;
}

/* ------------------------------------------------------------------------------------------------ object handles */

/* A handle is a userdata {obj, gen}: the pointer is trusted only while gen == s_generation (a level load frees the
 * level's objects). */
struct ModObjHandle {
    void *obj;
    u32 gen;
};

#define MOD_OBJ_MT "sdw.object"

static void *Mods_CheckObj(lua_State *L, int idx)
{
    ModObjHandle *h = (ModObjHandle *)luaL_checkudata(L, idx, MOD_OBJ_MT);

    if (h->gen != s_generation || h->obj == 0)
        luaL_error(L, "the object is gone (its level was unloaded)");
    return h->obj;
}

static void Mods_PushObj(lua_State *L, void *obj)
{
    ModObjHandle *h = (ModObjHandle *)lua_newuserdatauv(L, sizeof(ModObjHandle), 0);

    h->obj = obj;
    h->gen = s_generation;
    luaL_setmetatable(L, MOD_OBJ_MT);
}

static int Mods_ObjValid(lua_State *L)
{
    ModObjHandle *h = (ModObjHandle *)luaL_checkudata(L, 1, MOD_OBJ_MT);

    lua_pushboolean(L, h->gen == s_generation && h->obj != 0);
    return 1;
}

/* a stable key for tracking the object between frames (a table key: findObjects hands out a new userdata every
 * call). Valid while the level is loaded. */
static int Mods_ObjId(lua_State *L)
{
    ModObjHandle *h = (ModObjHandle *)luaL_checkudata(L, 1, MOD_OBJ_MT);

    lua_pushinteger(L, (lua_Integer)(uptr)h->obj);
    return 1;
}

static int Mods_ObjClassId(lua_State *L)
{
    lua_pushinteger(L, s_game->objectClassId(Mods_CheckObj(L, 1)));
    return 1;
}

static int Mods_ObjClassName(lua_State *L)
{
    u32 classId = s_game->objectClassId(Mods_CheckObj(L, 1));
    const ModClassInfo *cls = Mods_FindClass(classId);

    if (cls)
        lua_pushstring(L, cls->name);
    else
        lua_pushfstring(L, "#%d", (int)classId);
    return 1;
}

static int Mods_ObjPos(lua_State *L)
{
    s16 pos[3];

    s_game->objectPos(Mods_CheckObj(L, 1), pos);
    lua_pushinteger(L, pos[0]);
    lua_pushinteger(L, pos[1]);
    lua_pushinteger(L, pos[2]);
    return 3;
}

static int Mods_ObjSetPos(lua_State *L)
{
    void *obj = Mods_CheckObj(L, 1);
    s16 pos[3];

    pos[0] = (s16)luaL_checkinteger(L, 2);
    pos[1] = (s16)luaL_checkinteger(L, 3);
    pos[2] = (s16)luaL_checkinteger(L, 4);
    s_game->objectSetPos(obj, pos);
    return 0;
}

static int Mods_ObjRot(lua_State *L)
{
    s16 rot[3];

    s_game->objectRot(Mods_CheckObj(L, 1), rot);
    lua_pushinteger(L, rot[0]);
    lua_pushinteger(L, rot[1]);
    lua_pushinteger(L, rot[2]);
    return 3;
}

static int Mods_ObjSetRot(lua_State *L)
{
    void *obj = Mods_CheckObj(L, 1);
    s16 rot[3];

    rot[0] = (s16)luaL_checkinteger(L, 2);
    rot[1] = (s16)luaL_checkinteger(L, 3);
    rot[2] = (s16)luaL_checkinteger(L, 4);
    s_game->objectSetRot(obj, rot);
    return 0;
}

static int Mods_ObjFlags(lua_State *L)
{
    lua_pushinteger(L, s_game->objectFlags(Mods_CheckObj(L, 1)));
    return 1;
}

static int Mods_ObjSetFlags(lua_State *L)
{
    void *obj = Mods_CheckObj(L, 1);

    s_game->objectSetFlags(obj, (u32)luaL_checkinteger(L, 2));
    return 0;
}

static int Mods_ObjSetCollidable(lua_State *L)
{
    void *obj = Mods_CheckObj(L, 1);

    s_game->objectSetCollidable(obj, lua_toboolean(L, 2));
    return 0;
}

/* object:remove(): the object leaves the level (its collision, update and render go away). */
static int Mods_ObjRemove(lua_State *L)
{
    void *obj = Mods_CheckObj(L, 1);

    s_game->objectRemove(obj);
    return 0;
}

/* object:setScale(s [, rotY]) / object:setScale(sx, sy, sz [, rotY]): the render scale (1 = the model's size) and
 * the collision's yaw (4096 per turn, 0 default); the collision boxes follow both. */
static int Mods_ObjSetScale(lua_State *L)
{
    void *obj = Mods_CheckObj(L, 1);
    double sx = luaL_checknumber(L, 2);
    double sy = sx, sz = sx;
    lua_Integer rotY = 0;
    int n = lua_gettop(L);

    if (n == 3) {
        rotY = luaL_checkinteger(L, 3); /* setScale(s, rotY) */
    } else if (n >= 4) {
        sy = luaL_checknumber(L, 3);
        sz = luaL_checknumber(L, 4);
        if (n >= 5)
            rotY = luaL_checkinteger(L, 5);
    }
    s_game->objectSetScale(obj, (s16)(sx * 1024), (s16)(sy * 1024), (s16)(sz * 1024), (s16)rotY);
    return 0;
}

/* raw object memory (offsets in bytes from the object's start): the live fields, where getProp/setProp only reach
 * the WAR record most classes copy at load. Powerful and unsafe - a wrong offset corrupts the game. */
static int Mods_ObjReadU32(lua_State *L)
{
    void *obj = Mods_CheckObj(L, 1);
    lua_Integer offset = luaL_checkinteger(L, 2);

    lua_pushinteger(L, s_game->objectReadU32(obj, (u32)offset));
    return 1;
}

static int Mods_ObjWriteU32(lua_State *L)
{
    void *obj = Mods_CheckObj(L, 1);
    lua_Integer offset = luaL_checkinteger(L, 2);
    lua_Integer value = luaL_checkinteger(L, 3);

    s_game->objectWriteU32(obj, (u32)offset, (u32)value);
    return 0;
}

/* the (prop, class) pair of arguments 1/2, or a Lua error. */
static const ModPropInfo *Mods_CheckProp(lua_State *L, void **objOut, const ModClassInfo **clsOut)
{
    void *obj = Mods_CheckObj(L, 1);
    const char *name = luaL_checkstring(L, 2);
    const ModClassInfo *cls = Mods_FindClass(s_game->objectClassId(obj));
    const ModPropInfo *prop = Mods_FindProp(cls, name);

    if (prop == 0)
        luaL_error(L, "class %s has no property \"%s\"", cls ? cls->name : "?", name);
    if (!s_game->objectHasProps(obj))
        luaL_error(L, "the object has no designer properties");
    *objOut = obj;
    *clsOut = cls;
    return prop;
}

static int Mods_ObjGetProp(lua_State *L)
{
    void *obj;
    const ModClassInfo *cls;
    const ModPropInfo *prop = Mods_CheckProp(L, &obj, &cls);

    lua_pushinteger(L, s_game->objectGetProp(obj, prop->offset));
    return 1;
}

static int Mods_ObjSetProp(lua_State *L)
{
    void *obj;
    const ModClassInfo *cls;
    const ModPropInfo *prop = Mods_CheckProp(L, &obj, &cls);
    lua_Integer value = luaL_checkinteger(L, 3);

    s_game->objectSetProp(obj, prop->offset, (u32)value);
    return 0;
}

/* the property names of the object's class, for exploring from scripts. */
static int Mods_ObjProps(lua_State *L)
{
    void *obj = Mods_CheckObj(L, 1);
    const ModClassInfo *cls = Mods_FindClass(s_game->objectClassId(obj));
    u32 i;

    lua_newtable(L);
    if (cls)
        for (i = 0; i < cls->propCount; i++) {
            lua_pushstring(L, cls->props[i].name);
            lua_rawseti(L, -2, i + 1);
        }
    return 1;
}

static int Mods_ObjToString(lua_State *L)
{
    ModObjHandle *h = (ModObjHandle *)luaL_checkudata(L, 1, MOD_OBJ_MT);
    const ModClassInfo *cls;
    s16 pos[3];

    if (h->gen != s_generation || h->obj == 0) {
        lua_pushliteral(L, "object (gone)");
        return 1;
    }
    cls = Mods_FindClass(s_game->objectClassId(h->obj));
    s_game->objectPos(h->obj, pos);
    lua_pushfstring(L, "%s (%d, %d, %d)", cls ? cls->name : "object", (int)pos[0], (int)pos[1], (int)pos[2]);
    return 1;
}

static const luaL_Reg s_objMethods[] = {
    {"valid", Mods_ObjValid},     {"id", Mods_ObjId},           {"classId", Mods_ObjClassId},
    {"className", Mods_ObjClassName},
    {"pos", Mods_ObjPos},         {"setPos", Mods_ObjSetPos},     {"rot", Mods_ObjRot},
    {"setRot", Mods_ObjSetRot},   {"flags", Mods_ObjFlags},       {"setFlags", Mods_ObjSetFlags},
    {"getProp", Mods_ObjGetProp}, {"setProp", Mods_ObjSetProp},   {"props", Mods_ObjProps},
    {"readU32", Mods_ObjReadU32}, {"writeU32", Mods_ObjWriteU32}, {"setCollidable", Mods_ObjSetCollidable},
    {"remove", Mods_ObjRemove},   {"setScale", Mods_ObjSetScale}, {0, 0},
};

/* ------------------------------------------------------------------------------------------------ the sdw table */

static int Mods_LuaLog(lua_State *L)
{
    int n = lua_gettop(L);
    int i;
    std::string line;

    for (i = 1; i <= n; i++) {
        const char *s = luaL_tolstring(L, i, 0);
        if (i > 1)
            line += '\t';
        line += s;
        lua_pop(L, 1);
    }
    Mods_Log("lua: %s", line.c_str());
    return 0;
}

static int Mods_Level(lua_State *L);

/* set by ModsLua_FireLevelLoad for sdw.level() (the game passes it; modlua has no Progress access) */
static s32 s_currentLevel = -1;
static bool s_levelLoaded; /* s_currentLevel is a real level's: re-fire onLevelLoad after a reload */

static int Mods_Level(lua_State *L)
{
    lua_pushinteger(L, s_currentLevel);
    return 1;
}

static int Mods_FindObjects(lua_State *L)
{
    const char *nameFilter = 0;
    lua_Integer idFilter = -1;
    u32 i, count;
    int n;

    if (lua_isstring(L, 1)) {
        const ModClassInfo *cls = 0;

        nameFilter = lua_tostring(L, 1);
        for (i = 0; i < s_modClassCount; i++)
            if (Mods_NameEq(s_modClasses[i].name, nameFilter)) {
                cls = &s_modClasses[i];
                break;
            }
        if (cls == 0)
            return luaL_error(L, "unknown class \"%s\"", nameFilter);
        idFilter = cls->classId;
    } else if (lua_isinteger(L, 1)) {
        idFilter = lua_tointeger(L, 1);
    } else if (!lua_isnoneornil(L, 1)) {
        return luaL_error(L, "findObjects wants a class name, a class id or nothing");
    }
    lua_newtable(L);
    n = 1;
    count = s_game->objectCount();
    for (i = 0; i < count; i++) {
        void *obj = s_game->objectAt(i);
        if (obj == 0)
            continue;
        if (idFilter >= 0 && (lua_Integer)s_game->objectClassId(obj) != idFilter)
            continue;
        Mods_PushObj(L, obj);
        lua_rawseti(L, -2, n++);
    }
    return 1;
}

static int Mods_Classes(lua_State *L)
{
    u32 i;

    lua_newtable(L);
    for (i = 0; i < s_modClassCount; i++) {
        lua_pushstring(L, s_modClasses[i].name);
        lua_rawseti(L, -2, s_modClasses[i].classId + 1); /* +1: Lua arrays start at 1 */
    }
    return 1;
}

static int Mods_ReloadLua(lua_State *L)
{
    (void)L;
    s_reloadPending = true; /* reloading now would close the very state running this function */
    return 0;
}

/* the scancode of the key name argument ("1", "F4", "space", ...: SDL's scancode names), or a Lua error. */
static SDL_Scancode Mods_CheckKey(lua_State *L, int idx)
{
    const char *name = luaL_checkstring(L, idx);
    SDL_Scancode code = SDL_GetScancodeFromName(name);

    if (code == SDL_SCANCODE_UNKNOWN)
        luaL_error(L, "unknown key \"%s\"", name);
    return code;
}

/* sdw.keyDown(name): the key is held. */
static int Mods_KeyDown(lua_State *L)
{
    lua_pushboolean(L, s_keysNow[Mods_CheckKey(L, 1)]);
    return 1;
}

/* sdw.keyPressed(name): the key went down this frame (edge-triggered). */
static int Mods_KeyPressed(lua_State *L)
{
    SDL_Scancode code = Mods_CheckKey(L, 1);

    lua_pushboolean(L, s_keysNow[code] && !s_keysPrev[code]);
    return 1;
}

/* sdw.freeCamera(): the debug free camera (F5) is on. */
static int Mods_FreeCamera(lua_State *L)
{
    lua_pushboolean(L, s_game->freeCameraMode());
    return 1;
}

/* sdw.camera() -> x, y, z, dx, dy, dz: the camera's position and unit forward vector. */
static int Mods_Camera(lua_State *L)
{
    s16 pos[3];
    float dir[3];

    s_game->cameraPosDir(pos, dir);
    lua_pushinteger(L, pos[0]);
    lua_pushinteger(L, pos[1]);
    lua_pushinteger(L, pos[2]);
    lua_pushnumber(L, dir[0]);
    lua_pushnumber(L, dir[1]);
    lua_pushnumber(L, dir[2]);
    return 6;
}

/* sdw.spawn(class, x, y, z): a new object of the class, cloned from the record of an existing one on the level
 * (its model and designer properties stay valid). Returns the object, or raises an error. */
static int Mods_Spawn(lua_State *L)
{
    const ModClassInfo *cls = 0;
    u32 i, count;
    s16 pos[3];
    void *obj;

    if (lua_isstring(L, 1)) {
        const char *name = lua_tostring(L, 1);
        for (i = 0; i < s_modClassCount; i++)
            if (Mods_NameEq(s_modClasses[i].name, name)) {
                cls = &s_modClasses[i];
                break;
            }
        if (cls == 0)
            return luaL_error(L, "unknown class \"%s\"", name);
    } else if (lua_isinteger(L, 1)) {
        cls = Mods_FindClass((u32)lua_tointeger(L, 1));
        if (cls == 0)
            return luaL_error(L, "unknown class id %d", (int)lua_tointeger(L, 1));
    } else {
        return luaL_error(L, "spawn wants a class name or id, then x, y, z");
    }
    pos[0] = (s16)luaL_checkinteger(L, 2);
    pos[1] = (s16)luaL_checkinteger(L, 3);
    pos[2] = (s16)luaL_checkinteger(L, 4);

    /* the donor: any object of the class with a WAR record */
    count = s_game->objectCount();
    for (i = 0; i < count; i++) {
        void *donor = s_game->objectAt(i);
        const void *record;

        if (donor == 0 || s_game->objectClassId(donor) != cls->classId)
            continue;
        record = s_game->objectRecord(donor);
        if (record == 0)
            continue;
        obj = s_game->objectSpawn(cls->classId, record, 0x14 + cls->propSize, pos);
        if (obj == 0)
            return luaL_error(L, "spawning %s failed", cls->name);
        Mods_PushObj(L, obj);
        return 1;
    }
    return luaL_error(L, "no %s on this level to clone", cls->name);
}

/* sdw.groundY(x, y, z) -> y or nil: the y of the static level geometry under the point. */
static int Mods_GroundY(lua_State *L)
{
    s16 y;

    if (s_game->groundY((s16)luaL_checkinteger(L, 1), (s16)luaL_checkinteger(L, 2), (s16)luaL_checkinteger(L, 3),
                        &y)) {
        lua_pushinteger(L, y);
        return 1;
    }
    lua_pushnil(L);
    return 1;
}

/* sdw.mouseWheel(): the wheel notches since the last call (the mods' own wheel, separate from the game's zoom). */
static int Mods_MouseWheel(lua_State *L)
{
    lua_pushinteger(L, ModMenu_WheelDelta());
    return 1;
}

/* sdw.mousePressed(button): the mouse button (1 left, 2 middle, 3 right) was pressed since the last call. */
static int Mods_MousePressed(lua_State *L)
{
    lua_pushboolean(L, ModMenu_MouseClicked((int)luaL_checkinteger(L, 1)));
    return 1;
}

/* sdw.camKeyboard(on): the free camera's pad/keyboard movement switch (the mouse always works). */
static int Mods_CamKeyboard(lua_State *L)
{
    Mods_SetCamKeyboard(lua_toboolean(L, 1));
    return 0;
}

/* sdw.menuOpen(): the mods' overlay menu (TAB) is open. */
static int Mods_MenuOpen(lua_State *L)
{
    lua_pushboolean(L, ModMenu_IsOpen());
    return 1;
}

static const luaL_Reg s_sdwFuncs[] = {
    {"log", Mods_LuaLog},
    {"level", Mods_Level},
    {"findObjects", Mods_FindObjects},
    {"classes", Mods_Classes},
    {"reload", Mods_ReloadLua},
    {"keyDown", Mods_KeyDown},
    {"keyPressed", Mods_KeyPressed},
    {"freeCamera", Mods_FreeCamera},
    {"camera", Mods_Camera},
    {"groundY", Mods_GroundY},
    {"mouseWheel", Mods_MouseWheel},
    {"mousePressed", Mods_MousePressed},
    {"camKeyboard", Mods_CamKeyboard},
    {"menuOpen", Mods_MenuOpen},
    {"spawn", Mods_Spawn},
    {0, 0},
};

/* ------------------------------------------------------------------------------------------------ the Lua state */

/* the standard libraries minus what lets a mod outside its sandbox (files, shell, dynamic loading). */
static void Mods_OpenLibs(lua_State *L)
{
    static const luaL_Reg libs[] = {
        {LUA_GNAME, luaopen_base},       {LUA_TABLIBNAME, luaopen_table},
        {LUA_OSLIBNAME, luaopen_os},     {LUA_STRLIBNAME, luaopen_string},
        {LUA_MATHLIBNAME, luaopen_math}, {LUA_UTF8LIBNAME, luaopen_utf8},
        {0, 0},
    };
    const luaL_Reg *lib;

    for (lib = libs; lib->name; lib++) {
        luaL_requiref(L, lib->name, lib->func, 1);
        lua_pop(L, 1);
    }
    lua_pushnil(L);
    lua_setglobal(L, "dofile");
    lua_pushnil(L);
    lua_setglobal(L, "loadfile");
    lua_getglobal(L, "os");
    lua_pushnil(L);
    lua_setfield(L, -2, "execute");
    lua_pushnil(L);
    lua_setfield(L, -2, "exit");
    lua_pushnil(L);
    lua_setfield(L, -2, "remove");
    lua_pushnil(L);
    lua_setfield(L, -2, "rename");
    lua_pushnil(L);
    lua_setfield(L, -2, "setenv");
    lua_pop(L, 1);
    lua_pushcfunction(L, Mods_LuaLog);
    lua_setglobal(L, "print");
}

/* a mod folder's own .lua files */
static SDL_EnumerationResult Mods_ScriptEnumCb(void *userdata, const char *dirname, const char *fname);

/* every .lua of one mod folder (sorted), run in order with the folder's shared environment (registered for the
 * event calls); false on an error. Files share the environment: split a mod into files freely (01-util.lua,
 * 02-main.lua, ...). */
static bool Mods_LoadOne(const char *name)
{
    std::string dir = s_gameDir + "/Mods/" + name;
    std::vector<std::string> files;
    int envRef;
    size_t i;

    SDL_EnumerateDirectory(dir.c_str(), Mods_ScriptEnumCb, &files);
    std::sort(files.begin(), files.end());
    if (files.empty())
        return false;

    /* the mod's environment: its own table, the sandboxed globals reachable through __index */
    lua_newtable(s_L);
    lua_newtable(s_L);
    lua_pushglobaltable(s_L);
    lua_setfield(s_L, -2, "__index");
    lua_setmetatable(s_L, -2);

    for (i = 0; i < files.size(); i++) {
        std::string path = dir + "/" + files[i];

        if (luaL_loadfilex(s_L, path.c_str(), "t") != LUA_OK) {
            Mods_Log("%s: %s", name, lua_tostring(s_L, -1));
            lua_pop(s_L, 2); /* the error and the environment */
            return false;
        }
        lua_pushvalue(s_L, -2); /* the environment */
        lua_setupvalue(s_L, -2, 1); /* the chunk's _ENV; the stack is now: env, chunk */
        if (lua_pcall(s_L, 0, 0, 0) != LUA_OK) {
            Mods_Log("%s/%s: %s", name, files[i].c_str(), lua_tostring(s_L, -1));
            lua_pop(s_L, 2); /* the error and the environment */
            return false;
        }
    }
    envRef = luaL_ref(s_L, LUA_REGISTRYINDEX); /* pops the environment, keeps it for the event calls */
    s_mods.push_back(std::make_pair(std::string(name), envRef));
    Mods_Log("%s loaded (%d file(s))", name, (int)files.size());
    return true;
}

/* a mod folder's own .lua files (Mods_ScriptEnumCb's helper reads directory entries) */
static SDL_EnumerationResult Mods_ScriptEnumCb(void *userdata, const char *dirname, const char *fname)
{
    std::vector<std::string> *names = (std::vector<std::string> *)userdata;
    size_t len = strlen(fname);

    (void)dirname;
    if (len > 4 && Mods_NameEq(fname + len - 4, ".lua"))
        names->push_back(fname);
    return SDL_ENUM_CONTINUE;
}

static SDL_EnumerationResult Mods_EnumerateCb(void *userdata, const char *dirname, const char *fname)
{
    std::vector<std::string> *names = (std::vector<std::string> *)userdata;
    std::string dir = std::string(dirname) + "/" + fname;
    std::vector<std::string> files;

    SDL_EnumerateDirectory(dir.c_str(), Mods_ScriptEnumCb, &files);
    if (!files.empty())
        names->push_back(fname);
    return SDL_ENUM_CONTINUE;
}

void ModsLua_Init(const char *gameDir, const ModsGameApi *api)
{
    std::vector<std::string> names;
    std::string modsDir;
    size_t i;

    s_game = api;
    s_gameDir = gameDir;
    modsDir = s_gameDir + "/Mods";
    if (!SDL_GetPathInfo(modsDir.c_str(), 0)) {
        Mods_Log("no Mods folder, modding off");
        return;
    }
    SDL_EnumerateDirectory(modsDir.c_str(), Mods_EnumerateCb, &names);
    std::sort(names.begin(), names.end());
    if (names.empty()) {
        Mods_Log("no mods in %s", modsDir.c_str());
        return;
    }

    s_L = luaL_newstate();
    Mods_OpenLibs(s_L);

    /* the sdw table and the object metatable */
    luaL_newmetatable(s_L, MOD_OBJ_MT);
    lua_pushcfunction(s_L, Mods_ObjToString);
    lua_setfield(s_L, -2, "__tostring");
    lua_newtable(s_L);
    luaL_setfuncs(s_L, s_objMethods, 0);
    lua_setfield(s_L, -2, "__index");
    lua_pop(s_L, 1);
    lua_newtable(s_L);
    luaL_setfuncs(s_L, s_sdwFuncs, 0);
    lua_pushstring(s_L, SDW_VERSION);
    lua_setfield(s_L, -2, "version");
    lua_setglobal(s_L, "sdw");
    ModsLua_RegisterUi(s_L); /* the ui.* table for the onMenu handlers (modmenu.cpp) */

    for (i = 0; i < names.size(); i++)
        Mods_LoadOne(names[i].c_str());
    Mods_Log("%d mod(s) from %s", (int)s_mods.size(), modsDir.c_str());
}

void ModsLua_Reload()
{
    std::string dir;

    if (s_gameDir.empty())
        return;
    dir = s_gameDir;
    ModsLua_Shutdown();
    ModsLua_Init(dir.c_str(), s_game);
}

/* one event (name) of every loaded mod, with argCount values already pushed (they stay in place while each handler
 * gets its own copies); errors are logged, never fatal. */
static void Mods_Fire(const char *name, int argCount)
{
    size_t i;
    int base;

    if (s_L == 0)
        return;
    base = lua_gettop(s_L) - argCount; /* the args are at base+1 .. base+argCount */
    for (i = 0; i < s_mods.size(); i++) {
        int a;

        lua_rawgeti(s_L, LUA_REGISTRYINDEX, s_mods[i].second);
        lua_getfield(s_L, -1, name);
        if (!lua_isfunction(s_L, -1)) {
            lua_pop(s_L, 2);
            continue;
        }
        for (a = 0; a < argCount; a++)
            lua_pushvalue(s_L, base + 1 + a);
        if (lua_pcall(s_L, argCount, 0, 0) != LUA_OK) {
            Mods_Log("%s %s: %s", s_mods[i].first.c_str(), name, lua_tostring(s_L, -1));
            lua_pop(s_L, 1);
            if (strcmp(name, "onMenu") == 0)
                ModMenu_RecoverWindows(); /* the failed handler's unbalanced ui.beginWindow()s */
        }
        lua_pop(s_L, 1); /* the environment */
    }
    lua_pop(s_L, argCount);
}

void ModsLua_FireLevelLoad(s32 level)
{
    s_generation++;
    s_currentLevel = level;
    s_levelLoaded = true;
    if (s_L == 0)
        return;
    lua_pushinteger(s_L, level);
    Mods_Fire("onLevelLoad", 1);
}

/* the mods' onMenu(): called with an ImGui frame open, while the overlay menu is shown (modmenu.cpp) */
void ModsLua_FireMenu()
{
    if (s_L == 0)
        return;
    Mods_Fire("onMenu", 0);
}

bool ModsLua_FreeCameraMode()
{
    return s_game && s_game->freeCameraMode();
}

void ModsLua_FireUpdate(s32 dt, s32 dtRaw)
{
    const bool *keys;
    int numKeys = 0;

    /* the keyboard snapshot (sdw.keyDown/keyPressed): this frame's becomes the previous frame's */
    memcpy(s_keysPrev, s_keysNow, sizeof(s_keysPrev));
    keys = SDL_GetKeyboardState(&numKeys);
    memset(s_keysNow, 0, sizeof(s_keysNow));
    if (keys && numKeys > 0)
        memcpy(s_keysNow, keys, numKeys < (int)SDL_SCANCODE_COUNT ? numKeys : (int)SDL_SCANCODE_COUNT);

    /* F4 reloads every mod (edge-triggered); a script's sdw.reload() lands here too */
    if (s_keysNow[SDL_SCANCODE_F4]) {
        if (!s_reloadKeyHeld)
            s_reloadPending = true;
        s_reloadKeyHeld = s_keysNow[SDL_SCANCODE_F4];
    } else {
        s_reloadKeyHeld = false;
    }
    if (s_reloadPending) {
        s_reloadPending = false;
        ModsLua_Reload();
        if (s_L && s_levelLoaded) { /* let the fresh mods re-apply their level tweaks (they never saw this level load) */
            lua_pushinteger(s_L, s_currentLevel);
            Mods_Fire("onLevelLoad", 1);
        }
    }
    if (s_L == 0)
        return;
    lua_pushinteger(s_L, dt);
    lua_pushinteger(s_L, dtRaw);
    Mods_Fire("onUpdate", 2);
}

void ModsLua_Shutdown()
{
    if (s_L) {
        lua_close(s_L);
        s_L = 0;
    }
    s_mods.clear();
}
