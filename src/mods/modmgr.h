#ifndef SDW_MODS_MODMGR_H
#define SDW_MODS_MODMGR_H

/* The Lua modding API (modmgr.cpp): loads the mods of <game folder>/Mods/<name>/mod.lua and calls their
 * onLevelLoad(level) / onUpdate(dt) handlers. */

/* scans the Mods folder and loads every mod; cheap when Mods does not exist. Call once the game folder is known. */
void Mods_Init(const char *gameDir);

/* drops every mod and reloads the Mods folder (the F4 hot reload). */
void Mods_Reload();

/* the mods' onLevelLoad(level): after a level's objects were created. Invalidates every object handle of the
 * previous level. */
void Mods_OnLevelLoad();

/* the death/mini restart (Scenaric_ResetAll): every object was Reset, none was destroyed. The mods' handlers
 * re-fire, but the per-object state (scales, private models) stays - the objects are the same. */
void Mods_OnLevelReset();

/* the mods' onUpdate(dt, dtRaw): every frame, at the end of Scenaric_UpdateAll. Also the hot-reload key check. */
void Mods_OnUpdate();

/* closes the Lua state. */
void Mods_Shutdown();

/* the mods' per-object scale (modmgr.cpp): scenaric_loop's render passes draw through this so a scaled object
 * renders scaled (its RenderScaled instead of its Render). */
class ScnObject;
void Mods_RenderObject(ScnObject *obj);

/* the free camera's pad/keyboard movement switch (the mods' overlay can turn it off, mouse stays): camera.cpp's
 * Camera_UpdateDebugFreeCam reads it, a mod sets it through sdw.camKeyboard(on). */
void Mods_SetCamKeyboard(int on);
int Mods_CamKeyboardEnabled();

#endif
