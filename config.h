#ifndef CONFIG_H
#define CONFIG_H

// --- ESP32 CONFIGURATION ---
#define ADC_PIN               4       // Sesi okuma (RX)
#define PWM_PIN               5       // Sesi gönderme (TX)
#define PTT_PIN               7       // Push-to-Talk (Telsizi Mandallama)

// --- GPS (NMEA) ---
#define GPS_RX_PIN            16      // ESP32 RX <- GPS TX
#define GPS_TX_PIN            -1      // Kullanilmiyor (GPS'e veri gonderilmiyor, GPIO17 TX LED icin ayrildi)
#define GPS_BAUD              9600
#define GPS_FIX_TIMEOUT_MS    15000   // Bu sure boyunca gecerli cumle gelmezse fix kaybedilmis sayilir

// --- DURUM LED'LERI ---
#define RX_LED_PIN            15      // Gecerli paket alindiginda yanar (kisa sure)
#define TX_LED_PIN            17      // RF verici (TX) aktifken yanar
#define RX_LED_ON_MS          1500    // AFSK: gecerli paket alindiginda RX LED'in bir kez yanik kalacagi sure (1.5 saniye)

// LoRa paketi alindiginda RX LED'i (GPIO15) AFSK'tan ayirt edilebilmesi icin
// tek uzun yanma yerine kisa kisa BLINK_COUNT kez yanip sondurur.
#define LORA_RX_LED_BLINK_COUNT  3     // Kac kez yanip sonecegi
#define LORA_RX_LED_BLINK_MS     80    // Her yanma/sonme fazinin suresi


// --- EKRAN SECIMI (Web arayuzunden ayarlanir) ---
#define DISPLAY_NONE     0
#define DISPLAY_OLED     1
#define DISPLAY_NEXTION  2
#define DISPLAY_OLED_096 3

// --- OLED EKRAN (1.3", I2C) ---
#define OLED_SCL_PIN           3
#define OLED_SDA_PIN           2
#define OLED_UPDATE_MS       2000     // Ekranin ne siklikta yenilenecegi (I2C bus mesguliyetini azaltmak icin 2sn)
#define OLED_PAGE_COUNT   4
#define OLED_PAGE_MS   4000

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
#define MARK_FREQ             1200
#define SPACE_FREQ            2200

// --- YAZILIMSAL AGC ---
#define AGC_DECAY_SHIFT        7           // Zarfin ne kadar yavas "sondugu" (buyuk = yavas sonum)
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

// Butun EEPROM alanlari zincirleme offsetlerle (bir onceki alanin adresi+uzunlugu) hesaplaniyor.
// Ileride yeni bir alan eklenip toplam EEPROM_SIZE sinirini sessizce asmasini derleme zamaninda
// yakalamak icin: son alanin (LORA_ENABLED) bittigi yer EEPROM_SIZE'i gecerse derleme HATA verir.
static_assert(EEPROM_ADDR_LORA_ENABLED + EEPROM_LEN_LORA_ENABLED <= EEPROM_SIZE,
              "EEPROM alanlari EEPROM_SIZE sinirini asiyor - config.h'deki adres/uzunluk tanimlarini kontrol edin");

#endif // CONFIG_H
