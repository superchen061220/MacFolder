#pragma once
#include "probe/ProbeGate.h"
#include "ui/FolderWindow.h"
#include "config/ConfigStore.h"

namespace mf::probe::b5tests {
std::wstring MakeSandbox(const std::wstring& sub);
std::wstring MakeFile(const std::wstring& path, const std::string& content = "x");
bool Exists(const std::wstring& p);
std::string ReadContent(const std::wstring& p);
std::vector<std::wstring> Paths(const std::vector<b5::Item>& v);
std::wstring LeafName(const std::wstring& p);
std::wstring JoinLeaves(const std::vector<b5::Item>& v);
bool ReadPersistedOrder(const ConfigStore& store, std::vector<std::wstring>* out);
void Quiesce(FolderWindow* w);

// The caller owns the window and its persist callbacks for the whole run.
struct Cases {
  Gate& gate;
  FolderWindow& w;
  ConfigStore& store;
  const std::wstring& sandbox;
  const std::wstring& ownedRoot;
  HINSTANCE hInst;
  std::wstring& werr;

  void Menus();
  void Reorder();
  void DropCopy();
  void Isolation();
  void Completion(const std::vector<b5::Item>& init);
  void PendingCopies(const std::vector<b5::Item>& init);
  void Undo();
  void ClipboardAndStorage();
  void UndoFailures();
};

}  // namespace mf::probe::b5tests
