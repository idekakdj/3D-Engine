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
  -1, 0 or 1), `available()`.
  * Key names: `a`–`z`, `0`–`9`, `f1`–`f12`, `space enter escape tab backspace insert delete
    left right up down page_up page_down home end caps_lock minus equal comma period slash
    semicolon apostrophe grave left_bracket right_bracket backslash`.
  * Modifiers: `shift ctrl alt super` match either side; `left_shift`, `right_ctrl` and so on
    match one side.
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

## Audio

| Call | |
|---|---|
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
    controllers do not raise these events.
* **Execution wires** (white) run nodes in order. Flow nodes: *Branch*, *Sequence*, *Delay*,
  *For Loop*, *While* (stops after 10000 rounds with a warning), *For Each Child*, *Do Once*,
  *Gate*, *Flip Flop*, *Retriggerable Delay* and *Cooldown*.
* **Loop and event outputs** (`index`, `child`, `other`, `value`, raycast results) can only be
  read on the path that follows from their node, for example inside a loop's `body`. Store them in
  a variable to use them elsewhere.
* **Actions:** *Print*, *Set Position / World Position / Scale / Visible / Name / Tag*, *Move By*,
  *Rotate*, *Look At*, *Set Light Color / Intensity*, *Spawn Entity*, *Clone Entity* (a copy with
  its components: the way to spawn "prefabs" from a template in the scene), *Destroy Entity*,
  *Emit Event*, *Set Variable*, *Apply Impulse*, *Set Velocity*, *Raycast* and *Play Sound*
  (does nothing without the audio module).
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

1. Make a box for the goal with a static *Rigid Body* (*is_sensor* on) and a *Collider*, and give
   it the script `graphs/catch_the_balls.aegraph` (add a *Light* to see it turn green).
2. Make a small entity named `Ball` with a dynamic *Rigid Body* and a *Collider*, away from the
   goal. It is the template.
3. Press Play: a *For Loop* drops three copies into the goal, each scores, three win. **R** drops
   more. For a sound, put a file at the path in the *Play Sound* node or change the path.
