/* Platforma özgü yardımcıların arayüzü: saat, uyku, CPU süresi ve günlük. */
#ifndef SIM_UTILS_H
#define SIM_UTILS_H

#include <stdint.h>
#include <time.h>

// Birim dönüşüm sabitleri.
#define NS_PER_MS UINT64_C(1000000)
#define NS_PER_S UINT64_C(1000000000)
struct Simulation;
// Monoton saat (ns); süre ölçümleri için.
uint64_t now_ns(void);
// Sürecin toplam işlemci süresi (ns).
uint64_t cpu_ns(void);
// Çağıran iş parçacığını ms milisaniye uyutur.
void sleep_ms(unsigned ms);
// Zamanlayıcıyı işçiler başlamadan önce hazırlar.
void clock_prepare(void);
// clock_prepare'in yaptığı ayarı geri alır.
void clock_finish(void);
// Şu andan ms sonrasını mutlak duvar saati olarak verir (timedlock için).
struct timespec realtime_after(unsigned ms);
// Zaman damgalı tek satır günlük yazar; iş parçacığı güvenlidir.
void trace(struct Simulation *s, const char *fmt, ...);

#endif
