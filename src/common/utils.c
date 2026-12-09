/* Platforma özgü yardımcılar: monoton saat, uyku, CPU süresi ve satırları karışmayan günlük. */
#include "../sim.h"
#include <inttypes.h>
#include <stdarg.h>
#include <stdio.h>
#ifdef _WIN32
#include <windows.h>
#include <mmsystem.h>
static LARGE_INTEGER rate;
static bool timer_changed;
/* Zamanlayıcıyı işçiler başlamadan önce hazırlar; kilit gerekmez. */
void clock_prepare(void) {
    QueryPerformanceFrequency(&rate);
    timer_changed = timeBeginPeriod(1) == TIMERR_NOERROR;
}
/* Son işçi toplandıktan sonra işletim sistemi zamanlayıcısını geri yükler. */
void clock_finish(void) { if (timer_changed) timeEndPeriod(1); }
/* Süre ölçümlerinde duvar saati sıçramalarından etkilenmeyen saati okur. */
uint64_t now_ns(void) {
    LARGE_INTEGER n;
    QueryPerformanceCounter(&n);
    uint64_t ticks = (uint64_t)n.QuadPart, hz = (uint64_t)rate.QuadPart;
    // Taşmayı önlemek için tam ve kalan kısım ayrı ayrı nanosaniyeye çevrilir.
    return ticks / hz * NS_PER_S + ticks % hz * NS_PER_S / hz;
}
/* İşçiyi ms milisaniye uyutur; kendi başına kilit almaz. */
void sleep_ms(unsigned ms) { Sleep(ms); }
/* Süreçteki tüm iş parçacıklarının toplam işlemci zamanını döndürür. */
uint64_t cpu_ns(void) {
    FILETIME creation, exit, kernel, user;
    if (!GetProcessTimes(GetCurrentProcess(), &creation, &exit, &kernel, &user)) {
        return 0;
    }
    uint64_t k = ((uint64_t)kernel.dwHighDateTime << 32) | kernel.dwLowDateTime;
    uint64_t u = ((uint64_t)user.dwHighDateTime << 32) | user.dwLowDateTime;
    return (k + u) * 100;
}
#else
#include <errno.h>
#include <time.h>
/* Zamanlayıcıyı işçiler başlamadan önce hazırlar; kilit gerekmez. */
void clock_prepare(void) {}
/* Son işçi toplandıktan sonra işletim sistemi zamanlayıcısını geri yükler. */
void clock_finish(void) {}
/* Süre ölçümlerinde duvar saati sıçramalarından etkilenmeyen saati okur. */
uint64_t now_ns(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (uint64_t)t.tv_sec * NS_PER_S + (uint64_t)t.tv_nsec;
}
/* İşçiyi ms milisaniye uyutur; kendi başına kilit almaz. */
void sleep_ms(unsigned ms) {
    // nanosleep ile ms bekle; sinyal yarıda keserse kalan süre beklenir.
    struct timespec t = { ms / 1000, (long)(ms % 1000) * 1000000L };
    while (nanosleep(&t, &t) == -1 && errno == EINTR) { /* Sinyal sonrası kalanı bekle. */ }
}
/* Uykuyu dışarıda bırakarak sürecin toplam işlemci zamanını ölçer. */
uint64_t cpu_ns(void) {
    struct timespec t;
    if (clock_gettime(CLOCK_PROCESS_CPUTIME_ID, &t)) {
        return 0;
    }
    return (uint64_t)t.tv_sec * NS_PER_S + (uint64_t)t.tv_nsec;
}
#endif

/* pthread_mutex_timedlock mutlak duvar saati son tarihi ister. */
struct timespec realtime_after(unsigned ms) {
    struct timespec t;
    // Şimdiki duvar saati alınır ve ms eklenerek mutlak son tarih hesaplanır.
    timespec_get(&t, TIME_UTC);
    uint64_t ns = (uint64_t)t.tv_nsec + (uint64_t)ms * NS_PER_MS;
    t.tv_sec += (time_t)(ns / NS_PER_S);
    t.tv_nsec = (long)(ns % NS_PER_S);
    return t;
}

/* Satırları birbirine karıştırmaz; graph_lock içeriden alınmaz. */
void trace(Simulation *s, const char *fmt, ...) {
    // Günlük kilidi: farklı iş parçacıklarının satırları birbirine karışmaz.
    pthread_mutex_lock(&s->log_mutex);
    uint64_t t = (now_ns() - s->epoch) / UINT64_C(1000);
    // Zaman damgası, simülasyon başlangıcından itibaren geçen süredir.
    printf("[%6" PRIu64 ".%03" PRIu64 " ms] ", t / 1000, t % 1000);
    va_list ap;
    va_start(ap, fmt);
    vprintf(fmt, ap);
    va_end(ap);
    putchar('\n');
    pthread_mutex_unlock(&s->log_mutex);
}
