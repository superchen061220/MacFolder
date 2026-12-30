#include "b5/OleDrop.h"

#include <shellapi.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <wrl/client.h>

#include <cstring>

#include "common/Dpi.h"
#include "common/Log.h"
#include "common/Util.h"

namespace mf::b5 {
namespace {

thread_local DragOutContext* g_activeDragOut = nullptr;

// CF_HDROP 的 FORMATETC（tymed = HGLOBAL）
FORMATETC FmtHDrop() {
  FORMATETC f{};
  f.cfFormat = CF_HDROP;
  f.ptd = nullptr;
  f.dwAspect = DVASPECT_CONTENT;
  f.lindex = -1;
  f.tymed = TYMED_HGLOBAL;
  return f;
}

// "Preferred DropEffect" —— 这个名字就是注册用的字符串（设计-v6 §7.9）
CLIPFORMAT PreferredDropEffectFormat() {
  static CLIPFORMAT f = (CLIPFORMAT)RegisterClipboardFormatW(CFSTR_PREFERREDDROPEFFECT);
  return f;
}

CLIPFORMAT PerformedDropEffectFormat() {
  static CLIPFORMAT f = (CLIPFORMAT)RegisterClipboardFormatW(CFSTR_PERFORMEDDROPEFFECT);
  return f;
}

CLIPFORMAT LogicalPerformedDropEffectFormat() {
  static CLIPFORMAT f = (CLIPFORMAT)RegisterClipboardFormatW(CFSTR_LOGICALPERFORMEDDROPEFFECT);
  return f;
}

FORMATETC FmtDropEffect() {
  FORMATETC f{};
  f.cfFormat = PreferredDropEffectFormat();
  f.ptd = nullptr;
  f.dwAspect = DVASPECT_CONTENT;
  f.lindex = -1;
  f.tymed = TYMED_HGLOBAL;
  return f;
}

bool FmtIs(const FORMATETC* a, const FORMATETC* b) {
  return a && b && a->cfFormat == b->cfFormat && a->dwAspect == b->dwAspect &&
         a->lindex == b->lindex && (a->tymed & b->tymed) != 0;
}

HGLOBAL CloneHGlobal(HGLOBAL src) {
  if (!src) return nullptr;
  const SIZE_T bytes = GlobalSize(src);
  if (bytes == 0) return nullptr;
  const void* pSrc = GlobalLock(src);
  if (!pSrc) return nullptr;
  HGLOBAL dst = GlobalAlloc(GMEM_MOVEABLE, bytes);
  if (dst) {
    void* pDst = GlobalLock(dst);
    if (pDst) {
      std::memcpy(pDst, pSrc, bytes);
      GlobalUnlock(dst);
    } else {
      GlobalFree(dst);
      dst = nullptr;
    }
  }
  GlobalUnlock(src);
  return dst;
}

bool CloneStgMedium(const STGMEDIUM& src, STGMEDIUM* dst) {
  if (!dst) return false;
  ZeroMemory(dst, sizeof(*dst));
  dst->tymed = src.tymed;
  dst->pUnkForRelease = nullptr;
  switch (src.tymed) {
    case TYMED_HGLOBAL: {
      dst->hGlobal = CloneHGlobal(src.hGlobal);
      return dst->hGlobal != nullptr;
    }
    case TYMED_GDI: {
      dst->hBitmap = (HBITMAP)CopyImage(src.hBitmap, IMAGE_BITMAP, 0, 0, LR_CREATEDIBSECTION);
      return dst->hBitmap != nullptr;
    }
    case TYMED_ISTREAM: {
      dst->pstm = src.pstm;
      if (dst->pstm) dst->pstm->AddRef();
      return dst->pstm != nullptr;
    }
    case TYMED_ISTORAGE: {
      dst->pstg = src.pstg;
      if (dst->pstg) dst->pstg->AddRef();
      return dst->pstg != nullptr;
    }
    default:
      return false;
  }
}

// 尝试为外部 OLE 拖出附加系统原生半透明拖拽图标（失败静默降级为无图拖出）
void AttachShellDragImage(HWND owner, const std::wstring& path, IDataObject* data) {
  if (!data || path.empty()) return;
  SHFILEINFOW sfi{};
  if (!SHGetFileInfoW(path.c_str(), 0, &sfi, sizeof(sfi), SHGFI_ICON | SHGFI_LARGEICON) ||
      !sfi.hIcon) {
    return;
  }
  const UINT dpi = owner ? mf::DpiForWindow(owner) : 96u;
  const int sizePx = MulDiv(48, (int)dpi, 96);

  BITMAPINFO bi{};
  bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
  bi.bmiHeader.biWidth = sizePx;
  bi.bmiHeader.biHeight = -sizePx;
  bi.bmiHeader.biPlanes = 1;
  bi.bmiHeader.biBitCount = 32;
  bi.bmiHeader.biCompression = BI_RGB;

  void* bits = nullptr;
  HDC screenDc = GetDC(nullptr);
  HDC memDc = screenDc ? CreateCompatibleDC(screenDc) : nullptr;
  HBITMAP bmp = memDc ? CreateDIBSection(memDc, &bi, DIB_RGB_COLORS, &bits, nullptr, 0) : nullptr;
  if (bmp && bits && memDc) {
    std::memset(bits, 0, (size_t)sizePx * (size_t)sizePx * 4);
    HGDIOBJ old = SelectObject(memDc, bmp);
    DrawIconEx(memDc, 0, 0, sfi.hIcon, sizePx, sizePx, 0, nullptr, DI_NORMAL);
    SelectObject(memDc, old);
  }
  if (memDc) DeleteDC(memDc);
  if (screenDc) ReleaseDC(nullptr, screenDc);
  DestroyIcon(sfi.hIcon);
  if (!bmp) return;

  Microsoft::WRL::ComPtr<IDragSourceHelper> helper;
  HRESULT hr = CoCreateInstance(CLSID_DragDropHelper, nullptr, CLSCTX_INPROC_SERVER,
                                IID_PPV_ARGS(helper.GetAddressOf()));
  if (SUCCEEDED(hr) && helper) {
    SHDRAGIMAGE shdi{};
    shdi.sizeDragImage = SIZE{sizePx, sizePx};
    shdi.ptOffset = POINT{sizePx / 2, sizePx / 2};
    shdi.hbmpDragImage = bmp;
    shdi.crColorKey = CLR_NONE;
    hr = helper->InitializeFromBitmap(&shdi, data);
    if (SUCCEEDED(hr)) {
      // 成功时 IDragSourceHelper / IDataObject 接管 bmp 所有权
      return;
    }
  }
  DeleteObject(bmp);
}

// HGLOBAL → 路径列表（CF_HDROP 的标准布局：DROPFILES 头 + 宽字符路径列表）
bool PathsFromHDrop(HGLOBAL hglobal, std::vector<std::wstring>* out) {
  if (!hglobal || !out) return false;
  auto* base = (const BYTE*)GlobalLock(hglobal);
  if (!base) return false;
  const SIZE_T total = GlobalSize(hglobal);
  const DROPFILES* df = (const DROPFILES*)base;
  bool ok = false;
  // 只认 fWide=TRUE：设计里没有 ANSC 路径（UNICODE 全程）；拼错格式宁可拒绝也不要猜编码
  if (total >= sizeof(DROPFILES) && df->fWide && df->pFiles >= sizeof(DROPFILES) &&
      df->pFiles < total && (df->pFiles % sizeof(wchar_t)) == 0) {
    const wchar_t* p = (const wchar_t*)(base + df->pFiles);
    const SIZE_T chars = (total - df->pFiles) / sizeof(wchar_t);
    // 2026-10-25（P2）：原实现 `std::wstring(p+i)` 会一直读到某个 \0，若来源没有
    //   双空结尾就会越过 HGLOBAL 边界。这里按 chars 上限手动找终止符，绝不越界。
    out->clear();
    SIZE_T i = 0;
    while (i < chars) {
      SIZE_T len = 0;
      while (i + len < chars && p[i + len] != L'\0') ++len;
      if (i + len >= chars) break;   // 没有终止符 ⇒ 拒绝整块，不猜
      if (len == 0) { ok = !out->empty(); break; }   // 列表结束（双空）
      out->emplace_back(p + i, len);
      i += len + 1;
    }
  }
  GlobalUnlock(hglobal);
  return ok;
}

// 路径列表 → CF_HDROP 全局内存（拖出用）
HGLOBAL HDropFromPaths(const std::vector<std::wstring>& paths) {
  size_t chars = 1;
  for (const auto& p : paths) chars += p.size() + 1;
  const SIZE_T bytes = sizeof(DROPFILES) + chars * sizeof(wchar_t);
  HGLOBAL g = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, bytes);
  if (!g) return nullptr;
  auto* base = (BYTE*)GlobalLock(g);
  if (!base) { GlobalFree(g); return nullptr; }
  DROPFILES* df = (DROPFILES*)base;
  df->pFiles = sizeof(DROPFILES);
  df->fWide = TRUE;
  wchar_t* dst = (wchar_t*)(base + sizeof(DROPFILES));
  for (const auto& p : paths) {
    memcpy(dst, p.c_str(), p.size() * sizeof(wchar_t));
    dst += p.size();
    *dst++ = L'\0';
  }
  *dst = L'\0';
  GlobalUnlock(g);
  return g;
}

}  // namespace

ActiveDragOutScope::ActiveDragOutScope(DragOutContext* ctx) : prev_(g_activeDragOut) {
  g_activeDragOut = ctx;
}

ActiveDragOutScope::~ActiveDragOutScope() {
  g_activeDragOut = prev_;
}

bool ExtractDropPaths(IDataObject* data, std::vector<std::wstring>* out) {
  if (!data || !out) return false;
  FORMATETC f = FmtHDrop();
  STGMEDIUM m{};
  if (FAILED(data->GetData(&f, &m))) return false;
  const bool ok = m.tymed == TYMED_HGLOBAL && PathsFromHDrop(m.hGlobal, out);
  ReleaseStgMedium(&m);
  return ok;
}

// ===========================================================================
// DropTarget
// ===========================================================================
STDMETHODIMP DropTarget::QueryInterface(REFIID riid, void** ppv) {
  if (!ppv) return E_POINTER;
  if (riid == IID_IUnknown || riid == IID_IDropTarget) {
    *ppv = static_cast<IDropTarget*>(this);
    AddRef();
    return S_OK;
  }
  *ppv = nullptr;
  return E_NOINTERFACE;
}

STDMETHODIMP_(ULONG) DropTarget::AddRef() { return (ULONG)InterlockedIncrement(&refs_); }
STDMETHODIMP_(ULONG) DropTarget::Release() {
  const LONG n = InterlockedDecrement(&refs_);
  if (n == 0) delete this;
  return (ULONG)n;
}

bool DropTarget::Register(std::wstring* err) {
  if (!hwnd_) {
    if (err) *err = L"窗口句柄为空";
    return false;
  }
  const HRESULT hr = RegisterDragDrop(hwnd_, static_cast<IDropTarget*>(this));
  registered_ = SUCCEEDED(hr);
  if (!registered_) {
    // ⚠ 真机上失败的原因很具体，必须原样记下来（不要只报"注册失败"）：
    //   · RPC_E_WRONG_THREAD：窗口线程不是 STA（OLE 拖放要求单线程套间）
    //   · REGDB_E_CLASSNOTREG：OleInitialize 没做过
    //   · E_INVALIDARG：该 hwnd 已注册过别的 DropTarget
    if (err) *err = mf::HrText(hr);
    mf::Log::Error(std::wstring(L"DropTarget: RegisterDragDrop 失败: ") + mf::HrText(hr));
    return false;
  }
  mf::Log::Info(L"DropTarget: RegisterDragDrop 成功（本窗口可接收资源管理器拖入）");
  return true;
}

void DropTarget::Unregister() {
  if (registered_ && hwnd_) {
    RevokeDragDrop(hwnd_);
    registered_ = false;
    mf::Log::Info(L"DropTarget: RevokeDragDrop 完成");
  }
}

int DropTarget::ComputeInsertionIndex(POINT ptScreen, DropTargetInfo* outInfo) const {
  if (!host_) return -1;
  DropTargetInfo info = host_->QueryDropTargetInfo(ptScreen, false);
  if (outInfo) *outInfo = info;
  if (!AcceptsDrop(info)) return -1;
  return InsertionIndexFor(info, info.rightHalf);
}

DWORD DropTarget::NegotiateEffect(IDataObject* data, DWORD keyState, DWORD sourceAllowed,
                                  bool* isInternalTransfer) const {
  if (isInternalTransfer) *isInternalTransfer = false;
  if (g_activeDragOut && data && g_activeDragOut->dataObj == data) {
    // #1 防自拖：从本窗口拖出又拖回本窗口，拒绝投放，杜绝自我复制/重复引用
    if (hwnd_ && g_activeDragOut->sourceHwnd == hwnd_) {
      return DROPEFFECT_NONE;
    }
    // #5 跨 MacFolder 窗口转移：异窗默认 MOVE（按 Ctrl 为 COPY）
    if (hwnd_ && g_activeDragOut->sourceHwnd && g_activeDragOut->sourceHwnd != hwnd_) {
      if ((keyState & MK_CONTROL) != 0) {
        return sourceAllowed & DROPEFFECT_COPY;
      }
      if (isInternalTransfer) *isInternalTransfer = true;
      if (sourceAllowed & DROPEFFECT_MOVE) return DROPEFFECT_MOVE;
      return sourceAllowed & DROPEFFECT_COPY;
    }
  }
  return sourceAllowed & AllowedEffectsForDropIn();
}

void DropTarget::ClearDragState(bool notifyLeave) {
  dragAccepted_ = false;
  currentData_ = nullptr;
  lastIndex_ = -1;
  if (host_) {
    host_->OnDropHighlight(-1);
    if (notifyLeave) host_->OnDropLeave();
  }
}

STDMETHODIMP DropTarget::DragEnter(IDataObject* data, DWORD keyState, POINTL pt, DWORD* effect) {
  const DWORD sourceAllowed = effect ? *effect : DROPEFFECT_NONE;
  currentData_ = data;
  const DWORD negotiated = NegotiateEffect(data, keyState, sourceAllowed);
  std::vector<std::wstring> paths;
  // 只接文件；不接纯文本/位图（设计 §7.9 只定义 CF_HDROP，CF_UNICODETEXT 作 URL 兜底属 B6）
  dragAccepted_ = ExtractDropPaths(data, &paths);
  if (!dragAccepted_ || negotiated == DROPEFFECT_NONE) {
    if (lastIndex_ >= 0) {
      lastIndex_ = -1;
      if (host_) host_->OnDropHighlight(-1);
    }
    if (host_) host_->OnDropHover(POINT{pt.x, pt.y}, DropTargetInfo{}, false);
    if (effect) *effect = DROPEFFECT_NONE;
    mf::Log::Info(!dragAccepted_
                      ? L"DropTarget: DragEnter 被拒（IDataObject 里没有 CF_HDROP）"
                      : L"DropTarget: DragEnter 被拒（源端不允许或自拖保护）");
    return S_OK;
  }
  const POINT sp{pt.x, pt.y};
  DropTargetInfo info{};
  const int idx = ComputeInsertionIndex(sp, &info);
  if (idx < 0) {
    if (lastIndex_ >= 0) {
      lastIndex_ = -1;
      if (host_) host_->OnDropHighlight(-1);
    }
    if (host_) host_->OnDropHover(sp, info, false);
    if (effect) *effect = DROPEFFECT_NONE;
    return S_OK;
  }
  lastIndex_ = idx;
  if (host_) {
    host_->OnDropHighlight(idx);
    host_->OnDropHover(sp, info, true);
  }
  if (effect) *effect = negotiated;
  mf::Log::Info(L"DropTarget: DragEnter 接受 " + std::to_wstring(paths.size()) +
                L" 个文件，插入位=" + std::to_wstring(idx));
  return S_OK;
}

STDMETHODIMP DropTarget::DragOver(DWORD keyState, POINTL pt, DWORD* effect) {
  const DWORD sourceAllowed = effect ? *effect : DROPEFFECT_NONE;
  const DWORD negotiated = NegotiateEffect(currentData_, keyState, sourceAllowed);
  const POINT sp{pt.x, pt.y};
  if (!dragAccepted_ || negotiated == DROPEFFECT_NONE) {
    if (effect) *effect = DROPEFFECT_NONE;
    if (lastIndex_ >= 0) { lastIndex_ = -1; if (host_) host_->OnDropHighlight(-1); }
    if (host_) host_->OnDropHover(sp, DropTargetInfo{}, false);
    return S_OK;
  }
  DropTargetInfo info{};
  const int idx = ComputeInsertionIndex(sp, &info);
  if (idx < 0) {
    if (effect) *effect = DROPEFFECT_NONE;
    if (lastIndex_ >= 0) { lastIndex_ = -1; if (host_) host_->OnDropHighlight(-1); }
    if (host_) host_->OnDropHover(sp, info, false);
    return S_OK;
  }
  if (idx != lastIndex_) {
    lastIndex_ = idx;
    if (host_) host_->OnDropHighlight(idx);
  }
  if (host_) host_->OnDropHover(sp, info, true);
  if (effect) *effect = negotiated;
  return S_OK;
}

STDMETHODIMP DropTarget::DragLeave() {
  ClearDragState(true);
  return S_OK;
}

STDMETHODIMP DropTarget::Drop(IDataObject* data, DWORD keyState, POINTL pt, DWORD* effect) {
  const DWORD sourceAllowed = effect ? *effect : DROPEFFECT_NONE;
  bool isInternalTransfer = false;
  const DWORD negotiated = NegotiateEffect(data, keyState, sourceAllowed, &isInternalTransfer);
  // 真实放下不触发 OnDropLeave（避免把刚由悬停自动展开的面板在放下瞬间收起）
  ClearDragState(false);
  if (effect) *effect = DROPEFFECT_NONE;   // 先置 NONE：任何一步失败都不能谎称"已接收"
  if (negotiated == DROPEFFECT_NONE) {
    mf::Log::Info(L"DropTarget: Drop 被拒（源端不允许或自拖保护）");
    return S_OK;
  }
  std::vector<std::wstring> paths;
  if (!ExtractDropPaths(data, &paths)) return S_OK;

  const POINT sp{pt.x, pt.y};
  const int idx = ComputeInsertionIndex(sp);
  if (idx < 0) return S_OK;

  bool accepted = false;
  if (isInternalTransfer && g_activeDragOut && g_activeDragOut->dataObj == data) {
    bool fallbackCopy = false;
    accepted = host_ && host_->OnInternalTransfer(g_activeDragOut->itemPath,
                                                  g_activeDragOut->ownedCopy, idx, &fallbackCopy);
    if (accepted) {
      g_activeDragOut->transferredInProcess = true;
      g_activeDragOut->crossVolumeFallbackCopy = fallbackCopy;
    }
  } else {
    accepted = host_ && host_->OnDropFiles(paths, idx);
  }
  if (effect) *effect = accepted ? negotiated : DROPEFFECT_NONE;
  mf::Log::Info(std::wstring(L"DropTarget: Drop ") + (accepted ? L"已接收" : L"被宿主拒绝") +
                L"（" + std::to_wstring(paths.size()) + L" 个文件，插入位=" + std::to_wstring(idx) + L"）");
  return S_OK;
}

bool DropTarget::SimulateDrop(IDataObject* data, POINT ptScreen, DWORD* effectOut,
                              DWORD allowedEffects, DWORD keyState) {
  POINTL pt{ptScreen.x, ptScreen.y};
  DWORD e1 = allowedEffects;
  DragEnter(data, keyState, pt, &e1);
  if (e1 == DROPEFFECT_NONE) {
    if (effectOut) *effectOut = DROPEFFECT_NONE;
    return false;
  }
  DWORD e2 = allowedEffects;
  Drop(data, keyState, pt, &e2);
  if (effectOut) *effectOut = e2;
  return e2 != DROPEFFECT_NONE;
}

// ===========================================================================
// FileDataObject
// ===========================================================================
FileDataObject::FileDataObject(std::vector<std::wstring> paths, DWORD initialEffect)
    : paths_(std::move(paths)), initialEffect_(initialEffect) {}

FileDataObject::~FileDataObject() {
  for (auto& e : extraFormats_) {
    ReleaseStgMedium(&e.med);
  }
}

STDMETHODIMP FileDataObject::QueryInterface(REFIID riid, void** ppv) {
  if (!ppv) return E_POINTER;
  if (riid == IID_IUnknown || riid == IID_IDataObject) {
    *ppv = static_cast<IDataObject*>(this);
    AddRef();
    return S_OK;
  }
  *ppv = nullptr;
  return E_NOINTERFACE;
}

STDMETHODIMP_(ULONG) FileDataObject::AddRef() { return (ULONG)InterlockedIncrement(&refs_); }
STDMETHODIMP_(ULONG) FileDataObject::Release() {
  const ULONG n = (ULONG)InterlockedDecrement(&refs_);
  if (n == 0) delete this;
  return n;
}

STDMETHODIMP FileDataObject::GetData(FORMATETC* fmt, STGMEDIUM* med) {
  if (!fmt || !med) return E_POINTER;
  ZeroMemory(med, sizeof(*med));
  const FORMATETC hd = FmtHDrop();
  if (FmtIs(fmt, &hd)) {
    HGLOBAL g = HDropFromPaths(paths_);
    if (!g) return STG_E_MEDIUMFULL;
    med->tymed = TYMED_HGLOBAL;
    med->hGlobal = g;
    med->pUnkForRelease = nullptr;
    return S_OK;
  }
  const FORMATETC de = FmtDropEffect();
  if (FmtIs(fmt, &de)) {
    HGLOBAL g = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, sizeof(DWORD));
    if (!g) return STG_E_MEDIUMFULL;
    auto* p = (DWORD*)GlobalLock(g);
    if (!p) { GlobalFree(g); return STG_E_MEDIUMFULL; }
    *p = initialEffect_;
    GlobalUnlock(g);
    med->tymed = TYMED_HGLOBAL;
    med->hGlobal = g;
    med->pUnkForRelease = nullptr;
    return S_OK;
  }
  for (const auto& e : extraFormats_) {
    if (FmtIs(fmt, &e.fmt)) {
      if (!CloneStgMedium(e.med, med)) return STG_E_MEDIUMFULL;
      return S_OK;
    }
  }
  return DV_E_FORMATETC;
}

STDMETHODIMP FileDataObject::QueryGetData(FORMATETC* fmt) {
  if (!fmt) return E_POINTER;
  const FORMATETC hd = FmtHDrop();
  if (FmtIs(fmt, &hd)) return S_OK;
  const FORMATETC de = FmtDropEffect();
  if (FmtIs(fmt, &de)) return S_OK;
  for (const auto& e : extraFormats_) {
    if (FmtIs(fmt, &e.fmt)) return S_OK;
  }
  return DV_E_FORMATETC;
}

STDMETHODIMP FileDataObject::GetCanonicalFormatEtc(FORMATETC*, FORMATETC* out) {
  if (out) out->ptd = nullptr;
  return DATA_S_SAMEFORMATETC;
}

STDMETHODIMP FileDataObject::SetData(FORMATETC* fmt, STGMEDIUM* med, BOOL fRelease) {
  if (!fmt || !med) return E_POINTER;
  StoredFormat incoming{};
  incoming.fmt = *fmt;
  incoming.fmt.ptd = nullptr;
  if (fRelease) {
    incoming.med = *med;
  } else {
    if (!CloneStgMedium(*med, &incoming.med)) return E_NOTIMPL;
  }
  for (auto& e : extraFormats_) {
    if (e.fmt.cfFormat == incoming.fmt.cfFormat && e.fmt.dwAspect == incoming.fmt.dwAspect &&
        e.fmt.lindex == incoming.fmt.lindex) {
      ReleaseStgMedium(&e.med);
      e = incoming;
      return S_OK;
    }
  }
  extraFormats_.push_back(incoming);
  return S_OK;
}

bool FileDataObject::ReadDwordFormat(CLIPFORMAT cf, DWORD* out) const {
  if (!out) return false;
  for (const auto& e : extraFormats_) {
    if (e.fmt.cfFormat != cf) continue;
    if (e.med.tymed != TYMED_HGLOBAL || !e.med.hGlobal) return false;
    if (GlobalSize(e.med.hGlobal) < sizeof(DWORD)) return false;
    const auto* p = (const DWORD*)GlobalLock(e.med.hGlobal);
    if (!p) return false;
    *out = *p;
    GlobalUnlock(e.med.hGlobal);
    return true;
  }
  return false;
}

bool FileDataObject::ReadLogicalPerformedDropEffect(DWORD* out) const {
  return ReadDwordFormat(LogicalPerformedDropEffectFormat(), out);
}

bool FileDataObject::ReadPerformedDropEffect(DWORD* out) const {
  return ReadDwordFormat(PerformedDropEffectFormat(), out);
}

namespace {

// 枚举两种格式的最小实现
class FormatEnum final : public IEnumFORMATETC {
 public:
  explicit FormatEnum(std::vector<FORMATETC> fmts) : fmts_(std::move(fmts)) {}
  STDMETHODIMP QueryInterface(REFIID riid, void** ppv) override {
    if (!ppv) return E_POINTER;
    if (riid == IID_IUnknown || riid == IID_IEnumFORMATETC) {
      *ppv = static_cast<IEnumFORMATETC*>(this);
      AddRef();
      return S_OK;
    }
    *ppv = nullptr;
    return E_NOINTERFACE;
  }
  STDMETHODIMP_(ULONG) AddRef() override { return (ULONG)InterlockedIncrement(&refs_); }
  STDMETHODIMP_(ULONG) Release() override {
    const ULONG n = (ULONG)InterlockedDecrement(&refs_);
    if (n == 0) delete this;
    return n;
  }
  STDMETHODIMP Next(ULONG celt, FORMATETC* out, ULONG* fetched) override {
    // 2026-10-28：celt>0 而 out 为空时**不能**往下写（原实现直接 out[n++]，空指针即 AV）。
    if (celt > 0 && !out) {
      if (fetched) *fetched = 0;
      return E_POINTER;
    }
    ULONG n = 0;
    while (n < celt && pos_ < fmts_.size()) {
      out[n++] = fmts_[pos_++];
    }
    if (fetched) *fetched = n;
    return n == celt ? S_OK : S_FALSE;
  }
  STDMETHODIMP Skip(ULONG celt) override {
    // 2026-10-28：`pos_ += celt` 不夹取 ⇒ 失败后 pos_ 越界（Next 有 pos_<size 保护不会越读，
    //   但状态不是良定义的；连续的 Skip/Next 组合会放大误差）。先判剩余量再推进。
    const size_t remain = fmts_.size() - pos_;
    if ((size_t)celt > remain) {
      pos_ = fmts_.size();
      return S_FALSE;
    }
    pos_ += celt;
    return S_OK;
  }
  STDMETHODIMP Reset() override { pos_ = 0; return S_OK; }
  STDMETHODIMP Clone(IEnumFORMATETC** out) override {
    if (!out) return E_POINTER;
    auto* c = new FormatEnum(fmts_);
    c->pos_ = pos_;
    *out = c;
    return S_OK;
  }

 private:
  ~FormatEnum() = default;
  LONG refs_ = 1;
  std::vector<FORMATETC> fmts_;
  size_t pos_ = 0;
};

}  // namespace

STDMETHODIMP FileDataObject::EnumFormatEtc(DWORD dir, IEnumFORMATETC** out) {
  if (!out) return E_POINTER;
  if (dir != DATADIR_GET) return E_NOTIMPL;
  std::vector<FORMATETC> v;
  v.push_back(FmtHDrop());
  v.push_back(FmtDropEffect());
  for (const auto& e : extraFormats_) v.push_back(e.fmt);
  *out = new FormatEnum(std::move(v));
  return S_OK;
}

namespace {

// 最小 IDropSource：告诉 OLE"什么时候算拖起来了 / 用户按了 Esc 要不要取消"。
//   为什么不用 Shell 的现成实现：那需要 IShellFolder/IShellItem 一整套；
//   我们只有文件路径，自己实现反而小、可测、无额外依赖。
class FileDropSource final : public IDropSource {
 public:
  STDMETHODIMP QueryInterface(REFIID riid, void** ppv) override {
    if (!ppv) return E_POINTER;
    if (riid == IID_IUnknown || riid == IID_IDropSource) {
      *ppv = static_cast<IDropSource*>(this);
      AddRef();
      return S_OK;
    }
    *ppv = nullptr;
    return E_NOINTERFACE;
  }
  STDMETHODIMP_(ULONG) AddRef() override { return (ULONG)InterlockedIncrement(&refs_); }
  STDMETHODIMP_(ULONG) Release() override {
    const ULONG n = (ULONG)InterlockedDecrement(&refs_);
    if (n == 0) delete this;
    return n;
  }
  // 拖动是否继续：Esc 取消；三个键都松开 ⇒ 落点（交给目标）
  STDMETHODIMP QueryContinueDrag(BOOL escapePressed, DWORD keyState) override {
    if (escapePressed) return DRAGDROP_S_CANCEL;
    if (!(keyState & (MK_LBUTTON | MK_RBUTTON | MK_MBUTTON))) return DRAGDROP_S_DROP;
    return S_OK;
  }
  STDMETHODIMP GiveFeedback(DWORD) override { return DRAGDROP_S_USEDEFAULTCURSORS; }

 private:
  ~FileDropSource() = default;
  LONG refs_ = 1;
};

}  // namespace

DropEffect ResolveDragOutEffect(DWORD doDragDropResult, bool hasLogical, DWORD logicalEffect,
                                bool hasPerformed, DWORD performedEffect, DWORD allowedEffects) {
  if (hasLogical) {
    const DropEffect e = EffectFromDoDragDropResult(logicalEffect, allowedEffects);
    if (e != DropEffect::None) return e;
  }
  if (hasPerformed) {
    const DropEffect e = EffectFromDoDragDropResult(performedEffect, allowedEffects);
    if (e != DropEffect::None) return e;
  }
  return EffectFromDoDragDropResult(doDragDropResult, allowedEffects);
}

DropEffect DoDragOut(HWND owner, const std::vector<std::wstring>& paths, DWORD allowedEffects,
                     DWORD* rawResult, DragOutContext* ctx) {
  if (paths.empty()) {
    if (rawResult) *rawResult = DROPEFFECT_NONE;
    return DropEffect::None;
  }
  auto* data = new FileDataObject(paths, allowedEffects);
  AttachShellDragImage(owner, paths[0], data);
  auto* src = new FileDropSource();

  DragOutContext localCtx{};
  DragOutContext* active = ctx ? ctx : &localCtx;
  if (!active->sourceHwnd) active->sourceHwnd = owner;
  if (active->itemPath.empty()) active->itemPath = paths[0];
  active->dataObj = data;
  active->transferredInProcess = false;
  active->crossVolumeFallbackCopy = false;

  DWORD result = DROPEFFECT_NONE;
  HRESULT hr = E_FAIL;
  {
    ActiveDragOutScope scope(active);
    hr = DoDragDrop(data, src, allowedEffects, &result);
  }
  active->dataObj = nullptr;

  DWORD logicalEff = DROPEFFECT_NONE;
  DWORD performedEff = DROPEFFECT_NONE;
  const bool hasLogical = (hr == DRAGDROP_S_DROP) && data->ReadLogicalPerformedDropEffect(&logicalEff);
  const bool hasPerformed = (hr == DRAGDROP_S_DROP) && data->ReadPerformedDropEffect(&performedEff);

  src->Release();
  data->Release();
  if (hr == DRAGDROP_S_DROP) {
    if (rawResult) {
      *rawResult = hasLogical ? logicalEff : (hasPerformed ? performedEff : result);
    }
    const DropEffect resolved = ResolveDragOutEffect(result, hasLogical, logicalEff,
                                                     hasPerformed, performedEff, allowedEffects);
    mf::Log::Info(L"DoDragOut: 完成，目标实际 effect=" + std::to_wstring(result) +
                  (hasLogical ? (L" logical=" + std::to_wstring(logicalEff)) : L"") +
                  (hasPerformed ? (L" performed=" + std::to_wstring(performedEff)) : L""));
    return resolved;
  }
  if (rawResult) *rawResult = DROPEFFECT_NONE;
  mf::Log::Info(std::wstring(L"DoDragOut: 未完成（hr=") + mf::HrText(hr) + L"）");
  return DropEffect::None;
}

}  // namespace mf::b5
