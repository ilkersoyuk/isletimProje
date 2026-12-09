/* Üretici iş parçacığı: belirli aralıklarla tamsayı üretip tampona ekler. */
#include "sim.h"

/* Başlangıç kapısı açıldıktan sonra her periyotta tek öğe üretir.
   Gecikme sırasında tampon kilidi tutmaz; transfer FIFO'yu korur. */
void *producer(void *arg) {
    Worker *w = arg;
    const WorkerSpec *spec = &w->sim->cfg.worker[w->index];
    // Tüm işçiler hazır olana kadar başlangıç kapısında bekle.
    if (!begin_work(w)) {
        return NULL;
    }
    // Önce üretim aralığı kadar uyu (sleep), sonra tampona ekle; tampon doluysa transfer içinde bekler.
    while (worker_delay(w->sim, (unsigned)spec->period) && transfer(w, spec->out, true)) {
        /* Her turda bir üretim tamamlanır. */
    }
    return NULL;
}
