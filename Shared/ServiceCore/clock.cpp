#include "clock.hpp"
#include <cmath>
#include <cstdio>
#include <time.h>

namespace xsime::service {
namespace {
/// Days since 1970-01-01 of a date in the Gregorian calendar, and back.
std::int64_t DaysOf(std::int64_t year, int month, int day) {
    year -= month <= 2 ? 1 : 0;
    const std::int64_t era = (year >= 0 ? year : year - 399) / 400;
    const std::int64_t of_era = year - era * 400;
    const std::int64_t of_year = (153 * (month + (month > 2 ? -3 : 9)) + 2) / 5 + day - 1;
    return era * 146097 + of_era * 365 + of_era / 4 - of_era / 100 + of_year - 719468;
}

struct Date {
    std::int64_t year;
    int month, day;
};

Date DateOf(std::int64_t days) {
    days += 719468;
    const std::int64_t era = (days >= 0 ? days : days - 146096) / 146097;
    const std::int64_t of_era = days - era * 146097;
    const std::int64_t year_of_era = (of_era - of_era / 1460 + of_era / 36524 - of_era / 146096) / 365;
    const std::int64_t of_year = of_era - (365 * year_of_era + year_of_era / 4 - year_of_era / 100);
    const std::int64_t part = (5 * of_year + 2) / 153;
    const int month = static_cast<int>(part < 10 ? part + 3 : part - 9);
    return {year_of_era + era * 400 + (month <= 2 ? 1 : 0), month, static_cast<int>(of_year - (153 * part + 2) / 5 + 1)};
}
} // namespace

WallTime Now() { return std::chrono::duration<double>(std::chrono::system_clock::now().time_since_epoch()).count(); }

Instant ContinuousClock::now() {
#if defined(__linux__)
    // steady_clock stands still here while the machine is asleep.
    timespec time{};
    if (clock_gettime(CLOCK_BOOTTIME, &time) == 0)
        return Instant(std::chrono::seconds(time.tv_sec) + std::chrono::nanoseconds(time.tv_nsec));
#endif
    return Instant(std::chrono::duration_cast<duration>(std::chrono::steady_clock::now().time_since_epoch()));
}

std::optional<WallTime> ParseTime(std::string_view text) {
    std::size_t offset = 0;
    const auto digits = [&](int count, int& value) {
        value = 0;
        for (int index = 0; index < count; ++index, ++offset) {
            if (offset >= text.size() || text[offset] < '0' || text[offset] > '9') return false;
            value = value * 10 + (text[offset] - '0');
        }
        return true;
    };
    const auto mark = [&](char expected) {
        if (offset >= text.size() || text[offset] != expected) return false;
        ++offset;
        return true;
    };
    int year = 0, month = 0, day = 0, hour = 0, minute = 0, second = 0;
    if (!digits(4, year) || !mark('-') || !digits(2, month) || !mark('-') || !digits(2, day) || !mark('T')) return std::nullopt;
    if (!digits(2, hour) || !mark(':') || !digits(2, minute) || !mark(':') || !digits(2, second)) return std::nullopt;
    static constexpr int kDays[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    if (month < 1 || month > 12 || day < 1 || hour > 23 || minute > 59 || second > 59) return std::nullopt;
    const bool is_leap = year % 4 == 0 && (year % 100 != 0 || year % 400 == 0);
    if (day > kDays[month - 1] + (month == 2 && is_leap ? 1 : 0)) return std::nullopt;
    double fraction = 0;
    if (mark('.')) {
        double unit = 0.1;
        const std::size_t start = offset;
        for (; offset < text.size() && text[offset] >= '0' && text[offset] <= '9'; ++offset, unit /= 10) fraction += unit * (text[offset] - '0');
        if (offset == start) return std::nullopt;
    }
    int away = 0;
    if (!mark('Z')) {
        const bool is_ahead = offset < text.size() && text[offset] == '+';
        if (!is_ahead && !(offset < text.size() && text[offset] == '-')) return std::nullopt;
        ++offset;
        int hours = 0, minutes = 0;
        if (!digits(2, hours) || !mark(':') || !digits(2, minutes) || hours > 23 || minutes > 59) return std::nullopt;
        away = (hours * 60 + minutes) * (is_ahead ? 60 : -60);
    }
    if (offset != text.size()) return std::nullopt;
    return static_cast<double>(DaysOf(year, month, day) * 86400 + hour * 3600 + minute * 60 + second - away) + fraction;
}

std::string FormatTime(WallTime time) {
    const auto milliseconds = static_cast<std::int64_t>(std::llround(time * 1000));
    const std::int64_t of_day = (milliseconds % 86'400'000 + 86'400'000) % 86'400'000;
    const Date date = DateOf((milliseconds - of_day) / 86'400'000);
    char text[48];
    std::snprintf(text, sizeof text, "%04lld-%02d-%02dT%02d:%02d:%02d.%03dZ", static_cast<long long>(date.year), date.month, date.day,
                  static_cast<int>(of_day / 3'600'000), static_cast<int>(of_day / 60'000 % 60), static_cast<int>(of_day / 1000 % 60), static_cast<int>(of_day % 1000));
    return text;
}

int SystemZone(WallTime time) {
    const auto moment = static_cast<time_t>(time);
    tm local{};
#ifdef _WIN32
    if (localtime_s(&local, &moment) != 0) return 0;
#else
    if (localtime_r(&moment, &local) == nullptr) return 0;
#endif
    const std::int64_t there = DaysOf(local.tm_year + 1900LL, local.tm_mon + 1, local.tm_mday) * 86'400 + local.tm_hour * 3600 + local.tm_min * 60 + local.tm_sec;
    return static_cast<int>(there - static_cast<std::int64_t>(moment));
}

LocalTime In(const TimeZone& zone, WallTime time) {
    const std::int64_t there = static_cast<std::int64_t>(std::floor(time)) + zone(time);
    const std::int64_t days = there >= 0 ? there / 86'400 : (there - 86'399) / 86'400;
    const int second = static_cast<int>(there - days * 86'400);
    const Date date = DateOf(days);
    return {static_cast<int>(date.year), date.month, date.day, second / 3600, second / 60 % 60, days};
}

} // namespace xsime::service
