#!/usr/bin/env python3
"""Builds everything Lantern Hill is made of: models, sounds, the terrain and the two scenes.

Run it from anywhere (standard library only):

    python3 content/samples_game/lantern_hill/make_lantern_hill.py

It overwrites models/, sounds/, hill.aeterrain and content/scenes/lantern_hill/. Scripts are
written by hand (content/scripts/lantern_hill/) and are never touched. If you moved things around
in the editor and want to keep them, do not run it again.
"""
import json
import math
import random
import struct
import wave
from pathlib import Path

HERE = Path(__file__).resolve().parent
CONTENT = HERE.parent.parent
REL = HERE.relative_to(CONTENT).as_posix()  # "samples_game/lantern_hill"
SCENES = CONTENT / "scenes" / "lantern_hill"

# --------------------------------------------------------------------------------------------------
# Layout (metres). x is east, z is south, y is up. The summit is at the origin.
# --------------------------------------------------------------------------------------------------
TERRAIN_SIZE = 160.0
TERRAIN_SAMPLES = 257
TERRAIN_MAX_HEIGHT = 32.0

START = (0.0, 66.0)
LANTERNS = [(3.0, 52.0), (46.0, 30.0), (40.0, -40.0), (-34.0, -48.0), (-50.0, 14.0)]
GATE_Z = 22.0
RAMP_TOP_Z, RAMP_FOOT_Z, RAMP_HALF = 11.0, 28.0, 2.6
SUMMIT_HEIGHT = 15.0
# The trodden path, in the order the lanterns are best visited.
PATH = [START, LANTERNS[0], (24.0, 46.0), LANTERNS[1], (52.0, -6.0), LANTERNS[2], (6.0, -52.0),
        LANTERNS[3], (-52.0, -24.0), LANTERNS[4], (-26.0, 36.0), (0.0, 34.0), (0.0, 11.0), (0.0, 0.0)]
# Wisps drift back and forth between two points.
WISPS = [((15.0, 56.0), (26.0, 38.0)), ((56.0, 14.0), (40.0, -4.0)), ((44.0, -18.0), (58.0, -26.0)),
         ((24.0, -56.0), (16.0, -40.0)), ((-8.0, -58.0), (-10.0, -44.0)), ((-58.0, -34.0), (-40.0, -26.0)),
         ((-46.0, -2.0), (-60.0, 0.0)), ((-42.0, 30.0), (-30.0, 20.0)), ((-8.0, 40.0), (8.0, 32.0))]


# --------------------------------------------------------------------------------------------------
# Terrain
# --------------------------------------------------------------------------------------------------
def smooth(t):
    t = max(0.0, min(1.0, t))
    return t * t * (3.0 - 2.0 * t)


def _lattice(ix, iz):
    n = (ix * 374761393 + iz * 668265263) & 0xFFFFFFFF
    n = ((n ^ (n >> 13)) * 1274126177) & 0xFFFFFFFF
    return (n ^ (n >> 16)) / 0xFFFFFFFF


def noise(x, z):
    ix, iz = math.floor(x), math.floor(z)
    fx, fz = smooth(x - ix), smooth(z - iz)
    a = _lattice(ix, iz) * (1 - fx) + _lattice(ix + 1, iz) * fx
    b = _lattice(ix, iz + 1) * (1 - fx) + _lattice(ix + 1, iz + 1) * fx
    return a * (1 - fz) + b * fz


def segment_distance(p, a, b):
    ax, az, bx, bz = a[0], a[1], b[0], b[1]
    dx, dz = bx - ax, bz - az
    t = max(0.0, min(1.0, ((p[0] - ax) * dx + (p[1] - az) * dz) / (dx * dx + dz * dz or 1.0)))
    return math.hypot(p[0] - ax - dx * t, p[1] - az - dz * t)


def path_distance(x, z):
    segments = list(zip(PATH, PATH[1:])) + [(LANTERNS[0], (0.0, 34.0))]  # a short cut to the gate
    return min(segment_distance((x, z), a, b) for a, b in segments)


def base_height(x, z):
    """The land without the summit cliff and the ramp."""
    r = math.hypot(x, z)
    h = (noise(x / 13.0, z / 13.0) - 0.5) * 2.2 + (noise(x / 5.0 + 7.3, z / 5.0) - 0.5) * 0.45
    h *= smooth((r - 16.0) / 8.0)
    h += 7.0 * smooth((58.0 - r) / 42.0)
    edge = max(abs(x), abs(z)) - 72.0  # a rim so nobody walks off the world
    if edge > 0:
        h += edge * 2.0
    return h


def height(x, z):
    r = math.hypot(x, z)
    h = base_height(x, z)
    if r < 16.0:  # the cliff around the summit: far too steep to climb
        h += (SUMMIT_HEIGHT - h) * smooth((16.0 - r) / 3.0)
    if RAMP_TOP_Z - 1.0 <= z <= RAMP_FOOT_Z and abs(x) < RAMP_HALF + 0.7:  # the only way up
        foot = base_height(0.0, RAMP_FOOT_Z)
        ramp = SUMMIT_HEIGHT + (foot - SUMMIT_HEIGHT) * max(0.0, (z - RAMP_TOP_Z) / (RAMP_FOOT_Z - RAMP_TOP_Z))
        k = 1.0 - smooth((abs(x) - RAMP_HALF) / 0.7)
        h += (max(ramp, base_height(x, z)) - h) * k  # also cuts a notch into the cliff
    return h


class Terrain:
    def __init__(self):
        n = TERRAIN_SAMPLES
        cell = TERRAIN_SIZE / (n - 1)
        self.heights = []
        for j in range(n):
            for i in range(n):
                h = height(-TERRAIN_SIZE / 2 + i * cell, -TERRAIN_SIZE / 2 + j * cell)
                self.heights.append(max(0, min(65535, round(16384 + h * 65535.0 / TERRAIN_MAX_HEIGHT))))

    def height_at(self, x, z):
        """The same triangle split the engine uses, so props sit on the ground."""
        n = TERRAIN_SAMPLES
        cell = TERRAIN_SIZE / (n - 1)
        fx = max(0.0, min(n - 1.000001, (x + TERRAIN_SIZE / 2) / cell))
        fz = max(0.0, min(n - 1.000001, (z + TERRAIN_SIZE / 2) / cell))
        i, j = int(fx), int(fz)
        u, v = fx - i, fz - j

        def y(a, b):
            return (self.heights[b * n + a] - 16384) * TERRAIN_MAX_HEIGHT / 65535.0

        if u >= v:
            return y(i, j) + (y(i + 1, j) - y(i, j)) * u + (y(i + 1, j + 1) - y(i + 1, j)) * v
        return y(i, j) + (y(i + 1, j + 1) - y(i, j + 1)) * u + (y(i, j + 1) - y(i, j)) * v

    def save(self, path):
        n = TERRAIN_SAMPLES
        cell = TERRAIN_SIZE / (n - 1)
        weights = bytearray()
        for j in range(n):
            for i in range(n):
                x, z = -TERRAIN_SIZE / 2 + i * cell, -TERRAIN_SIZE / 2 + j * cell
                dirt = 1.0 - smooth((path_distance(x, z) - 1.0 + noise(x, z)) / 1.2)
                stone = 1.0 - smooth((math.hypot(x, z) - 8.0) / 2.0)
                dry = smooth((noise(x / 9.0 + 3.1, z / 9.0) - 0.55) / 0.2) * 0.7
                w_sand = round(255 * stone)
                w_dirt = round((255 - w_sand) * dirt)
                w_dry = round((255 - w_sand - w_dirt) * dry)
                weights += bytes((255 - w_sand - w_dirt - w_dry, 0, w_dirt + w_dry, w_sand))
        payload = struct.pack("<%dH" % len(self.heights), *self.heights) + bytes(weights)
        check = 2166136261
        for b in payload:
            check = ((check ^ b) * 16777619) & 0xFFFFFFFF
        path.write_bytes(struct.pack("<6I", 0x52544541, 1, n, 0, check, 0) + payload)


# --------------------------------------------------------------------------------------------------
# Models: flat-shaded shapes written as binary glTF, one primitive per material.
# --------------------------------------------------------------------------------------------------
MATERIALS = {
    "wood": ((0.20, 0.12, 0.07), 0.0, 0.85, (0, 0, 0)),
    "iron": ((0.05, 0.05, 0.06), 0.7, 0.45, (0, 0, 0)),
    "glass": ((0.25, 0.28, 0.32), 0.0, 0.15, (0, 0, 0)),
    "flame": ((1.0, 0.45, 0.1), 0.0, 0.5, (3.5, 1.2, 0.18)),
    "bark": ((0.16, 0.10, 0.07), 0.0, 0.95, (0, 0, 0)),
    "needles": ((0.05, 0.14, 0.09), 0.0, 0.9, (0, 0, 0)),
    "needles2": ((0.08, 0.19, 0.10), 0.0, 0.9, (0, 0, 0)),
    "rock": ((0.23, 0.22, 0.24), 0.0, 0.9, (0, 0, 0)),
    "stone": ((0.42, 0.39, 0.36), 0.0, 0.8, (0, 0, 0)),
    "wisp": ((0.3, 0.8, 1.0), 0.0, 0.5, (1.2, 3.6, 6.0)),
}


MODEL_SLOTS = {}  # model name -> number of materials


class Mesh:
    def __init__(self):
        self.parts = {}

    def tri(self, mat, a, b, c):
        u = [b[k] - a[k] for k in range(3)]
        v = [c[k] - a[k] for k in range(3)]
        n = [u[1] * v[2] - u[2] * v[1], u[2] * v[0] - u[0] * v[2], u[0] * v[1] - u[1] * v[0]]
        length = math.sqrt(sum(x * x for x in n))
        if length < 1e-9:
            return
        n = [x / length for x in n]
        pos, nrm = self.parts.setdefault(mat, ([], []))
        pos += [a, b, c]
        nrm += [n, n, n]

    def quad(self, mat, a, b, c, d):
        self.tri(mat, a, b, c)
        self.tri(mat, a, c, d)

    def box(self, mat, centre, half):
        cx, cy, cz = centre
        hx, hy, hz = half
        p = [(cx + sx * hx, cy + sy * hy, cz + sz * hz) for sy in (-1, 1) for sz in (-1, 1) for sx in (-1, 1)]
        for a, b, c, d in ((0, 1, 3, 2), (4, 6, 7, 5), (0, 4, 5, 1), (2, 3, 7, 6), (0, 2, 6, 4), (1, 5, 7, 3)):
            self.quad(mat, p[a], p[b], p[c], p[d])

    def frustum(self, mat, y0, y1, r0, r1, sides=8, centre=(0.0, 0.0), cap=True):
        cx, cz = centre
        ring = lambda y, r: [(cx + r * math.cos(2 * math.pi * i / sides), y,
                              cz - r * math.sin(2 * math.pi * i / sides)) for i in range(sides)]
        lo, hi = ring(y0, r0), ring(y1, r1)
        for i in range(sides):
            j = (i + 1) % sides
            self.quad(mat, lo[i], lo[j], hi[j], hi[i])
        if cap:
            for i in range(1, sides - 1):
                self.tri(mat, hi[0], hi[i], hi[i + 1])
                self.tri(mat, lo[0], lo[i + 1], lo[i])

    def blob(self, mat, radius, squash=1.0, jitter=0.0, seed=1, rings=4, sides=7):
        rng = random.Random(seed)
        grid = []
        for r in range(rings + 1):
            phi = math.pi * r / rings
            row = []
            for s in range(sides):
                theta = 2 * math.pi * s / sides
                k = radius * (1.0 + (rng.random() - 0.5) * jitter * (0 < r < rings))
                row.append((k * math.sin(phi) * math.cos(theta), k * math.cos(phi) * squash,
                            -k * math.sin(phi) * math.sin(theta)))
            grid.append(row)
        for r in range(rings):
            for s in range(sides):
                t = (s + 1) % sides
                self.quad(mat, grid[r][s], grid[r + 1][s], grid[r + 1][t], grid[r][t])

    def write_glb(self, path):
        blob = bytearray()
        views, accessors, primitives, materials = [], [], [], []
        for name, (pos, nrm) in self.parts.items():
            attrs = {}
            for key, data in (("POSITION", pos), ("NORMAL", nrm)):
                views.append({"buffer": 0, "byteOffset": len(blob), "byteLength": 12 * len(data), "target": 34962})
                blob += b"".join(struct.pack("<3f", *v) for v in data)
                acc = {"bufferView": len(views) - 1, "componentType": 5126, "count": len(data), "type": "VEC3"}
                if key == "POSITION":
                    acc["min"] = [min(v[k] for v in data) for k in range(3)]
                    acc["max"] = [max(v[k] for v in data) for k in range(3)]
                accessors.append(acc)
                attrs[key] = len(accessors) - 1
            views.append({"buffer": 0, "byteOffset": len(blob), "byteLength": 2 * len(pos), "target": 34963})
            blob += struct.pack("<%dH" % len(pos), *range(len(pos)))
            blob += b"\0" * (-len(blob) % 4)
            accessors.append({"bufferView": len(views) - 1, "componentType": 5123, "count": len(pos), "type": "SCALAR"})
            colour, metal, rough, emit = MATERIALS[name]
            mat = {"name": name, "pbrMetallicRoughness": {"baseColorFactor": [*colour, 1.0],
                   "metallicFactor": metal, "roughnessFactor": rough}}
            strength = max(emit)
            if strength > 0:
                mat["emissiveFactor"] = [e / strength for e in emit]
                mat["extensions"] = {"KHR_materials_emissive_strength": {"emissiveStrength": strength}}
            materials.append(mat)
            primitives.append({"attributes": attrs, "indices": len(accessors) - 1, "material": len(materials) - 1})
        gltf = {"asset": {"version": "2.0", "generator": "make_lantern_hill.py"},
                "extensionsUsed": ["KHR_materials_emissive_strength"], "scene": 0,
                "scenes": [{"nodes": [0]}], "nodes": [{"mesh": 0, "name": path.stem}],
                "meshes": [{"name": path.stem, "primitives": primitives}], "materials": materials,
                "accessors": accessors, "bufferViews": views, "buffers": [{"byteLength": len(blob)}]}
        text = json.dumps(gltf, separators=(",", ":")).encode()
        text += b" " * (-len(text) % 4)
        total = 12 + 8 + len(text) + 8 + len(blob)
        path.write_bytes(struct.pack("<3I", 0x46546C67, 2, total) + struct.pack("<2I", len(text), 0x4E4F534A) + text +
                         struct.pack("<2I", len(blob), 0x004E4942) + bytes(blob))


def make_models(folder):
    folder.mkdir(exist_ok=True)

    def save(name, mesh):
        mesh.write_glb(folder / (name + ".glb"))
        MODEL_SLOTS[name] = len(mesh.parts)

    post = Mesh()
    post.frustum("stone", -0.3, 0.3, 0.45, 0.34)
    post.box("wood", (0, 1.25, 0), (0.09, 1.0, 0.09))
    post.box("iron", (0, 2.3, 0), (0.30, 0.05, 0.30))
    for sx in (-1, 1):
        for sz in (-1, 1):
            post.box("iron", (0.24 * sx, 2.62, 0.24 * sz), (0.025, 0.30, 0.025))
    post.frustum("iron", 2.92, 3.20, 0.42, 0.05, sides=4)
    save("lantern_post", post)

    unlit = Mesh()
    unlit.box("glass", (0, 2.6, 0), (0.15, 0.22, 0.15))
    save("lantern_glass", unlit)
    lit = Mesh()
    lit.box("flame", (0, 2.6, 0), (0.18, 0.24, 0.18))
    save("lantern_flame", lit)

    for name, leaf in (("pine_a", "needles"), ("pine_b", "needles2")):
        pine = Mesh()
        pine.frustum("bark", -0.3, 1.2, 0.22, 0.17, sides=6, cap=False)
        for y0, y1, r in ((0.9, 2.7, 1.45), (1.9, 3.7, 1.10), (2.9, 4.7, 0.75)):
            pine.frustum(leaf, y0, y1, r, 0.02, sides=7)
        save(name, pine)

    rock = Mesh()
    rock.blob("rock", 1.0, squash=0.65, jitter=0.45, seed=4)
    save("rock", rock)

    wisp = Mesh()
    wisp.blob("wisp", 0.22, rings=5, sides=8)
    save("wisp", wisp)

    pillar = Mesh()
    pillar.box("stone", (0, 1.3, 0), (0.45, 2.1, 0.45))
    pillar.box("stone", (0, 3.5, 0), (0.6, 0.15, 0.6))
    pillar.frustum("stone", 3.65, 4.1, 0.45, 0.02, sides=4)
    save("gate_pillar", pillar)

    bars = Mesh()
    for i in range(-5, 6):
        bars.box("iron", (i * 0.48, 1.3, 0), (0.07, 1.4, 0.07))
        bars.frustum("iron", 2.7, 3.0, 0.11, 0.01, sides=4, centre=(i * 0.48, 0.0))
    for y in (0.35, 2.3):
        bars.box("iron", (0, y, 0), (2.6, 0.09, 0.05))
    save("gate_bars", bars)

    shrine = Mesh()
    shrine.frustum("stone", -0.2, 0.25, 2.2, 2.0, sides=10)
    shrine.frustum("stone", 0.25, 1.2, 0.45, 0.30, sides=8)
    shrine.frustum("iron", 1.2, 1.6, 0.35, 0.80, sides=8)
    for i in range(6):
        a = 2 * math.pi * i / 6
        shrine.box("stone", (3.6 * math.cos(a), 0.9, 3.6 * math.sin(a)), (0.25, 1.1, 0.25))
    save("shrine", shrine)

    fire = Mesh()
    fire.blob("flame", 0.45, squash=1.6, jitter=0.3, seed=9)
    save("shrine_flame", fire)


# --------------------------------------------------------------------------------------------------
# Sounds (16-bit mono)
# --------------------------------------------------------------------------------------------------
RATE = 22050


def write_wav(path, samples, peak):
    top = max(abs(s) for s in samples) or 1.0
    with wave.open(str(path), "wb") as w:
        w.setnchannels(1)
        w.setsampwidth(2)
        w.setframerate(RATE)
        w.writeframes(b"".join(struct.pack("<h", int(s / top * peak * 32767)) for s in samples))


def tone(seconds, fn):
    return [fn(i / RATE) for i in range(int(seconds * RATE))]


def bell(t, f, start, decay):
    u = t - start
    if u < 0:
        return 0.0
    return math.exp(-u * decay) * min(1.0, u * 200) * (
        math.sin(2 * math.pi * f * u) + 0.4 * math.sin(2 * math.pi * f * 2.01 * u))


def filtered_noise(seconds, alpha, seed):
    rng, y, out = random.Random(seed), 0.0, []
    for _ in range(int(seconds * RATE)):
        y += alpha * (rng.uniform(-1, 1) - y)
        out.append(y)
    return out


def make_sounds(folder):
    folder.mkdir(exist_ok=True)
    # Wind and a low chord, made to loop: every frequency fits the length exactly, the noise
    # fades into its own start.
    length, fade = 12.0, int(1.5 * RATE)
    raw = filtered_noise(length + 1.5, 0.035, 2)
    wind = raw[: int(length * RATE)]
    for i in range(fade):
        k = i / fade
        wind[i] = wind[i] * k + raw[int(length * RATE) + i] * (1 - k)
    amb = []
    for i, s in enumerate(wind):
        t = i / RATE
        swell = 0.55 + 0.45 * math.sin(2 * math.pi * t / length * 2)
        chord = sum(math.sin(2 * math.pi * round(f * length) / length * t) for f in (110.0, 164.8, 220.0))
        amb.append(s * swell * 2.2 + chord * 0.035 * (1.0 + 0.5 * math.sin(2 * math.pi * t / length)))
    write_wav(folder / "ambient.wav", amb, 0.35)
    write_wav(folder / "lantern.wav", tone(1.6, lambda t: bell(t, 523.25, 0, 3.0) + bell(t, 659.25, 0.12, 3.0)
                                           + bell(t, 783.99, 0.24, 2.5)), 0.7)
    write_wav(folder / "wisp.wav", tone(0.7, lambda t: math.exp(-t * 4) * math.sin(
        2 * math.pi * (600 * t - 340 * t * t) + 3 * math.sin(2 * math.pi * 31 * t))), 0.7)
    rumble = filtered_noise(2.8, 0.02, 7)
    write_wav(folder / "gate.wav", [s * min(1.0, i / 3000) * min(1.0, (len(rumble) - i) / 9000) +
                                    0.05 * math.sin(2 * math.pi * 55 * i / RATE) * math.exp(-i / RATE)
                                    for i, s in enumerate(rumble)], 0.8)
    notes = (392.0, 493.88, 587.33, 783.99)
    write_wav(folder / "ending.wav",
              tone(3.6, lambda t: sum(bell(t, f, 0.28 * i, 1.2) for i, f in enumerate(notes))), 0.75)
    write_wav(folder / "click.wav", tone(0.07, lambda t: math.exp(-t * 90) * math.sin(2 * math.pi * 900 * t)), 0.5)
    for name, seed in (("step_a", 11), ("step_b", 12)):
        n = filtered_noise(0.12, 0.18, seed)
        write_wav(folder / (name + ".wav"), [s * math.exp(-i / RATE * 40) * min(1.0, i / 60)
                                             for i, s in enumerate(n)], 0.5)


# --------------------------------------------------------------------------------------------------
# Asset ids (the engine derives them from the source path: XXH64 + FNV-1a of "path#key")
# --------------------------------------------------------------------------------------------------
_M = 0xFFFFFFFFFFFFFFFF
_P1, _P2, _P3, _P4, _P5 = (0x9E3779B185EBCA87, 0xC2B2AE3D27D4EB4F, 0x165667B19E3779F9,
                           0x85EBCA77C2B2AE63, 0x27D4EB2F165667C5)


def _rotl(x, r):
    return ((x << r) | (x >> (64 - r))) & _M


def _round(acc, lane):
    return _rotl((acc + lane * _P2) & _M, 31) * _P1 & _M


def xxh64(data, seed):
    n, p = len(data), 0
    if n >= 32:
        v = [(seed + _P1 + _P2) & _M, (seed + _P2) & _M, seed & _M, (seed - _P1) & _M]
        while p + 32 <= n:
            for k in range(4):
                v[k] = _round(v[k], int.from_bytes(data[p:p + 8], "little"))
                p += 8
        h = (_rotl(v[0], 1) + _rotl(v[1], 7) + _rotl(v[2], 12) + _rotl(v[3], 18)) & _M
        for k in range(4):
            h = ((h ^ _round(0, v[k])) * _P1 + _P4) & _M
    else:
        h = (seed + _P5) & _M
    h = (h + n) & _M
    while p + 8 <= n:
        h = (_rotl(h ^ _round(0, int.from_bytes(data[p:p + 8], "little")), 27) * _P1 + _P4) & _M
        p += 8
    if p + 4 <= n:
        h = (_rotl(h ^ (int.from_bytes(data[p:p + 4], "little") * _P1 & _M), 23) * _P2 + _P3) & _M
        p += 4
    while p < n:
        h = _rotl(h ^ (data[p] * _P5 & _M), 11) * _P1 & _M
        p += 1
    h = ((h ^ (h >> 33)) * _P2) & _M
    h = ((h ^ (h >> 29)) * _P3) & _M
    return h ^ (h >> 32)


def asset_id(model, sub):
    key = f"{REL}/models/{model}.glb#{sub}".encode()
    hi = xxh64(key, 0x4145544845524944)
    lo = 0xCBF29CE484222325
    for b in key:
        lo = ((lo ^ b) * 0x100000001B3) & _M
    return f"{hi:016x}{lo:016x}"


# --------------------------------------------------------------------------------------------------
# Scenes
# --------------------------------------------------------------------------------------------------
def quat_yaw(a):
    return [0.0, math.sin(a / 2), 0.0, math.cos(a / 2)]


def quat_sun(yaw, pitch):
    """A light's -Z turned by yaw (around Y) then tilted down by pitch."""
    cy, sy = math.cos(yaw / 2), math.sin(yaw / 2)
    cp, sp = math.cos(-pitch / 2), math.sin(-pitch / 2)
    return [cy * sp, sy * cp, -sy * sp, cy * cp]


class Scene:
    def __init__(self):
        self.entities = []

    def add(self, name, pos=(0, 0, 0), rot=(0, 0, 0, 1), scale=(1, 1, 1), visible=True, **components):
        uuid = f"{xxh64(f'lantern_hill/{len(self.entities)}/{name}'.encode(), 1):016x}"
        c = {"Name": {"name": name},
             "Transform": {"position": [round(v, 3) for v in pos], "rotation": [round(v, 6) for v in rot],
                           "scale": list(scale)},
             "Visibility": {"visible": visible}}
        c.update(components)
        self.entities.append({"uuid": uuid, "components": c})

    def save(self, path):
        path.parent.mkdir(exist_ok=True)
        doc = {"format": "aether.scene", "version": 1, "kind": "scene", "entities": self.entities}
        path.write_text(json.dumps(doc, indent=1) + "\n", encoding="utf-8", newline="\n")


def renderer(model, shadows=True):
    """MeshRenderer plus the model's materials, one per material slot (what dragging it in does)."""
    return {"MeshRenderer": {"mesh": asset_id(model, "mesh:0"), "cast_shadows": shadows},
            "MaterialOverrides": {"materials": [asset_id(model, f"material:{i}") for i in range(MODEL_SLOTS[model])]}}


def point_light(colour, intensity, reach):
    return {"kind": "Point", "color": list(colour), "intensity": intensity, "range": reach, "cast_shadows": False}


def script(path, **properties):
    return {"enabled": True, "script": path,
            "properties": [{"name": k, "value": v} for k, v in properties.items()]}


def body(motion="static", sensor=False):
    return {"motion": motion, "is_sensor": sensor}


def box_collider(half, offset=(0, 0, 0)):
    return {"shape": "box", "half_extents": list(half), "local_offset": list(offset)}


def capsule_collider(radius, half_height, offset):
    return {"shape": "capsule", "radius": radius, "half_height": half_height, "local_offset": list(offset)}


def sphere_collider(radius, offset=(0, 0, 0)):
    return {"shape": "sphere", "radius": radius, "local_offset": list(offset)}


def emitter(preset, **values):
    """A particle emitter. Fields left out keep the component's defaults, so set what matters."""
    e = {"preset": preset, "shape": "sphere", "blend": "additive", "sprite": "soft_dot", "loop": True,
         "playing": True, "texture": ""}
    e.update(values)
    return e


FLAME = dict(max_particles=90, rate=45.0, lifetime_min=0.35, lifetime_max=0.8, speed_min=0.3, speed_max=0.8,
             radius=0.14, direction=[0, 1, 0], gravity=[0, 1.2, 0], drag=0.6, size_start=0.22, size_mid=0.16,
             size_end=0.03, color_start=[1.0, 0.55, 0.15, 0.6], color_mid=[1.0, 0.25, 0.04, 0.4],
             color_end=[0.4, 0.04, 0.0, 0.0], intensity=1.6)
MOTES = dict(max_particles=60, rate=18.0, lifetime_min=1.0, lifetime_max=2.2, speed_min=0.05, speed_max=0.25,
             radius=0.55, direction=[0, 1, 0], gravity=[0, 0.25, 0], drag=0.6, turbulence=0.6, size_start=0.05,
             size_mid=0.07, size_end=0.01, color_start=[1.0, 0.7, 0.25, 0.0], color_mid=[1.0, 0.55, 0.15, 0.9],
             color_end=[0.9, 0.25, 0.0, 0.0], intensity=3.0)
BEACON = dict(max_particles=60, rate=14.0, lifetime_min=2.5, lifetime_max=4.0, speed_min=1.2, speed_max=2.2,
              shape="cone", cone_angle_deg=3.0, radius=0.15, direction=[0, 1, 0], gravity=[0, 0, 0], drag=0.1,
              size_start=0.10, size_mid=0.16, size_end=0.02, color_start=[0.5, 0.65, 1.0, 0.0],
              color_mid=[0.45, 0.6, 1.0, 0.8], color_end=[0.3, 0.4, 1.0, 0.0], intensity=2.2)
TRAIL = dict(max_particles=70, rate=30.0, lifetime_min=0.7, lifetime_max=1.5, speed_min=0.05, speed_max=0.3,
             radius=0.25, gravity=[0, 0.1, 0], drag=0.8, size_start=0.20, size_mid=0.12, size_end=0.02,
             color_start=[0.3, 0.8, 1.0, 0.7], color_mid=[0.2, 0.5, 1.0, 0.35], color_end=[0.1, 0.2, 0.8, 0.0],
             intensity=1.6)
BURST = dict(max_particles=160, rate=0.0, lifetime_min=0.6, lifetime_max=1.6, speed_min=1.5, speed_max=5.0,
             radius=0.2, gravity=[0, -4.0, 0], drag=0.4, size_start=0.07, size_mid=0.05, size_end=0.01,
             color_start=[1.0, 0.85, 0.4, 1.0], color_mid=[1.0, 0.55, 0.15, 0.9], color_end=[0.8, 0.2, 0.0, 0.0],
             intensity=4.0, playing=False)


def landscape(scene, terrain, seed=5):
    """Sun, post effects, ground, trees, rocks and the summit: shared by both scenes."""
    scene.add("Sun", rot=quat_sun(math.radians(105), math.radians(24)),
              Light={"kind": "Directional", "color": [1.0, 0.50, 0.26], "intensity": 3.4, "cast_shadows": True})
    scene.add("Dusk Post Processing", PostProcess={
        "enabled": True, "auto_exposure": False, "fog": True, "fog_color": [0.16, 0.11, 0.22],
        "fog_density": 0.011, "fog_height": 0.0, "fog_height_falloff": 0.05, "fog_start": 6.0,
        "fog_max_opacity": 0.88, "fog_sun_color": [0.9, 0.35, 0.12], "fog_sun_intensity": 0.6,
        "fog_sun_exponent": 6.0, "color_grading": True, "exposure_compensation": -0.8, "contrast": 1.08,
        "saturation": 1.05, "temperature": 0.06, "tint": 0.04, "vignette": 0.3})
    layer = lambda colour, tiling: {"color": colour, "tiling": tiling, "roughness": 0.95}
    scene.add("Hill", Terrain={
        "data": f"{REL}/hill.aeterrain", "size": TERRAIN_SIZE, "resolution": TERRAIN_SAMPLES,
        "max_height": TERRAIN_MAX_HEIGHT, "auto_rock": True, "rock_angle_deg": 38.0, "cast_shadows": True,
        "layers": [layer([0.34, 0.45, 0.24], 5.0), layer([0.44, 0.40, 0.40], 8.0),
                   layer([0.56, 0.42, 0.28], 4.0), layer([0.58, 0.54, 0.49], 3.0)]})

    ground = terrain.height_at
    rng = random.Random(seed)
    keep_clear = [START] + LANTERNS + [(0.0, GATE_Z)]
    placed = []

    def free_spot(x, z, gap, path_gap):
        r = math.hypot(x, z)
        return (r > 19.0 and path_distance(x, z) > path_gap
                and all(math.hypot(x - a, z - b) > 6.0 for a, b in keep_clear)
                and all(math.hypot(x - a, z - b) > gap for a, b in placed))

    trees = 0
    while trees < 130:
        x, z = rng.uniform(-76, 76), rng.uniform(-76, 76)
        if not free_spot(x, z, 3.4, 4.0):
            continue
        placed.append((x, z))
        trees += 1
        s = round(rng.uniform(0.85, 1.55), 2)
        scene.add(f"Pine {trees}", pos=(x, ground(x, z) - 0.05, z), rot=quat_yaw(rng.uniform(0, 6.28)),
                  scale=(s, s, s), RigidBody=body(), Collider=capsule_collider(0.3, 1.0, (0, 1.2, 0)),
                  **renderer("pine_a" if trees % 3 else "pine_b", math.hypot(x, z) < 62))
    rocks = 0
    while rocks < 45:
        x, z = rng.uniform(-70, 70), rng.uniform(-70, 70)
        if not free_spot(x, z, 2.5, 3.0):
            continue
        placed.append((x, z))
        rocks += 1
        s = round(rng.uniform(0.4, 1.4), 2)
        scene.add(f"Rock {rocks}", pos=(x, ground(x, z) + 0.1 * s, z), rot=quat_yaw(rng.uniform(0, 6.28)),
                  scale=(s, s, s), **renderer("rock"), RigidBody=body(),
                  Collider=sphere_collider(0.8 * s, (0, 0, 0)))

    y = ground(0, GATE_Z)
    for side, x in (("West", -3.05), ("East", 3.05)):
        scene.add(f"Gate Pillar {side}", pos=(x, y, GATE_Z), **renderer("gate_pillar"),
                  RigidBody=body(), Collider=box_collider((0.45, 2.1, 0.45), (0, 1.3, 0)))
    scene.add("Shrine", pos=(0, ground(0, 0), 0), **renderer("shrine"),
              RigidBody=body(), Collider=capsule_collider(0.55, 0.5, (0, 0.8, 0)))


def camera(scene, pos, fov=65.0, **extra):
    scene.add("Camera", pos=pos, Camera={"fov_y_deg": fov, "near_z": 0.1, "far_z": 400.0, "primary": True}, **extra)


def build_level(terrain):
    scene = Scene()
    ground = terrain.height_at
    sx, sz = START
    camera(scene, (sx, ground(sx, sz) + 1.6, sz))
    scene.add("Player", pos=(sx, ground(sx, sz) + 0.95, sz),
              CharacterController={"radius": 0.3, "half_height": 0.6, "max_slope_deg": 46.0,
                                   "step_up_height": 0.35, "jump_speed": 4.0},
              Script=script("lantern_hill/player.lua"))
    scene.add("Player Lamp", pos=(sx, ground(sx, sz) + 1.8, sz), Light=point_light((1.0, 0.78, 0.55), 3.0, 9.0))
    scene.add("Director", Script=script("lantern_hill/director.lua"))
    landscape(scene, terrain)

    for n, (x, z) in enumerate(LANTERNS, 1):
        y = ground(x, z)
        # One body per entity: the post is solid, the entity named "Lantern n" is the trigger.
        scene.add(f"Lantern {n} Post", pos=(x, y, z), **renderer("lantern_post"),
                  RigidBody=body(), Collider=capsule_collider(0.2, 0.9, (0, 1.1, 0)))
        scene.add(f"Lantern {n}", pos=(x, y + 1.0, z), RigidBody=body(sensor=True),
                  Collider=sphere_collider(2.0), Script=script("lantern_hill/lantern.lua", index=n))
        scene.add(f"Lantern {n} Glass", pos=(x, y, z), **renderer("lantern_glass", False))
        scene.add(f"Lantern {n} Flame", pos=(x, y, z), visible=False, **renderer("lantern_flame", False))
        scene.add(f"Lantern {n} Light", pos=(x, y + 2.7, z), Light=point_light((1.0, 0.55, 0.2), 0.0, 16.0))
        scene.add(f"Lantern {n} Fire", pos=(x, y + 2.55, z),
                  ParticleEmitter=emitter("Magic", **{**MOTES, "playing": False}))
        scene.add(f"Lantern {n} Beacon", pos=(x, y + 3.4, z), ParticleEmitter=emitter("Magic", **BEACON))
        scene.add(f"Lantern {n} Burst", pos=(x, y + 2.7, z), ParticleEmitter=emitter("Sparks", **BURST))

    for n, (a, b) in enumerate(WISPS, 1):
        y = ground(*a) + 1.1
        scene.add(f"Wisp {n}", pos=(a[0], y, a[1]), **renderer("wisp", False),
                  ParticleEmitter=emitter("Magic", **TRAIL),
                  Script=script("lantern_hill/wisp.lua", to_x=b[0], to_z=b[1], phase=round(n * 0.7, 2)))

    scene.add("Summit Gate", pos=(0, ground(0, GATE_Z), GATE_Z), **renderer("gate_bars"),
              RigidBody=body("kinematic"), Collider=box_collider((2.7, 1.9, 0.12), (0, 1.6, 0)),
              Script=script("lantern_hill/gate.aegraph"))
    top = ground(0, 0)
    scene.add("Summit", pos=(0, top + 1.0, 0), RigidBody=body(sensor=True), Collider=sphere_collider(4.5))
    scene.add("Summit Flame", pos=(0, top + 2.1, 0), visible=False, **renderer("shrine_flame", False))
    scene.add("Summit Light", pos=(0, top + 3.0, 0), Light=point_light((1.0, 0.6, 0.25), 0.0, 28.0))
    scene.add("Summit Fire", pos=(0, top + 1.9, 0),
              ParticleEmitter=emitter("Fire", **{**FLAME, "playing": False, "radius": 0.45, "max_particles": 220,
                                                 "rate": 110.0, "size_start": 0.55, "size_mid": 0.4,
                                                 "speed_max": 1.8}))
    scene.add("Summit Sparks", pos=(0, top + 2.4, 0),
              ParticleEmitter=emitter("Sparks", **{**BURST, "max_particles": 300}))
    scene.save(SCENES / "hill.aescene")


def build_title(terrain):
    scene = Scene()
    camera(scene, (20.0, 14.0, 66.0), 55.0, Script=script("lantern_hill/title.lua"))
    landscape(scene, terrain)
    top = terrain.height_at(0, 0)
    scene.add("Summit Flame", pos=(0, top + 2.1, 0), **renderer("shrine_flame", False))
    scene.add("Summit Light", pos=(0, top + 3.0, 0), Light=point_light((1.0, 0.6, 0.25), 60.0, 28.0))
    scene.add("Summit Fire", pos=(0, top + 1.9, 0),
              ParticleEmitter=emitter("Fire", **{**FLAME, "radius": 0.45, "max_particles": 220, "rate": 110.0,
                                                 "size_start": 0.55, "size_mid": 0.4, "speed_max": 1.8}))
    for n, (x, z) in enumerate(LANTERNS, 1):
        y = terrain.height_at(x, z)
        scene.add(f"Lantern {n} Post", pos=(x, y, z), **renderer("lantern_post"))
        scene.add(f"Lantern {n} Flame", pos=(x, y, z), **renderer("lantern_flame", False))
    scene.save(SCENES / "title.aescene")


def main():
    make_models(HERE / "models")
    make_sounds(HERE / "sounds")
    terrain = Terrain()
    terrain.save(HERE / "hill.aeterrain")
    build_level(terrain)
    build_title(terrain)
    total = sum(f.stat().st_size for d in (HERE, SCENES) for f in d.rglob("*") if f.is_file())
    print(f"Lantern Hill written: {total / 1024:.0f} KiB")


if __name__ == "__main__":
    main()
