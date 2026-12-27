/* Ortak veri yapıları ve sabitler: yapılandırma, tampon, işçi ve simülasyon durumu.
   Tüm .c dosyaları bu başlığı kullanır; iş parçacıkları arası paylaşılan alanların
   hangi kilitle korunduğu ilgili alanın yanında belirtilmiştir. */
#ifndef SIM_H
#define SIM_H

#include <pthread.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "common/utils.h"

// Tampon adları A–Z olduğu için en fazla 26 paylaşımlı tampon vardır.
#define BUFFER_N 26
// Desteklenen en fazla işçi (iş parçacığı) sayısı.
#define MAX_WORKERS 128
// Bir işçinin/tamponun ilişkili kaynağı yok anlamına gelen değer.
#define NO_RESOURCE (-1)
// İzleyicinin bekleme grafiğini tarama aralığı (ms).
#define MONITOR_MS 5U
// Zamanlı kilit beklemesinin ve uykunun dilimi (ms); her dilimde durdurma/geri çekilme denetlenir.
#define LOCK_SLICE_MS 20U
// Aynı işçiler bu kadar ms uyandırılamaz durumda kalırsa mantıksal kilitlenme bildirilir.
#define LOGICAL_IDLE_MS 2000U
// Kilitlenme kurbanının kilidi bıraktıktan sonra yeniden denemeden önce beklediği süre (ms).
#define RECOVERY_BACKOFF_MS 2U
// --no-recovery kipinde kilitlenme tespit edilirse programın çıkış kodu.
#define DEADLOCK_EXIT 6

// Yapılandırmadaki tek bir işçinin (üretici veya tüketici) tanımı.
typedef struct {
    char id[12];             /* P veya C ile başlayan benzersiz işçi kimliği. */
    int in, out;             /* Tampon indeksleri; bağlantı yoksa NO_RESOURCE. */
    int period;              /* Üretim aralığı veya işlem süresi, milisaniye. */
    bool holds;              /* Dönüştürücü bir tampon çevrimindeyse kaynak kilidini işlem boyunca tutar. */
} WorkerSpec;

typedef struct {
    int capacity[BUFFER_N];  /* Sıfır, tanımlanmamış tampon anlamına gelir. */
    int duration, count;     /* Çalışma süresi (saniye) ve işçi sayısı. */
    WorkerSpec worker[MAX_WORKERS];
} Config;

typedef struct {
    int64_t value;           /* Aktarılan tamsayı. */
    uint64_t inserted;       /* Bu tampona girişin monoton saati. */
} Item;

typedef struct {
    pthread_mutex_t lock;    /* FIFO, doluluk, indeks ve tampon sayaçlarını korur. */
    pthread_cond_t not_full, not_empty;
    int capacity, first, size;
    Item *data;              /* Dairesel kuyruk: ilk öğe first indeksindedir. */
    uint64_t puts, gets;
} Buffer;

// İşçinin bekleme durumu: READY çalışıyor; EMPTY boş tamponda veri bekliyor;
// FULL dolu tamponda yer bekliyor; LOCK başka işçinin tuttuğu mutex'i bekliyor (kaynak çekişmesi).
typedef enum { READY, EMPTY, FULL, LOCK, WAIT_COUNT } Wait;
struct Simulation;
typedef struct {
    struct Simulation *sim;
    int index;               /* Yapılandırma ve grafikteki işçi indeksi. */
    int resource;            /* graph_lock: beklenen tampon. */
    Wait wait;               /* graph_lock: yayımlanan bekleme durumu. */
    atomic_bool retry;       /* Monitör ister, tampon kilitlerini işçinin kendisi bırakır. */
    uint64_t wait_start, waits[WAIT_COUNT], blocked[WAIT_COUNT]; /* İşçiye özel ölçümler. */
    uint64_t gets, puts, residence; /* GET/PUT sayısı ve alınan öğelerin toplam bekleme ns'si. */
    uint64_t in_flight;      /* Kaynaktan alınmış, henüz hedefe yazılmamış öğe (0 veya 1). */
} Worker;

typedef struct Simulation {
    Config cfg;
    Buffer buffers[BUFFER_N];
    Worker workers[MAX_WORKERS];
    pthread_mutex_t graph_lock, log_mutex, start_lock;
    pthread_cond_t start_cond;
    int owner[BUFFER_N];     /* graph_lock: tampon mutex'inin bilinen sahibi. */
    bool started, quiet, no_recovery; /* started: start_lock; seçenekler değişmez. */
    atomic_bool stop, failed;
    atomic_uint_fast64_t progress, sequence; /* Toplam GET/PUT ve üretici kimlik sayacı. */
    unsigned deadlocks, logical_deadlocks;
    uint64_t epoch, deadline; /* Başlangıç kapısı açılmadan önce yayımlanır. */
    double elapsed, cpu_seconds;
} Simulation;

// Yapılandırma dosyasını okur ve doğrular; hata varsa -1 döndürür.
int config_read(const char *path, Config *cfg);
// Simülasyon hâlâ sürüyor mu? (süre dolmadı, durdurma ve hata bayrağı yok)
bool active(const Simulation *s);
// Başlangıç kapısında bekler; kapı açılınca true döndürür.
bool begin_work(Worker *w);
// Durdurma gelirse erken biten, süre sınırlı uyku (sleep).
bool worker_delay(const Simulation *s, unsigned ms);
// İşçinin bekleme durumunu ve beklediği kaynağı bekleme grafiğine yazar.
void waiting(Worker *w, Wait reason, int resource);
// Tek tamponlu üretim (put=true) veya uç tüketim (put=false).
bool transfer(Worker *w, int resource, bool put);
// Çevrimde olmayan dönüştürücü adımı: al, kilidi bırak, işle, hedefe yaz.
bool relay(Worker *w, const WorkerSpec *spec);
// Çevrimdeki dönüştürücü adımı: kaynak kilidini tutarken işleyip hedefi ister.
bool convert(Worker *w, const WorkerSpec *spec);
// Süre bitene veya kilitlenme nedeniyle durdurulana kadar kilitlenme izleme döngüsü.
void scan_until_stop(Simulation *s);
void *producer(void *arg);
void *consumer(void *arg);

#endif
