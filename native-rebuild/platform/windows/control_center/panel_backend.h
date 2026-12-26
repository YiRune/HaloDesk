#pragma once
#include "platform/windows/control_center/quick_panel_view.h"
#include <roapi.h>
#include <condition_variable>
#include <deque>
#include <functional>
#include <mutex>
#include <thread>

namespace lume::platform::windows::control_center {
// Only work requested by an open panel is queued. Never exchange COM pointers
// across apartments or put an owning pointer in a message to a recycled HWND.
class Backend : public std::enable_shared_from_this<Backend> {
    using Apply = std::function<void()>;
    using Query = std::function<Apply()>;
    struct Job { UINT_PTR generation; Target target; Query query; };
    std::mutex mutex_;
    std::condition_variable wake_;
    std::deque<Job> jobs_;
    std::deque<Apply> done_;
    std::thread worker_;
    UINT_PTR generation_ = 0;
    bool stopping_ = false;
    const UINT message_;
    void Run(HWND hwnd) {
        const auto apartment = RoInitialize(RO_INIT_MULTITHREADED);
        for (;;) {
            Job job;
            {
                std::unique_lock lock(mutex_);
                wake_.wait(lock, [&] { return stopping_ || !jobs_.empty(); });
                if (stopping_) break;
                job = std::move(jobs_.front());
                jobs_.pop_front();
            }
            try {
                auto apply = job.query();
                std::lock_guard lock(mutex_);
                if (!stopping_ && job.generation == generation_ && apply) {
                    done_.push_back(std::move(apply));
                    PostMessageW(hwnd, message_, generation_, 0);
                }
            } catch (...) { /* An unavailable device must not stop other queued reads. */ }
        }
        if (SUCCEEDED(apartment)) RoUninitialize();
    }
public:
    explicit Backend(UINT message) : message_(message) {}
    ~Backend() {
        {
            std::lock_guard lock(mutex_);
            stopping_ = true;
            jobs_.clear();
        }
        wake_.notify_one();
        if (worker_.joinable()) worker_.join();
    }
    void Begin() {
        std::lock_guard lock(mutex_);
        ++generation_;
        // A later surface supersedes pending reads. Preserve committed device changes.
        jobs_.erase(std::remove_if(jobs_.begin(), jobs_.end(),
            [](const Job& j) { return j.target.command == Command::Empty; }), jobs_.end());
        done_.clear();
    }
    void Queue(HWND hwnd, Target target, Query query) {
        std::lock_guard lock(mutex_);
        if (!worker_.joinable()) worker_ = std::thread([this, hwnd] { Run(hwnd); });
        if (target.IsSlider() && !jobs_.empty() && jobs_.back().generation == generation_ && jobs_.back().target == target)
            jobs_.pop_back();
        jobs_.push_back({generation_, target, std::move(query)});
        wake_.notify_one();
    }
    // Slow OS requests (pairing consent, connection and discovery) must not
    // block sliders, the STA, or shutdown. Store only a weak completion port.
    // Work may capture values only. The returned closure runs on the STA.
    void Async(HWND hwnd, Query query) {
        const auto weak = weak_from_this();
        const auto generation = generation_;
        auto task = std::make_unique<Apply>([weak, generation, hwnd, query = std::move(query)] {
            const auto apartment = RoInitialize(RO_INIT_MULTITHREADED);
            try {
                auto apply = query();
                if (auto self = weak.lock()) {
                    std::lock_guard lock(self->mutex_);
                    if (apply && !self->stopping_ && self->generation_ == generation) {
                        self->done_.push_back(std::move(apply));
                        PostMessageW(hwnd, self->message_, generation, 0);
                    }
                }
            } catch (...) {}
            if (SUCCEEDED(apartment)) RoUninitialize();
        });
        const auto callback = [](PTP_CALLBACK_INSTANCE, void* context) {
            std::unique_ptr<Apply> job(static_cast<Apply*>(context));
            (*job)();
        };
        if (TrySubmitThreadpoolCallback(callback, task.get(), nullptr)) task.release();
        else Queue(hwnd, {}, [job = std::move(*task)]() -> Apply { job(); return {}; });
    }
    void Dispatch(UINT_PTR generation) {
        for (;;) {
            Apply apply;
            {
                std::lock_guard lock(mutex_);
                if (generation != generation_ || done_.empty()) return;
                apply = std::move(done_.front());
                done_.pop_front();
            }
            apply();
        }
    }
};
}  // namespace lume::platform::windows::control_center
