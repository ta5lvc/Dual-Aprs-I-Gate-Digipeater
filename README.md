# Dual APRS I-Gate / Digipeater (AFSK 1200Baud + LoRa)

![Ön](images/DualOn.png)
![Arka](images/DualArka.png)
![Şematik](images/Schematic.png)
![Back](images/Back.jpeg)
![Front](images/Front.jpeg)
![Front1](images/Front1.jpeg)
![Dashboard AFSK](images/Dashboard AFSK.jpeg)
# DUAL APRS I-Gate / Digipeater — Proje Notu

(ESP32-S3, AFSK 1200 Baud + LoRa APRS, tek kart üzerinde birleşik firmware)

## 1) Bu cihaz ne yapar?

Tek bir ESP32-S3 kart üzerinde **iki bağımsız APRS alt sistemi aynı anda** çalışır:

- **AFSK tarafı**: Klasik 1200 baud Bell 202 AFSK/AX.25 paket-radyo modemi. Bir el/mobil
  telsizin hoparlör çıkışını (RX) ve mikrofon girişini (TX) kullanarak normal APRS
  frekansında (TR'de genelde 144.800 MHz) paket dinler/gönderir.
- **LoRa tarafı**: SX1268 modülü ile 433 MHz bandında LoRa APRS paketleri dinler/gönderir
  (Türkiye'de yaygın LoRa APRS ağı, genelde 433.775 MHz).

İkisi de aynı anda **I-Gate** (RF'ten duyduğunu internete/APRS-IS'e aktarma) ve/veya
**Digipeater** (RF'ten duyduğunu tekrar RF'ten basma) olarak çalışabilir. Hangi modun
aktif olacağı her iki taraf için de ayrı ayrı web arayüzünden seçilir.

Cihaz aynı zamanda **tek bir OLED ekranda** her iki tarafın durumunu sırayla gösterir,
**tek bir WiFi radyosunu** her iki tarafın da paylaştığı tek web sunucusu üzerinden
yönetir, ve **tek bir EEPROM**'da (farklı adres bölgelerinde) her iki tarafın ayarlarını
tutar.

## 2) Donanım / Pin Bağlantıları

| İşlev | Pin |
|---|---|
| AFSK RX (telsiz hoparlör çıkışı → ESP32 ADC) | GPIO4 |
| AFSK TX (ESP32 PWM → telsiz mikrofon girişi) | GPIO5 |
| PTT (telsizi mandallama) | GPIO7 |
| GPS RX (GPS modülünün TX'i buraya) | GPIO16 |
| DHT11 sıcaklık/nem sensörü | GPIO41 |
| Ortak RX/TX durum LED'i (AFSK ve LoRa paylaşır) | GPIO38 |
| OLED güç anahtarı (SI2302 MOSFET) | GPIO15 |
| Nextion ekran güç anahtarı (opsiyonel, SI2302) | GPIO17 |
| Nextion UART (opsiyonel) | RX=18, TX=21 |
| LoRa SPI: SCK / MISO / MOSI / CS / DIO1 | 9 / 6 / 8 / 11 / 10 |

LoRa modülü: **SX1268** (RadioLib kütüphanesi ile sürülüyor), -9..22 dBm TX gücü ve
akım sınırı (OCP) ayarlanabilir.

OLED: paylaşılan TEK ekran (1.3" SH1106, 128x64, I2C), hem AFSK hem LoRa durum
sayfalarını kendi rotasyonunda gösterir — AFSK'nin eskiden var olan ayrı OLED sürücüsü
kaldırıldı, ekranı artık sadece LoRa tarafının u8g2 sürücüsü yönetiyor.

## 3) İlk Açılış ve Bağlanma

1. Cihaza güç verilince kısa bir açılış sesi/LED yanıp sönmesi olur.
2. Cihaz EEPROM'da kayıtlı bir WiFi ağı yoksa **kendi AP'sini** açar: SSID, kayıtlı
   çağrı işaretiyle aynıdır (ilk kurulumda `NOCALL-10`), şifre varsayılan `12345678`.
3. Bu AP'ye bağlanıp tarayıcıdan **`http://192.168.4.1`** adresine gidin.
4. Eğer EEPROM'da bir Ev WiFi veya GSM WiFi bilgisi kayıtlıysa, cihaz AYRICA o ağa da
   bağlanmayı dener (AP+STA modu) — o durumda cihazın gerçek ağdaki IP adresinden de
   erişilebilir (seri port/monitörden IP loglanır).

## 4) Web Arayüzü Yapısı

İki ayrı dashboard/ayarlar seti vardır, aynı sunucu (port 80) üzerinde farklı yollarda:

- **AFSK tarafı**: `/` (dashboard), `/config` (ayarlar), `/update` (firmware)
- **LoRa tarafı**: `/lora` (dashboard), `/lora/config` (ayarlar), `/lora/update` (firmware)

Her iki dashboard'da da üstte nav bar ile diğerine geçiş linki vardır.

### LoRa Dashboard (`/lora`) neler gösterir
- RX / TX / Digipeated paket sayaçları, Uptime
- Son LoRa paketinin **RSSI/SNR sinyal göstergesi** (canlı, yeni paket gelince yanıp söner)
- **Pusula kartı**: en son konum içeren paketin bize göre mesafe/yönü, APRS sembol
  ikonuyla birlikte
- Bağlantı kartı: Callsign, Çalışma Modu, WiFi/APRS-IS durumu, batarya voltajı, boş heap
- Gate/Digipeat edilen paketlerin canlı listesi (renk kodlu: kendi paketin / gate edilen /
  digipeat edilen / lokal)

### LoRa Ayarlar (`/lora/config`) sekmeleri
- **İstasyon**: çağrı işareti, enlem/boylam, APRS sembol, yorum/durum metni, beacon
  periyodu, otomatik restart saati, kara liste
- **LoRa**: frekans, bant genişliği, Spreading Factor, Coding Rate, TX gücü, akım
  sınırı (OCP) — ayrıca tek tıkla RF test paketi gönderme butonu
- **APRS-IS**: sunucu/port/passcode (canlı WiFi + APRS-IS bağlantı durumu gösterilir)
- **Çalışma Modu**: Sadece I-Gate / Sadece Digipeat / İkisi de
- **WiFi**: Ev WiFi ve GSM WiFi bilgileri, aktif bağlantı yöntemi, statik IP
  (NOT: WiFi bilgileri aslında AFSK'nin EEPROM alanında tek bir fiziksel radyo için
  tutulur — LoRa ve AFSK AYNI WiFi ayarlarını paylaşır, çünkü kartta tek WiFi radyosu var)
- **AP Ayarları**: cihazın kendi yayınladığı ağın adı/şifresi
- **Yedek & Geri Yükle**: tüm ayarları JSON olarak indirme / JSON'dan geri yükleme

### Firmware Güncelleme (`/update` veya `/lora/update`)
İkisi de **aynı cihazın tüm firmware'ini** günceller (AFSK+LoRa birleşik tek `.bin`).
Arduino IDE'de **Sketch → Export Compiled Binary** ile üretilen `.ino.bin` dosyası
sürükle-bırak ile yüklenir. Yükleme tamamlanınca cihaz otomatik yeniden başlar ve sayfa
kendiliğinden ana ekrana yönlenir.

## 5) Çalışma Modları (her iki taraf için ayrı ayrı seçilebilir)

| Mod | Ne yapar |
|---|---|
| Sadece I-Gate | RF'ten duyduğunu APRS-IS'e (internete) aktarır, RF'ten tekrar basmaz |
| Sadece Digipeat | RF'ten duyduğunu RF'ten tekrar basar (WIDE1-1 vb.), internete bağlanmaz |
| İkisi de | Hem I-Gate hem Digipeat aynı anda |

## 6) Önemli Teknik Notlar

- **Kara liste**: AFSK ve LoRa ayrı kara liste alanlarına sahip ama bir çağrı işareti
  bir taraftan engellenince OTOMATİK olarak diğer taraftan da engellenir (çapraz kontrol).
- **Güç tasarrufu KAPALI** tutulmuş (WiFi.setSleep(false)): WiFi'nin periyodik uyku
  modu AFSK paket alımının bit senkronunu bozabildiği için bilerek devre dışı.
- AFSK alt sistemi web arayüzünden tamamen **Pasif** yapılabilir (donanım/RAM hiç
  kullanılmaz) — web sunucusu her zaman çalışmaya devam eder, tekrar Aktif yapılabilir.
- OTA (firmware) yüklemesi sırasında AFSK'nin ağır periyodik işleri (GPS/beacon/TX
  kuyruğu) otomatik olarak atlanır, böylece yükleme tıkanmaz.
- Cihaz isteğe bağlı olarak belirli saatte bir kendini otomatik yeniden başlatabilir
  (İstasyon ayarlarındaki "Otomatik Restart" seçeneği).

## 7) Sorun Giderme — Hızlı Kontrol Listesi

- **Ekran hiçbir şey göstermiyor**: OLED güç anahtarı (GPIO15) EEPROM ayarından kapalı
  olabilir, Sistem ayarlarından kontrol edin.
- **WiFi'ye bağlanamıyor**: Ayarlar → WiFi sekmesinden SSID/şifreyi kontrol edin; şifre
  en az 8 karakter olmalı.
- **APRS-IS "Bağlı (Doğrulanmadı!)" gösteriyor**: Passcode yanlış/eski — Ayarlar →
  APRS-IS sekmesinden passcode'u kontrol edin (callsign'a göre doğru passcode'u
  hesaplayan online araçlar mevcuttur).
- **Paket alınmıyor (AFSK)**: Telsiz ses seviyesi/squelch ayarı, web dashboard'daki
  canlı VU metre ile ayarlanabilir (kırpılma olmayacak şekilde).
- **Paket alınmıyor (LoRa)**: Frekans/SF/CR/BW ayarlarının karşı istasyonla (veya ağ
  standardıyla, TR'de genelde 433.775 MHz / SF12 / BW125 / CR5) eşleştiğinden emin olun.

## 8) Son Kullanıcı Sorumluluk Beyanı

Bu proje (donanım tasarımı, yazılım/firmware ve burada anlatılan kullanım/kurulum
yöntemleri) olduğu gibi, herhangi bir garanti verilmeksizin paylaşılmıştır. Cihazın
kurulumu, ayarlanması, bir telsiz/LoRa vericisine bağlanması, frekans/güç ayarlarının
yapılması, firmware güncellemesi yapılması ve günlük kullanımı **tamamen uygulayan/
kullanan kişinin sorumluluğundadır.**

- Yanlış frekans, güç seviyesi veya yayın ayarı nedeniyle oluşabilecek radyo
  spektrumu ihlalleri, lisans/izin gereklilikleri ve ilgili mevzuata uyum sorumluluğu
  kullanıcıya aittir.
- Donanıma (telsiz, LoRa modülü, ESP32 kart, güç kaynağı vb.) veya üçüncü taraf
  cihazlara gelebilecek hasarlardan, yanlış bağlantı/yanlış firmware yükleme gibi
  işlemlerden doğacak veya doğması muhtemel her türlü zarardan kullanıcı sorumludur.
- Bu notta veya projenin diğer dosyalarında yer alan bilgiler "olduğu gibi" sunulmuştur;
  doğacak, doğması muhtemel her türlü maddi/manevi zarar, veri kaybı veya üçüncü
  kişilere verilecek zararlardan geliştirici/hazırlayan sorumlu tutulamaz — sorumluluk
  uygulayan ve kullanana aittir.
