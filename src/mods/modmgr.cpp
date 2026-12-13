/*
 * The game side of the Lua modding API (modmgr.h): the accessors the Lua runtime (modlua.cpp) reaches the game's
 * objects with, and the entry points the game code calls.
 *
 * A mod is a folder of the game folder's Mods folder with a mod.lua in it:
 *
 *     Mods/
 *       01-my-mod/
 *         mod.lua
 *
 * Folder names sort the mods (start them with numbers to order the mods, as with language packs). Each mod.lua runs
 * in its own environment and may define onLevelLoad(level) and onUpdate(dt, dtRaw). The API they see:
 *
 *     sdw.log(...)                     a line in the game's log
 *     sdw.level()                      the current scene number
 *     sdw.version                      the game's version string
 *     sdw.findObjects([class])         an array of the level's objects; class is a name ("Sheep") or a CLASSID_*
 *     sdw.classes()                    an array of the class names, by class id
 *     sdw.reload()                     reload every mod (the F4 key does the same)
 *     object:valid()                   the object is still in the loaded level
 *     object:classId() / object:className()
 *     object:pos() / object:setPos(x, y, z)
 *     object:rot() / object:setRot(x, y, z)
 *     object:flags()                   the object's ScnObjFlags
 *     object:props()                   the names of the object's designer properties
 *     object:getProp(name) / object:setProp(name, value)   a designer property of the object's WAR record by its
 *                                                          name in src/include/scenaric_props.h (case-insensitive)
 *
 * F4 reloads every mod without restarting the game.
 */
#include "sdw_types.h"
#include "sdw_enums.h"
#include "../sdk/win32.h"
#include "../sdk/d3d7.h"
#include "../sdk/crt.h"
#include "sdw_classes.h"
#include "../app/app_main.h"
#include "../engine/progress.h"
#include "../engine/scenaric.h"
#include "../engine/game_state.h"
#include "../engine/collide.h"
#include "../engine/tex_table.h" /* Texture_AliasResource: a scaled object's private model renders the mesh */
#include "../engine/time.h"
#include "modmgr.h"
#include "modlua.h"
#include "modmenu.h"

/* ---- the SdwFilePtr runtime-pointer registry (sdw_fileptr.h) ----
 * WAR/DAV fields hold 32-bit offsets into their file's blob; a runtime pointer (a mod's scaled box list on the
 * level heap) is registered here and the field keeps 0x80000000 | slot. Never freed: the slots are few and a stale
 * pointer is never written back to a file. */
#define SDW_FILEPTR_REGISTRY_MAX 4096

static void *s_filePtrRegistry[SDW_FILEPTR_REGISTRY_MAX];
static u32 s_filePtrRegistryCount;

u32 SdwFilePtr_Register(void *p)
{
    u32 slot = s_filePtrRegistryCount++ % SDW_FILEPTR_REGISTRY_MAX;

    s_filePtrRegistry[slot] = p;
    return 0x80000000u | slot;
}

void *SdwFilePtr_FromRegistry(u32 handle)
{
    u32 slot = handle & 0x7fffffffu;

    if (slot >= SDW_FILEPTR_REGISTRY_MAX)
        return 0;
    return s_filePtrRegistry[slot];
}

/* ---- the mods' per-object scale and private collision boxes ----
 * The render side is a side table the render passes consult (Mods_RenderObject). The collision side: the box list
 * is the MODEL's, shared by every object of the kind, so an object whose boxes a mod touches (a scale, a rotation,
 * a setCollidable) first gets a shallow private model with its own copy of the boxes; joints and the anim table
 * stay shared, and the clone is registered as an alias of the model's mesh so the draw still finds it. Both the
 * model clone and the box lists live on the level heap. */
#define MODS_SCALE_MAX 128
#define MODS_SCALE_ONE 0x400 /* the game's fixed-point 1.0 for scales (1024) */

struct ModScaleEntry {
    ScnObject *obj;
    Model *origModel;  /* the object's shared model before the first scale */
    Model *cloneModel; /* the object's private model (origModel's shallow copy, an alias of its mesh) */
    Vec3s scale;       /* 0x400 = 1.0 */
};

static ModScaleEntry s_scales[MODS_SCALE_MAX];
static u32 s_scaleCount;

static ModScaleEntry *Mods_FindScale(ScnObject *obj)
{
    u32 i;

    for (i = 0; i < s_scaleCount; i++)
        if (s_scales[i].obj == obj)
            return &s_scales[i];
    return 0;
}

void Mods_RenderObject(ScnObject *obj)
{
    ModScaleEntry *e = Mods_FindScale(obj);

    if (e)
        obj->RenderScaled(&g_camera, &e->scale);
    else
        obj->Render(&g_camera);
}

/* the object's scale entry, made on first use; with makeClone the private model is made too (its boxes field is a
 * WAR offset slot, which the SdwFilePtr registry points at the level heap). 0 only when the table is full. */
static ModScaleEntry *Mods_EnsureScaleEntry(ScnObject *obj, int makeClone)
{
    ModScaleEntry *e = Mods_FindScale(obj);

    if (e == 0) {
        if (s_scaleCount >= MODS_SCALE_MAX)
            return 0;
        e = &s_scales[s_scaleCount++];
        e->obj = obj;
        e->origModel = obj->inst_model;
        e->cloneModel = 0;
        e->scale.x = e->scale.y = e->scale.z = MODS_SCALE_ONE;
    }
    if (makeClone && e->cloneModel == 0 && e->origModel != 0) {
        e->cloneModel = (Model *)g_scenaricLevelHeap.Alloc(sizeof(Model));
        if (e->cloneModel == 0)
            return e;
        memcpy(e->cloneModel, e->origModel, sizeof(Model));
        e->cloneModel->boxes = (ModelBoxList *)0;
        if (Texture_AliasResource(e->origModel, e->cloneModel))
            obj->inst_model = e->cloneModel;
    }
    return e;
}

/* (re)builds the entry's private box list from the ORIGINAL model's boxes: scaled, turned by rotY (4096 per turn)
 * and rewrapped to the axis-aligned bounds of the turned box (the game's boxes are always axis-aligned; for a
 * 90-degree step the wrap is exact). Repeated calls don't compound. */
static void Mods_CloneBoxes(ModScaleEntry *e, s16 sx, s16 sy, s16 sz, s16 rotY)
{
    ModelBoxList *origBoxes, *boxClone;
    double sn, cs;
    u32 i, n;

    if (e->origModel == 0)
        return;
    origBoxes = e->origModel->boxes;
    if (origBoxes == 0)
        return;
    n = origBoxes->count;
    boxClone = (ModelBoxList *)g_scenaricLevelHeap.Alloc(sizeof(u32) + n * sizeof(CollBox));
    if (boxClone == 0)
        return;
    boxClone->count = n;
    cs = cos(rotY * (3.14159265358979323846 * 2 / 4096));
    sn = sin(rotY * (3.14159265358979323846 * 2 / 4096));
    for (i = 0; i < n; i++) {
        const CollBox *b = &origBoxes->boxes[i];
        CollBox *d = &boxClone->boxes[i];
        s32 xs[2], zs[2];
        s32 loX, hiX, loZ, hiZ;
        int cx, cz;

        *d = *b;
        xs[0] = b->min.x * sx >> 10; /* the scaled box's corners, then turned by rotY */
        xs[1] = b->max.x * sx >> 10;
        zs[0] = b->min.z * sz >> 10;
        zs[1] = b->max.z * sz >> 10;
        loX = hiX = loZ = hiZ = 0;
        for (cx = 0; cx < 2; cx++)
            for (cz = 0; cz < 2; cz++) {
                double rx = xs[cx] * cs + zs[cz] * sn;
                double rz = -xs[cx] * sn + zs[cz] * cs;

                if (cx + cz) {
                    if ((s32)rx < loX) loX = (s32)rx;
                    if ((s32)rx > hiX) hiX = (s32)rx;
                    if ((s32)rz < loZ) loZ = (s32)rz;
                    if ((s32)rz > hiZ) hiZ = (s32)rz;
                } else {
                    loX = hiX = (s32)rx;
                    loZ = hiZ = (s32)rz;
                }
            }
        d->min.x = (s16)loX;
        d->min.y = (s16)(b->min.y * sy >> 10);
        d->min.z = (s16)loZ;
        d->max.x = (s16)hiX;
        d->max.y = (s16)(b->max.y * sy >> 10);
        d->max.z = (s16)hiZ;
    }
    e->cloneModel->boxes = boxClone;
}

/* sets the object's scale (0x400 = 1.0) and collision yaw (4096 per turn): the render side takes effect at once,
 * the collision side rebuilds the private box list. */
static void ModsGame_ObjectSetScale(void *vobj, s16 sx, s16 sy, s16 sz, s16 rotY)
{
    ScnObject *obj = (ScnObject *)vobj;
    ModScaleEntry *e;

    if (sx <= 0 || sy <= 0 || sz <= 0)
        return;
    if (sx == MODS_SCALE_ONE && sy == MODS_SCALE_ONE && sz == MODS_SCALE_ONE && rotY == 0 &&
        Mods_FindScale(obj) == 0)
        return; /* nothing to do: the shared model is already unit-scale */
    e = Mods_EnsureScaleEntry(obj, 1);
    if (e == 0)
        return;
    e->scale.x = sx;
    e->scale.y = sy;
    e->scale.z = sz;
    if (e->cloneModel != 0)
        Mods_CloneBoxes(e, sx, sy, sz, rotY);
}

/* ---- the accessors modlua.cpp reaches the objects with ---- */

static u32 ModsGame_ObjectCount()
{
    return g_scnActiveHigh;
}

static void *ModsGame_ObjectAt(u32 i)
{
    return g_scnActive[i];
}

static u32 ModsGame_ObjectClassId(void *obj)
{
    return ((ScnObject *)obj)->classId;
}

static void ModsGame_ObjectPos(void *obj, s16 out3[3])
{
    ScnObject *o = (ScnObject *)obj;

    out3[0] = o->pos.x;
    out3[1] = o->pos.y;
    out3[2] = o->pos.z;
}

/* SetPosition is virtual: it keeps the collision grid's occupancy in sync (a plain pos write corrupts it). The
 * WAR record's position field (+0x4) is updated too, so the death restart (Scenaric_ResetAll's Reset) restores
 * the position a mod moved the object to. */
static void ModsGame_ObjectSetPos(void *obj, const s16 in3[3])
{
    Vec3s v;
    void *record;

    v.x = in3[0];
    v.y = in3[1];
    v.z = in3[2];
    ((ScnObject *)obj)->SetPosition(&v);
    record = ((ScnObject *)obj)->Record();
    if (record != 0)
        *(Vec3s *)((u8 *)record + 4) = v;
}

static void ModsGame_ObjectRot(void *obj, s16 out3[3])
{
    ScnObject *o = (ScnObject *)obj;

    out3[0] = o->rot.x;
    out3[1] = o->rot.y;
    out3[2] = o->rot.z;
}

static void ModsGame_ObjectSetRot(void *obj, const s16 in3[3])
{
    ScnObject *o = (ScnObject *)obj;

    o->rot.x = in3[0];
    o->rot.y = in3[1];
    o->rot.z = in3[2];
}

static u32 ModsGame_ObjectFlags(void *obj)
{
    return ((ScnObject *)obj)->flags;
}

static void ModsGame_ObjectSetFlags(void *obj, u32 flags)
{
    ((ScnObject *)obj)->flags = (u16)flags;
}

/* the object has a WAR record (the record's header is 0x14 bytes; the designer properties follow) */
static bool ModsGame_ObjectHasProps(void *obj)
{
    return ((ScnObject *)obj)->Record() != 0;
}

static u32 ModsGame_ObjectGetProp(void *obj, u32 offset)
{
    return *(u32 *)((u8 *)((ScnObject *)obj)->Record() + 0x14 + offset);
}

static void ModsGame_ObjectSetProp(void *obj, u32 offset, u32 value)
{
    *(u32 *)((u8 *)((ScnObject *)obj)->Record() + 0x14 + offset) = value;
}

/* raw object memory: the u32 at obj + offset (the live fields, where the WAR record is only the load-time copy) */
static u32 ModsGame_ObjectReadU32(void *obj, u32 offset)
{
    return *(u32 *)((u8 *)obj + offset);
}

static void ModsGame_ObjectWriteU32(void *obj, u32 offset, u32 value)
{
    *(u32 *)((u8 *)obj + offset) = value;
}

static const void *ModsGame_ObjectRecord(void *obj)
{
    return ((ScnObject *)obj)->Record();
}

/* the collision toggle is per object: the box list is the MODEL's (shared by every object of the kind), so the
 * object first gets a private copy of it - otherwise one preview's collision toggle would switch every twin's
 * (and a removed object would leave the shared boxes switched off) */
static void ModsGame_ObjectSetCollidable(void *obj, bool on)
{
    ScnObject *o = (ScnObject *)obj;
    ModScaleEntry *e = Mods_EnsureScaleEntry(o, 1);

    if (e != 0 && e->cloneModel != 0 && e->cloneModel->boxes == 0)
        Mods_CloneBoxes(e, MODS_SCALE_ONE, MODS_SCALE_ONE, MODS_SCALE_ONE, 0);
    o->SetCollidable(on ? 1 : 0);
}

/* RemoveFromWorld: the object leaves the grid and the active list (its memory dies with the level's heap) */
static void ModsGame_ObjectRemove(void *obj)
{
    ModScaleEntry *e = Mods_FindScale((ScnObject *)obj);

    if (e) /* the heap memory may be handed out to another object: drop the stale scale entry */
        *e = s_scales[--s_scaleCount];
    ((ScnObject *)obj)->RemoveFromWorld();
}

static bool ModsGame_FreeCameraMode()
{
    return g_camDebugMode != 0;
}

/* the camera's position and forward vector (the view matrix's Z row is fixed-point 4.12) */
static void ModsGame_CameraPosDir(s16 posOut[3], float dirOut[3])
{
    posOut[0] = g_camera.pos.x;
    posOut[1] = g_camera.pos.y;
    posOut[2] = g_camera.pos.z;
    dirOut[0] = g_camera.viewMatS.rot[6] / 4096.0f;
    dirOut[1] = g_camera.viewMatS.rot[7] / 4096.0f;
    dirOut[2] = g_camera.viewMatS.rot[8] / 4096.0f;
}

/* the y of the static level geometry under (x, y, z): the collision code's own ground ray (static triangles,
 * the highest surface at or below a bit above y). False when nothing is there. */
extern "C" s16 Collide_GroundYRay(Vec3s *pos, Vec3s *outNormal, s16 minY);
static bool ModsGame_GroundY(s16 x, s16 y, s16 z, s16 *outY)
{
    Vec3s point, normal;
    s16 h;

    point.x = x;
    point.y = y;
    point.z = z;
    h = Collide_GroundYRay(&point, &normal, y + 128);
    if (h >= 32000)
        return false;
    *outY = h;
    return true;
}

/* Spawns an object of classId by cloning a donor's WAR record (mailbox.cpp's spawned floating boxes are the
 * in-game precedent). The copy lives on the level heap, so it dies with the level. The record's position field
 * (+0x4, a Vec3s) is set to pos. */
static void *ModsGame_ObjectSpawn(u32 classId, const void *donorRecord, u32 recordSize, const s16 pos[3])
{
    void *copy = g_scenaricLevelHeap.Alloc(recordSize);
    ScnObject *obj;
    Vec3s v;

    if (copy == 0)
        return 0;
    memcpy(copy, donorRecord, recordSize);
    v.x = pos[0];
    v.y = pos[1];
    v.z = pos[2];
    *(Vec3s *)((u8 *)copy + 4) = v;
    obj = Scenaric_CreateObject((u16)classId, copy);
    if (obj == 0)
        return 0;
    obj->PostLoadInit();
    obj->AddToWorld(&v);
    return obj;
}

/* the free camera's pad/keyboard movement switch (modmgr.h) */
static int s_camKeyboardEnabled = 1;

void Mods_SetCamKeyboard(int on)
{
    s_camKeyboardEnabled = on != 0;
}

int Mods_CamKeyboardEnabled()
{
    return s_camKeyboardEnabled;
}

static const ModsGameApi s_modsGameApi = {
    ModsGame_ObjectCount,   ModsGame_ObjectAt,      ModsGame_ObjectClassId, ModsGame_ObjectPos,
    ModsGame_ObjectSetPos,  ModsGame_ObjectRot,     ModsGame_ObjectSetRot,  ModsGame_ObjectFlags,
    ModsGame_ObjectSetFlags, ModsGame_ObjectHasProps, ModsGame_ObjectGetProp, ModsGame_ObjectSetProp,
    ModsGame_ObjectReadU32, ModsGame_ObjectWriteU32,
    ModsGame_ObjectRecord, ModsGame_ObjectSetCollidable, ModsGame_ObjectRemove, ModsGame_ObjectSpawn,
    ModsGame_FreeCameraMode, ModsGame_CameraPosDir, ModsGame_GroundY, ModsGame_ObjectSetScale,
};

/* ---- the entry points the game calls ---- */

void Mods_Init(const char *gameDir)
{
    ModsLua_Init(gameDir, &s_modsGameApi);
}

void Mods_Reload()
{
    ModsLua_Reload();
}

void Mods_OnLevelLoad()
{
    s_scaleCount = 0; /* the scaled objects and their cloned models died with the level's heap */
    ModsLua_FireLevelLoad(g_pProgress->currentLevel);
}

void Mods_OnLevelReset()
{
    /* the objects survived (Scenaric_ResetAll just Reset them): the scale table stays valid - the private models
     * are on the level heap, which a reset keeps. Only the mods' handlers re-fire. */
    ModsLua_FireLevelLoad(g_pProgress->currentLevel);
}

void Mods_OnUpdate()
{
    ModsLua_FireUpdate(g_dt, g_dtRaw);
}

void Mods_Shutdown()
{
    ModMenu_Shutdown();
    ModsLua_Shutdown();
}
