#pragma once

#include <ctime>

#define BSP_TZ_ADELAIDE "ACST-9:30ACDT-10:30,M10.1.0/2,M4.1.0/3"

#if defined(ARDUINO)
#include <Arduino.h>

inline void bsp_time_begin(const char* tz = BSP_TZ_ADELAIDE) {
    configTzTime(tz, "pool.ntp.org", "time.nist.gov", "time.google.com");
}

inline bool bsp_time_valid(void) {
    struct tm timeinfo;
    if (!getLocalTime(&timeinfo, 0)) {
        return false;
    }
    return (timeinfo.tm_year + 1900) > 2020;
}

inline bool bsp_time_now(struct tm& out) {
    if (!getLocalTime(&out, 0)) {
        return false;
    }
    return (out.tm_year + 1900) > 2020;
}

#else

inline void bsp_time_begin(const char* tz = BSP_TZ_ADELAIDE) { (void)tz; }
inline bool bsp_time_valid(void) { return false; }
inline bool bsp_time_now(struct tm& out) { (void)out; return false; }

#endif
