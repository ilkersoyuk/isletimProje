#ifndef SIM_UTILS_H
#define SIM_UTILS_H

#include <stdint.h>
#include <time.h>

#define NS_PER_MS UINT64_C(1000000)
#define NS_PER_S UINT64_C(1000000000)
struct Simulation;
uint64_t now_ns(void);
uint64_t cpu_ns(void);
void sleep_ms(unsigned ms);
void clock_prepare(void);
void clock_finish(void);
struct timespec realtime_after(unsigned ms);
void trace(struct Simulation *s, const char *fmt, ...);

#endif
