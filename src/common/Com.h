// MacFolder · common/Com.h
// 线程 COM/OLE 初始化（RAII）—— **产品启动与探针共用这一份**。
//
// ⚠ 为什么必须是 OleInitialize，而不是 CoInitializeEx：
//   B5 的拖放（IDropTarget / IDataObject / DoDragDrop）依赖 **OLE** 设施；
//   只有 OleInitialize 会把它起起来（它内部先做 CoInitializeEx(STA)）。
//   `CoInitializeEx(COINIT_APARTMENTTHREADED)` 只初始化 COM，不初始化 OLE ⇒
//   `RegisterDragDrop` 返回 **0x8007000E (E_OUTOFMEMORY)**（字面"内存不足"，
//   真实含义是"OLE 拖放设施没起来"）。
//
//   历史（KI-182 / KI-186，两次都栽在同一条）：
//     · KI-182 只移除了 `COINIT_DISABLE_OLE1DDE`，仍用 CoInitializeEx ⇒ 真机照旧失败；
//     · 而 `--test-drop` 探针自己又 `OleInitialize` 了一次 ⇒ 门禁全绿、真机拖放全死。
//   2026-10-18 的真实运行日志（16:29 / 19:08 / 次日 00:01 三次）都记到
//   `DropTarget: RegisterDragDrop 失败: 0x8007000E`，才把这条钉死。
//
//   ⇒ 本头文件的目的：两边**走同一段初始化**。探针不得再自己补 OLE 初始化，
//     否则"产品没做的事被夹具补上"，门禁会替缺陷背书（KI-092 同族）。
#pragma once

#include <windows.h>
#include <objbase.h>
#include <ole2.h>

namespace mf {

struct ComScope {
  HRESULT hr = E_FAIL;
  // S_OK    = 本对象把 OLE 起起来了，析构时负责 OleUninitialize
  // S_FALSE = 本线程已经初始化过（例如重复构造），不再反初始化
  bool owned = false;

  ComScope() noexcept {
    hr = OleInitialize(nullptr);
    owned = (hr == S_OK);
  }
  ~ComScope() {
    if (owned) OleUninitialize();
  }

  ComScope(const ComScope&) = delete;
  ComScope& operator=(const ComScope&) = delete;
};

}  // namespace mf
