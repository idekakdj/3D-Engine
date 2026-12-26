# Aether User Guide

This guide is for people who have never made a game or written a program. It uses Windows.
Names in **bold** are what you see on screen. "**File > Save**" means: open the **File** menu at the
top, then click **Save**.

Contents: [Install](#1-install) · [The editor](#2-the-editor-windows) · [First scene](#3-your-first-scene) ·
[Move, rotate, scale](#4-move-rotate-and-scale) · [Materials](#5-materials-colour-and-shine) ·
[Physics](#6-physics) · [Lights](#7-lights) · [Terrain](#8-terrain) · [Particles](#9-particles) ·
[Sound](#10-sound) · [Visual scripting](#11-visual-scripting) · [Lua](#12-lua-scripts-in-short) ·
[Saving](#13-saving) · [Export](#14-export-your-game) · [Problems](#15-when-something-goes-wrong)

## 1. Install

You need Windows 10 or 11 (64-bit) and a graphics card with an up-to-date driver (it must support
Vulkan 1.3; recent Intel, AMD and NVIDIA drivers do).

1. Run `Aether-<version>-windows-x64.exe` (the version is a number). It installs for you only and
   does not need an administrator.
2. Start **Aether Editor** from the Start menu or the desktop.

No installer? Unzip `Aether-<version>-windows-x64.zip` anywhere and run `bin\aether-editor.exe`.

The first start creates `Documents\Aether Projects\Starter Project`: a sample you can change freely.
Your work is always in your project folder, never in the install folder.

## 2. The editor windows

![The editor, with a floor, a ball and three coins](images/editor.png)

| Window | Where | What it is for |
|---|---|---|
| **Hierarchy** | left | A list of everything in the scene. Each thing is called an *entity*. |
| **Viewport** | middle | The 3D picture of your scene. |
| **Inspector** | right | Settings of the thing you selected. |
| **Assets** | bottom | Files in your project: scenes, scripts, sounds, models. |
| **Console** | bottom (a tab) | Messages and errors. |
| **Engine** | bottom right (a tab) | Speed and graphics settings. |

The buttons above the Viewport include **Play**, **Pause** and **Step**.

Looking around in the Viewport:

- Hold the **right mouse button** and use **W A S D** to fly, **Q / E** for down and up. Move the
  mouse to look.
- Turn the **mouse wheel** to move closer or away.
- **Left click** an object to select it. **F** centres the view on it.

Lost a window? Use **View > Reset Layout**. Text too small? Use **View > UI Scale**.

## 3. Your first scene

A *project* is a folder with your whole game. A *scene* is one level or screen.

1. **File > New Project...** Type a **Name**.
2. Under **Template**, pick **Empty (a camera, a sun and a floor)**. (The other choice,
   **Starter content**, gives you a finished showcase to explore.)
3. Click **Create and open**. The editor restarts on your project.
4. **Create > Sphere**. A ball appears in front of your view.
5. In the Inspector, under **Transform**, set **Position** to `0`, `0.5`, `0`. (The three numbers are
   left/right, up, forward/back. To type a number, double-click the box.)
6. **File > Save** (Ctrl+S).
7. Click **Play**, then **Stop**. The game is seen through the **Camera** entity. Nothing moves yet.

Everything you change *while playing* is thrown away when you press **Stop**.

To rename something, select it and type in the name box at the top of the Inspector. To copy it,
press **Ctrl+D**. To remove it, press **Delete**. **Ctrl+Z** undoes, **Ctrl+Y** redoes.

## 4. Move, rotate and scale

Select something, then choose a tool above the Viewport:

- **Move (W)**: drag an arrow to slide along one direction, or a small square to slide on a surface.
- **Rotate (E)**: drag a ring.
- **Scale (R)**: drag a handle to make it bigger or smaller.

**World / Local** chooses whether the arrows follow the world or the object's own directions. Tick
**Snap T**, **Snap R** or **Snap S** to move, turn or resize in fixed steps. You can also type exact
numbers in the Inspector under **Transform**.

To group things, drag one onto another in the Hierarchy. The child then moves with its parent.

## 5. Materials (colour and shine)

A *material* is how a surface looks.

1. Select an object. In the Inspector find **Mesh Renderer**.
2. Open the **Material** list and pick one, for example **Red**, **Blue** or **Gold**.
3. For your own colour, click **Edit...**, then **Create Material Instance** in the **Material**
   window. Change **Base color**, **Metallic** (how much like metal), **Roughness** (0 is mirror-like,
   1 is dull) and **Emissive** (glow).

## 6. Physics

Physics makes things fall, bump and roll. It runs only while you press **Play**. Use **Add
Component** at the bottom of the Inspector.

- **Collider**: the solid shape used for bumping. It is not visible. Set **Shape** to match the object.
  For a ball choose **Sphere**.
- **Rigid Body**: lets the object move under gravity. **Motion**: **Dynamic** moves freely, **Static**
  never moves.
- **Sensor (trigger)** (in Rigid Body): nothing bumps into it, but a script is told when something
  enters it. Good for coins and doors.

Try it: give the floor a **Collider**. Give a ball a **Collider** (Shape **Sphere**) and a **Rigid
Body** (**Dynamic**). Move the ball up, press **Play**, and it falls.

For a walking character there is also **Character Controller**.

## 7. Lights

Add lights from the **Create** menu. Settings are under **Light** in the Inspector: **Color**,
**Intensity** (brightness), **Cast shadows**.

- **Directional Light**: the sun. Position does not matter; *rotate* it to change the time of day.
- **Point Light**: a bulb that shines all around, up to its **Range**.
- **Spot Light**: a torch. **Inner cone** and **Outer cone** set the width of the beam.
- **GI Volume**: makes light bounce, so shaded corners pick up colour. It is a box: place it over
  your room and **scale** it to cover it. **Probe spacing** smaller is finer and slower.
- **Reflection Probe**: gives shiny surfaces a picture of their surroundings. Also a box you place and
  scale over the room.

You can use up to four GI Volumes in a scene; where they overlap, the smallest one counts.

Both boxes are approximations: a little light can still show along the edge of a very thin wall, and
reflections are not exact mirrors. Every extra light with shadows costs speed.

### Fog, brightness, colour and blur

**Create > Post Processing** adds one object that changes the look of the whole scene. Tick what you
want under **Post Processing** in the Inspector; everything is off at first.

- **Auto exposure**: adjusts the brightness by itself, like your eyes do.
- **Height fog**: mist that is thicker near the ground. Start with **Density**.
- **Colour grading**: **Contrast**, **Saturation**, **Temperature** (cold to warm) and **Vignette** (darker corners).
- **Screen-space reflections**: shiny floors mirror what is on screen. Things outside the picture are
  not mirrored; there the Reflection Probe or the sky is used.
- **Depth of field**: blurs what is nearer or farther than **Focus distance**. **Aperture** sets how much.

Use one per scene; if there are several, only one is used.

## 8. Terrain

![A terrain with the sculpt and paint tools](images/terrain.png)

1. **Create > Terrain**. Keep it selected.
2. In the Inspector, under **Sculpt and paint**, choose **Raise**, **Lower**, **Smooth**, **Flatten**,
   **Hills** or **Paint**. Set **Radius** and **Strength**.
3. Hold the left mouse button and drag on the ground. Hold **Shift** to do the opposite. Press **Esc**
   to stop using the brush.
4. With **Paint**, pick **Grass**, **Rock**, **Dirt** or **Sand**.

**Generate hills** makes a whole landscape at once. It replaces the heights you have.

## 9. Particles

Particles are many small dots that make fire, smoke and so on.

1. **Create > Particle Effect**.
2. Under **Particle Emitter**, pick a **Preset**: **Fire**, **Smoke**, **Sparks**, **Magic** or **Rain**.
3. Change settings to taste. **Restart** starts the effect again.

## 10. Sound

The **Starter content** project has sounds in its `sounds` folder. An **Empty** project has none:
copy your own `.wav`, `.ogg`, `.mp3` or `.flac` files into a folder
`Documents\Aether Projects\<your project>\content\sounds`.

1. Select an entity, then **Add Component > Audio Source**.
2. Drag a sound from **Assets** onto **Clip**.
3. Tick **Play on start** to hear it when you press **Play**. **Loop** repeats it.
   **Spatial (3D)** makes it quieter when the camera is far away. **Preview** plays it now.

In a visual script, the **Play Sound** node plays a sound when something happens.

## 11. Visual scripting

A *script* tells an object what to do. In a visual script you connect boxes (*nodes*) with wires.

- White triangle wires are the **order** things happen in.
- Coloured round dots carry **values** (numbers, text, objects).

### Your first graph

1. **Create > Cube** (a ball looks the same while it spins). **Add Component > Script**, then click
   **New Visual Script**.
2. A **Visual Script** window opens with a small graph that spins the object.
3. Press **Ctrl+S** with the graph window active, open the **Viewport** tab, and press **Play**. The
   cube spins.
4. Press **Stop**, then delete the cube.

How to work in the graph:

- **Add a node**: click its name in the list on the left, or right-click an empty spot and type in
  **search nodes**.
- **Connect**: drag from one dot or triangle to another. **Alt+click** a dot removes its wires.
- **Delete**: click a node and press **Delete**.
- **Move around**: drag with the right mouse button; zoom with the wheel.
- The line at the bottom says **Compiled OK**, or what is wrong. **Ctrl+S** saves and applies.

### Collect the coins

You will roll a ball, pick up three coins, count them and show a win message. Start from an **Empty**
project.

**Set up the scene**

1. Select **Floor**. **Add Component > Collider**. It fits the floor by itself.
2. **Create > Sphere**. Name it `Player`. Set **Position** `0`, `0.5`, `0`. Give it material **Blue**.
3. On `Player`: **Add Component > Collider**, set **Shape** to **Sphere**.
4. On `Player`: **Add Component > Rigid Body**. **Motion** **Dynamic**, **Mass** `1`, **Linear
   damping** `1.5` (so it slows down when you let go).
5. **Create > Sphere**. Name it `Coin`. **Position** `1.5`, `0.5`, `0`; **Scale** `0.5`, `0.5`, `0.5`;
   material **Gold**.
6. On `Coin`: **Collider** (**Sphere**), then **Rigid Body** with **Motion** **Static** and
   **Sensor (trigger)** ticked.
7. Press **Ctrl+D** twice and move the two copies to other places on the floor.

**Build the graph**

Select `Player`, **Add Component > Script**, **New Visual Script**. Click each starter node and press
**Delete**. On the left click **+ Variable**, call it `score`, type **Number**, default `0`.

*Part A: roll with W A S D.*

1. Add **On Fixed Update**, **Apply Impulse**, **Make Vector**, **Scale Vector**, and **Key Axis** twice.
2. In the first **Key Axis** type `d` in **positive** and `a` in **negative**. In the second type `s`
   and `w`.
3. Wire: On Fixed Update → Apply Impulse. First Key Axis **value** → Make Vector **x**. Second Key
   Axis **value** → Make Vector **z**. Make Vector **vector** → Scale Vector **vector**. Scale Vector
   **result** → Apply Impulse **impulse**.
4. In Scale Vector set **scale** to `0.15`.

*Part B: collect a coin.*

1. Add **On Trigger Enter**, **Destroy Entity**, **Set Variable**, **Get Variable** and **Add**.
   Choose `score` in both variable nodes.
2. Wire the triangles: On Trigger Enter → Destroy Entity → Set Variable.
3. Wire On Trigger Enter **other** → Destroy Entity **target**.
4. Wire Get Variable → Add **a**. Set Add **b** to `1`. Wire Add **result** → Set Variable **value**.

*Part C: score and win screen.*

1. Add **On Update**, another **Get Variable** (`score`), **Number To Text**, **Join Text**,
   **Draw Text** twice, **Branch** and **Greater**.
2. Get Variable → Number To Text **value** (**decimals** `0`). Number To Text → Join Text **b**. In
   Join Text **a** type `Coins: `. Join Text → first Draw Text **text**.
3. Wire On Update → first Draw Text → Branch.
4. First Draw Text: **anchor** **top_left**, **x** `32`, **y** `24`, **size** `48`.
5. Get Variable → Greater **a**. Set Greater **b** to `2`. Greater → Branch **condition**.
6. Branch **true** → second Draw Text. Type `You win!`, **anchor** **center**, **size** `120`.

![Part of the finished coin graph](images/graph.png)

Press **Ctrl+S**, open the **Viewport** and press **Play**. Roll with
**W A S D** into the coins. After the third one:

![The win screen](images/win.png)

Not working? Look at the **Console**. Check that each coin has **Sensor (trigger)** ticked and that
both ball and coins have a **Collider**.

Other useful nodes: **On Key Pressed**, **Play Sound**, **Button** and **Restart Game** (for a "play
again" button). For first-person games, **Capture Mouse** hides and locks the mouse and **Mouse
Delta** reports how far it moved. While playing in the editor, click the Viewport to give the game the
mouse; **Esc** takes it back.

### A finished game to explore

**Lantern Hill** is a small complete game made with Aether: title screen, five lanterns to light, a
gate, a pause menu, saving and an ending. In the engine's own project, open
`scenes/lantern_hill/title.aescene`, press **Play**, then **Start**. Its
`content/samples_game/lantern_hill/README.md` explains how each part is built.

## 12. Lua scripts, in short

You can also write scripts as text in the Lua language. They go in your project's `content\scripts`
folder; edit them with Notepad or any code editor. Put a script on an entity with **Add Component >
Script**. This one turns an object:

```lua
local Spin = {}

function Spin:on_update(dt)
    self.entity:rotate(vec3(0, 90 * dt, 0))   -- 90 degrees per second
end

return Spin
```

Saved changes are picked up while the editor runs. Mistakes show in the **Console**. Everything a
script can do is listed in the [scripting reference](../content/scripts/README.md). In the graph
window, **View > Show generated Lua** shows your visual script as Lua.

## 13. Saving

- **File > Save** (Ctrl+S) saves the scene. A `*` after the scene name (top right) means unsaved changes.
- The graph window saves on its own **Ctrl+S**, or its **File > Save**.
- **File > Open...** opens another scene, **File > Recent Projects** another project.
- To back up, copy the whole project folder.

## 14. Export your game

1. Save. Then **File > Export Game...**
2. Fill in **Game name**, pick the **Start scene**, the **Window title** and **Window size**, and
   whether to **Start in fullscreen**.
3. Choose the **Output folder**. Tick **Also create a .zip** to send it to a friend.
4. Click **Export** (the button may read **Save and export**).

The folder runs on other PCs without Aether. Run the program inside by double-clicking it. Keep all
the files together. In the game, **Esc** quits and **F11** switches fullscreen
(a game whose scripts use **Esc** themselves, for a pause menu, keeps it and needs its own Quit button). The other PC also
needs a graphics driver with Vulkan 1.3.

## 15. When something goes wrong

**The editor does not start, or the screen is black.** Update your graphics driver from the Intel,
AMD or NVIDIA website, then restart the PC. Very old graphics cards are not supported.

**The window flashes or flickers.** Turn on **View > Record flicker** and keep working. When a flash
is caught, pictures of it are saved in `%USERPROFILE%\.aether\cache\flicker` and the **Console** says so.
Send those pictures with your report.

**It is slow.** **View > Engine stats** opens the **Engine** window. Open **Profiler** to see where
the time goes. Fewer shadow-casting lights, fewer particles and a smaller window help.

**It crashed.** Aether writes a report to `%USERPROFILE%\.aether\cache\crashes`. The next time the
editor starts it offers **Open Folder**; you can also use **Help > Crash Reports Folder**. Nothing is
sent anywhere. If you report the problem, attach that folder. (It contains log lines, which can
include file paths with your user name.)

**Stuck mouse.** Press **Esc** (in the editor) or switch to another window with Alt+Tab. An exported
game may keep the mouse until its own menu releases it; **Alt+F4** closes it.

## What Aether does not do (yet)

- It runs on Windows (and Linux for developers). There are no phone or console builds.
- There is no multiplayer or networking.
- Models are made in other programs (such as Blender) and brought in as `.glb` or `.gltf` files:
  copy them into the project's `content` folder and double-click them in **Assets**.
- Scripts that are wrong stop for that object only; read the **Console**.
