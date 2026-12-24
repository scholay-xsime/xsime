#pragma once
#include <chrono>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>

namespace xsime::service {

/// A moment by the device's own clock, in seconds since 1970. That clock can be
/// wrong, and can be put right at any time.
using WallTime = double;
using WallClock = std::function<WallTime()>;

WallTime Now();

/// The seconds since 1970 as the protocols write them: never before that.
inline std::uint64_t Seconds(WallTime time) { return time > 0 ? static_cast<std::uint64_t>(time) : 0; }

/// Time that passes whatever anybody sets the clock to, also while the device sleeps.
struct ContinuousClock {
    using duration = std::chrono::nanoseconds;
    using rep = duration::rep;
    using period = duration::period;
    using time_point = std::chrono::time_point<ContinuousClock>;
    static constexpr bool is_steady = true;
    static time_point now();
};
using Instant = ContinuousClock::time_point;

inline ContinuousClock::duration Span(double seconds) {
    return std::chrono::duration_cast<ContinuousClock::duration>(std::chrono::duration<double>(seconds));
}

/// Reads and writes a time as ISO 8601 in UTC, as the service does. Fractions of a
/// second and other offsets are understood.
std::optional<WallTime> ParseTime(std::string_view text);
std::string FormatTime(WallTime time);

} // namespace xsime::service
