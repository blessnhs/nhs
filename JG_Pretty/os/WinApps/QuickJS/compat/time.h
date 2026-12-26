#ifndef JG_QJS_TIME_H
#define JG_QJS_TIME_H
#include <stdint.h>
typedef long long time_t;
struct tm {
    int tm_sec, tm_min, tm_hour, tm_mday, tm_mon, tm_year, tm_wday, tm_yday, tm_isdst;
    long tm_gmtoff;
};
#define CLOCK_REALTIME  0
#define CLOCK_MONOTONIC 1
struct timespec { long long tv_sec; long tv_nsec; };
time_t time(time_t* t);
time_t mktime(struct tm* tm);
int clock_gettime(int clk, struct timespec* ts);
struct tm* localtime(const time_t* t);
struct tm* gmtime(const time_t* t);
struct tm* localtime_r(const time_t* t, struct tm* out);
struct tm* gmtime_r(const time_t* t, struct tm* out);
#endif
