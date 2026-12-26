"""Real keyboard and mouse input plus screenshots on an X display (XTest through ctypes)."""
import ctypes
import subprocess
import time
from ctypes import c_int, c_uint, c_ulong, c_void_p

_x = ctypes.CDLL("libX11.so.6")
_t = ctypes.CDLL("libXtst.so.6")
_x.XOpenDisplay.restype = c_void_p
_x.XOpenDisplay.argtypes = [ctypes.c_char_p]
_x.XStringToKeysym.restype = c_ulong
_x.XStringToKeysym.argtypes = [ctypes.c_char_p]
_x.XKeysymToKeycode.restype = ctypes.c_ubyte
_x.XKeysymToKeycode.argtypes = [c_void_p, c_ulong]
_x.XFlush.argtypes = [c_void_p]
_t.XTestFakeKeyEvent.argtypes = [c_void_p, c_uint, c_int, c_ulong]
_t.XTestFakeButtonEvent.argtypes = [c_void_p, c_uint, c_int, c_ulong]
_t.XTestFakeMotionEvent.argtypes = [c_void_p, c_int, c_int, c_int, c_ulong]
_t.XTestFakeRelativeMotionEvent.argtypes = [c_void_p, c_int, c_int, c_ulong]


class Display:
    def __init__(self, name):
        self.name = name
        self.d = _x.XOpenDisplay(name.encode())
        if not self.d:
            raise RuntimeError("cannot open display " + name)

    def key(self, key, down):
        code = _x.XKeysymToKeycode(self.d, _x.XStringToKeysym(key.encode()))
        _t.XTestFakeKeyEvent(self.d, code, int(down), 0)
        _x.XFlush(self.d)

    def tap(self, key, hold=0.3):
        self.key(key, True)
        time.sleep(hold)
        self.key(key, False)

    def move(self, x, y):
        _t.XTestFakeMotionEvent(self.d, -1, int(x), int(y), 0)
        _x.XFlush(self.d)

    def move_by(self, dx, dy):
        _t.XTestFakeRelativeMotionEvent(self.d, int(dx), int(dy), 0)
        _x.XFlush(self.d)

    def click(self, x, y, hold=0.4):
        self.move(x, y)
        time.sleep(hold)
        _t.XTestFakeButtonEvent(self.d, 1, 1, 0)
        _x.XFlush(self.d)
        time.sleep(hold)
        _t.XTestFakeButtonEvent(self.d, 1, 0, 0)
        _x.XFlush(self.d)

    def screenshot(self, path, size):
        subprocess.run(["import", "-display", self.name, "-window", "root", "-crop", "%dx%d+0+0" % size,
                        "+repage", str(path)], check=True)
