#ifndef CONFIG_H
#define CONFIG_H

// --- ESP32 CONFIGURATION ---
#define ADC_PIN               4       // Sesi okuma (RX)
#define PWM_PIN               5       // Sesi gönderme (TX)
#define PTT_PIN               7       // Push-to-Talk (Telsizi Mandallama)

// --- DHT11 SICAKLIK/NEM SENSORU (SADECE AFSK tarafinda kullanilir) ---
#define DHT11_PIN             41      // Tek-hat (OneWire benzeri) veri hatti
#define DHT11_READ_INTERVAL_MS 60000  // DHT11 donanimsal olarak ~1sn'den sik okunamaz; beacon'a yetecek kadar seyrek okunur

// --- GPS (NMEA) ---
#define GPS_RX_PIN            16      // ESP32 RX <- GPS TX
#define GPS_TX_PIN            -1      // Kullanilmiyor (GPS'e veri gonderilmiyor)
#define GPS_BAUD              9600
#define GPS_FIX_TIMEOUT_MS    15000   // Bu sure boyunca gecerli cumle gelmezse fix kaybedilmis sayilir

// --- AFSK ILK RF BEACON GECIKMESI ---
// Sistem acildiktan sonra AFSK'nin kendini RF'ten "hazirim" diye bildiren ilk beacon
// paketi bu sure dolmadan gonderilmez (bkz. afsk_modem.cpp handleBeacon()) - pil ile
// calisirken OLED/Nextion guc anahtarlarinin kademeli acilisiyla (asagida) TX'in akim
// cekisinin CAKISMAMASI icin. SADECE RF'i geciktirir - APRS-IS'e (internet) giden
// beacon, WiFi/APRS-IS baglanti prosedurunun normal bir parcasi olarak bundan
// BAGIMSIZ, sistem acilir acilmaz (baglanti kurulur kurulmaz) gider.
#define AFSK_FIRST_BEACON_DELAY_MS  60000

// --- DURUM LED'I (TX ve RX ayni fiziksel LED/pini paylasir, GPIO38) ---
// TX: verici aktif oldugu surece TEK bir uzun yanma (mainTransmit/mainReceive HIGH/LOW).
// RX (hem AFSK hem LoRa): RX_LED_BLINK_COUNT kez kisa kisa yanip soner - TX'in tek-uzun-
// yanmasindan gozle ayirt edilebilsin diye (bkz. triggerRxLedBlink/serviceRxLedBlink).
#define STATUS_LED_PIN        38
#define RX_LED_BLINK_COUNT     2      // RX'te kac kez yanip sonecegi
#define RX_LED_BLINK_MS        80     // Her yanma/sonme fazinin suresi

// --- OLED GUC KONTROLU (SI2302 N-kanal MOSFET, dusuk-taraf anahtarlama) ---
// Gate GPIO15'e bagli: HIGH = MOSFET iletimde = OLED GND hattina baglanir = OLED ACIK.
// LOW = OLED'in gucu tamamen kesilir. setup() cold-boot'ta HER IKI ekran gucunu de
// GUVENLI VARSAYILAN olarak KAPALI baslatir (floating gate riskini onlemek icin);
// gercek ACMA islemi EEPROM'daki kayitli tercihe gore loadFromEEPROM() icinde,
// Nextion'dan DISPLAY_POWER_STAGGER_MS kadar once yapilir (bkz. asagidaki not).
// Web arayuzunden (Ayarlar->Sistem) acilip kapatilabilir, son durum EEPROM'da tutulur.
#define OLED_POWER_PIN         15
#define OLED_POWER_ON          HIGH
#define OLED_POWER_OFF         LOW

// --- NEXTION GUC KONTROLU (SI2302 N-kanal MOSFET, dusuk-taraf anahtarlama) ---
// Gate GPIO17'ye bagli: HIGH = MOSFET iletimde = Nextion GND hattina baglanir = ACIK.
// OLED ile ayni mantik (bkz. yukaridaki OLED_POWER_* notu).
#define NEXTION_POWER_PIN      17
#define NEXTION_POWER_ON       HIGH
#define NEXTION_POWER_OFF      LOW

// Pil ile calisirken OLED (GPIO15) ve Nextion (GPIO17) SI2302'lerinin AYNI ANDA devreye
// girip ani akim cekislerinin ust uste binmesi ESP32-S3'u brownout'a dusurup restart
// donguye sokabiliyordu. loadFromEEPROM() icinde OLED acildiktan DISPLAY_POWER_STAGGER_MS
// sonra Nextion acilarak bu yuk cakismasi onlenir (bkz. eeprom_store.cpp).
#define DISPLAY_POWER_STAGGER_MS  400


// --- EKRAN SECIMI (Web arayuzunden ayarlanir, karsilikli dislamali) ---
// OLED ve Nextion ayni anda calisamaz: biri secilince digeri otomatik kapanir.
// DISPLAY_NONE (0): Her iki ekran da pasif.
// DISPLAY_OLED (1): Paylasilan OLED (Lora_display_ui.cpp / u8g2) aktif, Nextion pasif.
// DISPLAY_NEXTION (2): Nextion (UART) aktif, OLED pasif.
// Varsayilan DISPLAY_OLED - I2C hattinda OLED bulunursa otomatik calisir.
#define DISPLAY_NONE     0
#define DISPLAY_OLED     1
#define DISPLAY_NEXTION  2
#define DISPLAY_OLED_096 3  // 0.96" SSD1306 (1 = 1.3" SH1106/SH1106G)

// --- NEXTION EKRAN (UART - GPIO18=RX, GPIO21=TX) ---
#define NEXTION_RX_PIN         18
#define NEXTION_TX_PIN         21
#define NEXTION_BAUD           9600
#define NEXTION_UPDATE_MS    1000

#define PWM_CHANNEL           0
#define PWM_FREQ              100000
#define PWM_RES               8
#define SAMPLE_RATE_TX        20000

#define WELCOME_MSG           "ESP32-S3 Standalone APRS iGate/Digipeater"
#define FIRMWARE_VERSION      "2.1.0"
#define MIN_PACKET_LEN        18
#define PACKET_SIZE           340
#define AX25_MARK             0
#define AX25_SPACE            1
#define CHECK_CRC_BY_DEFAULT  1

#define BIT_DELAY_US          833     // Microseconds for 1200 baud
#define TXDELAY               50      // Number of 6.7ms delay cycles (send flags)

// --- RX ORNEKLEME (DMA tabanli surekli ADC) ---
// Eskiden 13.2kHz'lik donanim zamanlayici kesmesi (timerAlarm(...,75,...)) her ornek icin
// modemTask'i uyandirip analogRead() cagiriyordu - CPU (WiFi/web gorevleriyle) gecikirse
// ornekler kacip DOGRUSAL INTERPOLASYONLA tahmin ediliyordu (bkz. eski missedSampleCount/
// maxMissedBurst mantigi). Artik ESP-IDF'in adc_continuous (DMA) surucusu kullaniliyor:
// ornekler donanim tarafindan TAM bu hizda toplanip bir ring buffer'a yazilir, CPU ne kadar
// gecikse de GERCEK ornek kaybolmaz (ring buffer tasmadigi surece). Hiz (13333 Hz = 1/75us)
// DEGISTIRILMEMELI - modemTask'teki bit-senkron matematigi (bit_timer'in 11'lik donguleri,
// ~1200 baud icin ~11.1 ornek/bit) bu hiza gore kalibre edilmistir.
#define AFSK_ADC_SAMPLE_RATE_HZ 13333
#define ADC_SAMPLE_RING_SIZE  512  // ~38ms paye (13333 Hz'de) - normal kosullarda hicbir zaman dolmaz
#define MARK_FREQ             1200
#define SPACE_FREQ            2200

// --- YAZILIMSAL AGC ---
// Telsiz squelch'i 0'da (surekli acik) calistirildigi icin modem HER ZAMAN bir arka plan
// gurultusune maruz kalir (sessizlik yok). Bu kosulda zarfi YAVAS sondurmek (buyuk shift)
// daha ISTIKRARLI bir taban/esik verir - hizli sonumde zarf her gurultu tepesine gore
// ziplayip esigi de oynatir, bu da zayif paketlerin gurultuyle karismasina/kacirilmasina
// yol acar. 7'den 8'e cikarildi (paket cozme basarisini artirmak icin); gerekirse 9'a
// kadar denenebilir.
#define AGC_DECAY_SHIFT        8           // Zarfin ne kadar yavas "sondugu" (buyuk = yavas sonum)
#define AGC_MAX_THRESHOLD      250         // Guvenlik ust siniri

// --- CANLI SINYAL SEVIYESI GOSTERGESI ---
#define SIGNAL_PEAK_WINDOW_MS 400
#define SIGNAL_PEAK_WINDOW_LONG_MS 10000
#define SIGNAL_PEAK_WINDOW_1S_MS 1000
#define SIG_HISTORY_SIZE 60

// Test Modu
#define TEST_TX_INTERVAL 10000

// Built-in RGB NeoPixel kontrolü (standart ESP32'de pin 48 çökmesini engellemek için)
#if defined(RGB_BUILTIN) && (RGB_BUILTIN >= 0) && (RGB_BUILTIN < SOC_GPIO_PIN_COUNT)
  #define SAFE_NEOPIXEL_WRITE(r, g, b) neopixelWrite(RGB_BUILTIN, r, g, b)
#else
  #define SAFE_NEOPIXEL_WRITE(r, g, b) do {} while(0)
#endif

// --- RF RX PACKET HISTORY (Web Dashboard için) ---
#define HISTORY_SIZE 50

// --- APRS MESAJ (Message) GECMISI - Web Dashboard icin ---
#define MSG_HISTORY_SIZE 15
// Paket durumu: telsizden duyulan HER paket (CRC hatali olsa bile) burada gorunsun istendigi icin durum kullanilir.
#define PKT_STATUS_CRC_ERROR 0  // Duyuldu ama icerik bozuk (CRC hatasi)
#define PKT_STATUS_LOCAL     1  // Gecerli paket, sadece RF (iGate'e iletilmedi)
#define PKT_STATUS_GATED     2  // Gecerli paket, APRS-IS'e iletildi
#define PKT_STATUS_ECHO      3  // CRC hatali, ama gecerli bir paketin hemen ardindan gelen "hayalet" kopya (ayni TX'in bozuk yankisi)
#define PKT_STATUS_NOISE     4  // CRC hatali VE AX.25/APRS yapisina uymuyor (isPlausibleAx25=false) - crcErrorCount'a sayilmaz,
                                 // ama ham yakalamayi gormek/denetlemek isteyenler icin gecmise yine de eklenir
#define PKT_STATUS_RECOVERED 5  // CRC hatali AMA yapisi (callsign/path/DTI) gecerli bir APRS cercevesine uyuyor (isPlausibleAx25=true) -
                                 // ve bit-duzeltme de basarisiz oldu; yine de yerel gecmiste gosterilir, ASLA gate/digipeat edilmez

// Bir paket dogru cozuldukten sonra bu sure icinde gelen CRC hatalari, ayni transmisyonun
// bozuk "hayalet" ikinci kopyasi sayilir (senkron toleransinin paket kuyrugunda sahte flag yakalamasi).
// ONEMLI: Bu deger RX_MUTE_AFTER_TX_MS'DEN BUYUK olmali! lastTxEndTime, TX bitisinde (PTT
// birakilirken) rx_mute_until ile AYNI ANDA kaydediliyor (bkz. mainReceive()). Eger bu sure
// mute penceresinden kisa/esit olursa, decoder mute bitip dinlemeye TAM basladigi anda yanki
// kontrolu zaten suresi dolmus olur - kendi TX'imizin kalinti/sizinti sesi HER ZAMAN gercek
// "CRC Hatasi" sayilir, asla yanki olarak filtrelenmez (saha testinde tam bu tespit edildi:
// kendi beacon paketimiz "CRC Hatasi" olarak duyuluyordu). Mute penceresinin (700ms) uzerine,
// decode/cerceveleme gecikmesi icin de pay birakip 1200ms yapildi.
#define ECHO_SUPPRESS_MS      2000
#define RX_MUTE_AFTER_TX_MS  1000

// Ring Buffer: Paket yığılmasında kayıp önlenir (5 slot, lock-free)
#define RX_RING_SIZE 5

// --- ANTI-FLOOD BUFFER ---
#define ANTI_FLOOD_SIZE 20

// --- TX QUEUE ---
#define TX_QUEUE_MAX 5
#define TX_QUEUE_MAX_PKT_LEN 256

// --- IS GATE QUEUE ---
// APRS-IS baglantisi kopukken (reconnect penceresi, WiFi kesintisi vb.) gate edilmesi
// gereken paketler dogrudan atilmasin diye kisa sureligine burada bekletilir.
#define IS_GATE_QUEUE_MAX 8
#define IS_GATE_QUEUE_PKT_LEN 220
// Kuyrukta bu sureden (ms) daha eski kalan paketler artik guncelligini yitirmis sayilip
// (ozellikle konum raporlarinda "gec kalmis" veri APRS-IS'e yanlis izlenim verir) atilir.
#define IS_GATE_MAX_AGE_MS 30000

// --- KAYITLI BULTEN ON-AYARLARI ---
#define BLN_PRESET_COUNT 5

// --- EEPROM CONFIGURATION ---
#define EEPROM_SIZE 1200

// Tum sketch (AFSK + LoRa) icin TEK EEPROM.begin() cagrisinda kullanilan toplam boyut
// (bkz. ana .ino setup()). AFSK 0x000-0x4AF (EEPROM_SIZE=1200) araligini kullanir, LoRa
// kendi adreslerini LORA_EEPROM_BASE (0x4B0) ile kaydirip oradan itibaren kullanir - toplam
// kullanilan en yuksek adres LORA_EEPROM_BASE + 0x222 = 0x6D2 (1746 bayt), bolluk payiyla
// 2048'e yuvarlandi. BURADA tanimlanmasinin sebebi: hem ana .ino (EEPROM.begin icin) HEM
// /reset_eeprom gibi "TUM EEPROM'u temizle" handler'larinin (Afsk_web_dashboard.cpp) AYNI
// degeri gorebilmesi - eskiden sadece .ino'da tanimliydi, /reset_eeprom yanlislikla SADECE
// EEPROM_SIZE (AFSK'nin kendi bolgesi) kadar temizleyip LoRa'nin ayarlarini (callsign, WiFi,
// LoRa radio parametreleri vb.) "Tum ayarlar silindi" mesajina ragmen SESSIZCE KORUYORDU.
#define COMBINED_EEPROM_SIZE 2048

#define EEPROM_LEN_CALLSIGN       9
#define EEPROM_LEN_LATI           9

#define EEPROM_LEN_LONG          10
#define EEPROM_LEN_TABLO          1
#define EEPROM_LEN_ICON           1
#define EEPROM_LEN_TUR            1
#define EEPROM_LEN_COMMENT       70
#define EEPROM_LEN_STATUS        70
#define EEPROM_LEN_DIGI           1
#define EEPROM_LEN_TIME           2
#define EEPROM_LEN_PASS           5
#define EEPROM_LEN_PORT           5
#define EEPROM_LEN_SERVER        45
#define EEPROM_LEN_WIFI1         25
#define EEPROM_LEN_PASS1         25
#define EEPROM_LEN_WIFI_GSM      25
#define EEPROM_LEN_PASS_GSM      25
#define EEPROM_LEN_WIFI_SEL       1

#define EEPROM_ADDR_CALLSIGN     0x000
#define EEPROM_ADDR_LATI         0x009
#define EEPROM_ADDR_LONG         0x012
#define EEPROM_ADDR_TABLO        0x01C
#define EEPROM_ADDR_ICON         0x01D
#define EEPROM_ADDR_TUR          0x01E
#define EEPROM_ADDR_COMMENT      0x01F
#define EEPROM_ADDR_STATUS       0x065
#define EEPROM_ADDR_DIGI         0x0AB
#define EEPROM_ADDR_TIME         0x0AE
#define EEPROM_ADDR_PASS         0x0B7
#define EEPROM_ADDR_PORT         0x0BC
#define EEPROM_ADDR_SERVER       0x0C1
#define EEPROM_ADDR_WIFI1        0x0EE
#define EEPROM_ADDR_PASS1        0x107
#define EEPROM_LEN_PATH          25
#define EEPROM_ADDR_PATH         0x120
#define EEPROM_ADDR_WIFI_GSM     0x139
#define EEPROM_ADDR_PASS_GSM     0x152
#define EEPROM_ADDR_WIFI_SEL     0x16B
#define EEPROM_LEN_OP_MODE        1
#define EEPROM_ADDR_OP_MODE      0x16C
#define EEPROM_LEN_STATIC_IP     16
#define EEPROM_ADDR_STATIC_IP    0x16D
#define EEPROM_ADDR_STATIC_GW    0x17D
#define EEPROM_ADDR_STATIC_SN    0x18D
#define EEPROM_ADDR_STATIC_DNS   0x19D
#define EEPROM_LEN_RUNTIME        5
#define EEPROM_ADDR_RUNTIME      0x1AD
#define EEPROM_LEN_RX_THRESH      3
#define EEPROM_ADDR_RX_THRESH    0x1B5
#define EEPROM_LEN_AGC_RATIO      3
#define EEPROM_ADDR_AGC_RATIO    0x1B8
#define EEPROM_LEN_DISPLAY_TYPE   1
#define EEPROM_ADDR_DISPLAY_TYPE 0x1BB
#define EEPROM_LEN_BLACKLIST    200
#define EEPROM_ADDR_BLACKLIST   0x1BC
#define EEPROM_LEN_MAX_SYNC_ERRS  3
#define EEPROM_ADDR_MAX_SYNC_ERRS 0x284
#define EEPROM_LEN_CARRIER_LOSS   3
#define EEPROM_ADDR_CARRIER_LOSS  0x287

// --- KAYITLI BULTEN ON-AYARLARI (5 slot: BLN numarasi + metin) ---
#define EEPROM_LEN_BLN_NUM        2   // "1".."9" + null
#define EEPROM_LEN_BLN_TEXT      80   // Bulten metni (APRS TX'te 67 karaktere kirpilir)
#define EEPROM_BLN_SLOT_SIZE      (EEPROM_LEN_BLN_NUM + EEPROM_LEN_BLN_TEXT)
#define EEPROM_ADDR_BLN_BASE     0x290 // slot i: BASE + i*EEPROM_BLN_SLOT_SIZE (numara sonra metin)

#define EEPROM_ADDR_BLN_AUTO_EN  (EEPROM_ADDR_BLN_BASE + BLN_PRESET_COUNT * EEPROM_BLN_SLOT_SIZE)
#define EEPROM_LEN_BLN_AUTO_EN    1
#define EEPROM_ADDR_BLN_AUTO_INT (EEPROM_ADDR_BLN_AUTO_EN + EEPROM_LEN_BLN_AUTO_EN)
#define EEPROM_LEN_BLN_AUTO_INT   5

// --- EN UZUN TEK DONMA (maxMissedBurst) KALICI REKOR - reboot sonrasi da korunsun diye EEPROM'a yazilir ---
#define EEPROM_ADDR_MAX_BURST    (EEPROM_ADDR_BLN_AUTO_INT + EEPROM_LEN_BLN_AUTO_INT)
#define EEPROM_LEN_MAX_BURST      11

// --- AP (Erisim Noktasi) AYARLARI - web arayuzunden degistirilebilir ---
#define EEPROM_LEN_AP_SSID       25
#define EEPROM_ADDR_AP_SSID      (EEPROM_ADDR_MAX_BURST + EEPROM_LEN_MAX_BURST)
#define EEPROM_LEN_AP_PASS       25
#define EEPROM_ADDR_AP_PASS      (EEPROM_ADDR_AP_SSID + EEPROM_LEN_AP_SSID)

// --- ALT SISTEM ACIK/KAPALI ANAHTARLARI (birlesik sketch) ---
// Kullanici AFSK ve LoRa alt sistemlerini birbirinden bagimsiz olarak devreye
// alip kapatabilsin diye. Ikisi de AFSK'nin (her zaman calisan, hicbir kosulda
// devre disi kalmayan) dashboard'undaki Sistem sayfasindan yonetilir - boylece
// LoRa'yi kapatsan bile onu tekrar acabilecegin bir kontrol paneli her zaman
// ayakta kalir. "LORA_ENABLED" burada AFSK'nin KENDI EEPROM alaninda tutulur
// (LoRa'nin kendi EEPROM bolgesinde degil) - AFSK dashboard'u LoRa'nin
// Lora_globals.h'sini hic include etmeden bu bayragi okuyup yazabilsin diye.
// loraSetup() bu adresi (Lora_globals.h'de AYNI SAYISAL DEGERLE tanimli
// AFSK_LORA_ENABLED_EEPROM_ADDR uzerinden) dogrudan EEPROM.read() ile okur.
#define EEPROM_LEN_AFSK_ENABLED  1
#define EEPROM_ADDR_AFSK_ENABLED (EEPROM_ADDR_AP_PASS + EEPROM_LEN_AP_PASS)
#define EEPROM_LEN_LORA_ENABLED  1
#define EEPROM_ADDR_LORA_ENABLED (EEPROM_ADDR_AFSK_ENABLED + EEPROM_LEN_AFSK_ENABLED)

// KORUMA: Lora_globals.h bu adresi Lora_globals.h'yi config.h'yle birlikte include
// EDEMEDIGI icin (makro cakismasi) AFSK_LORA_ENABLED_EEPROM_ADDR olarak 0x46E'ye
// ELLE KOPYALAMIS durumda. Yukaridaki zincirdeki herhangi bir alan (orn. EEPROM_ADDR_AP_PASS
// veya oncesi) buyur/kucultulurse bu deger sessizce kayar ve Lora_globals.h yanlis
// EEPROM baytini okur/yazar hale gelir (orn. "LoRa enable" anahtari calismaz olur).
// Bu assert o kaymayi derleme zamaninda yakalar.
static_assert(EEPROM_ADDR_LORA_ENABLED == 0x46E,
              "EEPROM_ADDR_LORA_ENABLED kaydi! Lora_globals.h'deki AFSK_LORA_ENABLED_EEPROM_ADDR degerini de guncelleyin.");

// --- PAYLASILAN OLED PANEL TIPI (1.3" SH1106 / 0.96" SSD1306) ---
// Fiziksel OLED'i LoRa tarafi yonetiyor (bkz. Lora_display_ui.cpp: setupOled()), ama secim
// AFSK'nin Ayarlar->Ekran sayfasindan yapiliyor - LORA_ENABLED ile ayni "AFSK'nin dashboard'u
// LoRa'nin globals.h'sini hic include etmeden, ELLE ESLESTIRILMIS SABIT bir sayisal EEPROM
// adresi uzerinden yazar/okur" mantigi (bkz. yukaridaki AFSK_LORA_ENABLED_EEPROM_ADDR notu).
// BU DEGER Lora_globals.h'deki EEPROM_ADDR_OLED_TYPE (= LORA_EEPROM_BASE + 0x222 = 0x6D2)
// ile SAYISAL OLARAK AYNI OLMALI - config.h buraya Lora_globals.h'yi include edemeyecegi
// icin (EEPROM_SIZE/EEPROM_LEN_*/EEPROM_ADDR_* makro cakismasi kurali) deger elle kopyalandi.
#define LORA_OLED_TYPE_EEPROM_ADDR 0x6D2
#define LORA_OLED_TYPE_SH1106_13   0  // 1.3" 128x64, SH1106 kontrolcu (varsayilan)
#define LORA_OLED_TYPE_SSD1306_096 1  // 0.96" 128x64, SSD1306 kontrolcu

// --- APRS MESAJI ILE HAVA DURUMU KOMUTU (AFSK RF, ornegin ":MYCALL   :ANKARA CANKAYA HAVA") ---
// Acik/kapali anahtari - varsayilan ACIK (0xFF/ilk kurulum = acik, sadece acikca 0 yazilmissa kapali).
#define EEPROM_LEN_WEATHER_CMD_EN  1
#define EEPROM_ADDR_WEATHER_CMD_EN (EEPROM_ADDR_LORA_ENABLED + EEPROM_LEN_LORA_ENABLED)

// --- OLED GUC ANAHTARI (SI2302, GPIO15) ACIK/KAPALI DURUMU ---
// Varsayilan ACIK (0xFF/ilk kurulum = acik, sadece acikca 0 yazilmissa kapali) -
// digipeat_en/weather_cmd_enabled ile ayni "ilk kurulumda EEPROM 0xFF, != 0 kontrolu
// ile ACIK sayilir" deseni (bkz. eeprom_store.cpp).
#define EEPROM_LEN_OLED_POWER_EN   1
#define EEPROM_ADDR_OLED_POWER_EN  (EEPROM_ADDR_WEATHER_CMD_EN + EEPROM_LEN_WEATHER_CMD_EN)

// --- NEXTION GUC ANAHTARI (SI2302, GPIO17) ACIK/KAPALI DURUMU ---
// Ayni "ilk kurulumda EEPROM 0xFF, != 0 kontrolu ile ACIK sayilir" deseni.
#define EEPROM_LEN_NEXTION_POWER_EN  1
#define EEPROM_ADDR_NEXTION_POWER_EN (EEPROM_ADDR_OLED_POWER_EN + EEPROM_LEN_OLED_POWER_EN)

// Butun EEPROM alanlari zincirleme offsetlerle (bir onceki alanin adresi+uzunlugu) hesaplaniyor.
// Ileride yeni bir alan eklenip toplam EEPROM_SIZE sinirini sessizce asmasini derleme zamaninda
// yakalamak icin: son alanin (NEXTION_POWER_EN) bittigi yer EEPROM_SIZE'i gecerse derleme HATA verir.
static_assert(EEPROM_ADDR_NEXTION_POWER_EN + EEPROM_LEN_NEXTION_POWER_EN <= EEPROM_SIZE,
              "EEPROM alanlari EEPROM_SIZE sinirini asiyor - config.h'deki adres/uzunluk tanimlarini kontrol edin");

#endif // CONFIG_H
