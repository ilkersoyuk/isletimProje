/* Kilitlenme izleyicisi. Bekleme grafiğinde (işçi → kilidin sahibi olan işçi)
   çevrim arar; ayrıca boş/dolu beklemesinden bir daha çıkamayacak işçileri
   (mantıksal kilitlenme) tespit eder. */
#include "sim.h"
#include <inttypes.h>
#include <stdio.h>
#include <string.h>

/* Yalnız graph_lock altında, mutex'i bekleyen işçiden bilinen sahibine kenar. */
static int successor(const Simulation *s, int i) {
    const Worker *w = &s->workers[i];
    // Kenar: kilit bekleyen işçi → o kilidin sahibi. Boş/dolu koşul beklemesi kilit çekişmesi olmadığı için kenar üretmez.
    return w->wait == LOCK ? s->owner[w->resource] : NO_RESOURCE;
}

/* graph_lock altında gerçek bir çevrimi arar. Geri çekilmekte olan bir
   üyenin çevrimi tekrar sayılmaz. En yüksek indeksli üye kurban seçilir. */
static int cycle(const Simulation *s, int chain[MAX_WORKERS], int *length) {
    // done: zaten incelenmiş düğümler; aynı yol tekrar gezilmez.
    bool done[MAX_WORKERS] = {false};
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

/* graph_lock altında çağrılır. Boş/dolu beklemesinden bir daha çıkamayacak işçileri bulur:
   boş tamponu bekleyeni ancak o tampona yazan, dolu tamponu bekleyeni ancak oradan okuyan
   bir işçi uyandırabilir. İlerleyebilecek uyandırıcısı olanlar kümeden çıkarılır; kalanlar
   sistemin geri kalanı çalışsa bile ilerleyemez (kısmi veya tam mantıksal kilitlenme). */
static int find_stuck(const Simulation *s, bool stuck[MAX_WORKERS]) {
    for (int i = 0; i < MAX_WORKERS; ++i) {
        stuck[i] = i < s->cfg.count && (s->workers[i].wait == EMPTY || s->workers[i].wait == FULL);
    }
    bool changed = true;
    while (changed) {
        changed = false;
        for (int i = 0; i < s->cfg.count; ++i) {
            for (int j = 0; stuck[i] && j < s->cfg.count; ++j) {
                const Worker *w = &s->workers[i];
                int link = w->wait == EMPTY ? s->cfg.worker[j].out : s->cfg.worker[j].in;
                if (!stuck[j] && link == w->resource) {
                    stuck[i] = false;
                    changed = true;
                }
            }
        }
    }
    int count = 0;
    for (int i = 0; i < s->cfg.count; ++i) {
        count += stuck[i];
    }
    return count;
}

/* graph_lock altında çağrılır. Bloke işçileri beklediği tamponla listeler ve her
   tamponun mutex'ini kaç işçinin beklediğini (kaynak çekişmesi) sayar. */
static void snapshot(const Simulation *s, char *blocked, size_t blocked_size,
                     char *contention, size_t contention_size) {
    static const char *const kind[] = { "", "bos", "dolu", "kilit" };
    int waiters[BUFFER_N] = {0};
    size_t used = 0;
    blocked[0] = contention[0] = '\0';
    for (int i = 0; i < s->cfg.count; ++i) {
        const Worker *w = &s->workers[i];
        if (w->wait == READY) {
            continue;
        }
        if (w->wait == LOCK) {
            ++waiters[w->resource];
        }
        used += (size_t)snprintf(blocked + used, blocked_size - used, " %s(%s %c)",
                                 s->cfg.worker[i].id, kind[w->wait], 'A' + w->resource);
    }
    used = 0;
    for (int r = 0; r < BUFFER_N; ++r) {
        if (waiters[r]) {
            used += (size_t)snprintf(contention + used, contention_size - used, " %c=%d", 'A' + r, waiters[r]);
        }
    }
}

/* Ana iş parçacığı yalnız izleme yapar. Grafiğin kilidi disk yazımı veya
   uyutma sırasında tutulmaz. Döngü, kurban tetiklenene kadar kilitlidir. */
void scan_until_stop(Simulation *s) {
    uint64_t idle_since = 0;
    bool announced = false;
    bool last_stuck[MAX_WORKERS] = {false};
    while (active(s)) {
        int chain[MAX_WORKERS], length = 0;
        bool stuck[MAX_WORKERS];
        // Grafiğin anlık görüntüsü kilit altında alınır; günlük yazarken kilit tutulmaz.
        pthread_mutex_lock(&s->graph_lock);
        int victim = cycle(s, chain, &length);
        int stuck_count = find_stuck(s, stuck);
        uint64_t progress = atomic_load_explicit(&s->progress, memory_order_relaxed);
        // Raporlanacak durum kilit altında metne kopyalanır; yazım kilit bırakıldıktan sonra yapılır.
        char blocked[MAX_WORKERS * 24], contention[BUFFER_N * 8];
        int wanted[MAX_WORKERS];
        snapshot(s, blocked, sizeof(blocked), contention, sizeof(contention));
        for (int i = 0; victim >= 0 && i < length; ++i) {
            wanted[i] = s->workers[chain[i]].resource;
        }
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
            // Döngüsel bekleme: her üyenin elindeki tampon, önceki üyenin beklediği tampondur.
            for (int i = 0; i < length; ++i) {
                trace(s, "WAITFOR %s holds=%c wants=%c owner=%s", s->cfg.worker[chain[i]].id,
                      'A' + wanted[(i + length - 1) % length], 'A' + wanted[i],
                      s->cfg.worker[chain[(i + 1) % length]].id);
            }
            trace(s, "BLOCKED%s", blocked);
            trace(s, "CONTENTION%s", contention);
            // Kurtarmasız kip: ilk tespitte döngüden çıkılır.
            if (s->no_recovery) {
                break;
            }
            // Kurtarma: kurban kilidini bırakıp yeniden denesin diye istek bayrağı konur.
            atomic_store(&s->workers[victim].retry, true);
        }
        uint64_t now = now_ns();
        // Takılı işçi kümesi yoksa veya değiştiyse süre yeniden başlar.
        if (!stuck_count) {
            idle_since = 0;
            announced = false;
        } else if (!idle_since || memcmp(stuck, last_stuck, sizeof(stuck))) {
            idle_since = now;
            announced = false;
        } else if (!announced && now - idle_since >= LOGICAL_IDLE_MS * NS_PER_MS) {
            // Aynı işçiler 2 sn boyunca uyandırılamaz durumda: mantıksal kilitlenme bildirilir.
            ++s->logical_deadlocks;
            announced = true;
            // Yalnız takılı işçiler ve bekledikleri tamponlar listelenir.
            char list[MAX_WORKERS * 24] = "";
            size_t used = 0;
            for (int i = 0; i < s->cfg.count; ++i) {
                if (stuck[i]) {
                    used += (size_t)snprintf(list + used, sizeof(list) - used, " %s", s->cfg.worker[i].id);
                }
            }
            trace(s, "LOGICAL_DEADLOCK stuck=%d/%d idle_ms=%u operations=%" PRIu64,
                  stuck_count, s->cfg.count, LOGICAL_IDLE_MS, progress);
            trace(s, "STUCK%s", list);
            trace(s, "BLOCKED%s", blocked);
            if (s->no_recovery) {
                break;
            }
        }
        memcpy(last_stuck, stuck, sizeof(stuck));
        sleep_ms(MONITOR_MS);
    }
}
