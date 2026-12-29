#pragma once
// MacFolder · shell/IconService.h
// B2′：IShellItemImageFactory 图标提取 + PNG 磁盘缓存（缓存键失效即重建）。
// 设计-v4 §7.1；附录 C.2 红线④（解码前查尺寸，上限 Util::kMaxImageDim）。

#include <windows.h>

#include <string>

namespace mf {

struct IconResult {
  bool ok = false;
  std::wstring pngPath;    // 成功：PNG 落盘路径
  HRESULT hr = S_OK;       // 失败原因
  double ms = 0.0;         // 提取耗时（含缓存命中/重建）
  bool fromCache = false;
};

class IconService {
 public:
  // outDir：缓存根目录（不存在则创建）。dims：目标尺寸（DIP，正方形边长）。
  explicit IconService(std::wstring cacheDir);
  ~IconService();

  // path：条目路径（exe / lnk / 文档 / UWP 的 AUMID 皆可交 factory 尝试）。
  // 失败不抛：结果带 hr；调用方决定灰显/降级。
  IconResult GetPng(const std::wstring& path, int dim);

  // 供缓存键。**口径 = 设计-v4 §7.2**：`sha1(路径 + mtime + size + 目标 .lnk 的 mtime)`。
  //  · srcMtime/srcSize：条目自身（UWP/虚拟路径取不到时用 0）；
  //  · lnkTargetMtime：条目的**图标来源**。.lnk 的图标来自其目标（或关联），仅看 .lnk
  //    自身的 mtime 会在"目标 exe 换了图标、.lnk 未变"时**永久命中陈旧图标**（B2′ 复检 KI-066）。
  //    非 .lnk 传 0。
  static std::wstring CacheKey(const std::wstring& path, int dim, long long srcMtime, long long srcSize,
                               long long lnkTargetMtime);

#ifdef MF_WITH_PROBES
  static void ResetNetworkAttrQueriesForTest();
  static int NetworkAttrQueriesForTest();
#endif

 private:
  std::wstring cacheDir_;
};

}  // namespace mf
