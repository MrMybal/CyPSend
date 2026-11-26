#pragma once

/// @file WorkerThread.hpp
/// The thread type of the session workers: std::jthread wherever the standard library has it, and
/// a minimal equivalent (cooperative stop request, join on destruction) where it does not. The
/// libc++ of the Android NDK releases before r27, and of older Apple toolchains, ships without
/// std::jthread and std::stop_token.

#include <version>

#if defined(__cpp_lib_jthread) && __cpp_lib_jthread >= 201911L

#    include <stop_token>
#    include <thread>

namespace cypsend::detail {

using WorkerThread = std::jthread;
using StopToken = std::stop_token;

} // namespace cypsend::detail

#else

#    include <atomic>
#    include <memory>
#    include <thread>
#    include <utility>

namespace cypsend::detail {

class StopToken {
public:
    StopToken() = default;
    explicit StopToken(std::shared_ptr<std::atomic<bool>> flag) noexcept : flag_(std::move(flag)) {}

    [[nodiscard]] bool stop_requested() const noexcept {
        return flag_ && flag_->load(std::memory_order_acquire);
    }

private:
    std::shared_ptr<std::atomic<bool>> flag_;
};

/// The subset of std::jthread the library uses.
class WorkerThread {
public:
    using id = std::thread::id;

    WorkerThread() noexcept = default;

    template <class Fn>
    explicit WorkerThread(Fn &&fn)
        : flag_(std::make_shared<std::atomic<bool>>(false)),
          thread_([flag = flag_, fn = std::forward<Fn>(fn)]() mutable { fn(StopToken(std::move(flag))); }) {}

    WorkerThread(WorkerThread &&) noexcept = default;

    WorkerThread &operator=(WorkerThread &&other) noexcept {
        if (this != &other) {
            stopAndJoin();
            flag_ = std::move(other.flag_);
            thread_ = std::move(other.thread_);
        }
        return *this;
    }

    ~WorkerThread() { stopAndJoin(); }

    [[nodiscard]] bool joinable() const noexcept { return thread_.joinable(); }
    [[nodiscard]] id get_id() const noexcept { return thread_.get_id(); }

    bool request_stop() noexcept {
        if (!flag_) {
            return false;
        }
        return !flag_->exchange(true, std::memory_order_acq_rel);
    }

    void join() { thread_.join(); }
    void detach() { thread_.detach(); }

private:
    void stopAndJoin() noexcept {
        if (thread_.joinable()) {
            request_stop();
            thread_.join();
        }
    }

    std::shared_ptr<std::atomic<bool>> flag_;
    std::thread thread_;
};

} // namespace cypsend::detail

#endif
