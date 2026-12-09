/* Kilitlenme izleyicisi. Bekleme grafiğinde (işçi → kilidin sahibi olan işçi)
   çevrim arar; ayrıca tüm işçilerin boş/dolu beklemesinde ilerleme olmayan
   mantıksal kilitlenmeyi tespit eder. */
#include "sim.h"
#include <inttypes.h>
#include <stdio.h>

/* Yalnız graph_lock altında, mutex'i bekleyen işçiden bilinen sahibine kenar. */
static int successor(const Simulation *s, int i) {
    const Worker *w = &s->workers[i];
    // Kenar: kilit bekleyen işçi → o kilidin sahibi. Boş/dolu koşul beklemesi kilit çekişmesi olmadığı için kenar üretmez.
    return w->wait == LOCK ? s->owner[w->resource] : NO_RESOURCE;
}

/* graph_lock altında gerçek bir çevrimi arar. Geri çekilmekte olan bir
   üyenin çevrimi tekrar sayılmaz. En yüksek indeksli üye kurban seçilir. */
static int cycle(const Simulation *s, int chain[MAX_WORKERS], int *length, bool *all_blocked) {
    // done: zaten incelenmiş düğümler; aynı yol tekrar gezilmez.
    bool done[MAX_WORKERS] = {false};
    // Tüm işçiler boş/dolu koşulunda mı? (mantıksal kilitlenme adayı)
    *all_blocked = true;
    for (int i = 0; i < s->cfg.count; ++i) {
        Wait w = s->workers[i].wait;
        if (w != EMPTY && w != FULL) {
            *all_blocked = false;
        }
    }
    // Her işçiden başlayıp bekleme zincirini izle (her düğümün en fazla bir çıkan kenarı vardır).
    for (int root = 0; root < s->cfg.count; ++root) {
        int pos[MAX_WORKERS], path[MAX_WORKERS], len = 0;
        for (int i = 0; i < s->cfg.count; ++i) {
            pos[i] = -1;
        }
        int node = root;
        while (node >= 0 && !done[node] && pos[node] < 0) {
            pos[node] = len;
            path[len++] = node;
            // Zincir, kilidin sahibine doğru ilerletilir.
            node = successor(s, node);
        }
        // Yolda daha önce görülen düğüme dönüldü: bu bir çevrim, yani gerçek kilitlenme.
        if (node >= 0 && !done[node] && pos[node] >= 0) {
            bool pending = false;
            int victim = node;
            *length = 0;
            for (int k = pos[node]; k < len; ++k) {
                int member = path[k];
                chain[(*length)++] = member;
                pending |= atomic_load(&s->workers[member].retry);
                // Kurban: çevrimdeki en yüksek indeksli işçi.
                if (member > victim) {
                    victim = member;
                }
            }
            // Çevrimden bir üye zaten geri çekiliyorsa aynı çevrim yeniden sayılmaz.
            if (!pending) {
                return victim;
            }
        }
        for (int i = 0; i < len; ++i) {
            done[path[i]] = true;
        }
    }
    return NO_RESOURCE;
}

/* Ana iş parçacığı yalnız izleme yapar. Grafiğin kilidi disk yazımı veya
   uyutma sırasında tutulmaz. Döngü, kurban tetiklenene kadar kilitlidir. */
void scan_until_stop(Simulation *s) {
    uint64_t previous = 0, idle_since = 0;
    bool announced = false;
    while (active(s)) {
        int chain[MAX_WORKERS], length = 0;
        bool all_blocked;
        // Grafiğin anlık görüntüsü kilit altında alınır; günlük yazarken kilit tutulmaz.
        pthread_mutex_lock(&s->graph_lock);
        int victim = cycle(s, chain, &length, &all_blocked);
        uint64_t progress = atomic_load_explicit(&s->progress, memory_order_relaxed);
        pthread_mutex_unlock(&s->graph_lock);
        // Çevrim bulundu: kullanıcıya gösterilir ve sayaç artırılır.
        if (victim >= 0) {
            char label[(MAX_WORKERS + 1) * 20] = "";
            size_t used = 0;
            for (int i = 0; i <= length; ++i) {
                used += (size_t)snprintf(label + used, sizeof(label) - used, "%s%s",
                    i ? " -> " : "", s->cfg.worker[chain[i % length]].id);
            }
            ++s->deadlocks;
            trace(s, "DEADLOCK %s", label);
            // Kurtarmasız kip: ilk tespitte döngüden çıkılır.
            if (s->no_recovery) {
                break;
            }
            // Kurtarma: kurban kilidini bırakıp yeniden denesin diye istek bayrağı konur.
            atomic_store(&s->workers[victim].retry, true);
        }
        uint64_t now = now_ns();
        // İlerleme var veya bazı işçiler çalışıyor: boşta sayacı sıfırlanır.
        if (!all_blocked || progress != previous) {
            idle_since = 0;
            announced = false;
        } else if (!idle_since) {
            idle_since = now;
        } else if (!announced && now - idle_since >= LOGICAL_IDLE_MS * NS_PER_MS) {
            // Tüm işçiler 2 sn boyunca hiç GET/PUT yapmadan bloke: mantıksal kilitlenme bildirilir.
            ++s->logical_deadlocks;
            announced = true;
            trace(s, "LOGICAL_DEADLOCK all_workers_blocked idle_ms=%u operations=%" PRIu64,
                  LOGICAL_IDLE_MS, progress);
            if (s->no_recovery) {
                break;
            }
        }
        previous = progress;
        sleep_ms(MONITOR_MS);
    }
}
