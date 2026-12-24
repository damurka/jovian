#ifndef THEMISTO_ISO_TIME_HPP
#define THEMISTO_ISO_TIME_HPP

#include <chrono>
#include <cstdio>
#include <string>

namespace themisto
{
    // "2026-01-31T12:00:00.000000Z" (by hand: std::format's chrono support is not in every libc++ we build with)
    inline std::string isoTime(std::chrono::system_clock::time_point time)
    {
        using namespace std::chrono;
        const auto day = floor<days>(time);
        const year_month_day date{ day };
        const hh_mm_ss clock{ floor<microseconds>(time - day) };
        char text[40];
        std::snprintf(text, sizeof(text), "%04d-%02u-%02uT%02d:%02d:%02d.%06dZ", int(date.year()), unsigned(date.month()), unsigned(date.day()),
                      int(clock.hours().count()), int(clock.minutes().count()), int(clock.seconds().count()), int(clock.subseconds().count()));
        return text;
    }
}

#endif
