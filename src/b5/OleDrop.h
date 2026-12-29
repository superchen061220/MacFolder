#pragma once
// MacFolder · b5/OleDrop.h
// B5（2026-10-17）· OLE 拖放的**实现层**（IDropTarget 拖入 / IDataObject + DoDragDrop 拖出）。
//
// 职责边界（刻意）：
//   · 本层只负责"把 OLE 的调用翻译成 b5 语义"：解析 CF_HDROP、算插入位、读回 effect；
//   · **真正改数据的动作**交给调用方（FolderWindow），因为那需要重排/重绘/落盘。
//     这样 OLE 层不必认识 Renderer / LayoutEngine，探针也能用假宿主驱动它。
//
// 硬约束（附录 C）：
//   · 不注入任何真实鼠标/键盘输入；拖放由用户在系统里自己发起；
//   · DoDragDrop 只在我们自己的窗口/条目上发起（用户按下条目并拖走），不是"替用户操作别的窗口"。

#include <ole2.h>
#include <windows.h>

#include <functional>
#include <string>
#include <vector>

#include "b5/DropPolicy.h"
#include "b5/UndoStack.h"

namespace mf::b5 {

  // 宿主（FolderWindow）要提供的回调：把"用户拖了什么、丢在哪"告诉它。
  //   用回调而不是直接要求宿主继承本类：FolderWindow.h 已经要 include 本头文件，
  //   若这里再要求"FolderWindow : public DropHost"就成了互相依赖（B5 第一版踩过）。
  //   同时纯虚接口也让 --test-drop 能用假宿主驱动同一份实现。
  struct DropHost {
    virtual ~DropHost() = default;
    // 询问当前拖放位置落在哪（屏幕坐标）。宿主负责把几何翻译成 DropTargetInfo。
    virtual DropTargetInfo QueryDropTargetInfo(POINT ptScreen, bool rightHalf) const = 0;
    // 拖入完成：返回 true 表示已接受（面板会立刻出现占位条目，A2 的 ≤300ms 从这里起算）
    virtual bool OnDropFiles(const std::vector<std::wstring>& paths, int insertionIndex) = 0;
    // 拖入/拖出过程中视觉反馈（高亮插入位）。index<0 表示清除。
    virtual void OnDropHighlight(int insertionIndex) = 0;
  };


// ---------------------------------------------------------------------------
// 拖入：IDropTarget
// ---------------------------------------------------------------------------
class DropTarget final : public IDropTarget {
 public:
  explicit DropTarget(DropHost* host, HWND hwnd) : host_(host), hwnd_(hwnd) {}

  // ---- IUnknown ----
  STDMETHODIMP QueryInterface(REFIID riid, void** ppv) override;
  STDMETHODIMP_(ULONG) AddRef() override;
  STDMETHODIMP_(ULONG) Release() override;

  // ---- IDropTarget ----
  STDMETHODIMP DragEnter(IDataObject* data, DWORD keyState, POINTL pt, DWORD* effect) override;
  STDMETHODIMP DragOver(DWORD keyState, POINTL pt, DWORD* effect) override;
  STDMETHODIMP DragLeave() override;
  STDMETHODIMP Drop(IDataObject* data, DWORD keyState, POINTL pt, DWORD* effect) override;

  // 注册/注销（RegisterDragDrop 的**唯一**调用点）
  bool Register(std::wstring* err);
  void Unregister();

  // 夹具用：直接喂一个 IDataObject 走同一条路径（不投递真实输入）
  bool SimulateDrop(IDataObject* data, POINT ptScreen, DWORD* effectOut,
                    DWORD allowedEffects = DROPEFFECT_COPY);

 private:
  // 从 IDataObject 取 CF_HDROP 的路径列表；拿不到返回空
  static bool ExtractPaths(IDataObject* data, std::vector<std::wstring>* out);
  // 屏幕坐标 → 插入位；同时驱动高亮
  int ComputeInsertionIndex(POINT ptScreen) const;

  LONG refs_ = 1;
  DropHost* host_ = nullptr;
  HWND hwnd_ = nullptr;
  bool registered_ = false;
  bool dragAccepted_ = false;
  int lastIndex_ = -1;
};

// ---------------------------------------------------------------------------
// 拖出：CF_HDROP 的 IDataObject
// ---------------------------------------------------------------------------
// 一个最小的 IDataObject：只提供 CF_HDROP 与 Preferred DropEffect。
//   为什么不用 shell 现成的（如 SHCreateDataObject）：那会要求同时提供 IShellFolder，
//   而我们只有一个文件路径；自己实现反而小、可控、可测。
class FileDataObject final : public IDataObject {
 public:
  explicit FileDataObject(std::vector<std::wstring> paths, DWORD initialEffect);

  STDMETHODIMP QueryInterface(REFIID riid, void** ppv) override;
  STDMETHODIMP_(ULONG) AddRef() override;
  STDMETHODIMP_(ULONG) Release() override;

  STDMETHODIMP GetData(FORMATETC* fmt, STGMEDIUM* med) override;
  STDMETHODIMP GetDataHere(FORMATETC*, STGMEDIUM*) override { return E_NOTIMPL; }
  STDMETHODIMP QueryGetData(FORMATETC* fmt) override;
  STDMETHODIMP GetCanonicalFormatEtc(FORMATETC*, FORMATETC* out) override;
  STDMETHODIMP SetData(FORMATETC*, STGMEDIUM*, BOOL) override { return E_NOTIMPL; }
  STDMETHODIMP EnumFormatEtc(DWORD dir, IEnumFORMATETC** out) override;
  STDMETHODIMP DAdvise(FORMATETC*, DWORD, IAdviseSink*, DWORD*) override { return OLE_E_ADVISENOTSUPPORTED; }
  STDMETHODIMP DUnadvise(DWORD) override { return OLE_E_ADVISENOTSUPPORTED; }
  STDMETHODIMP EnumDAdvise(IEnumSTATDATA**) override { return OLE_E_ADVISENOTSUPPORTED; }

 private:
  ~FileDataObject() = default;
  LONG refs_ = 1;
  std::vector<std::wstring> paths_;
  DWORD initialEffect_ = DROPEFFECT_COPY;
};

// 发起拖出。返回值 = DoDragDrop 的最终 effect（**由目标决定**，§7.9.1 第 1 条：不得臆测）。
//   allowedEffects 见 DropPolicy::InitialEffectForDragOut。
DropEffect DoDragOut(HWND owner, const std::vector<std::wstring>& paths, DWORD allowedEffects,
                     DWORD* rawResult = nullptr);

// 从 IDataObject 里读路径（供夹具与拖出后的自检共用，产品与断言同源）
bool ExtractDropPaths(IDataObject* data, std::vector<std::wstring>* out);

}  // namespace mf::b5
