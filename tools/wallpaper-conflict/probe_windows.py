# Read-only probe: inspect live MacFolder windows (display affinity / styles / z-order).
import ctypes
from ctypes import wintypes

u32 = ctypes.windll.user32
ENUMPROC = ctypes.WINFUNCTYPE(wintypes.BOOL, wintypes.HWND, wintypes.LPARAM)

u32.EnumWindows.argtypes = [ENUMPROC, ctypes.c_void_p]
u32.GetWindowDisplayAffinity.argtypes = [wintypes.HWND, ctypes.POINTER(ctypes.c_ulong)]
u32.GetWindowLongW.argtypes = [wintypes.HWND, ctypes.c_int]
u32.GetWindowLongW.restype = ctypes.c_long
u32.GetClassNameW.argtypes = [wintypes.HWND, wintypes.LPWSTR, ctypes.c_int]
u32.GetWindowTextW.argtypes = [wintypes.HWND, wintypes.LPWSTR, ctypes.c_int]
u32.GetWindowThreadProcessId.argtypes = [wintypes.HWND, ctypes.POINTER(wintypes.DWORD)]
u32.IsWindowVisible.argtypes = [wintypes.HWND]
u32.GetWindowRect.argtypes = [wintypes.HWND, ctypes.POINTER(wintypes.RECT)]
u32.GetWindow.argtypes = [wintypes.HWND, ctypes.c_uint]

GWL_EXSTYLE = -20
GW_OWNER = 4
WDA_NONE, WDA_MONITOR, WDA_EXCLUDEFROMCAPTURE = 0, 1, 0x11

AFF = {0: "WDA_NONE", 1: "WDA_MONITOR", 0x11: "WDA_EXCLUDEFROMCAPTURE"}

def decode_ex(ex):
    flags = []
    table = [
        (0x00000008, "WS_EX_TOPMOST"), (0x00000080, "WS_EX_TOOLWINDOW"),
        (0x00000020, "WS_EX_TRANSPARENT"), (0x00080000, "WS_EX_LAYERED"),
        (0x08000000, "WS_EX_NOACTIVATE"), (0x00200000, "WS_EX_NOREDIRECTION"),
        (0x00000200, "WS_EX_COMPOSITED"), (0x00000001, "WS_EX_ACCEPTFILES"),
    ]
    for bit, name in table:
        if ex & bit:
            flags.append(name)
    return "|".join(flags) or "-"

def zpos(hwnd):
    # walk the HWND chain from the top; count position
    h = u32.GetWindow(None, 3)  # GW_HWND_FIRST
    i = 0
    while h:
        if h == hwnd:
            return i
        h = u32.GetWindow(h, 2)  # GW_HWNDNEXT
        i += 1
        if i > 4000:
            break
    return -1

results = []

def enum_proc(hwnd, lp):
    pid = wintypes.DWORD(0)
    u32.GetWindowThreadProcessId(hwnd, ctypes.byref(pid))
    if pid.value != TARGET_PID:
        return True
    cls = ctypes.create_unicode_buffer(128)
    u32.GetClassNameW(hwnd, cls, 128)
    title = ctypes.create_unicode_buffer(256)
    u32.GetWindowTextW(hwnd, title, 256)
    aff = ctypes.c_ulong(0)
    ok = u32.GetWindowDisplayAffinity(hwnd, ctypes.byref(aff))
    rect = wintypes.RECT()
    u32.GetWindowRect(hwnd, ctypes.byref(rect))
    ex = u32.GetWindowLongW(hwnd, GWL_EXSTYLE)
    vis = u32.IsWindowVisible(hwnd)
    owner = u32.GetWindow(hwnd, GW_OWNER)
    results.append((hwnd, cls.value, title.value, aff.value if ok else -1,
                    (rect.left, rect.top, rect.right - rect.left, rect.bottom - rect.top),
                    hex(ex & 0xFFFFFFFF), decode_ex(ex), bool(vis), owner, zpos(hwnd)))
    return True

import sys
TARGET_PID = int(sys.argv[1]) if len(sys.argv) > 1 else 0
cb = ENUMPROC(enum_proc)
u32.EnumWindows(cb, 0)

print(f"=== pid={TARGET_PID} top-level windows: {len(results)} ===")
for hwnd, cls, title, aff, r, ex, exd, vis, owner, z in results:
    print(f"hwnd={hwnd:#x} cls={cls!r} title={title!r}")
    print(f"   affinity={AFF.get(aff, aff)} visible={vis} rect={r}")
    print(f"   exStyle={ex} [{exd}] owner={owner:#x} zpos_from_top={z}")

# also: total top-level windows and the first few (z-order context)
print("\n=== z-order context (first 12 top-level windows) ===")
h = u32.GetWindow(None, 3)
i = 0
while h and i < 12:
    cls = ctypes.create_unicode_buffer(128)
    u32.GetClassNameW(hwnd, cls, 128)
    pid = wintypes.DWORD(0)
    u32.GetWindowThreadProcessId(h, ctypes.byref(pid))
    vis = u32.IsWindowVisible(h)
    print(f"  z={i:2d} hwnd={h:#010x} pid={pid.value:6d} vis={vis} cls={cls.value!r}")
    h = u32.GetWindow(h, 2)
    i += 1
