#ifndef SDW_MODS_MODLUA_H
#define SDW_MODS_MODLUA_H

/* The Lua runtime of the modding API (modlua.cpp). Kept free of the game's headers: sdw_classes.h forward-declares
 * `struct FILE`, which no system header (stdio.h, via SDL or Lua) tolerates in the same translation unit. The game
 * objects it manipulates are opaque; the game side (modmgr.cpp) hands it the accessors below. */
#include "sdw_types.h"

struct ModsGameApi {
    u32 (*objectCount)();                                    /* the level's active objects (g_scnActive) */
    void *(*objectAt)(u32 i);
    u32 (*objectClassId)(void *obj);
    void (*objectPos)(void *obj, s16 out3[3]);
    void (*objectSetPos)(void *obj, const s16 in3[3]);
    void (*objectRot)(void *obj, s16 out3[3]);
    void (*objectSetRot)(void *obj, const s16 in3[3]);
    u32 (*objectFlags)(void *obj);
    void (*objectSetFlags)(void *obj, u32 flags);
    bool (*objectHasProps)(void *obj);                       /* the object has a WAR record with a property block */
    u32 (*objectGetProp)(void *obj, u32 offset);             /* the u32 at record + 0x14 + offset */
    void (*objectSetProp)(void *obj, u32 offset, u32 value);
    u32 (*objectReadU32)(void *obj, u32 offset);             /* raw object memory: the u32 at obj + offset */
    void (*objectWriteU32)(void *obj, u32 offset, u32 value);
    const void *(*objectRecord)(void *obj);                  /* the object's WAR record, 0 when it has none */
    void (*objectSetCollidable)(void *obj, bool on);         /* the object's collision */
    void (*objectRemove)(void *obj);                         /* RemoveFromWorld: the object leaves the level */
    /* spawns an object of classId by cloning the given donor record (its model and designer properties stay valid
     * for the level), at pos. The record copy lives on the level heap. 0 on failure. */
    void *(*objectSpawn)(u32 classId, const void *donorRecord, u32 recordSize, const s16 pos[3]);
    bool (*freeCameraMode)();                                /* the debug free camera (F5) is on */
    void (*cameraPosDir)(s16 posOut[3], float dirOut[3]);    /* the camera's position and forward vector */
    /* the y of the static level geometry under (x, y, z) (the search starts a bit above y and points down);
     * false when nothing is there. */
    bool (*groundY)(s16 x, s16 y, s16 z, s16 *outY);
    /* the object's render scale (0x400 = 1.0 per axis) and yaw (4096 per turn) for its collision: the collision
     * boxes follow (a private scaled copy of the model's box list, each box rewrapped to the axis-aligned box of
     * the rotated box). */
    void (*objectSetScale)(void *obj, s16 sx, s16 sy, s16 sz, s16 rotY);
};

/* scans <gameDir>/Mods and loads every <name>/mod.lua; a no-op without a Mods folder. */
void ModsLua_Init(const char *gameDir, const ModsGameApi *api);

/* drops every mod and reloads the Mods folder. */
void ModsLua_Reload();

/* the mods' onLevelLoad(level); invalidates the previous level's object handles. */
void ModsLua_FireLevelLoad(s32 level);

/* the mods' onUpdate(dt, dtRaw) and the F4 hot-reload key check. */
void ModsLua_FireUpdate(s32 dt, s32 dtRaw);

/* the mods' onMenu(), with an ImGui frame open (the overlay menu, modmenu.cpp). */
void ModsLua_FireMenu();

/* the debug free camera (F5) is on (modmenu.cpp gates its overlay with it). */
bool ModsLua_FreeCameraMode();

void ModsLua_Shutdown();

#endif
