/* Program girişi: komut satırı, simülasyonun kurulumu, iş parçacıklarının
   başlatılması/toplanması ve ölçüm özetinin yazdırılması. */
#include "sim.h"
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Ölçüm sunumunda nanosaniyeyi milisaniyeye çevirir. */
static double ms(uint64_t ns) {
    return (double)ns / NS_PER_MS;
}

/* İşçiler toplandıktan sonra kilitsiz okunabilen sayaçları karşılaştırır.
   Her tampon için PUT − GET = size ve 0 ≤ size ≤ capacity olmalıdır. */
static bool summary(const Simulation *s) {
    uint64_t gets = 0, puts = 0, terminal = 0, residence = 0;
    uint64_t buffered_puts = 0, buffered_gets = 0;
    uint64_t ns[WAIT_COUNT] = {0}, counts[WAIT_COUNT] = {0};
    bool valid = true;
    for (int i = 0; i < s->cfg.count; ++i) {
        const Worker *w = &s->workers[i];
        const WorkerSpec *spec = &s->cfg.worker[i];
        gets += w->gets;
        puts += w->puts;
        residence += w->residence;
        if (spec->out < 0) {
            terminal += w->gets;
        }
        for (int j = EMPTY; j < WAIT_COUNT; ++j) {
            ns[j] += w->blocked[j];
            counts[j] += w->waits[j];
        }
        printf("THREAD %s gets=%" PRIu64 " puts=%" PRIu64 " empty_ms=%.3f full_ms=%.3f lock_ms=%.3f blocked_ms=%.3f in_flight=%" PRIu64 "\n",
               spec->id, w->gets, w->puts, ms(w->blocked[EMPTY]), ms(w->blocked[FULL]), ms(w->blocked[LOCK]),
               ms(w->blocked[EMPTY] + w->blocked[FULL] + w->blocked[LOCK]), w->in_flight);
        // Normal bitişte hiçbir işçi bekleme durumunda kalmamalı; dönüştürücüde GET = PUT + elde kalan öğe olmalıdır.
        if (w->wait != READY || (spec->in >= 0 && spec->out >= 0 && w->puts + w->in_flight != w->gets)) {
            valid = false;
        }
    }
    for (int i = 0; i < BUFFER_N; ++i) {
        const Buffer *b = &s->buffers[i];
        if (!b->capacity) {
            continue;
        }
        buffered_puts += b->puts;
        buffered_gets += b->gets;
        printf("BUFFER %c capacity=%d size=%d puts=%" PRIu64 " gets=%" PRIu64 "\n",
               'A' + i, b->capacity, b->size, b->puts, b->gets);
        // Tampon değişmezleri: 0 ≤ size ≤ capacity ve PUT − GET = size; hiçbir mutex sahipli kalmamalı.
        if (b->size < 0 || b->size > b->capacity || b->puts < b->gets ||
            b->puts - b->gets != (uint64_t)b->size || s->owner[i] != NO_RESOURCE) {
            valid = false;
        }
    }
    // Çapraz sayaç denetimi: işçilerin toplamı tamponların toplamına eşit olmalıdır.
    valid = valid && gets == buffered_gets && puts == buffered_puts;
    // Ölçüm özeti: verim, bekleme, bloke süreleri ve kilitlenme sayıları tek satırda yazdırılır.
    uint64_t blocker = ns[EMPTY] + ns[FULL] + ns[LOCK];
    uint64_t episodes = counts[EMPTY] + counts[FULL] + counts[LOCK];
    double elapsed = s->elapsed;
    printf("SUMMARY duration_s=%.6f gets=%" PRIu64 " puts=%" PRIu64 " terminal_gets=%" PRIu64
           " throughput=%.3f terminal_throughput=%.3f wait_events=%" PRIu64 " avg_wait_ms=%.3f"
           " avg_residence_ms=%.3f blocked_ms=%.3f empty_ms=%.3f full_ms=%.3f lock_ms=%.3f"
           " deadlocks=%u logical_deadlocks=%u deadlocks_per_min=%.4f cpu_s=%.6f cpu_pct=%.3f invariants=%s\n",
           elapsed, gets, puts, terminal, (double)gets / elapsed, (double)terminal / elapsed,
           episodes, episodes ? ms(blocker) / (double)episodes : 0.0, gets ? ms(residence) / (double)gets : 0.0,
           ms(blocker), ms(ns[EMPTY]), ms(ns[FULL]), ms(ns[LOCK]), s->deadlocks, s->logical_deadlocks,
           s->deadlocks * 60.0 / elapsed, s->cpu_seconds, 100.0 * s->cpu_seconds / elapsed, valid ? "OK" : "FAIL");
    return valid;
}

/* Tamponu kısmi hata halinde de temizler; capacity yalnız başarıda atanır. */
static bool init_buffer(Buffer *b, int capacity) {
    // Dairesel kuyruğun belleği ayrılır.
    Item *data = calloc((size_t)capacity, sizeof(*data));
    if (!data) {
        return false;
    }
    if (pthread_mutex_init(&b->lock, NULL)) {
        goto free_data;
    }
    if (pthread_cond_init(&b->not_full, NULL)) {
        goto destroy_lock;
    }
    if (pthread_cond_init(&b->not_empty, NULL)) {
        goto destroy_full;
    }
    b->data = data;
    b->capacity = capacity;
    return true;
destroy_full:
    pthread_cond_destroy(&b->not_full);
destroy_lock:
    pthread_mutex_destroy(&b->lock);
free_data:
    free(data);
    return false;
}

/* Stop yayımlandıktan sonra tampon kilidiyle her koşulu uyandırır.
   Böylece koşulu kontrol edip uyumak üzere olan işçi yayını kaçırmaz. */
static void wake_buffers(Simulation *s) {
    for (int i = 0; i < BUFFER_N; ++i) {
        Buffer *b = &s->buffers[i];
        if (b->capacity) {
            pthread_mutex_lock(&b->lock);
            pthread_cond_broadcast(&b->not_full);
            pthread_cond_broadcast(&b->not_empty);
            pthread_mutex_unlock(&b->lock);
        }
    }
}

/* Süre ve erken durdurmayı aynı temizleme yoluna bağlar. İzleyici
   tamamlanınca hiçbir tampon kilidi tutulmadan pthread_join çağrılır. */
static int simulate(const Config *cfg, bool quiet, bool no_recovery) {
    Simulation s = {0};
    s.cfg = *cfg;
    s.quiet = quiet;
    s.no_recovery = no_recovery;
    atomic_init(&s.stop, false);
    atomic_init(&s.failed, false);
    atomic_init(&s.progress, 0);
    atomic_init(&s.sequence, 0);
    // result: çıkış kodu; made: başarıyla yaratılan işçi sayısı.
    int result = 3, made = 0;
    uint64_t cpu_start = 0;
    pthread_t thread[MAX_WORKERS];
    if (pthread_mutex_init(&s.graph_lock, NULL)) {
        goto sys_error;
    }
    if (pthread_mutex_init(&s.log_mutex, NULL)) {
        goto destroy_graph;
    }
    if (pthread_mutex_init(&s.start_lock, NULL)) {
        goto destroy_log;
    }
    if (pthread_cond_init(&s.start_cond, NULL)) {
        goto destroy_start;
    }
    clock_prepare();
    for (int i = 0; i < BUFFER_N; ++i) {
        s.owner[i] = NO_RESOURCE;
        if (cfg->capacity[i] && !init_buffer(&s.buffers[i], cfg->capacity[i])) {
            goto cleanup;
        }
    }
    for (; made < cfg->count; ++made) {
        Worker *w = &s.workers[made];
        w->sim = &s;
        w->index = made;
        w->resource = NO_RESOURCE;
        atomic_init(&w->retry, false);
        // Her işçi kendi iş parçacığında çalışır: girişi olmayan işçi üretici, diğerleri tüketicidir.
        int error = pthread_create(&thread[made], NULL, cfg->worker[made].in < 0 ? producer : consumer, w);
        if (error) {
            fprintf(stderr, "SYS pthread_create %s: %s\n", cfg->worker[made].id, strerror(error));
            break;
        }
    }
    // Başlangıç kapısı: tüm iş parçacıkları yaratıldıktan sonra aynı anda serbest bırakılır.
    pthread_mutex_lock(&s.start_lock);
    if (made == cfg->count) {
        cpu_start = cpu_ns();
        s.epoch = now_ns();
        s.deadline = s.epoch + (uint64_t)cfg->duration * NS_PER_S;
        s.started = true;
        trace(&s, "START seconds=%d workers=%d quiet=%d recovery=%d", cfg->duration, cfg->count, quiet, !no_recovery);
    } else {
        atomic_store(&s.stop, true);
    }
    pthread_cond_broadcast(&s.start_cond);
    pthread_mutex_unlock(&s.start_lock);
    if (s.started) {
        // Ana iş parçacığı, süre dolana veya kurtarmasız kilitlenmeye kadar izleme yapar.
        scan_until_stop(&s);
        atomic_store(&s.stop, true);
        s.elapsed = (double)(now_ns() - s.epoch) / NS_PER_S;
        s.cpu_seconds = (double)(cpu_ns() - cpu_start) / NS_PER_S;
        trace(&s, "STOP");
        // Koşul değişkenlerinde bekleyen işçiler uyandırılır ki sonlanabilsinler.
        wake_buffers(&s);
    }
    for (int i = 0; i < made; ++i) {
        // Tüm iş parçacıklarının bitmesi beklenir (hiçbir tampon kilidi tutulmadan).
        pthread_join(thread[i], NULL);
    }
    if (s.started) {
        bool valid = summary(&s);
        if (!atomic_load(&s.failed)) {
            // Çıkış kodu: 0 normal, 4 değişmez ihlali, 6 kurtarmasız kilitlenme.
            result = !valid ? 4 : no_recovery && (s.deadlocks || s.logical_deadlocks) ? DEADLOCK_EXIT : 0;
        }
    }
cleanup:
    for (int i = 0; i < BUFFER_N; ++i) {
        Buffer *b = &s.buffers[i];
        if (b->capacity) {
            pthread_cond_destroy(&b->not_empty);
            pthread_cond_destroy(&b->not_full);
            pthread_mutex_destroy(&b->lock);
            free(b->data);
        }
    }
    clock_finish();
    pthread_cond_destroy(&s.start_cond);
destroy_start:
    pthread_mutex_destroy(&s.start_lock);
destroy_log:
    pthread_mutex_destroy(&s.log_mutex);
destroy_graph:
    pthread_mutex_destroy(&s.graph_lock);
sys_error:
    if (result == 3) {
        fputs("SYS simülasyon çalışma hatası\n", stderr);
    }
    return result;
}

/* Bir yapılandırma yolu ve iki isteğe bağlı anahtar kabul eder. */
int main(int argc, char **argv) {
    bool quiet = false, no_recovery = false;
    const char *path = NULL;
    for (int i = 1; i < argc; ++i) {
        // Komut satırı: yapılandırma yolu ve isteğe bağlı --quiet / --no-recovery anahtarları.
        if (!strcmp(argv[i], "--quiet")) {
            quiet = true;
        } else if (!strcmp(argv[i], "--no-recovery")) {
            no_recovery = true;
        } else if (!path && argv[i][0] != '-') {
            path = argv[i];
        } else {
            path = NULL;
            break;
        }
    }
    if (!path) {
        fprintf(stderr, "Kullanım: %s [--quiet] [--no-recovery] configs/deney_1.cfg\n", argv[0]);
        return 2;
    }
    Config cfg;
    // Yapılandırma geçersizse çalışma başlamaz (çıkış kodu 2).
    if (config_read(path, &cfg)) {
        return 2;
    }
    // Çıktı tamponlanır; günlük yazımı işçileri yavaşlatmasın.
    static char output_buffer[32768];
    setvbuf(stdout, output_buffer, _IOFBF, sizeof(output_buffer));
    int result = simulate(&cfg, quiet, no_recovery);
    if (fflush(stdout) == EOF || ferror(stdout)) {
        fputs("SYS log yazma hatası\n", stderr);
        return 5;
    }
    return result;
}
