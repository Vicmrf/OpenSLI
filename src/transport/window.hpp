#pragma once
#include <algorithm>
#include <cstdint>
#include <stdexcept>

namespace opensli {

inline constexpr uint32_t max_copies = 3;

// A slot is occupied from source submission until its destination fence
// AND pixel check have completed. Only then may we record over its commands.
template<class Start, class Forward, class Retire>
uint32_t copy_window(uint32_t limit, uint32_t count, Start start, Forward forward, Retire retire) {
    if (limit < 1 || limit > max_copies || !count) throw std::invalid_argument("invalid copy window");
    uint32_t started = 0, forwarded = 0, retired = 0, peak = 0;
    while (retired < count) {
        while (started < count && started - retired < limit) {
            start(started % limit, started);
            ++started;
            peak = std::max(peak, started - retired);
        }
        while (forwarded < started) {
            forward(forwarded % limit, forwarded);
            ++forwarded;
        }
        retire(retired % limit, retired);
        ++retired;
    }
    return peak;
}

} // namespace opensli
