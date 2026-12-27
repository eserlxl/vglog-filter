#pragma once

#include <condition_variable>
#include <future>
#include <mutex>
#include <queue>
#include <thread>
#include <utility>
#include <vector>

class ThreadPool {
public:
  explicit ThreadPool(size_t threads);
  ~ThreadPool();

  auto enqueue(auto f) {
    std::packaged_task task(std::move(f));
    auto result = task.get_future();
    {
      std::lock_guard lock(queue_mutex);
      tasks.emplace(std::move(task));
    }
    condition.notify_one();
    return result;
  }

private:
  std::vector<std::thread> workers;
  std::queue<std::packaged_task<void()>> tasks;

  std::mutex queue_mutex;
  std::condition_variable condition;
  bool stop;
};

inline ThreadPool::ThreadPool(size_t threads) : stop(false) {
  try {
    for (size_t i = 0; i < threads; ++i)
      workers.emplace_back([this] {
        for (;;) {
          std::packaged_task<void()> task;
          {
            std::unique_lock<std::mutex> lock(this->queue_mutex);
            this->condition.wait(lock, [this] { return this->stop || !this->tasks.empty(); });
            if (this->tasks.empty())
              return;
            task = std::move(this->tasks.front());
            this->tasks.pop();
          }
          task();
        }
      });
  } catch (...) {
    // The system allows no more threads or memory: the threads that run do all of the work.
    if (workers.empty())
      throw;
  }
}

inline ThreadPool::~ThreadPool() {
  {
    std::lock_guard lock(queue_mutex);
    stop = true;
  }
  condition.notify_all();
  for (std::thread& worker : workers)
    worker.join();
}
