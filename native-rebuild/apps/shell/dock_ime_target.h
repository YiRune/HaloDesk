#pragma once

#include <cstdint>

namespace lume::shell {

// Protected by the telemetry mutex. Only the ticket crosses the unlocked
// IME query, since the foreground may leave and return to the same window.
template<class Window>
class DockImeTarget {
public:
    struct Ticket {
        Window window{};
        std::uint64_t generation = 0;
    };

    bool Select(Window window, bool crossedOtherWindow = false) noexcept {
        if (!window || (window == current_.window && !crossedOtherWindow)) return false;
        current_.window = window;
        ++current_.generation;
        ready_ = false;
        return true;
    }

    Ticket Capture() const noexcept { return current_; }
    bool Ready() const noexcept { return ready_; }

    bool Publish(Ticket sampled, bool changed) noexcept {
        if (!sampled.window || sampled.window != current_.window ||
            sampled.generation != current_.generation || (ready_ && !changed)) return false;
        ready_ = true;
        return true;
    }

private:
    Ticket current_{};
    bool ready_ = false;
};

}  // namespace lume::shell
