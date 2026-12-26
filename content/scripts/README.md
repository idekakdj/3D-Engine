# Aether Lua scripting reference

Scripts are Lua 5.4 files under `content/scripts/`. Attach one to an entity with a
`ScriptComponent` (`script = "rotator.lua"`, in the editor inspector or in an `.aescene`
file). Each entity gets its own **instance**: a `self` table that holds that entity's
state, with the script's functions as methods.

```lua
-- rotator.lua
properties = { speed = 90, axis = Vec3(0, 1, 0) }   -- defaults; the inspector can override them

function on_start(self)
    log.info("rotating", self.entity:name())
end

function on_update(self, dt)
    self.entity:rotate(Quat.angle_axis(math.rad(self.speed) * dt, self.axis))
end
```

## Lifecycle

| Callback | When |
|---|---|
| `on_start(self)` | Once, before the instance's first update or fixed update. |
| `on_update(self, dt)` | Every frame (variable `dt`, in seconds). |
| `on_fixed_update(self, dt)` (alias `on_fixed`) | Every fixed simulation step (deterministic `dt`, 1/60 s by default). |
| `on_reload(self)` | After a hot reload of the script. `self` keeps its fields. |
| `on_destroy(self)` | When the component or entity goes away, or the VM shuts down. Only called if `on_start` ran. |

* `self.entity` is the owning entity.
* `properties = { ... }` declares defaults. They are copied onto `self` (tables are deep-copied
  per instance). Component overrides win over the defaults.
* A script may instead `return` a table of callbacks (module style); that table is used
  instead of the script's globals.
* Instances are created at the next update after the component appears, and all instances
  run in attach order.

## Errors, budgets and hot reload

* Any error in a callback disables **that instance only**. The error is logged once,
  with file, line and traceback, and other scripts keep running.
* Each call into Lua has an instruction budget (10M instructions by default) and the Lua
  heap has a memory limit (256 MB). A runaway loop is killed, even inside `pcall`.
* Saving a script reloads it. Instances keep `self` and get `on_reload(self)`. If the new
  file fails to compile, the previous version keeps running. Instances that had failed are
  revived and restart with `on_start`.

## Sandbox

Available: `assert error ipairs next pairs pcall xpcall rawequal rawget rawlen rawset select
tonumber tostring type setmetatable getmetatable print load` (text chunks only),
`collectgarbage` (`count/step/collect/isrunning`), and the `math string table coroutine utf8`
libraries. From `os`, only `os.clock` and `os.time` are available.

Not available: `io`, the rest of `os`, `package`, `debug`, `dofile`, `loadfile`,
`string.dump`.

* Every script and module has its own global environment, so globals never leak between
  scripts. Engine tables (`math`, `world`, `Vec3`, ...) are read-only.
* `require("lib.easing")` or `require("lib/easing.lua")` loads modules from the script root
  only. Modules are cached and cycles are reported as errors. Editing a module reloads every
  script that required it.

## Math

Vectors and quaternions are **mutable userdata**: `local b = a` makes `b` another name for
the same value. Use `Vec3(a)` to copy. Getters such as `e:position()` always return a
fresh copy.

| Type | Construct | Fields / methods |
|---|---|---|
| `Vec2` | `Vec2()`, `Vec2(s)`, `Vec2(x, y)`, `Vec2(v)` | `x y`, `length length2 normalized dot distance lerp`, `Vec2.zero() Vec2.one()` |
| `Vec3` | `Vec3()`, `Vec3(s)`, `Vec3(x, y, z)`, `Vec3(v)` | `x y z`, `length length2 normalized dot cross distance lerp`, `Vec3.zero() one() up() right() forward()` (forward is -Z) |
| `Vec4` | `Vec4(x, y, z, w)`, `Vec4(v3, w)` | `x y z w`, `xyz length normalized dot lerp` |
| `Quat` | `Quat()` (identity), `Quat(x, y, z, w)` | `x y z w`, `inverse normalized euler rotate dot`, `Quat.identity() from_euler(pitch, yaw, roll) angle_axis(rad, axis) look_rotation(fwd [, up]) slerp(a, b, t)` |
| `Transform` | `Transform([pos [, rot [, scale]]])` | `position rotation scale`, `transform_point transform_direction` |

Operators: `+ - * /` (component-wise, or with a scalar), unary `-`, `==`, `tostring`.
`Quat * Quat` composes rotations and `Quat * Vec3` rotates a vector. Angles are in radians.

## Entities

| Method | Description |
|---|---|
| `valid()` / `id()` / `uuid()` | Liveness, runtime id, persistent 16-hex-digit uuid. |
| `name()` / `set_name(s)`, `tag()` / `set_tag(n)` | Name and user tag. |
| `position()` `rotation()` `scale()` `transform()` | Local TRS (copies). |
| `set_position(v)` `set_rotation(q)` `set_scale(v or s)` `set_transform(t)` | Set local TRS. |
| `translate(v)` / `rotate(q)` | Add to the local position, or rotate in the local frame. |
| `world_position()` / `set_world_position(v)`, `world_rotation()` / `set_world_rotation(q)` | World space. |
| `forward()` `right()` `up()` | World-space axes. |
| `look_at(pos or entity)` | Point forward (-Z) at a target. |
| `parent()` / `set_parent(e or nil [, keep_world = true])` | Reparent. Returns `false` if the change would create a cycle. |
| `children()`, `child(name)`, `find("A/B")` | Hierarchy queries. |
| `visible()` / `set_visible(b)` | Own visibility flag (children inherit it). |
| `light()` / `add_light([kind])` / `remove_light()` | Light: `kind color intensity range inner_cone outer_cone cast_shadows`. |
| `camera()` / `add_camera()` / `remove_camera()` | Camera: `fov near far primary`. |
| `particles()` / `add_particles([preset])` / `remove_particles()` | Particle emitter: `preset rate intensity speed_min speed_max playing`, `:burst(n)`, `:play()`, `:stop()`. Presets: `fire smoke sparks magic rain`. |
| `script()` / `has_script()` | The `self` table of another entity's script (to call its methods). |
| `add_script(path [, props])` / `remove_script()` | Deferred to the next update. |
| `destroy()` | Destroys the entity and its subtree after the current callbacks finish. |

Entities compare with `==` and can be used as table keys. Calling a method on a destroyed
entity raises an error. The only exceptions are `valid()` and `id()`.

## Globals

* **`world`**: `spawn([name [, parent]])`, `clone(e)` (copy with children and components), `find(name)`, `find_path("A/B")`,
  `find_uuid(hex)`, `destroy(e)`, `count()`, `roots()`.
* **`input`**: `key_down/key_pressed/key_released(name)`,
  `mouse_down/mouse_pressed/mouse_released("left"|"right"|"middle"|"button4"|"button5")`,
  `mouse_position()`, `mouse_delta()`, `scroll()`, `axis(pos_key, neg_key)` (returns
  -1, 0 or 1), `available()`, `set_mouse_captured(bool)`, `mouse_captured()`.
  * Key names: `a`–`z`, `0`–`9`, `f1`–`f12`, `space enter escape tab backspace insert delete
    left right up down page_up page_down home end caps_lock minus equal comma period slash
    semicolon apostrophe grave left_bracket right_bracket backslash`.
  * Modifiers: `shift ctrl alt super` match either side; `left_shift`, `right_ctrl` and so on
    match one side.
  * **Mouse look**: `set_mouse_captured(true)` hides and locks the cursor, and `mouse_delta()`
    (pixels this frame; read it in `on_update`) then has no screen edges. `mouse_captured()` says
    whether the game has the mouse *right now*. In the editor it takes effect after a click in the
    Viewport while playing, and Esc always releases it. In the player it takes effect at once;
    losing window focus releases it and a click takes it back. Releasing on Esc is up to the game:
    while the mouse is captured, Esc does not quit the player. Nor does it in a game whose scripts
    ask about Esc (`input.key_pressed("escape")`, *On Key Pressed* escape): a pause menu can close
    itself with Esc, and such a game offers its own Quit. Stop, a scene change, Restart and a
    script error release it. Visual script nodes: **Capture Mouse**, **Is Mouse Captured**,
    **Mouse Delta**.

    ```lua
    function M.on_start(self) input.set_mouse_captured(true) end
    function M.on_update(self, dt)
        if input.key_pressed("escape") then input.set_mouse_captured(false) end
        if input.mouse_captured() then
            local d = input.mouse_delta()
            self.yaw = (self.yaw or 0) - d.x * 0.15
        end
    end
    ```
* **`time`** (read-only): `time` (script seconds), `dt` (the running callback's dt),
  `frame_dt`, `fixed_dt`, `fixed_time`, `frame`.
* **`timer`**: `after(seconds, fn)` and `every(seconds, fn)` return a handle with
  `cancel()` and `active()`. `timer.cancel(h)` also works. Callbacks receive the handle.
  Timers use script time and stop when their instance goes away.
* **`events`**: `subscribe(name, fn(payload, name))` returns a handle with `cancel()` and
  `active()`. Also `unsubscribe(h)`, `emit(name, payload)` (returns the number of handlers
  called) and `count(name)`. Handlers run synchronously. A failing handler is removed and
  disables its instance.
* **`log`**: `debug/info/warn/error(...)`. `print(...)` logs at info level. Every message
  carries its file and line.

Engine modules can add more tables, for example `physics`. See `lua_integration.h`.

**Collisions and triggers** arrive as the events `physics.contact_begin` and
`physics.contact_end`, with `{ a, b, point, normal, speed, trigger }` (in a trigger event `a` is
the sensor). Every script hears every pair, so compare `a` and `b` with `self.entity`. Character
controllers raise them too, including for the floor they stand on.

```lua
function M.on_start(self)
    events.subscribe("physics.contact_begin", function(p)
        local other = p.a == self.entity and p.b or p.b == self.entity and p.a
        if other and p.trigger then log.info("entered by or into " .. tostring(other)) end
    end)
end
```

## Terrain

World coordinates; both return `nil` where no terrain covers (x, z). With several terrains the
highest one under the point answers.

| Call | |
|---|---|
| `terrain.height(x, z)` | height (world y) of the ground |
| `terrain.normal(x, z)` | surface normal (`Vec3`) |

```lua
local y = terrain.height(10, -4)
if y then self.entity:set_world_position(Vec3(10, y + 1, -4)) end
```

`physics.raycast` hits terrain too (its `entity` is the terrain). See `terrain/walker.lua`.

## Post effects (`post`)

Changes the scene's Post Processing component (Create > Post Processing). Names are those in the scene
file: `auto_exposure`, `fog`, `fog_density`, `fog_color`, `color_grading`, `contrast`, `saturation`,
`temperature`, `vignette`, `screen_space_reflections`, `depth_of_field`, `focus_distance`, `aperture`, ...

| Call | |
|---|---|
| `post.get(name)` | the value (boolean, number or `Vec3`), or `nil` without a component or for an unknown name |
| `post.set(name, value)` | `true` when set; `false` without a component, for an unknown name or a wrong type |

```lua
post.set("fog", true)
post.set("fog_density", 0.05)
```

## Audio

| Call | |
|---|---|
| `particles.burst(entity, count)` | Emits `count` particles from the entity's emitter at once. |
| `particles.play(entity)` / `particles.stop(entity)` | Starts (again) / stops emitting; live particles finish. |
| `audio.play(path [, opts])` | Plays a sound file from `content/` (`"sounds/hop.wav"`; WAV, OGG, MP3, FLAC) and returns a handle. |
| `audio.play_at(entity, path [, opts])` | 3D sound that follows the entity. If it is destroyed, a one-shot finishes and a loop stops. |
| `audio.set_group_volume(name, v)` / `audio.group_volume(name)` | Group gain: `"master"`, `"music"`, `"sfx"` (default group), `"ui"`. Reset on Stop. |
| `handle:stop()`, `handle:playing()` | Stop the sound; whether it is still playing. |
| `handle:set_volume(v)`, `handle:set_pitch(p)`, `handle:set_position(v)` | Change a playing sound. `set_position` makes it 3D. |

`opts`: `volume` (1), `pitch` (1), `loop` (false), `group` (`"sfx"`), `position` (a `Vec3`;
makes the sound 3D, heard from the active camera), `min_distance` (1) and `max_distance` (50):
full volume up to the first, silent from the second. A missing or unreadable file logs one
warning and returns a handle that does nothing. Sounds stop when play stops.

## Visual scripts (node graphs)

A visual script is a `.aegraph` file: a Blueprint-style node graph that the engine compiles to Lua
when it loads it. Attach it exactly like a Lua script (`ScriptComponent` with
`script = "graphs/spin_and_hop.aegraph"`), so it gets the same per-entity instance, sandbox,
error isolation and hot reload.

* **Create one:** select an entity, then in the inspector's *Script* section press
  **New Visual Script** (with an empty script path; add a *Script* component first). This makes
  `scripts/<entity name>.aegraph` with a starter graph and opens the **Visual Script** window.
  Double-click an `.aegraph` file in the Assets panel to edit it, or press **Edit Graph** in the
  inspector.
* **Events** (red) start execution: *On Start*, *On Update*, *On Fixed Update*, *On Destroy*,
  *On Key Pressed / Released*, *On Mouse Pressed*, *On Event* and *Every N Seconds*.
  * *Emit Event* fires *On Event* in every script and can carry one **payload** (number, text,
    entity, ...), read from *On Event*'s `value` (Lua sees `{ value = x }`).
  * *On Collision Begin / End* and *On Trigger Enter / Exit* give the `other` entity (Begin also
    the contact `point` and `speed`). They need a physics body. A trigger is a body with
    *is_sensor*; a static sensor only notices awake (moving) bodies. *End / Exit* also fire when a
    body is destroyed or falls asleep, so check *Is Valid* before using `other` there. Character
    controllers raise them too (they need no collider or rigid body).
* **Execution wires** (white) run nodes in order. Flow nodes: *Branch*, *Sequence*, *Delay*,
  *For Loop*, *While* (stops after 10000 rounds with a warning), *For Each Child*, *Do Once*,
  *Gate*, *Flip Flop*, *Retriggerable Delay* and *Cooldown*.
* **Loop and event outputs** (`index`, `child`, `other`, `value`, raycast results) can only be
  read on the path that follows from their node, for example inside a loop's `body`. Store them in
  a variable to use them elsewhere.
* **Actions:** *Print*, *Set Position / World Position / Scale / Visible / Name / Tag*, *Move By*,
  *Rotate*, *Look At*, *Set Light Color / Intensity*, *Spawn Entity*, *Clone Entity* (a copy with
  its components: the way to spawn "prefabs" from a template in the scene), *Destroy Entity*,
  *Emit Event*, *Set Variable*, *Apply Impulse*, *Set Velocity*, *Raycast*, *Burst / Play / Stop Particles*
  and *Play Sound*
  (does nothing without the audio module).
* **Menus and HUD** (*UI*): *Draw Text*, *Draw Bar*, *Draw Panel*, *Draw Image* and *Button* (its
  *clicked* output runs first, then *then*) call [`ui`](#game-ui-ui). They last one frame, so run
  them from *On Update*, back to front (panel before its text). `x` / `y` offset from the `anchor`
  (a drop-down); colours are vectors (0..1).
* **Saves** (*Save*): *Save Value*, *Load Value*, *Has Saved Value*, *Write Save* and *Read Save*
  (*success* / *failed*) call [`save`](#save-games-save). A number or `true` / `false` typed into
  *value* or *default* keeps its type; anything else is text.
* **Game flow** (*Game*): *Restart Game*, *Load Scene*, *Quit Game*, *Set Time Scale* and *Get Game
  Name* call [`game`](#game-flow-game). Like *Play Sound*, all of these do nothing where their
  module is missing (*Load Value* gives the default, *Read Save* takes *failed*).
* **Smooth motion:** *Move By Over Time*, *Move To Over Time* and *Rotate Over Time* animate over
  a number of seconds, with optional ease in/out. Their *then* output continues immediately;
  *finished* runs when the motion ends. Chain the *finished* outputs for sequences, such as a hop
  up and then back down.
* **Data wires** (coloured by type: green number, yellow vector, red bool, pink text, blue
  entity) feed values. They come from math, logic, vector, input, time and entity nodes. An
  unconnected input uses the value typed into the node. Entity inputs default to **Self**.
* **Variables** (left panel) are the graph's per-entity values. They become the script's
  `properties`, so the inspector can override them per entity.
* **Editing:**
  * Right-click the canvas, or drop a wire on empty space, to add a node. The list is filtered
    to nodes that fit the wire. The palette on the left has a search box.
  * Drag between pins to connect them. Dragging a connected input picks up its wire, and
    Alt+click clears a pin.
  * Drag empty canvas space (or right-drag) to pan, use the mouse wheel to zoom and press **F** to
    fit the selection (or everything).
  * **Shift+drag** box-selects. Ctrl/Shift+click toggles a node. Ctrl+A selects all.
  * Ctrl+C / X / V copy, cut and paste, also between graphs (the clipboard holds JSON text).
  * **C** puts a comment box around the selected nodes. Drag its title to move it with everything
    inside, its corner to resize, and double-click the title to rename.
  * Double-click a wire to add a **Reroute** dot.
  * Del deletes, Ctrl+D duplicates, Ctrl+Z / Ctrl+Y undo and redo, and Ctrl+S saves.
* **Live view:** while the game plays and this window is open, execution wires glow as they run.
  If you open the window during play, chains started by *On Start*, events and timers light up
  from the next Play.
* **Errors:** nodes with errors are outlined red, with a clickable list below the canvas. A
  graph with errors does not replace the running version.
* **Generated Lua:** *View > Show generated Lua* shows the code the graph turns into, which is
  handy for learning the Lua API.

Demo graphs in `graphs/`: `spin_and_hop.aegraph` (the *Graph Cube*) and
`catch_the_balls.aegraph`, a small game. To try the game:

1. Open `scenes/catch_the_balls.aescene` and press Play.
2. A *For Loop* drops three copies of `Ball` into the `Goal` sensor. Each one scores and plays
   `sounds/coin.wav`; three win and turn the goal's light green. **R** drops more. The score and a
   bar are on screen; winning shows a panel with a **Restart** button and the number of wins so far,
   kept in the save slot `balls`.
3. Select `Goal` and open its graph while playing to watch the wires light up.


## Game UI (`ui`)

Immediate mode: call these from `on_update` every frame for as long as the element should show.
(Calls made from `on_fixed_update` or event handlers that run outside the update are not drawn.)
The player draws over the whole window; the editor draws inside the Viewport while playing.

Layouts use a **virtual resolution of 1080 lines**, so they scale with the window; the width
follows the aspect ratio (`ui.size()` returns both, 1920 × 1080 at 16:9). `anchor` picks a point of
the screen (`"top_left"` (default), `"top"`, `"top_right"`, `"left"`, `"center"`, `"right"`,
`"bottom_left"`, `"bottom"`, `"bottom_right"`) and the same point of the element sits on it.
`x` moves right and `y` moves down from there, so `bottom_right` usually takes negative offsets.
Elements are drawn in call order.

| Call | |
|---|---|
| `ui.text(text [, opts])` | Text (or a number) with a drop shadow. `size` is the font height (36). |
| `ui.rect(opts)` | Filled rectangle (100 × 100, white). |
| `ui.panel(opts)` | Rounded dark backdrop (400 × 300). |
| `ui.bar(value [, opts])` | Progress bar, `value` 0..1 (320 × 24). `color` fills, `background` is the rest. |
| `ui.image(path [, opts])` | A texture from `content/` (PNG, JPG). `size` defaults to the image's; `color` tints. |
| `ui.button(label [, opts])` | Returns `true` once when clicked (pressed and released on it). |
| `ui.size()` | Virtual width and height. |

`opts`: `anchor`, `x`, `y`, `size` (`{w, h}` or a `Vec2`; for `ui.text` a number), `font_size`
(button label, 36), `color`, `text_color` (button), `background` (bar), `align`
(`"left" "center" "right"`: which side of a text sits on the anchor point, or where a button's label
goes) and `shadow` (true). Colours are `{r, g, b [, a]}` in 0..1, a `Vec3` or a `Vec4`.

Wrong types and non-finite numbers are script errors. Text is cut at 512 bytes, and elements past
1024 in one frame are dropped with one warning. Buttons cannot be clicked while the mouse is
captured (see **Mouse look** under Globals).

## Save games (`save`)

A key/value store in memory that survives scene changes, written to and read from named slots.

| Call | |
|---|---|
| `save.set(key, value)` | Booleans, numbers, strings, `Vec3`, and (nested) tables of those. `nil` removes the key. |
| `save.get(key [, default])` | A copy of the value, else `default`. |
| `save.has(key)` / `save.delete(key)` | |
| `save.write(slot)` | Writes the whole store to the slot. Returns `false` (with a warning) if it cannot. |
| `save.read(slot)` | Replaces the store with the slot's. Returns `true`, or `nil` if the slot is missing or corrupt (the store is then unchanged). |
| `save.slots()` / `save.erase(slot)` | Sorted slot names; delete a slot's file. |

Files are versioned JSON, replaced atomically, in `<Documents>/Aether Saves/<game name>/<slot>.json`
(the `AETHER_SAVE_DIR` environment variable replaces `<Documents>/Aether Saves`), never next to the
game, so an exported game works from a read-only folder. Slot names keep letters, digits, space,
`_` and `-` (others become `_`, at most 64). Limits: 4096 keys, 64 KiB per string, 4 MiB per file.
In the editor each Play starts with an empty store.

## Game flow (`game`)

| Call | |
|---|---|
| `game.load_scene(path)` | Switch to a scene (`"scenes/level2.aescene"`) before the next frame. Physics, scripts and sounds of the old scene are shut down. A missing scene is a script error. |
| `game.restart()` | Reload the running scene. |
| `game.quit()` | The player exits; the editor stops Play. |
| `game.time_scale([x])` | Sets (0..10) and returns the simulation speed. 0 pauses physics, animation and timers; `on_update` still runs with `dt` 0, so menus keep working. Sounds are not affected. Reset to 1 by every scene change. |
| `game.name()` | The project's name. |

In the editor, `load_scene` never touches the scene being edited: Stop restores it as usual, and
`restart()` restarts from the edited (even unsaved) version.

`scenes/mini_game.aescene` with `scripts/mini_game/` is a small complete example:
`aether-player --scene scenes/mini_game.aescene`.
