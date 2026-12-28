#pragma once

#include <cstddef>

namespace lume::platform::windows::dock_sources {

// A tap or nested chord consists of downs followed by matching ups in
// reverse order. Keep the original count so a partially delivered action
// is never mistaken for an untouched shortcut and replayed.
template<class Event, std::size_t N, class Send>
unsigned SendShortcutBatch(Event (&events)[N], Send send) {
    static_assert(N == 2 || N == 4);
    constexpr unsigned count = static_cast<unsigned>(N);
    const unsigned sent = send(count, events);
    if (sent && sent < count) {
        const unsigned held = sent <= count / 2 ? sent : count - sent;
        // Try each outstanding up even if releasing the inner key fails.
        for (unsigned i = count - held; i < count; ++i) send(1u, events + i);
    }
    return sent;
}

}  // namespace lume::platform::windows::dock_sources
