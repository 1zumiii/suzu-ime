#pragma once

// 几个帮手线程，把一帧里互不相干的行分开画。没有活时睡着，不占处理器。
// 每一行怎么算与线程数无关，所以分几个线程画出来都一样。

#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <exception>
#include <mutex>
#include <thread>
#include <vector>

#if defined(__APPLE__)
#include <pthread/qos.h>
#endif

namespace suzu::render {

class Crew {
 public:
  explicit Crew(int helpers) {
#if defined(__APPLE__)
    rank_ = qos_class_self();
#endif
    for (int i = 0; i < helpers; ++i) {
      try {
        team_.emplace_back([this] { Wait(); });
      } catch (...) {  // 系统不给线程时少几个帮手，照样画得完
        break;
      }
    }
  }
  ~Crew() {
    {
      const std::lock_guard<std::mutex> hold(lock_);
      over_ = true;
    }
    wake_.notify_all();
    for (std::thread& t : team_) t.join();
  }
  Crew(const Crew&) = delete;
  Crew& operator=(const Crew&) = delete;

  // 把 [from, to) 分成几段交给大家，段的边界是 4 的倍数：低分辨率的一行只归一个线程写
  template <class Fn>
  void Run(int from, int to, const Fn& fn) {
    Work work;
    work.fn = [](const void* f, int a, int b) { (*static_cast<const Fn*>(f))(a, b); };
    work.data = &fn, work.to = to, work.next = from;
    work.step = std::max(4, (to - from) / (static_cast<int>(team_.size() + 1) * 4) / 4 * 4);
    {
      const std::lock_guard<std::mutex> hold(lock_);
      work_ = &work, ++round_;
    }
    wake_.notify_all();
    Do(work);
    std::unique_lock<std::mutex> hold(lock_);
    work_ = nullptr;
    idle_.wait(hold, [&] { return busy_ == 0; });
    if (work.failed) std::rethrow_exception(work.failed);
  }

 private:
  struct Work {
    void (*fn)(const void*, int, int) = nullptr;
    const void* data = nullptr;
    int to = 0, step = 4;
    std::atomic<int> next{0};
    std::exception_ptr failed;
  };
  void Do(Work& w) noexcept {
    for (;;) {
      int a = w.next.load(), b = 0;
      do {
        if (a >= w.to) return;
        b = std::min(w.to, a / 4 * 4 + w.step);
      } while (!w.next.compare_exchange_weak(a, b));
      try {
        w.fn(w.data, a, b);
      } catch (...) {
        const std::lock_guard<std::mutex> hold(lock_);
        if (!w.failed) w.failed = std::current_exception();
        w.next = w.to;
      }
    }
  }
  void Wait() noexcept {
#if defined(__APPLE__)
    if (rank_ != QOS_CLASS_UNSPECIFIED) pthread_set_qos_class_self_np(rank_, 0);
#endif
    uint64_t seen = 0;
    std::unique_lock<std::mutex> hold(lock_);
    for (;;) {
      wake_.wait(hold, [&] { return over_ || (work_ != nullptr && round_ != seen); });
      if (over_) return;
      seen = round_;
      Work& w = *work_;
      ++busy_;
      hold.unlock();
      Do(w);
      hold.lock();
      if (--busy_ == 0) idle_.notify_one();
    }
  }

#if defined(__APPLE__)
  qos_class_t rank_ = QOS_CLASS_UNSPECIFIED;  // 与叫它干活的线程同级，否则会被排到省电核上拖慢整帧
#endif
  std::mutex lock_;
  std::condition_variable wake_, idle_;
  std::vector<std::thread> team_;
  Work* work_ = nullptr;
  uint64_t round_ = 0;
  int busy_ = 0;
  bool over_ = false;
};

// 有帮手就分着画，没有就自己从头画到尾。行数太少时不值得叫人
template <class Fn>
inline void Rows(Crew* crew, int from, int to, const Fn& fn) {
  if (to <= from) return;
  if (crew == nullptr || to - from < 16) fn(from, to);
  else crew->Run(from, to, fn);
}

}  // namespace suzu::render
