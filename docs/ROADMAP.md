# Aether — Roadmap to 1.0

Written 2026-12-25 from measurements and a code audit (not from a wish list). The architecture is in
`BLUEPRINT.md`; this file says what is left, in what order, and how each item is proven done.

## What "1.0" means
A person can download Aether, make a small complete game (move, collide, shoot, hear, see effects,
win / lose), and export it as a program that runs on another PC. Matching all of Unreal is **not** the
1.0 bar: that is decades of work by hundreds of people. Items beyond 1.0 are listed at the end.

## Where the engine stands (measured)
Release build, static cubes, 320x180, Mesa llvmpipe, CPU time only (`record` = renderer CPU time per
frame). "Effects" = one shadowed point light + GI volume + real-time reflection probe.

| Objects | Draws, no effects | Draws, effects | Record ms, no effects | Record ms, effects |
|---:|---:|---:|---:|---:|
| 500 | 6 | 5,221 | 0.18 | 0.89 |
| 2,000 | 6 | 20,629 | 0.28 | 2.80 |
| 5,000 | 6 | 51,540 | 0.48 | 6.50 |

**Main bottleneck.** The camera view is GPU-driven (6 draws for any object count), but every
*secondary* view (6 faces per point light, 6 per GI probe, 6 per reflection capture, spot shadows)
issues one draw per object. Up to 66 extra views per frame make draw count = views x objects.

**Other findings.** No audio, particles, terrain, in-game UI or save games. No profiler: only one GPU
number for the whole frame. No CI. Build scripts contain one user's home folder, so nobody else can
build on Windows. No LICENSE file (owner's decision). `renderer_frame.cpp` is 2,500 lines.

## Phase 1 — Speed, stability, foundations
| # | Item | Done when |
|---|---|---|
| 1.1 | **Instanced secondary views** | 5,000 objects with effects: < 1,000 draws (from 51,540); goldens unchanged |
| 1.2 | **Do less work**: skip shadow maps, GI probes and reflection captures whose inputs did not change | A static scene stops re-rendering them; moving one object refreshes what it affects |
| 1.3 | **Flicker watch**: record the frames actually sent to the screen, detect one-frame flashes, save them | A flash injected by a test is caught; the owner's Arc run says whether the bad frame is ours or the driver's |
| 1.4 | **Profiler**: GPU time per pass + CPU time per phase in the Engine panel | Pass times add up to the frame's GPU time |
| 1.5 | **CI and portable scripts** | Tests run on every push; scripts work from any user folder |

## Phase 2 — What a game needs
| # | Item | Done when |
|---|---|---|
| 2.1 | **Audio**: play / loop / stop, 3D position, volume groups, component, Lua + graph nodes | Showcase plays sounds; tests run without a sound card |
| 2.2 | **Visual scripting 2**: loops, collision events, physics / light / sound nodes, comments, copy / paste, live wire highlighting | A small game can be written with graphs alone |
| 2.3 | **Particles**: fire, smoke, sparks; component + inspector | 100k particles; golden image |
| 2.4 | **In-game UI**: text, bars, buttons from Lua / graphs | Showcase shows a score and a menu |
| 2.5 | **Save games and scene switching** | State survives a restart |

## Phase 3 — Worlds and looks
| # | Item | Done when |
|---|---|---|
| 3.1 | **Mesh LOD** (automatic simplification) | Triangle count falls with distance; no visible popping in the golden |
| 3.2 | **Terrain**: heightmap, sculpt + paint in the editor, collision | A 1 km terrain in the showcase budget |
| 3.3 | **GI / reflection quality**: probe visibility (less light leaking), several GI volumes, screen-space reflections | Leak golden: light no longer passes a thin wall |
| 3.4 | **Post**: auto exposure, depth of field, colour grading, fog | Goldens |

## Phase 4 — 1.0
| # | Item | Done when |
|---|---|---|
| 4.1 | One-click **Export Game** in the editor | Export runs on a PC without Aether |
| 4.2 | A small sample game made with Aether | Playable start to finish |
| 4.3 | User guide, crash reports, code signing, LICENSE | Signed installer (signing certificate and license are the owner's to choose) |

## Beyond 1.0
Virtualized geometry streaming (Nanite-class), hardware ray-traced GI, cloth / vehicles, networking,
animation graph editor, consoles, macOS.

## Status
| Item | State |
|---|---|
| 2.1 Audio | done on Linux (WAV, FLAC, MP3, OGG); audible output on Windows not yet confirmed |
| 1.3 Flicker watch | done; a real presentation bug found and fixed; waiting for the owner's Arc run |
| 1.4 Profiler | done on Linux (Engine panel > Profiler) |
| 2.2 Visual scripting 2 | done on Linux (mouse gestures and MSVC not yet confirmed). Menu, save and game-flow nodes included. Character controllers raise collision and trigger events (the floor counts too) |
| 2.4 In-game UI, 2.5 Saves and scene switching | done on Linux as the Lua tables `ui`, `save`, `game`; demo `scenes/mini_game.aescene`. Mouse capture for first-person games: Lua `input.set_mouse_captured`, nodes Capture Mouse / Mouse Delta |
| 1.5 CI and portable scripts | in: `.github/workflows/ci.yml` builds Windows (MSVC) and Linux on every push; all four jobs pass (Windows Debug + Release, Linux, golden images) |
| 2.3 Particles | done: GPU-simulated, 5 presets, golden image; demo `scenes/particles.aescene`. Cost on Arc not yet measured |
| 3.2 Terrain | done: Create > Terrain, sculpt / paint brushes, undo, collision, chunk LOD; demo `scenes/terrain.aescene`. Layers are blended per pixel (ADR-0024): sharp up close, 1 km terrain textures 91 -> 10 MB, paint step up to 8x faster |
| 3.3 GI / reflection quality | done: probe visibility (dark room beside a lit one, thin wall: grey level 22.1 -> 1.3), up to 4 GI volumes on one capture budget, optional screen-space reflections. Reflections in motion and cost on Arc still need a look |
| 3.4 Post effects | done: auto exposure, height fog, colour grading, depth of field; off by default, goldens added. Cost on Arc not yet measured |
| 3.1 LOD | done: up to 4 extra levels per mesh made at import, chosen by on-screen error. Stress scene 51.3 M -> 3.2 M triangles. Popping in motion and sun-shadow levels still need a look on Arc |
| 4.1 Export Game | done on Linux (File > Export Game, folder + zip); Windows run pending. Exported games still carry Aether's icon |
| 4.2 Sample game | done: Lantern Hill (`content/samples_game/lantern_hill/`), played from title to ending by `tests/playthrough/lantern_hill.py` with real keyboard and mouse input, also as an exported build. Not yet played on a real GPU or by a person |
| 4.3 User guide, crash reports | done: `docs/USER_GUIDE.md` (Help > User Guide), local crash reports tested on Linux; the Windows dump and message box are not yet tried by hand. Code signing and LICENSE wait for the owner |
| 1.1 Instanced secondary views | done: 5,000 objects with effects 51,392 -> 102 draws, record 7.5 -> 1.9 ms; 2,000 objects 20,561 -> 102 draws, 2.7 -> 1.3 ms (llvmpipe, CPU time; Arc numbers pending) |
| 1.2 Skip unchanged work | done for spot / point shadows, GI and reflection captures. Sun cascades follow the camera and are still redrawn every frame |
| everything else | planned |
