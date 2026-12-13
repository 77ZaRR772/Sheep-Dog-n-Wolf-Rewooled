#ifndef SDW_MODS_MODMENU_H
#define SDW_MODS_MODMENU_H

/* The mods' in-game overlay menu (modmenu.cpp): an ImGui overlay drawn on the swapchain at Present, toggled with F8.
 * While it is open the mods' onMenu() handlers run and draw with the ui.* Lua bindings. */

union SDL_Event; /* SDL3's SDL_Event is a union */
struct SDL_GPUDevice;
struct SDL_Window;
struct SDL_GPUCommandBuffer;
struct SDL_GPUTexture;

/* the SDL event loop's events (input for the overlay). */
void ModMenu_ProcessEvent(const SDL_Event *event);

/* the overlay is open (mods' onMenu runs). */
bool ModMenu_IsOpen();

/* closes the ui.beginWindow()s a mod's failed onMenu left open (called after a Lua error inside onMenu). */
void ModMenu_RecoverWindows();

/* the accumulated mouse wheel notches, cleared by the read (sdw.mouseWheel()). */
int ModMenu_WheelDelta();

/* whether the mouse button (SDL's numbering: 1 left, 2 middle, 3 right) was pressed since the last read; the read
 * clears it (sdw.mousePressed). */
int ModMenu_MouseClicked(int button);

/* one overlay frame: draws the mods' onMenu UIs onto the swapchain (after the game's blit, before submit).
 * Lazy-initialises ImGui on first call. */
void ModMenu_Frame(SDL_GPUDevice *gpu, SDL_Window *window, SDL_GPUCommandBuffer *cmd, SDL_GPUTexture *swapchain);

void ModMenu_Shutdown();

/* modlua.cpp calls this when it creates the Lua state; implemented in modmenu.cpp: registers the ui.* bindings. */
struct lua_State;
void ModsLua_RegisterUi(lua_State *L);

#endif
