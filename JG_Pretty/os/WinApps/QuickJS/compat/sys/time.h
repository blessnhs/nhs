#ifndef JG_QJS_SYS_TIME_H
#define JG_QJS_SYS_TIME_H
#include <time.h>
struct timeval { long long tv_sec; long tv_usec; };
int gettimeofday(struct timeval* tv, void* tz);
#endif
