/* Tüketici iş parçacığı: uç tüketici veya veriyi işleyip başka tampona yazan dönüştürücü. */
#include "sim.h"

/* Uç tüketici öğeyi çıkarıp kilitsiz işler. Dönüştürücü iki tamponu
   giriş→çıkış sırasıyla alır; yeniden deneme de aynı bağlantıyı izler. */
void *consumer(void *arg) {
    Worker *w = arg;
    const WorkerSpec *spec = &w->sim->cfg.worker[w->index];
    if (!begin_work(w)) {
        return NULL;
    }
    // Çıkış tamponu tanımlıysa tüketici, veriyi işleyip başka tampona yazan dönüştürücüdür.
    if (spec->out >= 0) {
        // Tampon çevrimindeyse kilidi tutan yol, değilse kilitsiz işleyen yol kullanılır.
        while (spec->holds ? convert(w, spec) : relay(w, spec)) {
            /* Dönüşümü tamamla veya koşullar değişince yeniden dene. */
        }
    } else {
        // Uç tüketici: tampondan alır, ardından işlem süresi kadar bekleyerek hesaplamayı simüle eder.
        while (transfer(w, spec->in, false) && worker_delay(w->sim, (unsigned)spec->period)) {
            /* Uç tüketim, simüle edilen işlem süresini içerir. */
        }
    }
    return NULL;
}
