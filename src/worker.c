/* İşçilerin ortak yardımcıları: başlangıç kapısı ve süre sınırlı uyku. */
#include "sim.h"

/* Son tarih ilk çalışmadan önce kapı ile yayımlanır; stop ve failed atomiktir. */
bool active(const Simulation *s) {
    return !atomic_load(&s->stop) && !atomic_load(&s->failed) && now_ns() < s->deadline;
}

/* Yalnız start_lock alınır. İşçi yaratma hatasında da kapı açılır ve işçi çıkar. */
bool begin_work(Worker *w) {
    Simulation *s = w->sim;
    pthread_mutex_lock(&s->start_lock);
    // Koşul değişkeniyle bekle: ana iş parçacığı başlangıç kapısını açana kadar.
    while (!s->started && !atomic_load(&s->stop)) {
        pthread_cond_wait(&s->start_cond, &s->start_lock);
    }
    bool begun = s->started;
    pthread_mutex_unlock(&s->start_lock);
    return begun && active(s);
}

/* Milisaniye gecikmesini sınırlar; kapanışta uzun aralıkların tamamını beklemez. */
bool worker_delay(const Simulation *s, unsigned ms) {
    // Bitiş zamanı simülasyonun son tarihini aşamaz.
    uint64_t end = now_ns() + (uint64_t)ms * NS_PER_MS;
    if (end > s->deadline) {
        end = s->deadline;
    }
    uint64_t now;
    while (active(s) && (now = now_ns()) < end) {
        uint64_t left = (end - now + NS_PER_MS - 1) / NS_PER_MS;
        // Uyku dilimlere bölünür; durdurma isteği geç kalmadan fark edilir.
        sleep_ms(left > LOCK_SLICE_MS ? LOCK_SLICE_MS : (unsigned)left);
    }
    return active(s);
}
