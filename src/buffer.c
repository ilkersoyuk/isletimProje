/* Sınırlı (bounded) FIFO tamponlar, kilit alma/bırakma ve bekleme mantığı.
   Her tamponun kendi mutex'i ve iki koşul değişkeni (dolu değil / boş değil) vardır.
   Sahiplik ve bekleme bilgisi, kilitlenme izleyicisi için bekleme grafiğine yazılır. */
#include "sim.h"
#include <errno.h>
#include <inttypes.h>

/* Durum ve beklenen kaynak grafiğe birlikte yazılır. Sayaçları yalnız
   ilgili işçi değiştirir. Çağıran bir tampon kilidi tutuyor olabilir. */
void waiting(Worker *w, Wait reason, int resource) {
    static const char *const names[] = { "ready", "wait_empty", "wait_full", "wait_lock" };
    // Durum değişmediyse hiçbir şey yapma (gereksiz kilit ve günlük önlenir).
    if (w->wait == reason && w->resource == resource) {
        return;
    }
    Simulation *s = w->sim;
    // Biten bekleme diliminin süresi işçinin bloke sayacına eklenir.
    uint64_t now = now_ns();
    if (w->wait != READY) {
        w->blocked[w->wait] += now - w->wait_start;
    }
    // Bekleme durumu grafiğe kilit altında yazılır; izleyici tutarlı bir görüntü okur.
    pthread_mutex_lock(&s->graph_lock);
    w->wait = reason;
    w->resource = resource;
    pthread_mutex_unlock(&s->graph_lock);
    w->wait_start = now;
    if (reason != READY) {
        ++w->waits[reason];
        if (!s->quiet) {
            trace(s, "%s %s %c", names[reason], s->cfg.worker[w->index].id, 'A' + resource);
        }
    }
}

/* Gerçek mutex alındıktan sonra sahipliği duyurur. FIFO burada değişmez. */
static void own(Worker *w, int r) {
    Simulation *s = w->sim;
    // Mutex alındı: işçi artık beklemiyor.
    waiting(w, READY, NO_RESOURCE);
    pthread_mutex_lock(&s->graph_lock);
    // Grafikte tamponun sahibi bu işçi olarak işaretlenir (bekleyenlerin kenar hedefi).
    s->owner[r] = w->index;
    pthread_mutex_unlock(&s->graph_lock);
    if (!s->quiet) {
        trace(s, "LOCK %s %c", s->cfg.worker[w->index].id, 'A' + r);
    }
}

/* Kilit sahibi bırakmadan önce kaydı kaldırır. graph_lock ile hiçbir
   zaman tampon mutex'i alınmaz; ters yönde bekleyen bir kenar oluşmaz. */
static void disown(Worker *w, int r) {
    Simulation *s = w->sim;
    if (!s->quiet) {
        trace(s, "UNLOCK %s %c", s->cfg.worker[w->index].id, 'A' + r);
    }
    pthread_mutex_lock(&s->graph_lock);
    // Gerçek mutex bırakılmadan önce sahiplik silinir; izleyici olmayan bir kenar görmez.
    s->owner[r] = NO_RESOURCE;
    pthread_mutex_unlock(&s->graph_lock);
}

/* Tampon mutex'ini yalnız sahibi bırakır, diğer tamponlara dokunmaz. */
static void release(Worker *w, int r) {
    // Önce sahiplik kaydı silinir, sonra gerçek mutex bırakılır.
    disown(w, r);
    pthread_mutex_unlock(&w->sim->buffers[r].lock);
}

/* Çekişmeyi grafiğe duyurur. Zaman aşımı tespit değildir; her dilimde
   monitörün geri çekilme isteğini ve kapanışı denetleme fırsatıdır. */
static bool acquire(Worker *w, int r) {
    Simulation *s = w->sim;
    Buffer *b = &s->buffers[r];
    // Varsayılan sonuç "kilit alınamadı"dır (durdurma veya geri çekilme isteğinde böyle kalır).
    int error = EBUSY;
    if (active(s) && !atomic_load(&w->retry)) {
        // Önce beklemeden dene: çekişme yoksa grafik hiç güncellenmez.
        error = pthread_mutex_trylock(&b->lock);
        // Kilit başka işçide: çekişmeyi grafiğe duyur ve zamanlı beklemeye geç.
        if (error == EBUSY) {
            waiting(w, LOCK, r);
            while (active(s) && !atomic_load(&w->retry)) {
                // Kilidi en fazla bir dilim bekle; sonra durdurma/geri çekilme isteğine tekrar bak.
                struct timespec until = realtime_after(LOCK_SLICE_MS);
                error = pthread_mutex_timedlock(&b->lock, &until);
                // Kilit alındıysa veya gerçek hata olduysa çık; yalnız zaman aşımında beklemeyi sürdür.
                if (error != ETIMEDOUT) {
                    break;
                }
            }
        }
    }
    // Kilit alındı: sahipliği yayımla.
    if (error == 0) {
        own(w, r);
        if (active(s) && !atomic_load(&w->retry)) {
            return true;
        }
        // Kilit alındı fakat durdurma/geri çekilme isteği geldi: hemen bırak.
        release(w, r);
    } else if (error != EBUSY && error != ETIMEDOUT) {
        // Beklenmeyen mutex hatası: simülasyon başarısız sayılır.
        trace(s, "ERROR mutex %c code=%d", 'A' + r, error);
        atomic_store(&s->failed, true);
    }
    waiting(w, READY, NO_RESOURCE);
    return false;
}

/* Dolu ve boş kontrolleri; tamponun mutex'i tutulurken çağrılır. */
static bool is_full(const Buffer *b) {
    return b->size == b->capacity;
}

// Okunacak öğe var mı kontrolü.
static bool is_empty(const Buffer *b) {
    return b->size == 0;
}

/* Tek tampon kilidiyle çağrılır. Koşul beklemesi o kilidi atomik
   bırakıp yeniden alır; sahte uyanmada while doluluğu tekrar sınar. */
static bool wait_for(Worker *w, int r, bool put) {
    Simulation *s = w->sim;
    Buffer *b = &s->buffers[r];
    // Koşul her uyanışta yeniden sınanır (sahte uyanmalara karşı güvenli).
    while (active(s) && (put ? is_full(b) : is_empty(b))) {
        waiting(w, put ? FULL : EMPTY, r);
        // Beklerken mutex serbest kalır; sahiplik kaydı da silinir.
        disown(w, r);
        // cond_wait tampon mutex'ini atomik olarak bırakır, uyanınca yeniden alır.
        int error = pthread_cond_wait(put ? &b->not_full : &b->not_empty, &b->lock);
        own(w, r);
        if (error) {
            trace(s, "ERROR condition %c code=%d", 'A' + r, error);
            atomic_store(&s->failed, true);
        }
    }
    return active(s);
}

/* Hedefte yer olmalı ve kilit tutulmalı; FIFO'nun sonuna yazar. */
static void enqueue(Worker *w, int r, int64_t value) {
    Simulation *s = w->sim;
    Buffer *b = &s->buffers[r];
    // Dairesel kuyruğun sonuna yaz; giriş zamanı tamponda kalma süresini ölçmek için saklanır.
    b->data[(b->first + b->size) % b->capacity] = (Item){value, now_ns()};
    ++b->size;
    ++b->puts;
    ++w->puts;
    atomic_fetch_add_explicit(&s->progress, 1, memory_order_relaxed);
    if (!s->quiet) {
        trace(s, "PUT %s %c value=%" PRId64 " size=%d", s->cfg.worker[w->index].id, 'A' + r, value, b->size);
    }
    // Veri bekleyen bir tüketiciyi uyandır.
    pthread_cond_signal(&b->not_empty);
}

/* Kaynak boş olmamalı ve kilit tutulmalı; FIFO başı tam bir kez çıkar. */
static int64_t dequeue(Worker *w, int r) {
    Simulation *s = w->sim;
    Buffer *b = &s->buffers[r];
    // FIFO başındaki öğe alınır.
    Item item = b->data[b->first];
    // Baş gösterici dairesel olarak bir ilerler.
    b->first = (b->first + 1) % b->capacity;
    --b->size;
    ++b->gets;
    ++w->gets;
    // Öğenin tamponda geçirdiği süre toplama eklenir.
    w->residence += now_ns() - item.inserted;
    atomic_fetch_add_explicit(&s->progress, 1, memory_order_relaxed);
    if (!s->quiet) {
        trace(s, "GET %s %c value=%" PRId64 " size=%d", s->cfg.worker[w->index].id, 'A' + r, item.value, b->size);
    }
    // Yer bekleyen bir üreticiyi uyandır.
    pthread_cond_signal(&b->not_full);
    return item.value;
}

/* Normal üretim ve uç tüketim yalnız bir tamponun mutex'ini kullanır. */
bool transfer(Worker *w, int r, bool put) {
    // Karşılıklı dışlama: işlem boyunca tek bir tamponun mutex'i tutulur.
    if (!acquire(w, r)) {
        return false;
    }
    bool ok = wait_for(w, r, put);
    if (ok && put) {
        // Her üretilen tamsayı, benzersiz bir sıra numarasından türetilir.
        uint64_t id = atomic_fetch_add_explicit(&w->sim->sequence, 1, memory_order_relaxed);
        enqueue(w, r, (int64_t)(id + 1));
    } else if (ok) {
        dequeue(w, r);
    }
    release(w, r);
    return ok;
}

/* Dönüştürülen değer: taşmayı önlemek için asal sayıya göre mod alınır. */
static int64_t transform(int64_t value) {
    return (value + 1) % INT64_C(1000000007);
}

/* Tampon çevriminde olmayan dönüştürücü (A→B, geri dönüş yok). Öğe alınır alınmaz
   kaynaktan silinir; işlem süresi boyunca hiçbir mutex tutulmaz. Kapanış bu arada
   gelirse öğe in_flight sayacında görünür, böylece sayaç denetimi kayıpsız kalır. */
bool relay(Worker *w, const WorkerSpec *spec) {
    if (!acquire(w, spec->in)) {
        return false;
    }
    bool ok = wait_for(w, spec->in, false);
    int64_t value = ok ? dequeue(w, spec->in) : 0;
    release(w, spec->in);
    if (!ok) {
        return false;
    }
    w->in_flight = 1;
    if (!worker_delay(w->sim, (unsigned)spec->period) || !acquire(w, spec->out)) {
        return false;
    }
    ok = wait_for(w, spec->out, true);
    if (ok) {
        enqueue(w, spec->out, transform(value));
        w->in_flight = 0;
    }
    release(w, spec->out);
    return ok;
}

/* Dönüştürücü kaynağı tutup işlem süresini geçirir ve ardından hedefi ister.
   Yalnız tampon çevrimindeki (A→B ve B→A) dönüştürücüler bu yolu kullanır; ödevdeki
   yapay kilitlenme bu tut-ve-bekle düzeniyle oluşur.
   GET ancak iki kilit ve boş yer varken kesinleşir: iptalde öğe FIFO'da kalır.
   Dolu hedefte koşul beklemeden önce giriş bırakılır. Aynı tampon rotasyonu
   tek kilit altında yapılır ve dolu tampon için de güvenlidir. */
bool convert(Worker *w, const WorkerSpec *spec) {
    Simulation *s = w->sim;
    int in = spec->in, out = spec->out;
    // 1) Kaynak tamponun kilidi alınır ve işlem süresi boyunca tutulur. Kilitler giriş → çıkış sırasıyla
    // alınır; Deney 3'te karşıt yönlü iki dönüştürücü gerçek bir kilitlenme çevrimi oluşturur.
    if (!acquire(w, in)) {
        return false;
    }
    if (!wait_for(w, in, false) || !worker_delay(s, (unsigned)spec->period)) {
        release(w, in);
        return false;
    }
    // Aktarılacak değer: baştaki öğenin dönüştürülmüş hâli (öğe henüz kuyruktan çıkarılmadı).
    int64_t value = transform(s->buffers[in].data[s->buffers[in].first].value);
    // 2) Hedef tamponun kilidi istenir. Alınamazsa (kurban seçildi) kaynak bırakılır ve öğe FIFO'da kalır.
    if (in != out && !acquire(w, out)) {
        bool retry = atomic_load(&w->retry);
        if (retry) {
            trace(s, "RECOVERY %s releases %c; FIFO unchanged", spec->id, 'A' + in);
        }
        release(w, in);
        atomic_store(&w->retry, false);
        return retry && worker_delay(s, RECOVERY_BACKOFF_MS);
    }
    // Hedef doluysa kaynak kilidi bırakılır ve yalnız hedefte yer beklenir; sonra işlem baştan denenir.
    if (in != out && is_full(&s->buffers[out])) {
        release(w, in);
        bool ok = wait_for(w, out, true);
        release(w, out);
        return ok;
    }
    // 3) İki kilit de elde: öğe kaynaktan çıkarılıp hedefe eklenir (bölünmez aktarım).
    dequeue(w, in);
    enqueue(w, out, value);
    // Kilitler alınışın tersi sırayla bırakılır.
    if (in != out) {
        release(w, out);
    }
    release(w, in);
    return true;
}
