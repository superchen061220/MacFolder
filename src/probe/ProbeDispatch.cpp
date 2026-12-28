// MacFolder · src/probe/ProbeDispatch.cpp
// 2026-10-30（KI-272）：探针/诊断入口的**唯一分发点**。
//   此前 30 个 --test-*/--probe-* 分支直接写在 wWinMain 里 ⇒ 产品构建无法整体剔除
//   probe/ 目录（16236 行 = 源码 42%）⇒ 全部编进 exe。搬到此处后：
//     · 默认构建（MF_WITH_PROBES=ON）：行为与改动前**逐分支等价**；
//     · 瘦身构建（OFF）：不链接 src/probe/*.cpp，改链 app/NoProbeDispatch.cpp。
#include "probe/ProbeDispatch.h"

#include <windows.h>

#include <string>

#include "common/CmdLine.h"
#include "common/Log.h"
#include "probe/Probes.h"
#include "probe/ShotCapture.h"   // WriteBgraToPng（capture-region 分支用）

namespace mf {

bool DispatchProbe(const CmdLine& cl, int* outRc) {
  if (!outRc) return false;
  if (cl.Has(L"crash-test")) {
    // KI-263 自检：制造一次"无人处理的 ACCESS_VIOLATION"，验证 minidump 真的落盘。
    //   用 RaiseException 而不是写空指针：后者在 Release 下有可能被优化掉，
    //   门禁就会变成"恒绿夹具"（写了断言却测不到东西）。
    //   这是唯一允许制造崩溃的入口；它不进 RunApp，不碰单实例与配置。
    mf::Log::Info(L"crash-test: 故意抛出 ACCESS_VIOLATION（验证 minidump）");
    mf::Log::Info(L"crash-test-buffered-tail");
    ::RaiseException(0xC0000005u, 0, 0, nullptr);
    *outRc = 1;
    return true;   // 不会执行到这里
  }
  if (cl.Has(L"probe-desktop-layer")) {
    *outRc = mf::RunProbeDesktopLayer();
    return true;
  }
  if (cl.Has(L"probe-duplication")) {
    *outRc = mf::RunProbeDuplication();
    return true;
  }
  if (cl.Has(L"probe-dwm-backdrop")) {
    *outRc = mf::RunProbeDwmBackdrop();
    return true;
  }
  if (cl.Has(L"probe-glass-chain")) {
    *outRc = mf::RunProbeGlassChain();
    return true;
  }
  if (cl.Has(L"probe-shots")) {
    *outRc = mf::RunProbeShots(cl.Get(L"probe-shots"));
    return true;
  }
  if (cl.Has(L"probe-icons")) {
    *outRc = mf::RunProbeIcons(cl.Get(L"probe-icons", L"icons-out"));
    return true;
  }
  if (cl.Has(L"probe-shortcuts")) {
    *outRc = mf::RunProbeShortcuts(cl.Get(L"probe-shortcuts", L"shortcuts-out"));
    return true;
  }
  if (cl.Has(L"test-launch")) {
    int n = 100;
    std::wstring v = cl.Get(L"test-launch");
    if (!v.empty()) n = _wtoi(v.c_str());
    *outRc = mf::RunTestLaunch(n);
    return true;
  }
  if (cl.Has(L"test-layout")) {
    *outRc = mf::RunTestLayout(cl.Get(L"test-layout", L"layout-out"), cl.Has(L"test-layout-break"));
    return true;
  }
  if (cl.Has(L"test-render")) {
    *outRc = mf::RunTestRender(cl.Get(L"test-render", L"render-out"), cl.Has(L"test-render-break"));
    return true;
  }
  if (cl.Has(L"test-widget")) {
    *outRc = mf::RunTestWidget(cl.Get(L"test-widget", L"widget-out"));
    return true;
  }
  if (cl.Has(L"test-drop")) {
    *outRc = mf::RunTestDrop(cl.Get(L"test-drop", L"drop-out"), cl.Has(L"test-drop-break"));
    return true;
  }
  if (cl.Has(L"test-drop-break")) {
    *outRc = mf::RunTestDrop(cl.Get(L"test-drop-break", L"drop-break-out"), true);
    return true;
  }
  if (cl.Has(L"test-undo")) {
    *outRc = mf::RunTestUndo(cl.Get(L"test-undo", L"undo-out"), cl.Has(L"test-undo-break"));
    return true;
  }
  if (cl.Has(L"test-undo-break")) {
    *outRc = mf::RunTestUndo(cl.Get(L"test-undo-break", L"undo-break-out"), true);
    return true;
  }
  if (cl.Has(L"test-config")) {
    *outRc = mf::RunTestConfig(cl.Get(L"test-config", L"config-out"), cl.Has(L"test-config-break"));
    return true;
  }
  if (cl.Has(L"test-config-break")) {
    *outRc = mf::RunTestConfig(cl.Get(L"test-config-break", L"config-break-out"), true);
    return true;
  }
  if (cl.Has(L"test-app")) {
    *outRc = mf::RunTestApp(cl.Get(L"test-app", L"app-out"), cl.Has(L"test-app-break"));
    return true;
  }
  if (cl.Has(L"test-app-break")) {
    *outRc = mf::RunTestApp(cl.Get(L"test-app-break", L"app-break-out"), true);
    return true;
  }
  if (cl.Has(L"test-settings")) {
    *outRc = mf::RunTestSettings(cl.Get(L"test-settings", L"settings-out"),
                             cl.Has(L"test-settings-break"));
    return true;
  }
  if (cl.Has(L"test-settings-break")) {
    *outRc = mf::RunTestSettings(cl.Get(L"test-settings-break", L"settings-break-out"), true);
    return true;
  }
  if (cl.Has(L"test-capture")) {
    *outRc = mf::RunTestCapture(cl.Get(L"test-capture", L"capture-out"),
                            cl.Has(L"test-capture-break"));
    return true;
  }
  if (cl.Has(L"test-capture-break")) {
    *outRc = mf::RunTestCapture(cl.Get(L"test-capture-break", L"capture-break-out"), true);
    return true;
  }
  if (cl.Has(L"dump-widget")) {
    *outRc = mf::RunDumpWidget(cl.Get(L"dump-widget", L"dump-out"));
    return true;
  }
  if (cl.Has(L"test-material")) {
    *outRc = mf::RunTestMaterial(cl.Get(L"test-material", L"material-out"),
                             cl.Has(L"test-material-break"));
    return true;
  }
  if (cl.Has(L"probe-gpu-glass")) {
    // 2026-10-22：GPU 液态玻璃内核（D3D11 + 内嵌 HLSL）出图对照：CPU / GPU / 无折射三张
    *outRc = mf::RunProbeGpuGlass(cl.Get(L"probe-gpu-glass", L"gpu-glass-out"));
    return true;
  }
  if (cl.Has(L"capture-region")) {
    // G4 临时验证：--capture-region=x,y,w,h,out.png —— 抓屏一次（验证 GPU 玻璃上屏）
    const std::wstring spec2 = cl.Get(L"capture-region", L"0,0,100,100,out.png");
    const int cx = _wtoi(spec2.c_str());
    const int c1 = (int)spec2.find(L',');
    const int c2 = (int)spec2.find(L',', c1 + 1);
    const int c3 = (int)spec2.find(L',', c2 + 1);
    const int c4 = (int)spec2.find(L',', c3 + 1);
    RECT r{ cx, _wtoi(spec2.c_str() + c1 + 1), _wtoi(spec2.c_str() + c2 + 1),
            _wtoi(spec2.c_str() + c3 + 1) };
    const std::wstring outP = spec2.c_str() + c4 + 1;
    std::vector<unsigned char> bgra;
    int cw = 0, ch = 0;
    const bool okC = mf::CaptureRegionToBgra(r, &bgra, &cw, &ch);
    std::wstring e2;
    const bool okP = okC && mf::WriteBgraToPng(bgra, cw, ch, outP, &e2);
    mf::Log::Info(std::wstring(L"capture-region: ") + (okP ? L"ok " : L"FAIL ") + outP);
    *outRc = okP ? 0 : 1;
    return true;
  }
  if (cl.Has(L"probe-dcomp-show")) {
    // G1：DComp 可见性证明（D64 遗留门禁）—— 裸窗呈现图案 + 桌面实拍逐点核对
    *outRc = mf::RunProbeDcompShow(cl.Get(L"probe-dcomp-show", L"dcomp-show-out"));
    return true;
  }
  if (cl.Has(L"probe-desktop-snapshot")) {
    // C1（2026-10-25）：桌面宿主快照能否作为“面板背后的背景”源
    *outRc = mf::RunProbeDesktopSnapshot(cl.Get(L"probe-desktop-snapshot", L"snapshot-out"));
    return true;
  }
  if (cl.Has(L"probe-glass-snapshot")) {
    // D77（2026-10-25）：宿主快照背板的视觉 A/B（桌面 / 背板 / 有背板 / 无背板）
    *outRc = mf::RunProbeGlassSnapshot(cl.Get(L"probe-glass-snapshot", L"glass-snapshot-out"));
    return true;
  }
  if (cl.Has(L"probe-glass-snapshot-break")) {
    // 门禁 0（双向证明）：故意不把背板喂给着色器 ⇒ 两条核心断言必须报红
    *outRc = mf::RunProbeGlassSnapshot(cl.Get(L"probe-glass-snapshot-break", L"glass-snapshot-break-out"),
                                   true);
    return true;
  }
  if (cl.Has(L"test-crash")) {
    *outRc = mf::RunTestCrash(cl.Get(L"test-crash", L"crash-out"), cl.Has(L"test-crash-break"));
    return true;
  }
  if (cl.Has(L"test-crashdump")) {
    // KI-263：spawn 一个 `--crash-test` 子进程，断言它留下有效 minidump
    *outRc = mf::RunTestCrashDump(cl.Get(L"test-crashdump", L"crashdump-out"));
    return true;
  }
  if (cl.Has(L"test-crash-break")) {
    *outRc = mf::RunTestCrash(cl.Get(L"test-crash-break", L"crash-break-out"), true);
    return true;
  }
  if (cl.Has(L"save-loop")) {
    // A5 夹具的子进程：一直原子写，父进程会在随机时刻强杀它
    *outRc = mf::RunSaveLoop(cl.Get(L"save-loop", L""), cl.Get(L"first-save", L""),
                              cl.Has(L"slow-first-save"));
    return true;
  }
  if (cl.Has(L"help")) {
    mf::Log::Info(L"MacFolder 探针/测试开关（B1 + B2′ + B4 + B5 + B6）：");
    mf::Log::Info(L"  --probe-desktop-layer / --probe-duplication / --probe-dwm-backdrop / --probe-glass-chain");
    mf::Log::Info(L"  --probe-desktop-snapshot=<目录>  C1：桌面宿主快照（壁纸+图标，不含本窗口）");
    mf::Log::Info(L"  --probe-shots / --probe-icons / --probe-shortcuts / --test-launch");
    mf::Log::Info(L"  --test-layout / --test-render / --test-widget / --test-drop / --test-undo");
    mf::Log::Info(L"  --test-config=<目录>     B6：settings 全字段 + folders[] + schema 1→2 迁移（含对抗输入）");
    mf::Log::Info(L"  --test-config-break     同上，故意把期望改错（门禁 0）");
    mf::Log::Info(L"  --test-app=<目录>        B6：热键解析/注册冲突 · 自启开关 · 托盘 6 项 · 面板 7 项 · 文件夹命名");
    mf::Log::Info(L"  --test-app-break        同上，门禁 0");
    mf::Log::Info(L"  --test-crash=<目录>      A5：强杀子进程 16 次，配置零损坏");
    mf::Log::Info(L"  --test-crash-break      同上，门禁 0");
    mf::Log::Info(L"  --save-loop=<目录>       A5 子进程模式（无限原子写，供强杀）");
    mf::Log::Info(L"  --trial                 B6 试用模式：打印多文件夹/菜单/热键说明");
    mf::Log::Info(L"  --label=<名字>          主文件夹的收起态标签（并持久化）");
    mf::Log::Info(L"  --autostart=on|off      开机自启（HKCU Run；**默认关**，此参数即用户同意）");
    mf::Log::Info(L"  --no-anim               显式关闭展开/收起动画");
    mf::Log::Info(L"  --config=<路径>         夹具/诊断：指定配置文件（默认 %APPDATA%\\MacFolder\\folders.json）");
    mf::Log::Info(L"  --expand-all            诊断：启动后把全部面板展开（A4 展开态采样）");
    mf::Log::Info(L"  --test-settings=<目录>  B6b：设置面板逐字段往返 + 定位 clamp + 三入口；可加 --test-settings-break");
    mf::Log::Info(L"  --test-capture=<目录>   B7a-1：抓帧服务（成本拆分/零帧/自反馈/重建/跨屏）；可加 --test-capture-break");
    mf::Log::Info(L"  --test-material=<目录>  B7a-2：CPU 材质链（模糊/饱和/圆角距离/三尺寸耗时）；可加 --test-material-break");
    mf::Log::Info(L"  --version               版本信息");
    *outRc = 0;
    return true;
  }
  if (cl.Has(L"version")) {
    mf::Log::Info(L"MacFolder B6 + B6b (schema 2 full, settings panel) build 0.3.0");
    *outRc = 0;
    return true;
  }
  return false;
}

}  // namespace mf
