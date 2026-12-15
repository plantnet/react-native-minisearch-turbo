#pragma once

#include <condition_variable>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <thread>

namespace minisearchturbo {

/**
 * One background thread running tasks in the order they were posted. The thread is detached and owns
 * the queue: stopping it lets the task in progress finish without making its owner wait for it.
 */
class Worker {
 public:
  Worker() : state_(std::make_shared<State>()) {
    std::thread([state = state_] { run(*state); }).detach();
  }

  ~Worker() { stop(); }

  Worker(const Worker&) = delete;
  Worker& operator=(const Worker&) = delete;

  void post(std::function<void()> task) {
    {
      std::lock_guard<std::mutex> lock(state_->mutex);
      if (state_->isStopped) {
        return;
      }
      state_->tasks.push_back(std::move(task));
    }
    state_->wakeUp.notify_one();
  }

  /** Drops the tasks not started yet */
  void stop() {
    {
      std::lock_guard<std::mutex> lock(state_->mutex);
      state_->isStopped = true;
      state_->tasks.clear();
    }
    state_->wakeUp.notify_one();
  }

 private:
  struct State {
    std::mutex mutex;
    std::condition_variable wakeUp;
    std::deque<std::function<void()>> tasks;
    bool isStopped = false;
  };

  std::shared_ptr<State> state_;

  static void run(State& state) {
    while (true) {
      std::function<void()> task;
      {
        std::unique_lock<std::mutex> lock(state.mutex);
        state.wakeUp.wait(lock, [&state] { return state.isStopped || !state.tasks.empty(); });
        if (state.isStopped) {
          return;
        }
        task = std::move(state.tasks.front());
        state.tasks.pop_front();
      }
      task();
    }
  }
};

} // namespace minisearchturbo
