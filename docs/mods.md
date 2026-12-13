# Mods

Rewooled runs Lua mods: scripts that see and change the live level's objects. A mod needs no tools and never touches
the game's files.

## Installing a mod

A mod is a folder with `.lua` files in it, in the game folder's `Mods` folder (beside `Levels`; make it if it isn't
there):

```
Mods/
  01-hard-mode/
    01-util.lua
    02-main.lua
```

A folder's files run in name order and share one environment (split a mod into files freely; a single `mod.lua`
works too). Mods load in folder-name order; start the names with numbers of the same length to order them
(`01-...`, `02-...`), as with language packs. Start the game: each mod's loading is logged (`[mods] ...`). While
playing, **F4** reloads every mod — the current level's `onLevelLoad` fires again, so tweaks re-apply without
restarting.

## The overlay menu

**TAB** toggles the mods' overlay menu (an ImGui overlay drawn over the game), but only while the free camera
(F5) is active — the overlay needs the mouse, which the free camera otherwise holds; leaving free camera closes
it. While the overlay is open the free camera holds still and the OS cursor (normally hidden over the game) is
back. While it is open, every mod's
`onMenu()` handler runs and can draw windows with the `ui.*` table:

```lua
local speed = 3
function onMenu()
    if ui.beginWindow("My mod") then
        ui.text("Settings")
        speed = ui.sliderInt("Speed", speed, 1, 10)
        if ui.button("Do the thing") then
            sdw.log("did the thing")
        end
    end
    ui.endWindow()
end
```

`ui.*` (valid inside `onMenu` only): `beginWindow(name)`/`endWindow()`, `text(s)`, `button(label)` → clicked,
`checkbox(label, value)` → value, `sliderInt(label, value, min, max)` → value,
`combo(label, {items}, selected)` → selected (1-based), `sameLine()`, `separator()`, `closeMenu()` (closes the
overlay — for a button that starts an in-world mode).

## What a mod looks like

Each `mod.lua` runs in its own environment (its globals don't leak into other mods) and may define two event
handlers:

```lua
local frames = 0

function onLevelLoad(level)
    frames = 0
    sdw.log("level", level, "loaded")
    for _, sheep in ipairs(sdw.findObjects("Sheep")) do
        sheep:setFlags(sheep:flags() | 0x0800)   -- every sheep is invisible (but still there!)
    end
end

function onUpdate(dt, dtRaw)
    frames = frames + 1
end
```

A script error is logged and the game keeps running; it never crashes the game.

## The `sdw` table

- `sdw.log(...)` — a line in the game's log (also as `print`).
- `sdw.level()` — the current scene number (0..17 for the levels; negative for the title wheel and the like).
- `sdw.version` — the game's version string.
- `sdw.findObjects([class])` — an array of the level's objects. `class` is a designer class name (`"Sheep"`,
  `"Sam"`, `"Dynamite"`, case-insensitive) or a `CLASSID_*` number; with no argument, every object.
- `sdw.classes()` — the class names indexed by class id (+1: Lua arrays start at 1).
- `sdw.reload()` — reloads every mod (what F4 does).
- `sdw.keyDown(name)` / `sdw.keyPressed(name)` — a key held / just pressed, by its SDL scancode name (`"1"`,
  `"F4"`, `"space"`, ...).
- `sdw.spawn(class, x, y, z)` — a new object of the class, cloned from the record of an existing one on the level
  (its model and designer properties stay valid); returns the object. Raises an error when no object of the class
  is on the level to clone.
- `sdw.freeCamera()` — true while the debug free camera (F5) is on.
- `sdw.camera()` → `x, y, z, dx, dy, dz` — the camera's position and unit forward vector (for "in front of the
  camera" placement: `x + dx * dist, ...`).
- `sdw.groundY(x, y, z)` → y or nil — the y of the static level geometry under the point (a ray straight down;
  the vertical axis points down, so a bigger y is lower).
- `sdw.mouseWheel()` — the wheel notches since the last call (the mods' own wheel, separate from the game's zoom).
- `sdw.mousePressed(button)` — the mouse button (1 left, 2 middle, 3 right) was pressed since the last call.
- `sdw.camKeyboard(on)` — turns the free camera's pad/keyboard movement on and off (the mouse always works).
  While the overlay menu is open the free camera holds still on its own.

## Objects

An object value is valid while its level is loaded; after a level change it is a harmless "gone" value:

- `object:valid()` — false once the object's level was unloaded.
- `object:id()` — a stable number for tracking the object between frames (`findObjects` hands out a new value
  every call, so use `id()` as a table key, not the object itself).
- `object:classId()`, `object:className()` — the `CLASSID_*` and its designer name.
- `object:pos()` → `x, y, z`; `object:setPos(x, y, z)` — the world position.
- `object:rot()` → `x, y, z`; `object:setRot(x, y, z)` — the rotation (4096 per turn).
- `object:flags()` / `object:setFlags(v)` — the object's `ScnObjFlags` (`0x0800` hides the object, `0x2000` stops
  its update — hiding and freezing work live).
- `object:props()` — the names of the object's designer properties (for exploring from a script).
- `object:getProp(name)` / `object:setProp(name, value)` — a designer property (the u32 values the level's `.WAR`
  file sets) by its name in `src/include/scenaric_props.h`, case-insensitive: `sam:getProp("DISTCATCH_PATROL")`.
  Reading or setting an unknown name raises a script error naming the class.

  **Note:** this reads and writes the object's WAR record. Most classes copy their properties into their own fields
  at load and never look at the record again — a `setProp` then has no visible effect. It works for properties a
  class reads live, and for objects a script spawns later. For live fields use `readU32`/`writeU32`.
- `object:readU32(offset)` / `object:writeU32(offset, value)` — the object's raw memory, the u32 at `offset` bytes
  from its start. This reaches the live C++ fields (the layouts are `src/include/sdw_classes.h`). Powerful and
  unsafe: a wrong offset corrupts the game.
- `object:setCollidable(bool)` — turns the object's collision on and off (a preview object shouldn't block the
  player). Per object: the object gets a private copy of its model's box list first, so its twins are unaffected.
- `object:setScale(s [, rotY])` / `object:setScale(sx, sy, sz [, rotY])` — the render scale (1 = the model's
  size), and the collision's yaw (4096 per turn, 0 default). The collision boxes follow both (the object gets a
  private copy of its model's box list, each box scaled and rewrapped to the axis-aligned bounds of the rotated
  box — exact for 90-degree turns). The scale is per object and dies with the level; classes that override
  `Render` without `RenderScaled` may lose custom draw behavior while scaled.
- `object:remove()` — removes the object from the level (its handle turns invalid).

## Sandboxing

Mods get the standard `string`, `table`, `math`, `utf8` libraries and `os.time`/`os.clock`-style calls, but no file,
shell or dynamic-loading access (`io`, `package`, `dofile`, `loadfile`, `os.execute` and friends are absent). Mods
still run with the game's full rights through C++ — only install mods you trust.

## For developers

- The runtime is `src/mods/modlua.cpp` (Lua, no game headers — `sdw_classes.h`'s `struct FILE;` forward declaration
  forbids mixing it with system headers in one translation unit); the game-object accessors are
  `src/mods/modmgr.cpp`, the entry points the game calls are `src/mods/modmgr.h`.
- The property-name table is `src/mods/mod_props.inc`, generated by `tools/gen_mod_props.py` from
  `src/include/scenaric_props.h` — rerun it when that header changes.
- Hooks: `Mods_Init` in `Game_Main` (after the languages), `Mods_OnLevelLoad` at the end of `Game_ReloadLevel`,
  `Mods_OnUpdate` at the end of `Scenaric_UpdateAll`, `Mods_Shutdown` in `App_Shutdown`. The overlay menu is
  `src/mods/modmenu.cpp`: its input comes from `Platform_PollEvents` and it draws in
  `Sdl3RenderDevice::Present` onto the swapchain; it fires the mods' `onMenu`.
- Lua 5.4 and Dear ImGui are fetched and built by CMake (the `lua` `FetchContent` block, and the launcher shares
  its `imgui` one).
