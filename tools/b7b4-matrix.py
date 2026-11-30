#!/usr/bin/env python3
# B7b-4b 截图矩阵：浅/深 x 3 网格（3x3 / 4x4 / 5x4）
#
# 为什么要自建（而不是复用 --probe-shots）：B1 的探针只拍「收起态/被覆盖/托盘」三张，
#   与主题、网格无关；而截图必须**可复现**（D.2）：本脚本一次性写出 6 份配置、
#   6 张 PNG，并把每张的窗口矩形与 DPI 记进 manifest.txt。
#
# 口径：
#   · 产品按 `--config=<临时配置> --expand-all` 启动；**不碰**用户真实配置（只读复制条目）
#   · 抓屏走 GetDC(0)+BitBlt（分层窗 ULW 的内容已被 DWM 合成到屏幕上；D74 起不再设 WDA）
#   · 每张图裁到「窗口矩形 + 8px」：窗口矩形已含 shadowMargin，等于连投影一起拍
#   · 退出走命名管道 `quit`（与产品自身的单实例指令同一条路径，不 TaskKill）

import ctypes
import ctypes.wintypes as wt
import json
import os
import struct
import subprocess
import sys
import time
import zlib

user32 = ctypes.windll.user32
gdi32 = ctypes.windll.gdi32

ROOT = r"C:\Users\19155\Desktop\MacFolder"
EXE = os.path.join(ROOT, "build", "bin", "MacFolder.exe")
OUT = os.path.join(ROOT, "docs", "evidence", "B7b4-matrix-20261130")
TMP = os.path.join(os.environ["TEMP"], "mfb7b4")
CLS = "MacFolder.FolderWidget"
PIPE = r"\\.\pipe\MacFolder.SingleInstance"

ITEMS = [
    ("命令提示符", r"C:\Windows\System32\cmd.exe"),
    ("字符映射表", r"C:\Windows\System32\charmap.exe"),
    ("注册表编辑器", r"C:\Windows\regedit.exe"),
    ("用户目录", r"C:\Users"),
    ("资源管理器", r"C:\Windows\explorer.exe"),
    ("记事本", r"C:\Windows\System32\notepad.exe"),
    ("DirectX 诊断", r"C:\Windows\System32\dxdiag.exe"),
    ("坏条目（不存在）", r"C:\no\such\target.exe"),
    ("Windows 目录", r"C:\Windows"),
    ("一个非常长的程序名称用来测试两行截断与省略号", r"C:\Windows\System32\calc.exe"),
    ("计算器", r"C:\Windows\System32\calc.exe"),
    ("画图", r"C:\Windows\System32\mspaint.exe"),
    ("任务管理器", r"C:\Windows\System32\taskmgr.exe"),
    ("远程桌面连接", r"C:\Windows\System32\mstsc.exe"),
    ("控制面板", r"C:\Windows\System32\control.exe"),
    ("屏幕键盘", r"C:\Windows\System32\osk.exe"),
    ("放大镜", r"C:\Windows\System32\magnify.exe"),
    ("截图工具", r"C:\Windows\System32\SnippingTool.exe"),
    ("系统配置", r"C:\Windows\System32\msconfig.exe"),
    ("写字板", r"C:\Windows\System32\write.exe"),
]


def write_png(path, w, h, bgra):
    raw = bytearray()
    for y in range(h):
        raw.append(0)
        raw += bgra[y * w * 4:(y + 1) * w * 4]
    def chunk(tag, data):
        c = struct.pack(">I", len(data)) + tag + data
        return c + struct.pack(">I", zlib.crc32(tag + data) & 0xFFFFFFFF)
    ihdr = struct.pack(">IIBBBBB", w, h, 8, 6, 0, 0, 0)
    png = b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", ihdr)
    png += chunk(b"IDAT", zlib.compress(bytes(raw), 6)) + chunk(b"IEND", b"")
    with open(path, "wb") as f:
        f.write(png)


def quit_instance(wait=6.0):
    try:
        k32 = ctypes.windll.kernel32
        k32.CreateFileW.restype = wt.HANDLE
        k32.CreateFileW.argtypes = [wt.LPCWSTR, wt.DWORD, wt.DWORD, ctypes.c_void_p,
                                    wt.DWORD, wt.DWORD, wt.HANDLE]
        # ⚠ 不设 restype 时返回值按 32 位 int 截断，句柄高位丢失 ⇒ WriteFile 恒失败。
        h = k32.CreateFileW(PIPE, 0x40000000, 0, None, 3, 0, None)
        if not h or h == wt.HANDLE(-1).value:
            return False
        n = wt.DWORD(0)
        # 产品侧按 wchar_t 读（见 SingleInstance::SendToPrimary），必须写 UTF-16LE，
        # 写成 ASCII 会被解析成乱码指令 —— 首版就这么失败过（退出没生效，还以为是权限问题）。
        payload = "quit".encode("utf-16-le")
        ok = k32.WriteFile(h, payload, len(payload), ctypes.byref(n), None)
        k32.FlushFileBuffers(h)
        k32.CloseHandle(h)
        if not ok:
            return False
        deadline = time.time() + wait
        while time.time() < deadline:
            if not find_widgets():
                return True
            time.sleep(0.2)
        return False
    except Exception as e:
        print("quit failed:", e)
        return False


def find_widgets():
    found = []
    CB = ctypes.WINFUNCTYPE(wt.BOOL, wt.HWND, wt.LPARAM)
    def cb(hwnd, _):
        buf = ctypes.create_unicode_buffer(256)
        user32.GetClassNameW(hwnd, buf, 256)
        if buf.value == CLS and user32.IsWindowVisible(hwnd):
            found.append(hwnd)
        return True
    user32.EnumWindows(CB(cb), 0)
    return found


def rect_of(hwnd):
    r = wt.RECT()
    user32.GetWindowRect(hwnd, ctypes.byref(r))
    return r


def capture(rect, pad, path):
    w = rect.right - rect.left + pad * 2
    h = rect.bottom - rect.top + pad * 2
    x = rect.left - pad
    y = rect.top - pad
    sdc = user32.GetDC(0)
    mdc = gdi32.CreateCompatibleDC(sdc)
    bmp = gdi32.CreateCompatibleBitmap(sdc, w, h)
    gdi32.SelectObject(mdc, bmp)
    # CAPTUREBLT：连分层窗一起拷（SRCCOPY|CAPTUREBLT = 0x00CC0020|0x40000000）
    gdi32.BitBlt(mdc, 0, 0, w, h, sdc, x, y, 0x40CC0020)

    class BMIH(ctypes.Structure):
        _fields_ = [("biSize", wt.DWORD), ("biWidth", wt.LONG), ("biHeight", wt.LONG),
                    ("biPlanes", wt.WORD), ("biBitCount", wt.WORD), ("biCompression", wt.DWORD),
                    ("biSizeImage", wt.DWORD), ("biXPelsPerMeter", wt.LONG),
                    ("biYPelsPerMeter", wt.LONG), ("biClrUsed", wt.DWORD), ("biClrImportant", wt.DWORD)]

    bi = BMIH()
    bi.biSize = ctypes.sizeof(BMIH)
    bi.biWidth = w
    bi.biHeight = -h          # 负数 = 自上而下
    bi.biPlanes = 1
    bi.biBitCount = 32
    bi.biCompression = 0      # BI_RGB
    buf = ctypes.create_string_buffer(w * h * 4)
    gdi32.GetDIBits(mdc, bmp, 0, h, buf, ctypes.byref(bi), 0)

    # BGRA -> BGRA(带 alpha=255)，PNG 写 RGBA 通道顺序需要交换 R/B
    data = bytearray(buf.raw)
    for i in range(0, len(data), 4):
        data[i], data[i + 2] = data[i + 2], data[i]
        data[i + 3] = 255
    write_png(path, w, h, data)

    gdi32.DeleteObject(bmp)
    gdi32.DeleteDC(mdc)
    user32.ReleaseDC(0, sdc)
    return w, h


def make_config(path, theme, grid):
    cfg = {
        "schema": 3,
        "settings": {
            "theme": theme, "grid": grid, "glassStrength": 0.5, "backdropBlur": 0.6,
            "glassOpacity": 0.68, "veilStrength": 0.5, "collapseAfterLaunch": False,
            "hotkey": "Ctrl+Alt+Space", "coexistWarn": True, "portable": False,
            "onboardingDone": True, "autostart": False,
        },
        "folders": [{
            "id": "g-01", "name": "程序文件夹", "label": "文件夹",
            "lastMonitor": r"\\.\DISPLAY1",
            "positions": [],
            "appearance": {"grid": grid},
            "sourceMode": "owned", "sourcePath": "",
            "items": [{"path": p, "order": i, "display": d, "icon": ""}
                      for i, (d, p) in enumerate(ITEMS)],
        }],
    }
    with open(path, "w", encoding="utf-8") as f:
        json.dump(cfg, f, ensure_ascii=False, indent=2)


def launch(cfg):
    return subprocess.Popen([EXE, "--config=" + cfg, "--expand-all"],
                            stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)


def wait_stable(timeout=12.0):
    end = time.time() + timeout
    last = None
    stable = 0
    while time.time() < end:
        ws = find_widgets()
        if ws:
            r = rect_of(ws[0])
            cur = (r.left, r.top, r.right, r.bottom)
            if cur == last and (r.right - r.left) > 60:
                stable += 1
                if stable >= 6:
                    return ws[0], r
            else:
                stable = 0
            last = cur
        time.sleep(0.12)
    return (find_widgets()[0], rect_of(find_widgets()[0])) if find_widgets() else (None, None)


def main():
    # ⚠ 必须先声明 Per-Monitor-V2：否则本进程是 DPI-unaware，
    #   GetWindowRect 返回的是**虚拟化坐标**（301px 的窗口报成 241px = ÷1.25），
    #   而 BitBlt 又按虚拟坐标拷 ⇒ 第一版就裁掉了面板右侧一条（实测踩到）。
    user32.SetProcessDpiAwarenessContext(ctypes.c_void_p(-4))
    os.makedirs(OUT, exist_ok=True)
    os.makedirs(TMP, exist_ok=True)
    quit_instance()
    time.sleep(0.5)

    manifest = []
    only = sys.argv[1:] or None
    for theme in ("dark", "light"):
        for grid in ("3x3", "4x4", "5x4"):
            tag = f"{theme}-{grid}"
            if only and tag not in only:
                continue
            cfg = os.path.join(TMP, tag + ".json")
            make_config(cfg, theme, grid)
            p = launch(cfg)
            hwnd, r = wait_stable()
            if not hwnd:
                print(f"{tag}: NO WINDOW"); p.kill(); continue
            # 判据：展开态窗口必须显著大于收起态（95px 级）。首版就是没查这条，
            #   截到的是「别人/上一个实例」的 97px 收起块 + 桌面内容，还当成功了。
            if r.right - r.left < 150:
                print(f"{tag}: NOT EXPANDED (win={r.right-r.left}x{r.bottom-r.top}) — 检查单实例是否释放")
                quit_instance(); p.wait(timeout=8); continue
            time.sleep(0.45)
            hwnd, r = find_widgets()[0], rect_of(find_widgets()[0])
            png = os.path.join(OUT, f"B7b4-{theme}-{grid}.png")
            w, h = capture(r, 8, png)
            line = (f"{tag}\twin=({r.left},{r.top},{r.right},{r.bottom}) "
                    f"size={r.right-r.left}x{r.bottom-r.top}\tpng={w}x{h}\tdpi={user32.GetDpiForWindow(hwnd)}")
            print(line)
            manifest.append(line)
            quit_instance()
            p.wait(timeout=8)
            time.sleep(0.35)

    with open(os.path.join(OUT, "manifest.txt"), "w", encoding="utf-8") as f:
        f.write("B7b-4b 截图矩阵 · 2026-11-30 · 125% (120dpi, 1920x1200)\n")
        f.write("口径：--config=<夹具> --expand-all；抓屏 BitBlt(0x40CC0020)，裁到窗口矩形 +8px\n\n")
        f.write("\n".join(manifest) + "\n")
    print("done ->", OUT)


if __name__ == "__main__":
    main()
