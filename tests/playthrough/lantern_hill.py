#!/usr/bin/env python3
"""Plays Lantern Hill from the title screen to the ending with real keyboard and mouse input.

Nothing in the game knows about this test. It copies the game into a temporary project, adds
one read-only "observer" script that prints where things are, and then steers with the mouse
and WASD through XTest. Checks: the closed gate blocks, a wisp sends you back, Esc opens and
closes the pause menu, Continue restores the save (also after restarting the player), the
gate opens after five lanterns and the ending appears.

    Xvfb :97 -screen 0 1920x1080x24 &
    python3 tests/playthrough/lantern_hill.py --display :97 --player build/bin/aether-player \\
            --out build/tmp/lantern [--width 1920 --height 1080] [--exported <export folder>]

Linux/X11 only. Use a display of its own: it moves the pointer and types. Build the player in
Release on a software GPU, or a frame takes too long to steer.
"""
import argparse
import json
import math
import os
import shutil
import subprocess
import sys
import time
from pathlib import Path

sys.dont_write_bytecode = True
ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(Path(__file__).resolve().parent))
sys.path.insert(0, str(ROOT / "content" / "samples_game" / "lantern_hill"))
import make_lantern_hill as level  # noqa: E402  (the layout: lanterns, path, gate)
from xinput import Display  # noqa: E402

OBSERVER = r"""
-- Test only: prints the state of the game, never changes it.
function on_update(self, dt)
    local out = { "OBS" }
    local player, director = world.find("Player"), world.find("Director")
    if not player then
        out[#out + 1] = "scene=title"
    elseif director and director:script() then
        local d, p = director:script(), player:world_position()
        out[#out + 1] = string.format("scene=level x=%.2f y=%.2f z=%.2f yaw=%.1f count=%d paused=%d finished=%d",
            p.x, p.y, p.z, player:script().yaw, d.count, d.paused and 1 or 0, d.finished and 1 or 0)
        out[#out + 1] = string.format("captured=%d time=%.1f", input.mouse_captured() and 1 or 0, d.time)
        local gate = world.find("Summit Gate")
        out[#out + 1] = string.format("gate=%.2f", gate:position().y)
        local wisps = {}
        for i = 1, 32 do
            local w = world.find("Wisp " .. i)
            if not w then break end
            local q = w:position()
            wisps[#wisps + 1] = string.format("%.1f:%.1f", q.x, q.z)
        end
        out[#out + 1] = "wisps=" .. table.concat(wisps, ";")
    end
    out[#out + 1] = "frame=" .. time.frame
    log.info(table.concat(out, " "))
end
"""


class Failure(Exception):
    pass


def check(ok, what):
    print(("  ok   " if ok else "  FAIL ") + what, flush=True)
    if not ok:
        raise Failure(what)


def prepare(args, work):
    """A temporary project (or a copy of an export) with the observer added."""
    project = work / "project"
    shutil.rmtree(project, ignore_errors=True)
    if args.exported:
        shutil.copytree(args.exported, project)
        content = project / "content"
    else:
        content = project / "content"
        shutil.copytree(ROOT / "content", content, ignore=shutil.ignore_patterns("__pycache__"))
        (project / "game.aeproject").write_text(json.dumps({
            "format": "aether.project", "version": 1, "name": "Lantern Hill",
            "startup_scene": "scenes/lantern_hill/title.aescene", "content_root": "content",
            "window": {"title": "Lantern Hill", "width": args.width, "height": args.height, "vsync": False},
        }), encoding="utf-8")
    (content / "scripts" / "test_observer.lua").write_text(OBSERVER, encoding="utf-8")
    for name in ("title", "hill"):
        path = content / "scenes" / "lantern_hill" / (name + ".aescene")
        scene = json.loads(path.read_text(encoding="utf-8"))
        scene["entities"].append({"uuid": "7e57000000000001", "components": {
            "Name": {"name": "Test Observer"},
            "Script": {"enabled": True, "script": "test_observer.lua", "properties": []}}})
        path.write_text(json.dumps(scene), encoding="utf-8")
    return project


class Game:
    def __init__(self, args, project, work, display):
        self.args, self.d, self.work = args, display, work
        self.project, self.runs = project, 0
        self.keys = set()
        self.proc = None
        self.log_text = []

    def start(self):
        self.runs += 1
        self.log_path = self.work / ("player%d.log" % self.runs)
        env = dict(os.environ, DISPLAY=self.args.display, HOME=str(self.work / "home"),
                   AETHER_SAVE_DIR=str(self.work / "saves"))
        if self.args.exported:
            exe = next(p for p in self.project.iterdir() if p.is_file() and os.access(p, os.X_OK))
            command = [str(exe)]
        else:
            command = [str(Path(self.args.player).resolve()), str(self.project / "game.aeproject"), "--check"]
        command += ["--width", str(self.args.width), "--height", str(self.args.height), "--no-vsync"]
        self.d.move(self.args.width / 2, self.args.height / 2)
        self.proc = subprocess.Popen(command, stdout=self.log_path.open("w"), stderr=subprocess.STDOUT, env=env,
                                     cwd=str(self.project))
        self.log_file = self.log_path.open("r", errors="replace")
        self.state, self.tail = {}, ""

    def read(self):
        self.tail += self.log_file.read()
        lines = self.tail.split("\n")
        self.tail = lines.pop()
        for line in lines:
            if " OBS " in line:
                body = line.split(" OBS ", 1)[1].split()
                state = {}
                for item in body:
                    if "=" in item:
                        k, v = item.split("=", 1)
                        if k == "wisps":
                            state[k] = [tuple(map(float, w.split(":"))) for w in v.split(";") if w]
                        elif k == "scene":
                            state[k] = v
                        else:
                            state[k] = float(v.split()[0].rstrip(")"))
                self.state = state
        return self.state

    def wait(self, what, predicate, timeout=60.0):
        end = time.time() + timeout
        while time.time() < end:
            state = self.read()
            if state and predicate(state):
                return state
            if self.proc.poll() is not None:
                raise Failure("the player exited while waiting for " + what)
            time.sleep(0.05)
        raise Failure("timed out waiting for %s (last state: %s)" % (what, self.state))

    def frames(self, n=3):
        start = self.read().get("frame", 0)
        self.wait("frames", lambda s: s.get("frame", 0) >= start + n)

    def hold(self, *keys):
        for k in self.keys - set(keys):
            self.d.key(k, False)
        for k in set(keys) - self.keys:
            self.d.key(k, True)
        self.keys = set(keys)

    def click(self, x, y):
        """x, y in the 1080-line virtual resolution of the game UI."""
        s = self.args.height / 1080.0
        self.d.click(x * s, y * s, hold=0.35)

    def click_center(self, y_offset):
        self.click(self.args.width / self.args.height * 540, 540 + y_offset)

    def screenshot(self, name):
        self.frames(3)
        path = self.work / ("%s_%dx%d.png" % (name, self.args.width, self.args.height))
        self.d.screenshot(path, (self.args.width, self.args.height))
        print("  shot", path, flush=True)

    def turn_to(self, x, z):
        """Moves the mouse towards the heading of (x, z); returns the remaining error in degrees."""
        s = self.state
        want = math.degrees(math.atan2(-(x - s["x"]), -(z - s["z"])))
        error = (want - s["yaw"] + 180) % 360 - 180
        if abs(error) > 2:
            self.d.move_by(max(-400, min(400, -0.45 * error / 0.12)), 0)  # damped: the state lags a frame
        return error

    def walk(self, x, z, reach=1.5, until=None, avoid=True, timeout=120.0):
        """Walks to (x, z). Returns "there", "until" or "hit" (a wisp sent us back)."""
        end = time.time() + timeout
        last = None
        progress = (time.time(), 1e9)
        while time.time() < end:
            frame = self.read().get("frame")
            s = self.state
            if until and until(s):
                self.hold()
                return "until"
            if last and math.hypot(s["x"] - last[0], s["z"] - last[1]) > 6.0:
                self.hold()
                return "hit"
            last = (s["x"], s["z"])
            distance = math.hypot(x - s["x"], z - s["z"])
            if distance < reach:
                self.hold()
                return "there"
            error = self.turn_to(x, z)
            danger = None
            if avoid:
                for wx, wz in s["wisps"]:
                    wd = math.hypot(wx - s["x"], wz - s["z"])
                    ahead = ((wx - s["x"]) * (x - s["x"]) + (wz - s["z"]) * (z - s["z"])) / (wd * distance + 1e-6)
                    if wd < 2.6:
                        danger = ("flee", wx, wz)
                        break
                    if wd < 5.5 and ahead > 0.6:
                        danger = ("wait", wx, wz)
            if danger and danger[0] == "flee":
                # Away from it, whichever way we are facing.
                yaw = math.radians(s["yaw"])
                ax, az = s["x"] - danger[1], s["z"] - danger[2]
                f = ax * -math.sin(yaw) + az * -math.cos(yaw)
                r = ax * math.cos(yaw) + az * -math.sin(yaw)
                self.hold("Shift_L", "w" if f > 0 else "s", "d" if r > 0 else "a")
                progress = (time.time(), distance)
            elif danger:
                self.hold()
                progress = (time.time(), distance)
            elif abs(error) < 30:
                # Slow down near the target so that a slow frame cannot overshoot it for ever.
                self.hold("w", *(["Shift_L"] if distance > 5 else []))
            else:
                self.hold()
            if distance < progress[1] - 0.5:
                progress = (time.time(), distance)
            elif time.time() - progress[0] > 12:
                progress = (time.time(), 1e9)
                self.hold("d")  # step round whatever is in the way
                time.sleep(1.0)
                self.hold()
            self.wait("a frame", lambda st: st.get("frame") != frame, 30)
        self.hold()
        raise Failure("could not walk to (%.0f, %.0f); at %s" % (x, z, self.state))

    def route(self, points, **kwargs):
        """Follows points; after a wisp hit starts the leg again."""
        for attempt in range(8):
            for x, z in points:
                result = self.walk(x, z, **kwargs)
                if result == "hit":
                    print("  (a wisp got us, walking the leg again)", flush=True)
                    break
                if result == "until":
                    return result
            else:
                return "there"
        raise Failure("the wisps were too much")

    def stop(self):
        self.hold()
        if self.proc and self.proc.poll() is None:
            self.proc.terminate()
            self.proc.wait(30)


def play(game):
    L = level.LANTERNS
    title_start = (410, 540 - 110)  # centre of the first button
    game.start()
    print("title", flush=True)
    game.wait("the title", lambda s: s.get("scene") == "title", 180)
    game.frames(10)
    game.screenshot("title")
    game.click(*title_start)
    game.wait("the level", lambda s: s.get("scene") == "level" and s.get("count") == 0, 120)
    game.wait("mouse capture", lambda s: s["captured"] == 1)
    check(True, "Start loads the level and captures the mouse")
    game.frames(10)
    game.screenshot("play")

    print("lantern 1", flush=True)
    game.route([(0.0, 60.0), L[0]], until=lambda s: s["count"] == 1)
    check(game.state["count"] == 1, "walking up to a lantern lights it")
    game.hold("s")
    game.wait("stepping back", lambda s: s["z"] > L[0][1] + 4.0)
    game.hold()
    for _ in range(20):
        if abs(game.turn_to(*L[0])) < 3:
            break
        game.frames(2)
    game.d.move_by(0, -90)  # look up at the flame
    time.sleep(1.5)
    game.screenshot("lantern")
    game.d.move_by(0, 90)

    print("closed gate", flush=True)
    game.route([(L[0][0], L[0][1]), (0.0, 34.0), (0.0, 26.0)])
    game.hold("w")
    for _ in range(30):
        game.turn_to(0.0, 0.0)
        game.frames(2)
    game.hold()
    check(game.state["z"] > level.GATE_Z, "the closed gate stops you (z=%.1f)" % game.state["z"])

    print("hazard", flush=True)
    game.route([(0.0, 34.0)], avoid=False)
    checkpoint = (L[0][0], L[0][1] + 1.5)
    wisp = min(range(len(level.WISPS)), key=lambda i: math.hypot(level.WISPS[i][0][0] - 0, level.WISPS[i][0][1] - 34))
    for _ in range(600):
        frame = game.state["frame"]
        wx, wz = game.state["wisps"][wisp]
        before = (game.state["x"], game.state["z"])
        game.turn_to(wx, wz)
        game.hold("w")
        game.wait("a frame", lambda s: s["frame"] != frame, 30)
        if math.hypot(game.state["x"] - before[0], game.state["z"] - before[1]) > 6.0:
            break
    game.hold()
    s = game.state
    check(math.hypot(s["x"] - checkpoint[0], s["z"] - checkpoint[1]) < 2.0 and s["count"] == 1,
          "a wisp sends you back to the last lantern (%.1f, %.1f)" % (s["x"], s["z"]))

    print("lantern 2", flush=True)
    game.route([(24.0, 46.0), (L[1][0], L[1][1])], until=lambda s: s["count"] == 2)
    check(game.state["count"] == 2, "second lantern")

    print("pause", flush=True)
    game.d.tap("Escape", 0.4)
    game.wait("the pause menu", lambda s: s["paused"] == 1 and s["captured"] == 0)
    clock = game.state["time"]
    game.screenshot("pause")
    game.frames(5)
    check(game.state["time"] == clock, "Esc pauses, releases the mouse and stops the clock")
    game.d.tap("Escape", 0.4)
    game.wait("resume", lambda s: s["paused"] == 0 and s["captured"] == 1)
    check(game.proc.poll() is None, "Esc again closes the pause menu (the player does not quit)")
    game.d.tap("Escape", 0.4)
    game.wait("the pause menu", lambda s: s["paused"] == 1)
    game.click_center(100)  # Title screen
    game.wait("the title", lambda s: s.get("scene") == "title")
    game.frames(5)
    game.screenshot("title_continue")
    game.click(410, 540 - 2)  # Continue
    game.wait("the saved game", lambda s: s.get("scene") == "level" and s.get("count") == 2)
    check(True, "Title screen, then Continue restores two lanterns")

    print("restart the player", flush=True)
    game.stop()
    game.start()
    game.wait("the title", lambda s: s.get("scene") == "title", 180)
    game.frames(10)
    game.click(410, 540 - 2)
    game.wait("the saved game", lambda s: s.get("scene") == "level" and s.get("count") == 2, 120)
    game.wait("mouse capture", lambda s: s["captured"] == 1)
    game.frames(5)
    s = game.state
    check(math.hypot(s["x"] - L[1][0], s["z"] - L[1][1] - 1.5) < 1.0 and s["time"] >= clock,
          "Continue after a restart: at the last lantern, clock kept (%.1f s)" % s["time"])

    legs = [[(52.0, -6.0), L[2]], [(6.0, -52.0), L[3]], [(-52.0, -24.0), L[4]]]
    for n, leg in enumerate(legs, 3):
        print("lantern %d" % n, flush=True)
        game.route(leg, until=lambda s, n=n: s["count"] == n)
        check(game.state["count"] == n, "lantern %d" % n)

    print("summit", flush=True)
    game.wait("the gate to sink", lambda s: s["gate"] < game.state["gate"] + 0.001, 5)
    game.route([(-26.0, 36.0), (0.0, 34.0), (0.0, 26.0), (0.0, 12.0), (0.0, 0.0)],
               until=lambda s: s["finished"] == 1)
    check(game.state["finished"] == 1, "through the gate, up the ramp: the ending (%.1f s)" % game.state["time"])
    game.wait("the mouse to be free", lambda s: s["captured"] == 0)
    time.sleep(2.0)
    game.screenshot("ending")
    game.click_center(80)  # Play again
    game.wait("a new game", lambda s: s.get("scene") == "level" and s["count"] == 0 and s["finished"] == 0)
    check(True, "Play again starts over")
    game.d.tap("Escape", 0.4)
    game.wait("the pause menu", lambda s: s["paused"] == 1)
    game.click_center(200)  # Quit game
    game.proc.wait(60)
    check(game.proc.returncode == 0, "Quit leaves with exit code 0")


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--display", default=":97")
    parser.add_argument("--player", default=str(ROOT / "build" / "bin" / "aether-player"))
    parser.add_argument("--exported", help="play this exported game folder instead")
    parser.add_argument("--out", default=str(ROOT / "build" / "tmp" / "lantern"))
    parser.add_argument("--width", type=int, default=1280)
    parser.add_argument("--height", type=int, default=720)
    args = parser.parse_args()
    work = Path(args.out).resolve()
    work.mkdir(parents=True, exist_ok=True)
    shutil.rmtree(work / "saves", ignore_errors=True)
    project = prepare(args, work)
    game = Game(args, project, work, Display(args.display))
    began = time.time()
    try:
        play(game)
    except Failure as e:
        print("FAILED:", e)
        return 1
    finally:
        game.stop()
    errors = sum(line.count("[ERROR]") + line.count("VUID") + line.count("SYNC-HAZARD")
                 for f in work.glob("player*.log") for line in f.open(errors="replace"))
    print("PASSED in %.0f s; %d error lines in the player logs" % (time.time() - began, errors))
    return 1 if errors else 0


if __name__ == "__main__":
    sys.exit(main())
