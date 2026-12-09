"""Ölçüm CSV'sinden kod içermeyen PDF raporu ve teslim arşivi üretir."""
import csv
from html import escape
import json
import os
from pathlib import Path
from statistics import mean, stdev
import re
from zipfile import ZipFile, ZIP_DEFLATED

import pymupdf as pdf

ROOT = Path(__file__).resolve().parents[1]
DOCS = ROOT / 'docs'
OUT = ROOT / 'outputs'
FONT = None  # render() içinde, Türkçe karakterli çizim metni için Unicode yazı tipi dosyasına ayarlanır


def identity():
    fields = json.loads((DOCS / 'grup.json').read_text('utf-8'))
    group, number = fields['grup_adi'].strip(), fields['ogrenci_no'].strip()
    members = [x.strip() for x in fields['uyeler']]
    if len(members) != 3 or any(len(x) > 64 for x in [group, *members]):
        raise ValueError('Üç üye alanı ve en fazla 64 karakterlik adlar gerekli.')
    if group and (not re.fullmatch(r'[\w -]+', group) or group.upper() in {'CON','PRN','AUX','NUL',*(f'{p}{i}' for p in ('COM','LPT') for i in range(1,10))}):
        raise ValueError('Grup adı ZIP dosya adı için uygun değil.')
    if number and not re.fullmatch(r'[A-Za-z0-9_-]{1,32}', number):
        raise ValueError('Öğrenci numarası teslim dizini için uygun değil.')
    complete = bool(group and number and all(members) and len(set(m.casefold() for m in members)) == 3)
    return group, number, members, complete


def figures(value, places=2):
    return f'{float(value):,.{places}f}'.translate(str.maketrans(',.', '.,'))


def table(headers, rows):
    return '<table><tr>' + ''.join(f'<th>{escape(str(x))}</th>' for x in headers) + '</tr>' + ''.join(
        '<tr>' + ''.join(f'<td>{escape(str(x))}</td>' for x in row) + '</tr>' for row in rows) + '</table>'


def body(title, intro, rest):
    return f'<h1>{title}</h1><p class="intro">{intro}</p>{rest}'


def read_runs(path):
    """Yalnız doğrulanmış, dengeli tekrar kümelerini yayımla."""
    with path.open(encoding='utf-8', newline='') as source:
        rows = list(csv.DictReader(source))
    by = {}
    for r in rows:
        key = int(r['experiment']), r['mode']
        elapsed = float(r['duration_s'])
        early = r['mode'] == 'no_recovery'
        if (r['invariants'] != 'OK' or r['exit_code'] != ('6' if early else '0') or
                not (0 < elapsed < 60 if early else 60 <= elapsed < 61)):
            raise ValueError(f'Geçersiz deney sonucu: {r}')
        by.setdefault(key, []).append(r)
    expected = {(i, 'logging') for i in range(1, 6)} | {(2, 'quiet'), (3, 'no_recovery')}
    if set(by) != expected:
        raise ValueError('Deney sonuçlarının tüm senaryo ve modları bulunamadı.')
    count = len(by[1, 'logging'])
    if not 3 <= count <= 5 or any(sorted(int(r['run']) for r in group) != list(range(1, count+1)) for group in by.values()):
        raise ValueError('Her senaryo ve mod için 3–5 eşlenik koşu gerekli.')
    return by


def stats(rows, key, divisor=1):
    values = [float(r[key]) / divisor for r in rows]
    return mean(values), stdev(values)


def cell(rows, key, divisor=1, places=2):
    return ' ± '.join(figures(x, places) for x in stats(rows, key, divisor))


def pages(group, number, members, complete, by):
    base = {i: by[i, 'logging'] for i in range(1, 6)}
    runs = len(base[1])
    quiet, early = by[2, 'quiet'], by[3, 'no_recovery']
    sample = next((x.split('] ', 1)[-1].strip() for x in (OUT/'deney_3.txt').read_text('utf-8').splitlines()
                   if '] DEADLOCK ' in x), 'İlk kayıt kesitinde çevrim bulunmadı.')
    cycle5 = sum(int(r['deadlocks']) for r in base[5])
    logical5 = sum(int(r['logical_deadlocks']) for r in base[5])
    exp5 = ('Tamponların ters sırada alınması bu deneyde de gerçek mutex çevrimleri üretti.' if cycle5 else
            'Geri besleme olmasına rağmen ölçülen koşularda gerçek mutex çevrimi oluşmadı.')
    exp5 += (' İlerleme izleyicisi ayrıca tüm işçilerin boş/dolu beklemesinde kaldığı anları bildirdi.' if logical5 else
             ' Tüm işçilerin kesintisiz olarak boş/dolu beklemesinde kaldığı iki saniyelik bir pencere gözlenmedi.')
    text = []
    text.append('''<p class="label">SAKARYA ÜNİVERSİTESİ<br>BİLGİSAYAR MÜHENDİSLİĞİ BÖLÜMÜ</p>
      <p class="cover">Üretici–Tüketici Sistemi<br>ve Kilitlenme Tespiti</p>
      <p class="intro">2026–2027 Güz · İşletim Sistemleri · Teknik Rapor</p>''' +
      ('<p class="card">Kapak taslağı: Grup bilgileri henüz tamamlanmadı.</p>' if not complete else '') +
      table(['Alan', 'Bilgi'], [('Grup adı', group or '—'), ('Öğrenci numarası', number or '—'),
                               *((f'Üye {i}', m or '—') for i, m in enumerate(members, 1))]))
    text.append(body('1. Giriş', 'Birden fazla iş parçacığının sınırlı tamponları paylaşması hem eşzamanlılık hem de ilerleme sorunları doğurur.', '''
      <h2>Amaç</h2><p>Sınırlı FIFO kuyrukta kapasite ve öğe sırasını korumak; boş/dolu tampon beklemesini gerçek kilit çekişmesinden ayırmak; ortaya çıkan mutex çevrimini tespit edip kullanıcıya göstermek.</p>
      <h2>Model</h2><p>Üreticiler tamsayı oluşturur. Uç tüketiciler öğeyi çıkarıp işlem süresini bekler; dönüştürücüler öğeyi işleyip başka bir tampona iletir. İşçi aralıkları, kapasite ve veri yolları yapılandırma dosyasından gelir.</p>
      <h2>Ölçüm sınırları</h2><p>İşleme gecikmeleri uyutmayla temsil edildiğinden sonuç, işlemcinin hesaplama gücünü değil bu zamanlama ve tampon düzenindeki alım hızını gösterir. Thread zamanlayıcısı ve günlük kaydı koşular arası fark yaratabilir.</p>'''))
    text.append(body('2. Tasarım yaklaşımı', 'Ayrıştırıcı kapasiteyi, süreleri ve yönlü bağlantıları doğrular; çalışanlar ortak başlangıç kapısı açılana kadar bekler.', '''
      <h2>Veri akışı</h2><p>Üretici öğeyi kaynak FIFO’ya ekler. Dönüştürücü baştaki öğeyi kaynak kilidi altında okur ve işleme gecikmesini uygular. Hedef kilidi de alındığında ve yer varsa, kaynak alımı ile hedef yazımı tamamlanır. Uç tüketici ise tek tampon kullanır.</p>
      <h2>Sonlandırma</h2><p>Monoton saat süreyi belirler. Durdurma bayrağı yayımlanır; ana iş parçacığı tampon koşullarını uyandırır, bütün işçileri toplar ve değişmezleri doğrular. Tamponlarda kalan öğeler kayıp olarak değil kapanış doluluğu olarak raporlanır.</p>
      <p class="note">Şekil 1. Veri yolu ve gözlemci. İzleyici öğe aktarmadan sahiplik ve ilerleme bilgisini okur.</p>'''))
    text.append(body('3. Senkronizasyon tasarımı', 'Her tampon kendi mutex’i ve iki koşul değişkeniyle korunur; tampon işlemlerini serileştiren tek bir global kilit yoktur.', '''
      <h2>Kritik bölge ve değişmezler</h2><p>Dairesel kuyruk indeksleri, kapasite kontrolü ve ilgili sayaçlar tampon mutex’i altında değiştirilir. Her tampondaki yazım eksi alım sayısı son doluluğa eşittir. İşçi sayaçları kendilerine özeldir ve kapanıştan sonra okunur.</p>
      <h2>Bekleme disiplini</h2><p>Dolu tamponda yer, boş tamponda veri beklenir. Koşul beklemesi yalnız beklenen tamponun mutex’ini bırakır; uyanıldığında koşul yeniden sınanır. Üretim ve tüketim uygun karşı koşula tek sinyal verir; durdurmada tüm bekleyenlere yayın yapılır.</p>
      <h2>İki tamponlu aktarım</h2><p>Hedef doluysa dönüştürücü kaynak kilidini bırakır, yalnız hedef koşulunda bekler ve baştan dener. Kurtarmada devir tamamlanmadığı için kaynak öğe yerinde kalır. Böylece normal çıkışta her dönüştürücünün GET ve PUT sayıları aynıdır.</p>
      <h2>Günlük ve grafik</h2><p>Grafik mutex’i yalnız sahiplik ve bekleme durumunu korur. Günlük mutex’i satırları karışmadan yazar. Tampon sırasını yeniden oynatabilmek için ayrıntılı olay yazımı tampon kilidi altındadır; sessiz kip bu olayları atlar, her iki kip de kilitlenme ve özeti yayımlar.</p>'''))
    text.append(body('4. Kilitlenme tespit yöntemi', 'Beklenen tampon mutex’inin sahibi varsa, bekleyen işçiden sahibine bir ok eklenir. İzleyici yönlü çevrimi arar.',
      '''<h2>Gerçek çevrim</h2><p>Deney 3’te C1 kaynak A’yı tutarken B’yi, C2 kaynak B’yi tutarken A’yı ister. Ayrı tetik satırı veya bariyer yoktur. Zamanlı kilit dilimleri işçilerin çıkış isteğini denetler; tek başına zaman aşımı kilitlenme kararı değildir.</p>
      <h2>Önleme ve çözüm</h2><p>Sabit tampon kilidi sırası çevrimi önleyebilirdi; bu projede karşılaştırma için giriş→çıkış sırası korunur. İzleyici çevrimden en yüksek işçi indeksini seçer. Kurban kendi kilidini bırakır ve kısa geri çekilmeden sonra yeniden dener. Bu seçim adalet garantisi vermez.</p>
      <h2>Mantıksal ilerlememe</h2><p>Tüm işçiler boş/dolu koşulunda beklerken iki saniye GET/PUT görülmezse ayrı bir olay yazılır. Diğer işçiler ilerlerken görülen uzun beklemeler bu sınıfa girmez. Kurtarmasız kip ilk tespitte işlemleri durdurur, kilitleri temizler ve 6 koduyla çıkar.</p>
      <p class="note">Şekil 2. İki yönlü bekleme grafiği. Gerçek logdan: ''' + escape(sample) + '</p>'))
    text.append(body('5. Deneyler', f'Her temel senaryo {runs} kez, her tamamlanan koşu 60 saniye çalıştırıldı. Süreçler çakışmadan çalıştı.',
      table(['Deney', 'Üreticiler', 'Tüketiciler', 'Tampon'], [
        ('1 · Düşük yük','2 × 10 ms','2 × 10 ms','A: 6'), ('2 · Yüksek yük','10 × 10 ms','10 × 10 ms','A: 20'),
        ('3 · Kilitlenme','4 × 10 ms','5 × 10 ms','A: 5, B: 5'), ('4 · Darboğaz','4 × 50 ms','10 × 10 ms','A: 5'),
        ('5 · Döngüsel bağımlılık','2 × 100 ms','10 × 10 ms','A: 5, B: 5')]) +
      '<h2>Ek koşular</h2><p>Deney 2’nin sessiz koşuları günlükle ölçümü karşılaştırır. Deney 3’te kurtarmasız koşular ilk tespitte kesilir; bu nedenle 60 saniyelik hız ölçümleriyle aynı grupta toplanmaz.</p>' +
      '<h2>Ortam ve birimler</h2><p>Windows x64, MinGW-w64 GCC ve GNU Make. Tablolarda ortalama ± örnek standart sapma kullanılmıştır. İşçi bloke süresi duvar saati değil, işçiler arasındaki süre toplamıdır. CPU oranı süreç CPU süresinin geçen süreye oranıdır ve çok çekirdekte %100’ü aşabilir. Windows süreç CPU sayacı yaklaşık 15,6 ms çözünürlüklü olduğundan ve işçiler çoğunlukla uyuduğundan CPU değerleri çok küçüktür ve yalnız bir büyüklük sırası gösterir; karşılaştırma için verim ve bloke süreleri esas alınmalıdır.</p>'))
    text.append(body('6. Performans değerlendirmesi', 'Alım/s bütün tampon alımlarını, uç/s yalnız son tüketimi sayar. Tamponda kalma ve bloke olma farklı ölçümlerdir.',
      table(['D.', 'Alım/s', 'Uç/s', 'Tamponda ms', 'Bloke işçi·s', 'Mutex/dk'], [
        (i, cell(base[i], 'throughput'), cell(base[i], 'terminal_throughput'), cell(base[i], 'avg_residence_ms'),
         cell(base[i], 'blocked_ms', 1000), cell(base[i], 'deadlocks_per_min')) for i in base]) +
      table(['D.', 'Boş işçi·s', 'Dolu işçi·s', 'Kilit işçi·s', 'Bloke/dilim ms', 'CPU %'], [
        (i, *(cell(base[i], k, 1000) for k in ('empty_ms','full_ms','lock_ms')),
         cell(base[i], 'avg_wait_ms'), cell(base[i], 'cpu_pct')) for i in base]) +
      '<h2>Günlük yazmanın maliyeti · Deney 2</h2>' + table(['Kip', 'Alım/s', 'CPU %'], [
        ('Günlüklü', cell(base[2], 'throughput'), cell(base[2], 'cpu_pct')),
        ('Sessiz', cell(quiet, 'throughput'), cell(quiet, 'cpu_pct'))]) +
      f'<h2>Kurtarmasız çıkış · Deney 3</h2><p>İlk tespitte çıkışa kadar {cell(early, "duration_s", places=3)} s; tüm koşuların çıkış kodu 6. Kurtarmalı koşularda ölçüm 60 s sürer ve çevrimler tekrar sayılabilir.</p>'))
    text.append(body('6.1. Karşılaştırma grafikleri', 'Çubuklar ortalamayı, uç çizgiler ± bir örnek standart sapmayı gösterir. Deney numaraları bir önceki sayfayla aynıdır.',
      f'<p><b>Darboğaz:</b> Deney 4’te boş tampon beklemesi {cell(base[4], "empty_ms", 1000)} işçi·s. Tüketici sayısı ve tüketim hızı, 50 ms aralıklı üreticilerden daha fazla talep yarattı.</p>' +
      f'<p><b>Geri besleme:</b> Deney 5’te {cycle5} mutex çevrimi, {logical5} mantıksal ilerlememe olayı. {exp5} 100 ms üretim aralığı ile işçilerin boş giriş/çıkış beklemeleri ve ters sıradaki kilit çekişmesi, bloke sürelerinin dağılımını belirler.</p>'))
    text.append(body('7. Sonuç', 'Tampon başına koşullar, gerçek mutex çevrimi tespiti ve ölçümü aynı yapılandırılabilir C uygulamasında birleştirildi.', '''
      <h2>Doğrulama</h2><p>Kapasite 1, FIFO, zincirleme dönüşüm, tekrarlayan gerçek mutex çevrimi, erken durdurma, mantıksal ilerlememe, sessiz kip ve geçersiz yapılandırmalar test edildi. Günlüklü deneylerde FIFO sırası ve sahiplik kaydı ham çıktı üzerinden yeniden denetlendi; teslimde kısa kesitler verildi.</p>
      <h2>Sınırlamalar</h2><p>Test edilen koşular kilit adaleti garantilemez; mutex çevrimi ve mantıksal ilerlememe birbirinden farklıdır. İlerleme izleyicisi, yalnız bazı işçilerin aç kaldığı veya zamanlama gecikmesiyle ilerlemeyen tüm durumları tespit etmez. Üretici ve tüketici gecikmeleri uyutma ile modellendiği için işlemci ağırlıklı gerçek işler ayrıca ölçülmelidir.</p>
      <h2>Tekrarlanabilirlik</h2><p>Deney bağlantıları, 60 saniyelik yapılandırmalar ve gerçek koşu özetleri paylaşılmıştır. Sayılar ortam değiştikçe farklılaşabilir.</p>'''))
    return text


def diagram(page, title, labels, y, loop=False):
    ink, edge, fill = (0.10, 0.32, 0.44), (0.13, 0.47, 0.54), (0.91, 0.96, 0.97)
    page.insert_text((54, y - 13), title, fontname='trf', fontfile=FONT, fontsize=10, color=ink)
    width, gap = 450/len(labels)-14, 20
    for i, label in enumerate(labels):
        x = 55 + i * (width + gap)
        box = pdf.Rect(x, y, x + width, y + 40)
        page.draw_rect(box, color=edge, fill=fill)
        page.insert_textbox(pdf.Rect(x+3, y+13, x+width-3, y+36), label, fontname='trf', fontfile=FONT, fontsize=8.5, align=1, color=ink)
        if i:
            py = y+15 if loop else y+20
            page.draw_line((x-gap, py), (x-2, py), color=edge, width=1.3)
            page.draw_line((x-7, py-3), (x-2, py), color=edge, width=1.3)
            page.draw_line((x-7, py+3), (x-2, py), color=edge, width=1.3)
            if loop:
                py = y+28
                page.draw_line((x-2, py), (x-gap, py), color=edge, width=1.3)
                page.draw_line((x-gap+5, py-3), (x-gap, py), color=edge, width=1.3)
                page.draw_line((x-gap+5, py+3), (x-gap, py), color=edge, width=1.3)


def chart(page, by, key, title, y, divisor=1):
    stats_rows = [stats(by[i, 'logging'], key, divisor) for i in range(1, 6)]
    maximum = max(1, max(avg + sd for avg, sd in stats_rows))
    ink, teal = (0.10, 0.32, 0.44), (0.12, 0.49, 0.56)
    left, span = 88, 365
    page.insert_text((54, y), title, fontname='trf', fontfile=FONT, fontsize=11, color=ink)
    for i, (avg, sd) in enumerate(stats_rows, 1):
        line_y = y + i * 20
        pos = left + avg / maximum * span
        lo, hi = left + max(0, avg - sd) / maximum * span, left + (avg + sd) / maximum * span
        page.insert_text((57, line_y+3), f'D{i}', fontname='trf', fontfile=FONT, fontsize=8, color=ink)
        page.draw_rect(pdf.Rect(left, line_y-5, max(left+.2, pos), line_y+5), color=None, fill=teal)
        page.draw_line((lo, line_y), (hi, line_y), color=ink, width=1)
        for x in (lo, hi):
            page.draw_line((x,line_y-4), (x,line_y+4), color=ink, width=.8)
        page.insert_text((hi+6, line_y+3), f'{avg:.1f}', fontname='trf', fontfile=FONT, fontsize=8, color=ink)


def render(contents, destination, by):
    fonts = Path(os.environ.get('REPORT_FONT_DIR', r'C:\Windows\Fonts'))
    normal, bold = 'arial.ttf', 'arialbd.ttf'
    if not (fonts / normal).is_file():
        fonts = Path(os.environ.get('REPORT_FONT_DIR', '/usr/share/fonts/truetype/dejavu'))
        normal, bold = 'DejaVuSans.ttf', 'DejaVuSans-Bold.ttf'
    global FONT
    FONT = str(fonts / normal)
    archive = pdf.Archive(str(fonts))
    css = f'''@font-face {{font-family: Body; src: url({normal});}}
    @font-face {{font-family: Body; src: url({bold}); font-weight: bold;}}
    body {{font-family: Body; font-size: 11pt; color: #253343; margin: 0;}}
    h1 {{font-size: 27pt; margin: 0 0 12pt; color: #112842;}}
    h2 {{font-size: 14pt; margin: 13pt 0 4pt; color: #153e5c;}}
    p {{line-height: 1.37; margin: 0 0 10pt;}}
    li {{margin-bottom: 5pt;}}
    .intro {{font-size: 13pt; color: #245779;}}
    .label {{font-size: 13pt; font-weight: bold; color: #245779; margin-top: 39pt;}}
    .cover {{font-size: 34pt; line-height: 1.18; font-weight: bold; margin: 29pt 0 15pt; color: #112842;}}
    .card {{background: #e9f4f6; border-left: 3pt solid #1f7786; padding: 9pt; margin: 13pt 0;}}
    .note {{font-size: 9pt; color: #465b6e; margin-top: 14pt;}}
    table {{border-collapse: collapse; margin: 5pt 0 10pt; width: 100%;}}
    th, td {{border: 0.6pt solid #becbd6; padding: 5pt 6pt; text-align: left; font-size: 9.4pt;}}
    th {{background: #e2eef2; font-weight: bold;}}'''
    with pdf.open() as doc:
        doc.set_metadata({'title': 'Üretici–Tüketici Sistemi ve Kilitlenme Tespiti', 'subject': 'İşletim Sistemleri Teknik Raporu'})
        for i, text in enumerate(contents, 1):
            page = doc.new_page(width=595, height=842)
            page.draw_rect(pdf.Rect(48, 44, 547, 45.5), fill=(0.10,0.46,0.54), color=None)
            page.insert_textbox(pdf.Rect(48, 27, 547, 42), 'BSM   /   2026-2027   /   TEKNİK RAPOR', fontname='trf', fontfile=FONT, fontsize=8, color=(0.16,0.32,0.43))
            max_y = {3: 380, 5: 420, 8: 310}.get(i, 781)
            spare, scale = page.insert_htmlbox(pdf.Rect(48, 64, 547, max_y), text, css=css, archive=archive, scale_low=1)
            if spare < 0 or scale != 1:
                raise ValueError(f'Rapor sayfa {i} yazı alanına sığmadı: {spare}, {scale}')
            if i == 3:
                diagram(page, 'FIFO: doğrudan veya dönüştürülmüş veri akışı', ['Üretici', 'FIFO A', 'Dönüştürücü', 'FIFO B', 'Tüketici'], 415)
                diagram(page, 'Gözlem: öğe verisi değil, durum ve ilerleme', ['İşçiler / Tamponlar', 'Bekleme grafiği', 'İzleyici'], 530)
            if i == 5:
                diagram(page, 'C1, B’yi bekliyor; C2, A’yı bekliyor', ['C1, A’yı tutuyor', 'C2, B’yi tutuyor'], 470, loop=True)
            if i == 8:
                chart(page, by, 'throughput', 'Şekil 3. Verim (GET/s)', 335)
                chart(page, by, 'blocked_ms', 'Şekil 4. Bloke süresi (işçi·saniye)', 490, 1000)
            page.draw_line(pdf.Point(48, 795), pdf.Point(547, 795), color=(0.74,0.80,0.84), width=0.6)
            page.insert_textbox(pdf.Rect(48, 804, 547, 826), f'{i:02d} / {len(contents):02d}', align=2, fontname='trf', fontfile=FONT, fontsize=9)
        doc.save(destination, deflate=True, garbage=4)
    with pdf.open(destination) as check:
        assert 6 <= len(check) == len(contents) <= 10
        assert all(len(p.get_text()) > 220 for p in check)
        normalized = [' '.join(p.get_text().split()) for p in check]
        assert 'Kilitlenme tespit yöntemi' in normalized[4]
        assert 'Performans değerlendirmesi' in normalized[6]
        assert 'Kaynak: işletim.pdf' not in ' '.join(normalized)
        assert all(check[i].get_drawings() for i in (2, 4, 7))


def package(group, number, complete):
    folder = number if complete else 'OGR_NO_EKLENECEK'
    destination = ROOT / (f'{group}.zip' if complete else 'TESLIM_ONIZLEME.zip')
    if complete and destination.name.casefold() == 'teslim_onizleme.zip':
        raise ValueError('TESLIM_ONIZLEME grup adı olarak kullanılamaz.')
    include = [ROOT/'Makefile', ROOT/'README.md', DOCS/'REPORT.pdf']
    include += list((ROOT/'src').rglob('*.c')) + list((ROOT/'src').rglob('*.h'))
    include += sorted((ROOT/'configs').glob('*.cfg'))
    logs = [OUT/'derleme_ve_test.txt', OUT/'ornek.txt', *(OUT/f'deney_{i}.txt' for i in range(1, 6)),
            OUT/'deney_2_quiet.txt', OUT/'deney_3_no_recovery.txt']
    sections = []
    for file in logs:
        content = file.read_text(encoding='utf-8')
        if file.name != 'derleme_ve_test.txt':
            if len(content.splitlines()) > 430 or content.count('\nSUMMARY ') != 1:
                raise ValueError(f'Terminal kesiti veya SUMMARY geçersiz: {file.name}')
        sections.append('=== ' + file.name + ' ===\n' + content)
    giris = ('Bu dosya, çalışan uygulamanın terminal çıktısını içerir. Uzun deney günlükleri kısaltılmıştır:\n'
             'her bölümde ilk ve son olay kesitleri, kritik olaylar (DEADLOCK, RECOVERY, STOP) ve tam SUMMARY satırı bulunur.\n'
             'Tam ham günlük FIFO, kapasite, sahiplik ve sayaç denetiminden geçirilmiştir (README: Ölçüm ve doğrulama).\n\n')
    terminal = (giris + '\n'.join(sections)).encode('utf-8')
    expected = {f'{folder}/{p.relative_to(ROOT).as_posix()}': p.read_bytes() for p in include}
    expected[f'{folder}/outputs/terminal.txt'] = terminal
    tmp = destination.with_suffix('.zip.tmp')
    try:
        with ZipFile(tmp, 'w', compression=ZIP_DEFLATED, compresslevel=7) as z:
            for name, data in sorted(expected.items()):
                z.writestr(name, data)
        with ZipFile(tmp) as z:
            assert set(z.namelist()) == set(expected) and z.testzip() is None
            for name, data in expected.items():
                assert z.read(name) == data, name
        os.replace(tmp, destination)
    finally:
        tmp.unlink(missing_ok=True)
    print(f'{destination} ({len(expected)} dosya; içerik doğrulandı)')


def main():
    group, number, members, complete = identity()
    by = read_runs(OUT/'ozet.csv')
    path = DOCS/'REPORT.pdf'
    temp = path.with_name('REPORT.tmp.pdf')
    try:
        report = pages(group, number, members, complete, by)
        render(report, temp, by)
        os.replace(temp, path)
    finally:
        temp.unlink(missing_ok=True)
    package(group, number, complete)
    print(f'{path} ({len(report)} sayfa)')
    if not complete:
        print('TASLAK: docs/grup.json dosyasına gerçek grup adı, öğrenci numarası ve üç üye adı girilmeli.')


if __name__ == '__main__':
    main()
