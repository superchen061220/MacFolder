#include <windows.h>

#include <d3d11.h>
#include <dxgi1_2.h>

#include <cstdio>
#include <string>

#include "common/Log.h"
#include "probe/DxgiCapture.h"

using namespace mf;

int wmain() {
  LogConfig lc;
  lc.alsoStdout = true;
  lc.dir.clear();
  Log::Init(lc);

  Log::Info(L"===== 复检夹具 test-format 开始 =====");
  Log::Info(L"目的：分辨【DXGI_OUTDUPL_DESC.ModeDesc.Format（Init 读的）】与"
            L"【实际 AcquireNextFrame 拿到的纹理格式（Sample 读的）】是否一致 ——"
            L"归档结论「本机桌面是 HDR(R16G16B16A16_FLOAT)，按 8bit 读会得到垃圾」依赖于二者一致。");

  DxgiCapture cap;
  if (!cap.Init()) {
    Log::Error(L"Init 失败");
    Log::Shutdown();
    return 0;
  }
  wchar_t buf[384]{};
  _snwprintf_s(buf, _TRUNCATE, L"outputFormat_（ModeDesc）= %s", DxgiFormatName(cap.outputFormat()));
  Log::Info(buf);

  RECT r{600, 400, 664, 464};
  int seenHdr = 0, seenSdr = 0;
  DXGI_FORMAT first = DXGI_FORMAT_UNKNOWN;
  for (int i = 0; i < 12; ++i) {
    DxgiCapture::Sample s;
    if (!cap.SampleRegion(r, &s)) { Log::Info(L"  采样失败（超时）"); continue; }
    if (first == DXGI_FORMAT_UNKNOWN) first = s.format;
    if (s.hdr) ++seenHdr; else ++seenSdr;
    _snwprintf_s(buf, _TRUNCATE,
                 L"  第 %2d 次: 纹理格式=%-28s hdr分支=%d  R=%.1f G=%.1f B=%.1f",
                 i + 1, DxgiFormatName(s.format), s.hdr ? 1 : 0, s.r, s.g, s.b);
    Log::Info(buf);
  }
  _snwprintf_s(buf, _TRUNCATE,
               L"统计：HDR 分支命中 %d 次 / 8bit 分支命中 %d 次；首次纹理格式=%s",
               seenHdr, seenSdr, DxgiFormatName(first));
  Log::Info(buf);
  if (cap.outputFormat() == DXGI_FORMAT_R16G16B16A16_FLOAT && seenHdr == 0) {
    Log::Warn(L"★ 结论：ModeDesc 说 HDR，但实际纹理是 8bit → "
              L"「按 8bit BGRA 读 HDR 会得到垃圾」这一归档归因**与实测不符**；"
              L"ReadPixel 的 HDR 分支在本机是**死代码**（且其 R/B 顺序是错的）");
  }
  Log::Info(L"===== 复检夹具 test-format 结束 =====");
  Log::Shutdown();
  return 0;
}
