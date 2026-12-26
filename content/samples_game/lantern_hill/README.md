# Lantern Hill

A small first-person game, about five minutes long, made only with what Aether gives you:
scenes, components, Lua scripts and one visual script. Light the five lanterns, avoid the
drifting wisps and climb to the summit.

Controls: **WASD** walk, **Shift** run, **mouse** look (arrow keys work too), **Esc** pause.

## Play it

* **In the editor:** open `scenes/lantern_hill/title.aescene` in the Assets panel, press
  **Play**, then **Start**. The game gets the mouse with that click; **Esc** gives it back and pauses.
  (The editor's own view may start inside the hill: hold the right mouse button and fly out with
  **E**, or select an entity and press **F**.)
* **In the player:** `aether-player --scene scenes/lantern_hill/title.aescene`
* **As a game of its own:** *File > Export Game*, pick `scenes/lantern_hill/title.aescene` as the
  start scene. From a terminal:
  `aether-editor --export <folder> --export-name "Lantern Hill" --export-scene scenes/lantern_hill/title.aescene`
  (the export takes everything in the project's `content` folder, the other samples included).

## How it is built

| Piece | Where |
|---|---|
| Title screen and level | `scenes/lantern_hill/title.aescene`, `hill.aescene` |
| Walking and mouse look | `scripts/lantern_hill/player.lua` on a *Character Controller* |
| Rules, HUD, pause, saving, ending | `scripts/lantern_hill/director.lua` on the *Director* entity |
| Lighting a lantern | `scripts/lantern_hill/lantern.lua` on a sensor body around each post |
| The hazard | `scripts/lantern_hill/wisp.lua` |
| The gate that sinks away | `scripts/lantern_hill/gate.aegraph`, a **visual script** |
| Title screen menu | `scripts/lantern_hill/title.lua` on the title camera |
| Dusk look | the *Dusk Post Processing* entity (fog and colour grading) and a low orange *Sun* |
| Ground | `hill.aeterrain`, a *Terrain* you can sculpt and paint in the editor |
| Models and sounds | `models/*.glb`, `sounds/*.wav` in this folder |

One lantern is several entities with the same number: `Lantern 1` (the trigger and script),
`Lantern 1 Post`, `Glass`, `Flame`, `Light`, `Fire`, `Beacon` and `Burst`. The scripts find
them by name, so keep the pattern when you copy one. `Director.total` says how many there are.

Scripts talk to each other with events: a lantern emits `lantern.touched`, a wisp emits
`wisp.hit`, and the director emits `gate.open`, which the gate's graph listens for.

## Change these first

1. **Walk faster:** select *Player* and edit `speed` / `run_speed` in the Script section.
2. **Kinder or meaner wisps:** `speed` and `reach` on each *Wisp*. Or delete some.
3. **Another mood:** on *Dusk Post Processing* try `fog_density`, `fog_color` and
   `temperature`; rotate the *Sun* to raise or set it.
4. **Move a lantern:** select all its entities and drag them. Press Play to try it.
5. **Change the gate:** double-click `gate.aegraph`. The *Move By Over Time* node says how far
   it goes and how long it takes.

## The generator

`make_lantern_hill.py` built the models, sounds, terrain and both scenes, so the game contains
nothing downloaded and nothing with a licence. Running it again **overwrites** those files,
including anything you changed in the two scenes or the terrain in the editor. Scripts are
never touched.

The automated playthrough is `tests/playthrough/lantern_hill.py` in the engine's source.
