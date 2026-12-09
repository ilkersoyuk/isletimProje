# İşletim Sistemleri Projesi — Üretici / Tüketici

Sınırlı FIFO tamponlar, veri dönüştüren tüketiciler, `pthread` ile eşzamanlılık ve bekleme grafiğinden kilitlenme tespiti. Kaynak kod C11; uygulamayı derlemek için Python gerekmez.

## Derleme ve çalıştırma

Linux / WSL (GCC, GNU Make ve POSIX threads):

```sh
make
./simulator configs/ornek.cfg
./simulator --quiet configs/deney_2.cfg
./simulator --no-recovery configs/deney_3.cfg
make test
make clean
```

Windows (MinGW-w64 GCC, Windows pthread kitaplığı ve GNU Make):

```powershell
mingw32-make
.\simulator.exe configs/ornek.cfg
.\simulator.exe --no-recovery configs/deney_3.cfg
mingw32-make test
mingw32-make clean
```

Uygulamayı bir konsoldan yapılandırma yolu vererek çalıştırın. `make test` ve deney araçları geliştirme klasöründedir ve Python 3.8+ gerekir. Teslim ZIP’inde normal `make` hedefi kullanılır; ikili, testler ve rapor araçları arşivde bulunmaz.

## Yapılandırma

- `A[5]`: A tamponu, beş öğe. Tampon adları A–Z.
- `P1>A`: P1 üreticisinin çıkışı A.
- `A>C1`: C1 tüketicisinin girişi A; `A>C1>B` kullanılırsa tüketici aldığı değeri işler ve B'ye yazar.
- `P1:10`, `C1:10`: Üretim aralığı ve tüketimden sonraki işlem süresi (milisaniye).
- `t:60`: Çalışma süresi (saniye). En az üç işçi, en az bir üretici ve bir tüketici; her işçinin hem bağlantısı hem süresi gerekli.
- `//` ile başlayan kısım yorumdur. Bildirimlerin sırası serbesttir. Ters yönlü dönüştürücüler giriş ve çıkış kilitlerini ters sırada isteyebilir; ayrı kilitlenme tetik satırı yoktur.

Her tamponun kendi mutex'i ve boş/dolu koşulları vardır. Dönüştürücü kaynağı, hedefte yer olduğu doğrulanana kadar değiştirmez; seçilen kurban kendi kilidini bırakıp tekrar dener. Tüm işçiler boş/dolu koşulunda beklerken iki saniye GET/PUT yoksa `LOGICAL_DEADLOCK` yazılır.

`--quiet` ayrıntılı günlükleri kapatır; kilitlenme ve özet görünür kalır. `--no-recovery` ilk kilitlenmede temiz çıkış yapar. Çıkış kodları: 0 normal, 2 seçenek/yapılandırma hatası, 3 çalışma hatası, 4 değişmez ihlali, 5 çıktı hatası, 6 kurtarmasız kilitlenme.

## Ölçüm ve doğrulama

`python3 tools/run_experiments.py --runs 3` beş 60 saniyelik deneyi üçer kez, Deney 2'yi ayrıca üç sessiz koşuda, Deney 3'ü ayrıca üç kurtarmasız koşuda ve yönergedeki örneği 20 saniye çalıştırır. `--runs` 3–5 tekrar kabul eder. Süreçler çakışmaz. Ham günlük FIFO, kapasite, sahiplik ve sayaç denetiminde kullanılır; diskte yalnızca ilk/son kesitler, kritik olaylar ve SUMMARY tutulur. Tekil koşular `outputs/ozet.csv` dosyasındadır. Yeni ölçüm mevcut dosyaların üzerine yazar.

Verim saniyedeki başarılı tampon alımıdır (`GET/s`); hattın sonundaki tüketim ayrıca `terminal_throughput` olarak ölçülür. `avg_residence_ms` bir öğenin tamponda kalma süresi, `avg_wait_ms` bir bloke olma dilimi başına ortalama, `blocked_ms` tüm işçilerin toplamıdır. `deadlocks_per_min` gerçek mutex çevrimlerini esas alır. `cpu_pct` süreç CPU süresinin duvar saatine oranıdır ve platformun zamanlayıcı çözünürlüğüne bağlıdır. Windows'ta bu sayaç yaklaşık 15,6 ms çözünürlüklüdür ve işçiler çoğunlukla uyuduğu için değerler çok küçüktür; karşılaştırmada verim ve bloke süreleri esas alınmalıdır.

## Teslim

- `docs/REPORT.pdf`: Teknik rapor; kısa terminal çıktıları `outputs/` altında.
- `TESLIM_ONIZLEME.zip`: Kaynaklar, Makefile, yapılandırmalar, rapor ve kısa terminal çıktıları. Kimlik bilgileri eksikken yüklenmemelidir.
- `docs/grup.json`: Grup adını, teslim dizini için öğrenci numarasını ve üç gerçek üyenin adını yazın. `pymupdf` kurulu Python ile `python tools/build_delivery.py` çalıştırıldığında rapor ve grup adlı ZIP yeniden hazırlanır. Windows yazı tipleri otomatik seçilir; diğer ortamlarda `REPORT_FONT_DIR` arabirimi için betiğe bakın.
- Grup temsilcisi GitHub deposunu grup adıyla paylaşmalı ve ders yürütücüleri/yardımcılarına okuma erişimi vermelidir. Diğer iki üye kendi hesabıyla en az bir gerçek commit yapmalıdır. Son ZIP SABİS'e yüklenmelidir. Bunlar bu yerel paket tarafından gerçekleştirilmez.
- Yönergede teslim tarihi: **27 Aralık 2026, 23:59**.
