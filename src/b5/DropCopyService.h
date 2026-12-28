#pragma once

#include <windows.h>

#include <atomic>
#include <functional>
#include <memory>
#include <thread>
#include <vector>

#include "b5/ItemModel.h"

namespace mf::b5 {

struct CopySink;

// 每个宿主独占一个队列。工作线程只触发非阻塞通知，模型始终由宿主线程更新。
class DropCopyService {
 public:
  explicit DropCopyService(std::function<void()> notify);
  ~DropCopyService();
  DropCopyService(const DropCopyService&) = delete;
  DropCopyService& operator=(const DropCopyService&) = delete;

  bool Start(const std::vector<std::wstring>& paths, const std::vector<uint64_t>& ids,
             const std::wstring& root);
  int Pending() const;
  // 返回值表示条目是否发生变化。关闭后无法再接收新任务。
  bool Drain(std::vector<Item>& items, const std::wstring& root, std::vector<std::wstring>* failed = nullptr);
  bool Finish(ULONGLONG deadline, std::vector<Item>& items, const std::wstring& root);
#ifdef MF_WITH_PROBES
  void OnProgressForTest(std::function<void(const std::atomic_bool&)> hook);
  void BeforePostForTest(std::function<void()> hook);
#endif

 private:
  std::shared_ptr<CopySink> Stop(ULONGLONG deadline);
  std::shared_ptr<CopySink> sink_;
  std::vector<std::thread> workers_;
};

}  // namespace mf::b5
