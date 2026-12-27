/* Yapılandırma dosyası ayrıştırıcısı. Örnek söz dizimi: A[22] (tampon boyutu),
   P1>A (üretici çıkışı), A>C1 ve A>C3>B (tüketici girişi / çıkışı),
   P1:2 (süre, ms), t:20 (çalışma süresi, sn). // ile başlayan kısım yorumdur. */
#include "sim.h"
#include <ctype.h>
#include <stdio.h>
#include <string.h>

/* Üst sınırı aşan veya sıfırla başlayan pozitif tamsayıları reddeder. */
#define NUMBER_BASE 10
#define MAX_WORKER_ID 999999
#define MAX_DURATION_S 86400
#define MAX_PERIOD_MS 3600000
#define MAX_CAPACITY 100000
#define CONFIG_LINE_SIZE 512

// Metindeki pozitif sayıyı okur; geçersizse -1 döndürür.
static int number(const char **p, int max) {
    // Sayı sıfırla başlayamaz ve üst sınırı aşamaz.
    int n = 0;
    if (**p < '1' || **p > '9') {
        return -1;
    }
    // Basamaklar taşma olmadan okunur.
    while (isdigit((unsigned char)**p)) {
        int digit = **p - '0';
        if (n > max / NUMBER_BASE || (n == max / NUMBER_BASE && digit > max % NUMBER_BASE)) {
            return -1;
        }
        n = n * NUMBER_BASE + digit;
        ++*p;
    }
    return n;
}

/* Tek harfli tampon adını dizi indeksine dönüştürür. */
static int resource(const char **p) {
    // Tampon adı yalnız A–Z büyük harfidir.
    if (**p < 'A' || **p > 'Z') {
        return -1;
    }
    return *(*p)++ - 'A';
}

/* Beklenen ayırıcıyı tüketir; yoksa konumu değiştirmez. */
static bool take(const char **p, char c) {
    if (**p != c) {
        return false;
    }
    ++*p;
    return true;
}

/* P/C kimliğini ve sayısal son ekini okur. */
static bool worker_id(const char **p, char out[12]) {
    const char *start = *p;
    // Kimlik P (üretici) veya C (tüketici) ile başlar.
    if (**p != 'C' && **p != 'P') {
        return false;
    }
    ++*p;
    if (number(p, MAX_WORKER_ID) < 0) {
        return false;
    }
    size_t len = (size_t)(*p - start);
    // Kimlik metni (ör. P1, C12) çıkış dizisine kopyalanır.
    memcpy(out, start, len);
    out[len] = '\0';
    return true;
}

/* Önceden kaydedilen işçi kimliğini arar. */
static int find(const Config *cfg, const char *id) {
    for (int i = 0; i < cfg->count; ++i) {
        // Aynı kimlik daha önce tanımlandıysa aynı işçi kaydı kullanılır.
        if (strcmp(cfg->worker[i].id, id) == 0) {
            return i;
        }
    }
    return -1;
}

/* Var olan işçiyi döndürür veya boş bir işçi kaydı açar. */
static int get_worker(Config *cfg, const char *id) {
    int i = find(cfg, id);
    if (i >= 0) {
        return i;
    }
    // İşçi sayısı üst sınırı aşılamaz.
    if (cfg->count == MAX_WORKERS) {
        return -1;
    }
    i = cfg->count++;
    strcpy(cfg->worker[i].id, id);
    cfg->worker[i].in = cfg->worker[i].out = -1;
    return i;
}

/* Yorumdan temizlenmiş bildirimi okur; hata nedenini döndürür. */
static const char *parse(Config *cfg, const char *p) {
    char id[12];
    const char *begin = p;
    if (!*p) {
        return NULL;
    }
    // Çalışma süresi satırı: t:60
    if (strncmp(p, "t:", 2) == 0) {
        p += 2;
        int n = number(&p, MAX_DURATION_S);
        if (n < 0 || *p || cfg->duration) {
            return "geçersiz/tekrarlı çalışma süresi";
        }
        cfg->duration = n;
        return NULL;
    }
    // İşçi satırları: P1>A (üretici çıkışı) veya P1:10 / C1:10 (süre, ms).
    if (worker_id(&p, id)) {
        int i = get_worker(cfg, id);
        if (i < 0) {
            return "fazla iş parçacığı";
        }
        WorkerSpec *w = &cfg->worker[i];
        // Süre bildirimi (milisaniye).
        if (take(&p, ':')) {
            int n = number(&p, MAX_PERIOD_MS);
            if (n < 0 || *p || w->period) {
                return "geçersiz/tekrarlı işçi süresi";
            }
            w->period = n;
        } else {
            // Çıkış bağlantısı yalnız üreticiler içindir ve P1>A biçimindedir.
            if (id[0] != 'P' || !take(&p, '>')) {
                return "geçersiz üretici bağlantısı";
            }
            int out = resource(&p);
            if (out < 0 || *p || w->out >= 0) {
                return "geçersiz/tekrarlı üretici çıkışı";
            }
            w->out = out;
        }
        return NULL;
    }
    // İşçi satırı değilse satır bir tampon bildirimi (A[5]) veya tüketici bağlantısıdır (A>C1, A>C1>B).
    p = begin;
    int in = resource(&p);
    if (in < 0) {
        return "tanınmayan bildirim";
    }
    // Tampon boyutu bildirimi: A[22]
    if (take(&p, '[')) {
        int n = number(&p, MAX_CAPACITY);
        if (n < 0 || !take(&p, ']') || *p || cfg->capacity[in]) {
            return "geçersiz/tekrarlı tampon";
        }
        cfg->capacity[in] = n;
        return NULL;
    }
    // Tüketici bağlantısı: A>C1 (uç tüketici) veya A>C1>B (veriyi işleyip B'ye yazan tüketici).
    if (!take(&p, '>') || !worker_id(&p, id) || id[0] != 'C') {
        return "geçersiz tüketici bağlantısı";
    }
    int out = -1;
    if (take(&p, '>') && (out = resource(&p)) < 0) {
        return "geçersiz tüketici çıkışı";
    }
    int i = get_worker(cfg, id);
    if (i < 0 || *p || cfg->worker[i].in >= 0) {
        return "geçersiz/tekrarlı tüketici";
    }
    cfg->worker[i].in = in;
    cfg->worker[i].out = out;
    return NULL;
}

/* Dönüştürücü bağlantılarını izleyerek from tamponundan to tamponuna yol arar. */
static bool reaches(const Config *cfg, int from, int to) {
    bool seen[BUFFER_N] = {false};
    seen[from] = true;
    // Her turda en az bir yeni tampon bulunmalı; en fazla BUFFER_N tur yeter.
    for (int pass = 0; pass < BUFFER_N; ++pass) {
        for (int i = 0; i < cfg->count; ++i) {
            const WorkerSpec *w = &cfg->worker[i];
            if (w->in >= 0 && w->out >= 0 && seen[w->in]) {
                seen[w->out] = true;
            }
        }
    }
    return seen[to];
}

/* Yapılandırmayı açar ve başvuruları doğrular. İşçiler başlamadığı için kilit gerekmez. */
int config_read(const char *path, Config *cfg) {
    FILE *f = fopen(path, "r");
    if (!f) {
        perror("CONFIG");
        return -1;
    }
    memset(cfg, 0, sizeof(*cfg));
    char line[CONFIG_LINE_SIZE];
    const char *error = NULL;
    int line_no = 0;
    while (fgets(line, sizeof(line), f)) {
        ++line_no;
        if (!strchr(line, '\n') && !feof(f)) {
            error = "satır çok uzun";
            break;
        }
        // // ile başlayan yorum kısmı atılır.
        char *comment = strstr(line, "//");
        if (comment) {
            *comment = '\0';
        }
        char *start = line;
        // Dosya başında UTF-8 BOM işareti varsa atlanır.
        if (line_no == 1 && strncmp(start, "\xef\xbb\xbf", 3) == 0) {
            start += 3;
        }
        /* Belirteçler arası boşluk kabul edilir; kimlik ve sayı bölünemez. */
        char *to = start;
        for (char *from = start; *from; ++from) {
            if (!isspace((unsigned char)*from)) {
                *to++ = *from;
                continue;
            }
            char *next = from;
            while (isspace((unsigned char)*next)) {
                ++next;
            }
            if (to > start && isalnum((unsigned char)to[-1]) && isalnum((unsigned char)*next)) {
                error = "kimlik veya sayı içinde boşluk";
                break;
            }
            from = next - 1;
        }
        *to = '\0';
        if (error || (error = parse(cfg, start))) {
            break;
        }
    }
    if (!error && ferror(f)) {
        error = "dosya okunamadı";
    }
    fclose(f);
    if (error) {
        fprintf(stderr, "CONFIG %s:%d: %s\n", path, line_no, error);
        return -1;
    }
    // Yönerge: çalışma süresi tanımlı olmalı ve en az 3 iş parçacığı bulunmalıdır.
    if (!cfg->duration || cfg->count < 3) {
        error = "t ve en az üç işçi gerekli";
    }
    bool has_producer = false, has_consumer = false;
    for (int i = 0; !error && i < cfg->count; ++i) {
        WorkerSpec *w = &cfg->worker[i];
        if (w->id[0] == 'P') {
            has_producer = true;
        } else {
            has_consumer = true;
        }
        // Her işçinin süresi, bağlantısı ve bağlı olduğu tamponların boyutu tanımlı olmalıdır.
        if (!w->period || (w->id[0] == 'P' && w->out < 0) ||
            (w->id[0] == 'C' && w->in < 0) ||
            (w->in >= 0 && !cfg->capacity[w->in]) || (w->out >= 0 && !cfg->capacity[w->out])) {
            fprintf(stderr, "CONFIG %s: %s için eksik süre, bağlantı veya tampon\n", path, w->id);
            return -1;
        }
    }
    // En az bir üretici ve bir tüketici gerekir.
    if (!error && (!has_producer || !has_consumer)) {
        error = "üretici ve tüketici birlikte gerekli";
    }
    if (error) {
        fprintf(stderr, "CONFIG %s: %s\n", path, error);
        return -1;
    }
    // Çıkışından girişine geri yol olan dönüştürücü bir tampon çevrimindedir.
    for (int i = 0; i < cfg->count; ++i) {
        WorkerSpec *w = &cfg->worker[i];
        w->holds = w->in >= 0 && w->out >= 0 && reaches(cfg, w->out, w->in);
    }
    return 0;
}
