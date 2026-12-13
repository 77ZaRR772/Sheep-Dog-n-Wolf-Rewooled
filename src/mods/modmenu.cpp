/*
 * The mods' in-game overlay menu (modmenu.h): an ImGui overlay on the swapchain, toggled with TAB while the
 * free camera (F5) is active.
 *
 * Everything happens at Present (ModMenu_Frame): the ImGui frame is opened, every mod's onMenu() runs (its ui.*
 * calls draw), and the result is rendered onto the swapchain in a load-op render pass after the game's blit.
 * No game headers here (the `struct FILE;` clash, see modlua.cpp) - the Lua state and the mods' event dispatch
 * come from modlua.cpp.
 */
#include "modmenu.h"
#include "modlua.h"

#include <SDL3/SDL.h>

#include <imgui.h>
#include <imgui_impl_sdl3.h>
#include <imgui_impl_sdlgpu3.h>

extern "C" {
#include <lua.h>
#include <lauxlib.h>
}

/* platform.h's declaration (its include pulls sdk/crt.h, no better than sdw_classes.h here) */
extern void Platform_Log(const char *fmt, ...);

static bool s_ready;       /* ImGui and its backends are initialised */
static bool s_open;        /* the overlay is shown */
static bool s_toggleHeld;  /* TAB edge */
static bool s_closeWanted; /* a script's ui.closeMenu() */
static bool s_mouseFreed;  /* we switched the window out of relative mouse mode while the overlay is open */
static float s_wheel;      /* mouse wheel notches since the last ModMenu_WheelDelta() */
static u32 s_clicks;       /* mouse buttons pressed since the last ModMenu_MouseClicked() (bit per SDL button) */
static int s_uiDepth;      /* the open ui.beginWindow() count of the onMenu running now */

/* the accumulated mouse wheel notches, cleared by the read (sdw.mouseWheel(): the event loop's wheel for scripts,
 * separate from the game's own zoom wheel). */
int ModMenu_WheelDelta()
{
    int delta = (int)s_wheel;

    s_wheel = 0;
    return delta;
}

/* whether the button (SDL's numbering: 1 left, 2 middle, 3 right) was pressed since the last read; the read
 * clears it (sdw.mousePressed). */
int ModMenu_MouseClicked(int button)
{
    u32 bit = 1u << (button & 7);
    int was = (s_clicks & bit) != 0;

    s_clicks &= ~bit;
    return was;
}

/* closes the ui.beginWindow()s a mod's failed onMenu left open (a Lua error between Begin and End would
 * otherwise trip ImGui's "Missing End()" assert). */
void ModMenu_RecoverWindows()
{
    while (s_uiDepth-- > 0)
        ImGui::End();
    s_uiDepth = 0;
}

bool ModMenu_IsOpen()
{
    return s_open;
}

void ModMenu_ProcessEvent(const SDL_Event *event)
{
    if (event->type == SDL_EVENT_MOUSE_WHEEL)
        s_wheel += event->wheel.y;
    else if (event->type == SDL_EVENT_MOUSE_BUTTON_DOWN)
        s_clicks |= 1u << (event->button.button & 7);
    if (s_ready)
        ImGui_ImplSDL3_ProcessEvent(event);
}

/* ------------------------------------------------------------------------------------------------ the ui.* Lua bindings
 * Valid inside onMenu only (an ImGui frame is open then). */

static int Ui_BeginWindow(lua_State *L)
{
    lua_pushboolean(L, ImGui::Begin(luaL_checkstring(L, 1)));
    s_uiDepth++; /* every Begin pairs with an End, whatever it returned */
    return 1;
}

static int Ui_EndWindow(lua_State *L)
{
    (void)L;
    ImGui::End();
    if (s_uiDepth > 0)
        s_uiDepth--;
    return 0;
}

static int Ui_Text(lua_State *L)
{
    ImGui::TextUnformatted(luaL_checkstring(L, 1));
    return 0;
}

static int Ui_Button(lua_State *L)
{
    lua_pushboolean(L, ImGui::Button(luaL_checkstring(L, 1)));
    return 1;
}

/* ui.checkbox(label, value) -> value (the new one); ui.setTooltip? no. */
static int Ui_Checkbox(lua_State *L)
{
    bool value = lua_toboolean(L, 2);

    ImGui::Checkbox(luaL_checkstring(L, 1), &value);
    lua_pushboolean(L, value);
    return 1;
}

/* ui.sliderInt(label, value, min, max) -> value */
static int Ui_SliderInt(lua_State *L)
{
    int value = (int)luaL_checkinteger(L, 2);
    int vmin = (int)luaL_checkinteger(L, 3);
    int vmax = (int)luaL_checkinteger(L, 4);

    ImGui::SliderInt(luaL_checkstring(L, 1), &value, vmin, vmax);
    lua_pushinteger(L, value);
    return 1;
}

/* ui.combo(label, {items}, selected) -> selected (1-based, like Lua) */
static int Ui_Combo(lua_State *L)
{
    const char *label = luaL_checkstring(L, 1);
    int selected = (int)luaL_checkinteger(L, 3);
    int n = (int)luaL_len(L, 2);
    const char *preview = "";
    int i;

    luaL_checktype(L, 2, LUA_TTABLE);
    if (selected >= 1 && selected <= n && lua_geti(L, 2, selected) == LUA_TSTRING)
        preview = lua_tostring(L, -1);
    lua_pop(L, 1);
    if (ImGui::BeginCombo(label, preview)) {
        for (i = 1; i <= n; i++) {
            const char *item = "";
            if (lua_geti(L, 2, i) == LUA_TSTRING)
                item = lua_tostring(L, -1);
            if (ImGui::Selectable(item, i == selected))
                selected = i;
            if (i == selected)
                ImGui::SetItemDefaultFocus();
            lua_pop(L, 1);
        }
        ImGui::EndCombo();
    }
    lua_pushinteger(L, selected);
    return 1;
}

static int Ui_SameLine(lua_State *L)
{
    (void)L;
    ImGui::SameLine();
    return 0;
}

static int Ui_Separator(lua_State *L)
{
    (void)L;
    ImGui::Separator();
    return 0;
}

/* ui.closeMenu(): close the overlay (a menu button that starts a placement mode and the like). */
static int Ui_CloseMenu(lua_State *L)
{
    (void)L;
    s_closeWanted = true;
    return 0;
}

void ModsLua_RegisterUi(lua_State *L)
{
    static const luaL_Reg uiFuncs[] = {
        {"beginWindow", Ui_BeginWindow}, {"endWindow", Ui_EndWindow}, {"text", Ui_Text},
        {"button", Ui_Button},           {"checkbox", Ui_Checkbox},   {"sliderInt", Ui_SliderInt},
        {"combo", Ui_Combo},             {"sameLine", Ui_SameLine},   {"separator", Ui_Separator},
        {"closeMenu", Ui_CloseMenu},     {0, 0},
    };

    lua_newtable(L);
    luaL_setfuncs(L, uiFuncs, 0);
    lua_setglobal(L, "ui");
}

/* ------------------------------------------------------------------------------------------------ the overlay frame */

static void ModMenu_Init(SDL_GPUDevice *gpu, SDL_Window *window)
{
    ImGui_ImplSDLGPU3_InitInfo info;

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGui::GetIO().IniFilename = 0; /* no imgui.ini next to the game */
    ImGui::GetIO().ConfigFlags &= ~ImGuiConfigFlags_NavEnableKeyboard; /* TAB is ours */
    ImGui::StyleColorsDark();
    if (!ImGui_ImplSDL3_InitForSDLGPU(window)) {
        Platform_Log("[mods] ImGui SDL3 backend failed to init");
        return;
    }
    info.Device = gpu;
    info.ColorTargetFormat = SDL_GetGPUSwapchainTextureFormat(gpu, window);
    info.MSAASamples = SDL_GPU_SAMPLECOUNT_1;
    if (!ImGui_ImplSDLGPU3_Init(&info)) {
        Platform_Log("[mods] ImGui SDL-GPU backend failed to init");
        ImGui_ImplSDL3_Shutdown();
        return;
    }
    s_ready = true;
    if (SDL_getenv("SDW_MENU_TEST")) /* headless smoke test: the overlay opens at startup */
        s_open = true;
    Platform_Log("[mods] overlay menu ready (TAB in free camera mode toggles it)");
}

void ModMenu_Frame(SDL_GPUDevice *gpu, SDL_Window *window, SDL_GPUCommandBuffer *cmd, SDL_GPUTexture *swapchain)
{
    const bool *keys = SDL_GetKeyboardState(0);
    SDL_GPUColorTargetInfo color;
    SDL_GPURenderPass *pass;

    if (!s_ready)
        ModMenu_Init(gpu, window);
    if (!s_ready || swapchain == 0)
        return;

    /* TAB toggles the overlay, but only while the free camera (F5) is active: the overlay is a build/debug
     * tool and needs the mouse, which the free camera holds in relative mode. Leaving free cam closes it. */
    {
        bool freeCam = ModsLua_FreeCameraMode() != 0;
        bool wantOpen = s_open;

        if (SDL_getenv("SDW_MENU_TEST"))
            freeCam = true; /* the smoke test has no input */
        if (!freeCam)
            wantOpen = false;
        else if (keys[SDL_SCANCODE_TAB]) {
            if (!s_toggleHeld)
                wantOpen = !s_open;
            s_toggleHeld = true;
        } else {
            s_toggleHeld = false;
        }
        if (s_closeWanted) {
            wantOpen = false;
            s_closeWanted = false;
        }
        if (wantOpen != s_open) {
            s_open = wantOpen;
            if (s_open) {
                if (SDL_GetWindowRelativeMouseMode(window)) {
                    SDL_SetWindowRelativeMouseMode(window, false); /* free the cursor for the menu */
                    s_mouseFreed = true;
                }
            } else if (s_mouseFreed) {
                SDL_HideCursor(); /* the game's no-cursor state again */
                if (freeCam)
                    SDL_SetWindowRelativeMouseMode(window, true);
                s_mouseFreed = false;
            }
        }
    }

    ImGui_ImplSDLGPU3_NewFrame();
    ImGui_ImplSDL3_NewFrame();
    ImGui::NewFrame();
    if (s_open) {
        SDL_ShowCursor(); /* the game hides the OS cursor over its window; the overlay needs it back */
        s_uiDepth = 0;
        ModsLua_FireMenu();
    }
    ImGui::Render();

    Imgui_ImplSDLGPU3_PrepareDrawData(ImGui::GetDrawData(), cmd);
    SDL_zero(color);
    color.texture = swapchain;
    color.load_op = SDL_GPU_LOADOP_LOAD; /* over the game's blit */
    color.store_op = SDL_GPU_STOREOP_STORE;
    pass = SDL_BeginGPURenderPass(cmd, &color, 1, 0);
    if (pass) {
        ImGui_ImplSDLGPU3_RenderDrawData(ImGui::GetDrawData(), cmd, pass);
        SDL_EndGPURenderPass(pass);
    }
}

void ModMenu_Shutdown()
{
    if (!s_ready)
        return;
    ImGui_ImplSDLGPU3_Shutdown();
    ImGui_ImplSDL3_Shutdown();
    ImGui::DestroyContext();
    s_ready = false;
    s_open = false;
}
