# İşletim Sistemleri Projesi — Üretici / Tüketici

Sınırlı FIFO tamponlar, veri dönüştüren tüketiciler, `pthread` ile eşzamanlılık ve bekleme grafiğinden kilitlenme tespiti. Kaynak kod C11; uygulamayı derlemek için Python gerekmez.

## Derleme ve çalıştırma

Linux / WSL (GCC, GNU Make ve POSIX threads):

```sh
make
./simulator configs/ornek.cfg
./simulator --quiet configs/deney_2.cfg
./simulator --no-recovery configs/deney_3.cfg
make clean
```

Windows (MinGW-w64 GCC, Windows pthread kitaplığı ve GNU Make):

```powershell
mingw32-make
.\simulator.exe configs/ornek.cfg
.\simulator.exe --no-recovery configs/deney_3.cfg
mingw32-make clean
```

Uygulamayı bir konsoldan yapılandırma yolu vererek çalıştırın. Derleme ve çalıştırma için `make` yeterlidir.

## Yapılandırma

- `A[5]`: A tamponu, beş öğe. Tampon adları A–Z.
- `P1>A`: P1 üreticisinin çıkışı A.
- `A>C1`: C1 tüketicisinin girişi A; `A>C1>B` kullanılırsa tüketici aldığı değeri işler ve B'ye yazar.
- `P1:10`, `C1:10`: Üretim aralığı ve tüketimden sonraki işlem süresi (milisaniye).
- `t:60`: Çalışma süresi (saniye). En az üç işçi, en az bir üretici ve bir tüketici; her işçinin hem bağlantısı hem süresi gerekli.
- `//` ile başlayan kısım yorumdur. Bildirimlerin sırası serbesttir. Ters yönlü dönüştürücüler giriş ve çıkış kilitlerini ters sırada isteyebilir; ayrı kilitlenme tetik satırı yoktur.

Her tamponun kendi mutex'i ve boş/dolu koşulları vardır. Dönüştürücü kaynağı, hedefte yer olduğu doğrulanana kadar değiştirmez; seçilen kurban kendi kilidini bırakıp tekrar dener. Bir tampon çevriminde (A→B ve B→A) olmayan dönüştürücü öğeyi aldığı anda kilidi bırakır ve kilitsiz işler. Aynı işçiler iki saniye boyunca hiçbir işçinin uyandıramayacağı boş/dolu beklemesinde kalırsa `LOGICAL_DEADLOCK` yazılır; sistemin geri kalanı çalışıyor olsa da tespit edilir.

Her kilitlenme tespitinde döngü (`DEADLOCK`), her üyenin tuttuğu ve istediği tampon (`WAITFOR`), bloke işçiler ve bekleme nedenleri (`BLOCKED`) ile tampon başına mutex bekleyen işçi sayısı (`CONTENTION`) yazdırılır.

`--quiet` ayrıntılı günlükleri kapatır; kilitlenme ve özet görünür kalır. `--no-recovery` ilk kilitlenmede temiz çıkış yapar. Çıkış kodları: 0 normal, 2 seçenek/yapılandırma hatası, 3 çalışma hatası, 4 değişmez ihlali, 5 çıktı hatası, 6 kurtarmasız kilitlenme.

## Ölçüm ve doğrulama

Her deney `configs/deney_N.cfg` dosyasıyla 60 saniye çalışır. Rapordaki değerler her deneyin üç koşusunun ortalamasıdır; tekil koşular `outputs/ozet.csv` dosyasındadır.

Verim saniyedeki başarılı tampon alımıdır (`GET/s`); hattın sonundaki tüketim ayrıca `terminal_throughput` olarak ölçülür. `avg_residence_ms` bir öğenin tamponda kalma süresi, `avg_wait_ms` bir bloke olma dilimi başına ortalama, `blocked_ms` tüm işçilerin toplamıdır. `deadlocks_per_min` gerçek mutex çevrimlerini esas alır. `cpu_pct` süreç CPU süresinin duvar saatine oranıdır ve platformun zamanlayıcı çözünürlüğüne bağlıdır. Windows'ta bu sayaç yaklaşık 15,6 ms çözünürlüklüdür ve işçiler çoğunlukla uyuduğu için değerler çok küçüktür; karşılaştırmada verim ve bloke süreleri esas alınmalıdır.

## Dizin yapısı

- `Makefile`: `make` ile derler, `make clean` ile temizler.
- `src/`: C kaynakları; ortak yardımcılar `src/common/` altındadır.
- `configs/`: Örnek ve beş deney yapılandırması.
- `docs/REPORT.pdf`: Teknik rapor.
- `outputs/`: Derleme ve deney çalıştırmalarının terminal çıktıları.
