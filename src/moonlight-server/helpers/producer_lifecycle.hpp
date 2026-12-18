#pragma once

#include <chrono>
#include <condition_variable>
#include <memory>
#include <mutex>

namespace wolf::core {

// A stable session ID must not be reused until its old producer threads have
// released their globally registered interpipe nodes.
class ProducerLifecycle : public std::enable_shared_from_this<ProducerLifecycle> {
  std::mutex mutex_;
  std::condition_variable changed_;
  unsigned active_ = 0;

public:
  std::shared_ptr<void> begin() {
    const auto self = shared_from_this();
    std::lock_guard lock(mutex_);
    ++active_;
    return std::shared_ptr<void>(nullptr, [self](void *) {
      std::lock_guard finished(self->mutex_);
      --self->active_;
      self->changed_.notify_all();
    });
  }

  bool wait_stopped(std::chrono::milliseconds timeout) {
    std::unique_lock lock(mutex_);
    return changed_.wait_for(lock, timeout, [this] { return active_ == 0; });
  }
};

} // namespace wolf::core
