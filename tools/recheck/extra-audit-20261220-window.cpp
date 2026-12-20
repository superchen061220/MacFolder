// Standalone audit harness: links the already-built product .obj files (except main/probe).
#include <windows.h>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <string>
#include <vector>
#include <filesystem>

#include "common/Com.h"
#include "common/Dpi.h"
#include "common/Log.h"
#include "ui/FolderWindow.h"

namespace {

std::wstring g_root;

void PrintRect(const char* tag, const RECT& r) {
  std::printf("%s rect=(%ld,%ld)-(%ld,%ld) %ldx%ld\n", tag, r.left, r.top, r.right, r.bottom,
              r.right - r.left, r.bottom - r.top);
}

void TestDpiAnchor() {
  std::printf("=== Test 1: WM_DPICHANGED handler vs anchor ===\n");
  mf::FolderWindow w;
  if (!w.Create(GetModuleHandleW(nullptr), 520, 360)) { std::printf("Create failed\n"); return; }
  w.SetShadowMarginDip(10);   // same value CreateWidget sets on the product path
  RECT r0 = w.rect();
  POINT a0 = w.anchorForTest();
  std::printf("with product shadow margin 10 DIP\n");
  std::printf("initial anchor=(%ld,%ld) has=%d\n", a0.x, a0.y, (int)w.hasAnchorForTest());
  PrintRect("initial", r0);

  // Synthetic WM_DPICHANGED. The host display DPI does not actually change (DpiForWindow stays
  // 120 on this machine), so ApplyDpiForWindow keeps the old anchor; any anchor movement is
  // caused solely by the handler's suggested-rect SetWindowPos -> WM_WINDOWPOSCHANGED path.
  RECT suggested{300, 220, 300 + (r0.right - r0.left), 220 + (r0.bottom - r0.top)};
  SendMessageW(w.hwnd(), WM_DPICHANGED, MAKEWPARAM(120, 120), (LPARAM)&suggested);
  POINT a1 = w.anchorForTest();
  RECT r1 = w.rect();
  std::printf("after WM_DPICHANGED(suggested.left=300, top=220): anchor=(%ld,%ld) delta=(%ld,%ld)\n",
              a1.x, a1.y, a1.x - a0.x, a1.y - a0.y);
  PrintRect("after", r1);
  w.Destroy();
}

void TestCancelModeCapture() {
  std::printf("=== Test 2: WM_CANCELMODE during icon drag ===\n");
  mf::FolderWindow w;
  if (!w.Create(GetModuleHandleW(nullptr), 520, 360)) { std::printf("Create failed\n"); return; }
  // Collapsed window: pick a point inside the icon block (client center).
  RECT r = w.rect();
  POINT c{(r.left + r.right) / 2, (r.top + r.bottom) / 2};
  POINT cl{c.x - r.left, c.y - r.top};
  LPARAM lp = MAKELPARAM(cl.x, cl.y);
  SendMessageW(w.hwnd(), WM_LBUTTONDOWN, MK_LBUTTON, lp);
  const bool heldBefore = (GetCapture() == w.hwnd());
  std::printf("after LBUTTONDOWN on icon: captureIsWindow=%d captureHeld=%d\n", (int)heldBefore,
              (int)w.captureHeldForTest());
  SendMessageW(w.hwnd(), WM_CANCELMODE, 0, 0);
  const bool heldAfter = (GetCapture() == w.hwnd());
  std::printf("after WM_CANCELMODE: captureIsWindow=%d captureHeld=%d\n", (int)heldAfter,
              (int)w.captureHeldForTest());
  if (heldAfter) ReleaseCapture();
  w.Destroy();
}

void TestUndoBackupCollision() {
  std::printf("=== Test 3: Undo remove after a new same-name file occupies the path ===\n");
  std::wstring owned = g_root + L"\\owned-test";
  CreateDirectoryW(owned.c_str(), nullptr);
  std::wstring path = owned + L"\\doc.txt";
  auto writeFile = [](const std::wstring& p, const char* s) {
    FILE* f = nullptr;
    if (_wfopen_s(&f, p.c_str(), L"wb") == 0 && f) { fwrite(s, 1, strlen(s), f); fclose(f); }
  };
  writeFile(path, "OLD-CONTENT");
  mf::FolderWindow w;
  if (!w.Create(GetModuleHandleW(nullptr), 520, 360)) { std::printf("Create failed\n"); return; }
  mf::b5::Item it;
  it.path = path; it.sourcePath = path; it.display = L"doc";
  it.ownedCopy = true; it.origin = mf::b5::ItemOrigin::OwnedCopy;
  w.SetModel({it}, owned);
  std::printf("model before remove: n=%zu path0=%ls\n", w.model().size(), w.model()[0].path.c_str());
  (void)0;
  const bool invoked = w.InvokeMenuItem(0, mf::FolderWindow::kMenuRemoveRef);
  std::printf("InvokeMenuItem(remove) returned %d; model n=%zu\n", (int)invoked, w.model().size());
  // Simulate the user dropping a NEW file with the same original name into the now-free slot.
  writeFile(path, "NEW-CONTENT");
  const bool undone = w.Undo();
  std::printf("undo returned %d\n", (int)undone);
  std::printf("lastUndoMessage (utf8 bytes follow) = ");
  { std::string u8 = mf::Narrow(w.lastUndoMessage()); std::printf("%s\n", u8.c_str()); }
  std::printf("model after undo: n=%zu\n", w.model().size());
  for (size_t i = 0; i < w.model().size(); ++i) {
    std::printf("  item[%zu] missing=%d path=%ls\n", i, (int)w.model()[i].missing, w.model()[i].path.c_str());
  }
  // Read content behind the restored entry's path: it is the NEW file, not the removed one.
  char buf[64]{};
  FILE* f = nullptr;
  if (_wfopen_s(&f, w.model()[0].path.c_str(), L"rb") == 0 && f) { fread(buf, 1, 32, f); fclose(f); }
  std::printf("content at restored entry path = %s\n", buf);
  // Check hidden backup still exists.
  int backups = 0;
  for (auto& e : std::filesystem::directory_iterator(owned)) {
    if (e.path().filename().wstring().find(L".b5bak-") != std::wstring::npos) ++backups;
  }
  std::printf("hidden backup files left = %d\n", backups);
  if (GetCapture() == w.hwnd()) ReleaseCapture();
  w.Destroy();
}

void TestDragOffset() {
  std::printf("=== Test 4: real mouse drag start offset (shadow margin) ===\n");
  mf::FolderWindow w;
  if (!w.Create(GetModuleHandleW(nullptr), 520, 360)) { std::printf("Create failed\n"); return; }
  w.SetShadowMarginDip(10);   // same value CreateWidget sets on the product path
  RECT r0 = w.rect();
  POINT a0 = w.anchorForTest();
  std::printf("with product shadow margin 10 DIP:\n");
  std::printf("anchor=(%ld,%ld) window=(%ld,%ld)-(%ld,%ld) windowMinusAnchor=(%ld,%ld)\n",
              a0.x, a0.y, r0.left, r0.top, r0.right, r0.bottom,
              r0.left - a0.x, r0.top - a0.y);
  POINT c{(r0.left + r0.right) / 2, (r0.top + r0.bottom) / 2};
  POINT cl{c.x - r0.left, c.y - r0.top};
  SendMessageW(w.hwnd(), WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(cl.x, cl.y));
  std::printf("after down: captureHeld=%d\n", (int)w.captureHeldForTest());
  const int dxRequested = 30;
  SendMessageW(w.hwnd(), WM_MOUSEMOVE, MK_LBUTTON, MAKELPARAM(cl.x + dxRequested, cl.y));
  POINT a1 = w.anchorForTest();
  RECT r1 = w.rect();
  std::printf("after move +%dpx: anchor=(%ld,%ld) deltaFromStart=(%ld,%ld) expected=(%d,0)\n",
              dxRequested, a1.x, a1.y, a1.x - a0.x, a1.y - a0.y, dxRequested);
  std::printf("window moved by (%ld,%ld)\n", r1.left - r0.left, r1.top - r0.top);
  if (GetCapture() == w.hwnd()) ReleaseCapture();
  w.Destroy();
}

}  // namespace

int main(int argc, char** argv) {
  setvbuf(stdout, nullptr, _IONBF, 0);
  const int only = (argc > 1) ? atoi(argv[1]) : 0;
  wchar_t tmp[MAX_PATH]{};
  GetTempPathW(MAX_PATH, tmp);
  g_root = std::wstring(tmp) + L"mf-audit\\run";
  std::filesystem::remove_all(g_root);
  std::filesystem::create_directories(g_root + L"\\logs");
  mf::LogConfig lc;
  lc.dir = g_root + L"\\logs";
  lc.alsoStdout = false;
  lc.minLevel = mf::LogLevel::Warn;
  mf::Log::Init(lc);
  mf::EnablePerMonitorDpiAwareness();
  mf::ComScope com;
  std::printf("OleInitialize hr=0x%08X\n", (unsigned)com.hr);
  std::printf("harness start, only=%d\n", only);
  if (only == 0 || only == 1) { TestDpiAnchor(); std::printf("returned from Test1\n"); }
  if (only == 0 || only == 2) { TestCancelModeCapture(); std::printf("returned from Test2\n"); }
  if (only == 0 || only == 3) { TestUndoBackupCollision(); std::printf("returned from Test3\n"); }
  if (only == 0 || only == 4) { TestDragOffset(); std::printf("returned from Test4\n"); }
  std::printf("main: before Log::Shutdown\n");
  mf::Log::Shutdown();
  std::printf("main: after Log::Shutdown\n");
  try { std::filesystem::remove_all(g_root); } catch (...) { std::printf("cleanup skipped\n"); }
  std::printf("main: done\n");
  return 0;
}
