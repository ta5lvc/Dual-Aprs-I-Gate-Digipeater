// ESP32-S3 Standalone APRS iGate/Digipeater
//
// Kod, Arduino IDE'nin coklu-sekme (multi-tab .cpp/.h) yapisina bolunmustur:
//   config.h          - pin/EEPROM/AFSK sabitleri
//   globals.h         - tum paylasilan global degiskenler (extern) ve fonksiyon prototipleri
//   gps_aprs_math.*   - GPS (NMEA) ayristirma + APRS konum/mesafe/yon hesaplari
//   display_ui.*      - OLED (u8g2) + Nextion ekran gorevleri
//   eeprom_store.*     - EEPROM okuma/yazma ve ayar yukleme
//   web_dashboard.*    - Web sunucu (dashboard + ayarlar + OTA)
//   afsk_modem.*       - AFSK/AX.25 modem (ISR, TX/RX), TX kuyrugu, telemetri, beacon
// Bu dosyada (ana .ino) sadece setup()/loop(), ag/APRS-IS baglantisi (networkTask/
// handleNetwork) ve butun modullerin ortak kullandigi global degiskenlerin
// TANIMLARI (definition) bulunur - davranis eskisiyle birebir aynidir.

#include "Afsk_globals.h"
#include <esp_arduino_version.h>
#include "driver/ledc.h"
#include "esp_wifi.h"
#include "eeprom_mutex.h"
#include "dht11_sensor.h"
#include <LittleFS.h> // Pusula kartindaki APRS sembol ikonlarini (data/icons/*.png) sunmak icin

// ============================================================
// LORA ALT SISTEMI (bagimsiz modul - bkz. Lora_main.cpp, Lora_globals.h)
// ============================================================
// DIKKAT: Bu .ino kasten Lora_globals.h'yi INCLUDE ETMIYOR - o header
// config.h'dekiyle AYNI ISIMLI ama FARKLI DEGERLI EEPROM_SIZE/EEPROM_LEN_*/
// EEPROM_ADDR_* makrolari tanimliyor; iki globals header'i ayni ceviri
// biriminde (translation unit) bulusturmak makro yeniden-tanimlama
// cakismasina yol acardi (bkz. gorev talimatindaki "bir .cpp sadece bir
// globals.h dahil eder" kurali). Bunun yerine LoRa tarafinin bu dosyadan
// cagirilan SADECE 1 fonksiyonu (startLoraTask) burada DAR (narrow) bir
// ileri bildirimle tanitiliyor - Lora_globals.h'nin geri kalani hic
// gorulmuyor. loraSetup() ARTIK BURADAN CAGRILMIYOR (bkz. asagidaki not
// ve Lora_main.cpp: loraTask()) - bu yuzden burada bildirilmesine de
// gerek yok.
void startLoraTask();
// loraTask'in stack kullanimini da checkTaskStacks() erken-uyari sistemine dahil
// edebilmek icin dar (narrow) bir extern - Lora_main.cpp'de tanimli gercek sembole
// baglanir, Lora_globals.h'nin tamamini include etmeye gerek yok.
extern TaskHandle_t loraTaskHandle;
// Ayni dar-extern mantigi: TWDT (task watchdog) fonksiyonlari Lora_globals.h'de
// bildirilip globals.cpp'de tanimli - networkTask (bu dosyada) kendini izlemeye
// alabilsin diye sadece bu 3 fonksiyon tek tek tanitiliyor (bkz. kararlilik
// denetimi notu: eskiden SADECE loraTask TWDT'ye kayitliydi).
extern void initWatchdogSystem();
extern void addThisTaskToWatchdog(const char* taskName);
extern void feedWatchdog();

// EEPROM.begin() artik TUM sketch icin BURADA TEK SEFER cagriliyor (asagida,
// mevcut EEPROM.begin(EEPROM_SIZE) yerine). COMBINED_EEPROM_SIZE artik config.h'de
// tanimli (hem burada hem /reset_eeprom gibi baska yerlerin AYNI degeri gorebilmesi icin
// - bkz. config.h'deki detayli not).

// ============================================================
// EKRAN SECIMI (Web arayuzunden ayarlanir)
// ============================================================
int display_type = DISPLAY_OLED; // Varsayilan: OLED (I2C), EEPROM'dan yuklenir

// ============================================================
// DEPREM ALARMI
// ============================================================
uint32_t eq_alarm_time = 0;
String eq_alarm_text = "";

// ============================================================
// NETWORK & STATION VARIABLES
// ============================================================
String wifi_ssid = "";
String wifi_pass = "";
String wifi_gsm_ssid = "";
String wifi_gsm_pass = "";
int wifi_sel = 0; // 0: Ev, 1: GSM

// AP (Erisim Noktasi) ayarlari - web arayuzunden degistirilebilir
String ap_ssid = "ESP32-APRS-iGate";
String ap_pass = "12345678";

// Ev WiFi Statik IP ayarları (Boş ise DHCP kullanılır)
String static_ip  = "";
String static_gw  = "";
String static_sn  = "255.255.255.0";
String static_dns = "8.8.8.8";

// Calisma suresi (saat). 1-720 saat arası ayarlanabilir.
int run_duration_hour = 1;

// RX Hassasiyeti: korelatorun (mult_sum) dogrudan karsilastirildigi SABIT esik degeri
// (bkz. afsk_modem.cpp Schmitt Trigger karari). Dusuk deger = daha hassas ama gurultuye
// acik; yuksek deger = daha az hassas ama daha temiz. Varsayilan 100 (referans KI4MCW/
// N1VG TNC ile ayni - bkz. eeprom_store.cpp), buradaki baslangic degeri sadece EEPROM
// henuz okunmadan once gecerli olan gecici bir deger, loadFromEEPROM() boot'ta ezer.
volatile int rx_threshold = 100;

// signal_envelope/ai_noise_floor: karar mekanizmasini ARTIK ETKILEMEZ (fixed-threshold
// mimarisine gecildi) - sadece web dashboard'daki teshis gostergeleri icin hesaplanir
// (bkz. afsk_modem.cpp).
volatile int16_t signal_envelope = 0;      // Kayan tepe (leaky peak) takibi
volatile int agc_ratio = 35;               // Esigin zarfin yuzde kaci olacagi (1-90 arasi mantikli)

// Bit-zamanlama senkron tolerans - FT2D gibi el telsizleri için artırıldı, ama fazla
// yüksek olursa paket sonu/gürültüde sahte ikinci senkrona ("hayalet" bozuk paket
// üretimine) çok istekli olur. Varsayilan 20, web'den ayarlanabilir (5-50 arasi mantikli).
volatile int max_sync_errs = 20;
// Tasiyici kaybi (carrier loss) esigi: kanal bu kadar ornek boyunca hic sembol gecisi
// gostermezse "sessizlesti" sayilip dinleme durumuna donulur (bkz. modemTask). Normal
// bit-stuffing'in en uzun gecissiz araligindan (~55 ornek) fazlasiyla genis tutulmali.
// Varsayilan 200, web'den ayarlanabilir (50-250 arasi mantikli).
volatile int carrier_loss_samples = 200;

// --- CANLI SINYAL SEVIYESI GOSTERGESI (Telsiz ses seviyesi ayarlama yardimcisi) ---
// Ham ADC ornekelerinin DC bias'tan (128) sapmasinin belirli bir pencerede gordugu
// en yuksek deger. Web dashboard'da "canli VU metre" olarak gosterilip, kullanicinin
// telsiz ses seviyesini kirpilma (clipping) olmayacak sekilde ayarlamasina yardimci olur.
volatile uint8_t signalPeakLevel = 0;   // 0-128 arasi, merkezden en yuksek sapma (son pencerede)
uint32_t signalPeakWindowStart = 0;

// Uzun pencereli tepe gostergesi: 400ms'lik pencere kisa ama guclu darbeleri (nadir
// gelen bir istasyonun kirpilma yapan tepe seviyesi gibi) kacirabiliyordu - trim pot
// ayari yaparken "ortalama iyi gorunuyor ama arada kirpiliyor" karisikligina yol
// aciyordu. Bu pencere son 10 saniyedeki GERCEK tepe degeri tutar, ayar yaparken
// daha guvenilir bir referans olur.
volatile uint8_t signalPeakLevelLong = 0;
uint32_t signalPeakWindowStartLong = 0;

// Waterfall (SDR benzeri kayan seviye seridi) icin: her 1 saniyede bir o saniyenin
// tepe degerini bir halka tampona kaydedip web'e diziyi dondururuz. Boylece kullanici
// zaman icindeki sinyal/kirpilma paternini (orn. periyodik guclu istasyon, surekli
// gurultu vb.) gorsel olarak takip edebilir.
volatile uint8_t signalPeakLevel1s = 0;
uint32_t signalPeakWindowStart1s = 0;
uint8_t sigHistory[SIG_HISTORY_SIZE] = {0};
uint8_t sigHistoryIdx = 0; // bir sonraki yazilacak (en eski) slot

// Forward declarations (Arduino IDE normalde bunlari otomatik uretir)
String getActiveSSID();
String getActivePass();
bool isBlacklisted(const String& call);
bool isCallsignBlacklisted(const char* callsign); // Lora_globals.h/config_store.cpp - LoRa kara listesi (bkz. isBlacklisted)
void checkTaskStacks();
String getUptimeString();
void setup();
void handleNetwork();
static void checkRuntimeRestart();
void networkTask(void *pvParameters);
void loop();

String getActiveSSID() {
    return (wifi_sel == 1) ? wifi_gsm_ssid : wifi_ssid;
}

String getActivePass() {
    return (wifi_sel == 1) ? wifi_gsm_pass : wifi_pass;
}

String aprs_callsign = "NOCALL-10";
String aprs_pass = "12345";
String aprs_server = "euro.aprs2.net";
int aprs_port = 14580;
bool digipeat_en = true;
int op_mode = 2; // 0: Sadece i-Gate, 1: Sadece Digipeat, 2: Her ikisi de

// AFSK alt sisteminin ana acik/kapali anahtari (bkz. config.h: EEPROM_ADDR_AFSK_ENABLED).
// false ise: modem donanimi (PWM/ADC/13.2kHz timer/modemTask) hic kurulmaz, networkTask
// AFSK'ya ozel islevleri (GPS/beacon/digipeat/APRS-IS/TX kuyrugu) atlar - ama paylasilan
// web sunucusu (dolayisiyla bu ayari geri acabilecegin Sistem sayfasi) HER ZAMAN calisir.
bool afsk_enabled = true;

// Station Configuration
String aprs_lat = "0000.00N";
String aprs_lon = "00000.00E";
String aprs_table = "/";
String aprs_symbol = "-";
String aprs_comment = "ESP32 AFSK iGate";
String aprs_status = "Listening...";
String aprs_path = "WIDE1-1,WIDE2-1";

// Kara Liste: burada kayitli cagri isaretlerinden gelen paketler ne APRS-IS'e gate edilir ne de digipeat edilir.
// Virgulle ayrilmis liste (orn "TA1ABC,TA2XYZ-9"). SSID'siz girilen bir kayit (orn "TA1ABC"), o cagri
// isaretinin TUM SSID varyantlarini (TA1ABC-1, TA1ABC-9 vb.) da kapsar.
String blacklist_calls = "";

// Verilen cagri isaretinin (SSID dahil, orn "TB5O-9") kara listede olup olmadigini kontrol eder.
bool isBlacklisted(const String& call) {
    // Iki radyo tarafi (AFSK/LoRa) ayri EEPROM alaninda/web sayfasinda tutulan kendi kara
    // listesine sahip. Operatorun bir istasyonu bir taraftan engelleyince otomatik olarak
    // diger taraftan da engellenmesini beklemesi dogal oldugundan, buradan LoRa listesini
    // de kontrol ediyoruz (bkz. isCallsignBlacklisted, config_store.cpp).
    if (isCallsignBlacklisted(call.c_str())) return true;
    if (blacklist_calls.length() == 0) return false;
    String upperCall = call;
    upperCall.toUpperCase();
    String baseCall = upperCall;
    int dashPos = baseCall.indexOf('-');
    if (dashPos > 0) baseCall = baseCall.substring(0, dashPos);

    int start = 0;
    while (start < (int)blacklist_calls.length()) {
        int comma = blacklist_calls.indexOf(',', start);
        if (comma == -1) comma = blacklist_calls.length();
        String entry = blacklist_calls.substring(start, comma);
        entry.trim();
        entry.toUpperCase();
        if (entry.length() > 0) {
            if (entry == upperCall) return true;
            if (entry.indexOf('-') == -1 && entry == baseCall) return true; // SSID'siz kayit -> tum SSID'leri kapsar
        }
        start = comma + 1;
    }
    return false;
}
int beacon_interval = 10; // minutes

// APRS mesaji ile hava durumu komutu (bkz. Afsk_globals.h, weather_cmd.cpp)
bool weather_cmd_enabled = true;
WeatherRequest pendingWeatherReq = {{0}, {0}, {0}};
std::atomic<bool> weatherReqPending(false);

// DHT11 sicaklik/nem sensoru (GPIO41, bkz. dht11_sensor.cpp) - SADECE AFSK tarafinda
float dht_temp_c = 0;
float dht_humidity = 0;
bool  dht_valid = false;

WiFiClient espClient;
unsigned long lastWifiCheck = 0;
unsigned long lastAprsCheck = 0;
unsigned long lastBeaconTime = 0;
unsigned long lastStatusTime = 0;
unsigned long lastRxTime = 0;
bool isConnectedToAPRS = false;
// TCP soketinin acik olmasi, APRS-IS sunucusunun login'i (passcode) kabul ettigi anlamina
// GELMEZ - eskiden bu ayrim yapilmiyordu, yanlis/eskimis bir passcode ile bile "Bagli"
// gorunup paketler sunucu tarafinda sessizce reddediliyordu (istasyon RF'den baska
// i-gate'ler tarafindan gate ediliyor ama KENDI baglantisi hicbir sey gondermiyor gibi
// gorunuyordu). Sunucunun "# logresp ... verified/unverified" yanitina gore ayarlanir.
bool aprsVerified = false;

// Test Modu: Aktifken her TEST_TX_INTERVAL surede bir RF'den test paketi yollar.
// Kalici bir ayar degildir (EEPROM'a yazilmaz), her reboot'ta pasif baslar - guvenlik icin.
volatile bool test_mode_en = false; // Core0 (web) yazar, Core1 (modemTask) okur
unsigned long lastTestTxTime = 0;

// Status LED Variables
uint32_t led_turn_off_time = 0;
bool led_is_on = false;

// Paylasilan TX/RX durum LED'i (GPIO38, bkz. config.h STATUS_LED_PIN). RX (hem AFSK
// hem LoRa kaynakli) kisa kisa birkac kez yanip soner - TX'in (mainTransmit/mainReceive)
// tek-uzun-yanmasindan gozle ayirt edilsin diye. volatile: modemTask/loraTask (Core1/
// Core0) tetikler, networkTask (Core0) servis eder.
volatile uint8_t rx_led_blink_toggles_left = 0;
volatile uint32_t rx_led_blink_next_toggle = 0;

// RX (AFSK veya LoRa) paketi alindiginda cagirilir: LED'i RX_LED_BLINK_COUNT kez kisa
// kisa yakip sondurmek icin toggle sayacini baslatir - gercek yanip sonme
// serviceRxLedBlink() icinde, non-blocking sekilde (delay() YOK) networkTask
// dongusunde yapilir. Zaten devam eden bir blink varsa baştan baslatir (son paket kazanir).
void triggerRxLedBlink() {
    rx_led_blink_toggles_left = RX_LED_BLINK_COUNT * 2; // her blink = ON + OFF (2 toggle)
    rx_led_blink_next_toggle = millis();
}

// networkTask dongusunde her turda cagirilir. Kalan toggle sayisi CIFT ise LED'i yakar,
// TEK ise sondurur.
void serviceRxLedBlink() {
    if (rx_led_blink_toggles_left == 0) return;
    if (millis() < rx_led_blink_next_toggle) return;

    bool turnOn = (rx_led_blink_toggles_left % 2) == 0;
    digitalWrite(STATUS_LED_PIN, turnOn ? HIGH : LOW);
    rx_led_blink_toggles_left--;
    rx_led_blink_next_toggle = millis() + RX_LED_BLINK_MS;
}

// OLED guc anahtari (SI2302, GPIO15, bkz. config.h OLED_POWER_PIN/OLED_POWER_ON/OFF).
bool oled_power_en = true; // Varsayilan ACIK - loadFromEEPROM() gercek kayitli degeri uygular

void setOledPower(bool on) {
    oled_power_en = on;
    digitalWrite(OLED_POWER_PIN, on ? OLED_POWER_ON : OLED_POWER_OFF);
}

// Nextion guc anahtari (SI2302, GPIO17, bkz. config.h NEXTION_POWER_PIN/NEXTION_POWER_ON/OFF).
bool nextion_power_en = true; // Varsayilan ACIK - loadFromEEPROM() gercek kayitli degeri uygular

void setNextionPower(bool on) {
    nextion_power_en = on;
    digitalWrite(NEXTION_POWER_PIN, on ? NEXTION_POWER_ON : NEXTION_POWER_OFF);
}

// Statistics
uint32_t rxCount = 0;
uint32_t txCount = 0;
uint32_t digipeatCount = 0;
uint32_t crcErrorCount = 0;
uint32_t blacklistBlockedCount = 0; // Kara listedeki bir cagri isaretinden geldigi icin gate/digipeat edilmeyen paket sayisi
volatile uint32_t audioClipCount = 0;
// Bozuk paket tanisi icin ek sayaclar: hangi asamada kayip oldugunu ayirt etmek icin
volatile uint32_t syncAbortCount = 0;   // Bit-zamanlama senkronu MAX_SYNC_ERRS asarak koptu
volatile uint32_t frameAbortCount = 0;  // Cerceve PACKET_SIZE sinirini asti (tasma/kilitlenme)
volatile uint32_t missedSampleCount = 0; // ISR zamaninda islenemeyip interpolasyonla dolduruldu (gorev gecikmesi gostergesi)
// missedSampleCount toplami tek basina "cok sayida kucuk gecikme" ile "nadir ama uzun donma"
// arasini ayirt edemiyor - kok neden analizi icin en kotu TEK SEFERLIK gecikmeyi (ornek cinsinden,
// kirpilmadan once) ayrica tutuyoruz. Ornegin 50+ ornek = ~3.75ms+ tek bir donma, birkac AFSK bitini
// tamamen siler ve CRC hatasina yol acar; oysa surekli 1-2 orneklik sapmalar byte kaybina yol acmaz.
volatile uint32_t maxMissedBurst = 0;
// Ring buffer (rx_ring) doluyken dusurulen paket sayisi - once sessizce atiliyordu, artik izlenebilir.
volatile uint32_t ringOverflowCount = 0;
// Sadece zaman penceresine dayanarak (cagri isareti eslesmesi olmadan) "yanki" sayilip
// crcErrorCount'a hic yansitilmayan CRC hatalarinin sayaci - tanisal amacli.
volatile uint32_t timingOnlyEchoCount = 0;

// Telemetri
uint16_t telemetry_seq = 0;
bool telemetry_defs_sent = false;

// --- RF RX PACKET HISTORY (Web Dashboard için) ---
HistoryPacket rx_history[HISTORY_SIZE];
volatile uint8_t rx_history_index = 0;
volatile uint8_t rx_history_count = 0;

// --- BIZE GELEN APRS MESAJLARI (Web Dashboard için) ---
MsgHistory msg_history[MSG_HISTORY_SIZE];
uint8_t msg_history_index = 0;
uint8_t msg_history_count = 0;

// --- KAYITLI BULTEN ON-AYARLARI (Web'den duzenlenir, EEPROM'a yazilir) ---
// Ilk kurulumda (EEPROM bos) slot 1 asagidaki varsayilan metinle gelir, digerleri bostur.
String bulletin_text[BLN_PRESET_COUNT] = {
    "Ey insanlar yakiti tas ve ates olan cehennem atesinden kendinizi koruyun.",
    "", "", "", ""
};
String bulletin_slot[BLN_PRESET_COUNT] = {"1", "2", "3", "4", "5"};
bool bulletin_auto_en = false;
int bulletin_auto_interval = 0; // dakika, 0 = otomatik gonderim kapali
unsigned long lastBulletinAutoTime = 0;
uint8_t bulletinAutoIdx = 0;

// ESP32 DDS / Modem
TaskHandle_t modemTaskHandle = NULL;
TaskHandle_t networkTaskHandle = NULL;
TaskHandle_t displayTaskHandle = NULL;

// Gorev yigin (stack) kullanimini izler: uzun sureli calismada bir gorevin
// stack'i sinira yaklasirsa (ornegin agir bir web istegi/OTA veya derin bir
// String zinciri beklenenden fazla yigin harcarsa) crash/reboot OLMADAN ONCE
// Serial'de uyari verir - boylece "neden resetlendi" diye tahmin etmek yerine
// hangi gorevin ne kadar yaklastigi loglardan gorulebilir. 512 bayt (128 word)
// guvenlik payi: FreeRTOS "az kaldi" seviyesi genelde bunun altindadir.
#define STACK_WARN_WORDS 128
static uint32_t lastStackCheckTime = 0;
void checkTaskStacks() {
    if (millis() - lastStackCheckTime < 60000 && lastStackCheckTime != 0) return;
    lastStackCheckTime = millis();

    struct { const char* name; TaskHandle_t handle; } tasks[] = {
        {"modemTask",   modemTaskHandle},
        {"networkTask", networkTaskHandle},
        {"displayTask", displayTaskHandle},
        {"loraTask",    loraTaskHandle},
    };
    for (uint8_t i = 0; i < 4; i++) {
        if (tasks[i].handle == NULL) continue;
        UBaseType_t freeWords = uxTaskGetStackHighWaterMark(tasks[i].handle);
        if (freeWords < STACK_WARN_WORDS) {
            Serial.print("[STACK WARN] ");
            Serial.print(tasks[i].name);
            Serial.print(" stack tasmaya yaklasiyor! Kalan: ");
            Serial.print((uint32_t)freeWords * 4);
            Serial.println(" bayt");
        }
    }
}

String getUptimeString() {
    uint32_t ms = millis();
    uint32_t sec = ms / 1000;
    uint32_t d = sec / 86400;
    uint32_t h = (sec % 86400) / 3600;
    uint32_t m = (sec % 3600) / 60;
    char buf[20];
    snprintf(buf, sizeof(buf), "%dd:%dh:%dm", d, h, m);
    return String(buf);
}

void setup() {
    // --- OLED GUCU (SI2302, GPIO15) VE NEXTION GUCU (SI2302, GPIO17): cold-boot'ta
    // GUVENLI VARSAYILAN olarak HER IKISI DE KAPALI baslatilir (pinMode hemen sonrasinda,
    // MOSFET gate'i asla floating kalmasin diye). Gercek ACMA islemi - EEPROM'daki kayitli
    // tercihe gore VE birbirinden kademeli/gecikmeli olarak - loadFromEEPROM() icinde yapilir
    // (bkz. eeprom_store.cpp notu). Pil ile calisirken iki SI2302'nin ayni anda devreye girip
    // ani akim cekislerinin UST USTE binmesi ESP32-S3'u brownout'a dusurup restart donguye
    // sokabiliyordu - kademeli acilis bu yuk cakismasini onler.
    pinMode(OLED_POWER_PIN, OUTPUT);
    digitalWrite(OLED_POWER_PIN, OLED_POWER_OFF);
    pinMode(NEXTION_POWER_PIN, OUTPUT);
    digitalWrite(NEXTION_POWER_PIN, NEXTION_POWER_OFF);

    // --- ACILIS SELAMLAMA (GPIO38 paylasimli TX/RX LED 2 kez yanip soner) ---
    pinMode(STATUS_LED_PIN, OUTPUT);
    digitalWrite(STATUS_LED_PIN, LOW);

    for (uint8_t i = 0; i < 2; i++) {
        digitalWrite(STATUS_LED_PIN, HIGH);
        delay(250);
        digitalWrite(STATUS_LED_PIN, LOW);
        delay(200);
    }

    Serial.begin(19200);
    delay(2000); // Wait for Serial Monitor to connect

    // --- BOOT SEBEBI LOGLAMA ---
    esp_reset_reason_t resetReason = esp_reset_reason();
    Serial.print("[BOOT] Reset sebebi: ");
    switch (resetReason) {
        case ESP_RST_POWERON:  Serial.println("Guc acildi (Power-on)"); break;
        case ESP_RST_SW:      Serial.println("Yazilimsal restart (ESP.restart)"); break;
        case ESP_RST_PANIC:   Serial.println("!!! PANIC / CRASH !!!"); break;
        case ESP_RST_INT_WDT: Serial.println("!!! Interrupt Watchdog Timeout !!!"); break;
        case ESP_RST_TASK_WDT:Serial.println("!!! Task Watchdog Timeout !!!"); break;
        case ESP_RST_WDT:     Serial.println("!!! Watchdog (diger) !!!"); break;
        case ESP_RST_BROWNOUT:Serial.println("!!! Brownout (dusuk voltaj) !!!"); break;
        case ESP_RST_DEEPSLEEP:Serial.println("Deep Sleep'ten uyanma"); break;
        default:              Serial.println("Bilinmeyen (" + String((int)resetReason) + ")"); break;
    }

    // EEPROM'a Core0/Core1 gorevlerinden es zamanli erisimi (networkTask/loraTask'in
    // web kaydetme islemleri ile modemTask'in APRS mesaj-komutu EEPROM yazimi) güvenli
    // hale getiren mutex - herhangi bir EEPROM erisiminden ONCE kurulmali (bkz. eeprom_mutex.h).
    eepromMutexInit();

    // DHT11 sicaklik/nem sensoru (GPIO41) - SADECE AFSK beacon'ina eklenir (bkz. config.h)
    initDHT11();

    // Tum sketch (AFSK + LoRa) icin TEK EEPROM.begin() cagrisi - bkz. COMBINED_EEPROM_SIZE
    // tanimindaki not. LoRa tarafi (Lora_main.cpp: loraSetup()) artik KENDI EEPROM.begin()'ini
    // cagirmiyor.
    EEPROM.begin(COMBINED_EEPROM_SIZE);
    loadFromEEPROM();

    // Pusula kartindaki APRS sembol ikonlari (data/icons/*.png, ~53KB/96 dosya) buradan
    // sunulur - partitions.csv'deki "spiffs" bolumu (128KB) icin. true=format gerekirse
    // (ilk acilista veya bozulma durumunda) otomatik formatlar, cihazi kilitlemez.
    if (!LittleFS.begin(true)) {
        Serial.println("[LittleFS] Baslatma hatasi - pusula ikonlari sunulamayacak (Arduino IDE 1.8.x: Tools > ESP32 LittleFS Data Upload ile data/ klasorunu yuklediginizden emin olun).");
    }

    // ============================================================
    // AG / AP / WEB ARAYUZU - EEPROM'daki WiFi ağlarını tara ve bağlan
    // ============================================================
    String primary_ssid = getActiveSSID();
    String primary_pass = getActivePass();
    String secondary_ssid = (wifi_sel == 0) ? wifi_gsm_ssid : wifi_ssid;
    String secondary_pass = (wifi_sel == 0) ? wifi_gsm_pass : wifi_pass;

    String target_ssid = "";
    String target_pass = "";
    int homeChannel = 0; // 0 = bulunamadi, WiFi.softAP() varsayilan (kanal 1) kullanacak

    if (primary_ssid == "" && secondary_ssid == "") {
        WiFi.mode(WIFI_AP);
        Serial.println("[WiFi] Mode: AP Only (EEPROM'da kayitli WiFi SSID yok)");
    } else {
        WiFi.mode(WIFI_AP_STA);
        Serial.println("[WiFi] EEPROM'da kayitli WiFi aglari taraniyor...");

        int foundNets = WiFi.scanNetworks();
        Serial.println("[WiFi] Taramada " + String(foundNets) + " adet ag bulundu:");

        bool primaryFound = false;
        bool secondaryFound = false;
        int primaryChan = 0;
        int secondaryChan = 0;

        for (int i = 0; i < foundNets; i++) {
            String netSSID = WiFi.SSID(i);
            int netChan = WiFi.channel(i);
            int netRSSI = WiFi.RSSI(i);
            Serial.println("  " + String(i + 1) + ") " + netSSID +
                            "  | Kanal: " + String(netChan) +
                            "  | RSSI: " + String(netRSSI) + " dBm" +
                            "  | " + (WiFi.encryptionType(i) == WIFI_AUTH_OPEN ? "Acik" : "Sifreli"));

            if (primary_ssid.length() > 0 && netSSID == primary_ssid) {
                primaryFound = true;
                primaryChan = netChan;
            }
            if (secondary_ssid.length() > 0 && netSSID == secondary_ssid) {
                secondaryFound = true;
                secondaryChan = netChan;
            }
        }

        // Taranan aglardan EEPROM'da kayitli olani sec
        if (primaryFound) {
            target_ssid = primary_ssid;
            target_pass = primary_pass;
            homeChannel = primaryChan;
            Serial.println("[WiFi] EEPROM Birincil ag bulundu: " + target_ssid + " (Kanal " + String(homeChannel) + ")");
        } else if (secondaryFound) {
            target_ssid = secondary_ssid;
            target_pass = secondary_pass;
            homeChannel = secondaryChan;
            Serial.println("[WiFi] EEPROM Ikincil ag (Yedek) bulundu: " + target_ssid + " (Kanal " + String(homeChannel) + ")");
        } else if (primary_ssid.length() > 0) {
            // Taramada gorunmedi (gizli SSID olabilir veya menzil disi), yine de birincil ag deneniyor
            target_ssid = primary_ssid;
            target_pass = primary_pass;
            Serial.println("[WiFi] Kayitli ag taramada gorunmedi! Gizli/Uzak ag olarak deneniyor: " + target_ssid);
        }

        WiFi.scanDelete();

        // Ev WiFi seçili ve statik IP girilmişse uygula
        if (wifi_sel == 0 && static_ip.length() > 0) {
            IPAddress ip, gw, sn, dns;
            ip.fromString(static_ip);
            gw.fromString(static_gw);
            sn.fromString(static_sn);
            dns.fromString(static_dns);
            WiFi.config(ip, gw, sn, dns);
            Serial.println("[WiFi] Statik IP ayarlandi: " + static_ip);
        }

        // Disconnect event loglama
        WiFi.onEvent([](WiFiEvent_t event, WiFiEventInfo_t info) {
            if (event == ARDUINO_EVENT_WIFI_STA_DISCONNECTED) {
                Serial.print("[WiFi] STA_DISCONNECTED - reason kodu: ");
                Serial.println(info.wifi_sta_disconnected.reason);
            }
        });

        if (target_ssid.length() > 0) {
            Serial.println("[WiFi] Kayitli aga baglaniliyor: " + target_ssid + " ...");
            WiFi.begin(target_ssid.c_str(), target_pass.c_str());
            WiFi.setAutoReconnect(true);

            // PMF ayari
            wifi_config_t staConf = {};
            if (esp_wifi_get_config(WIFI_IF_STA, &staConf) == ESP_OK) {
                staConf.sta.pmf_cfg.capable = true;
                staConf.sta.pmf_cfg.required = false;
                esp_wifi_set_config(WIFI_IF_STA, &staConf);
            }

            // Hızlı ilk baglanti kontrolu (maksimum 2 saniye / 10 * 200ms - Watchdog kilitlenmesini onler)
            uint8_t waitCount = 0;
            while (WiFi.status() != WL_CONNECTED && waitCount < 10) {
                delay(200);
                Serial.print(".");
                waitCount++;
            }
            Serial.println();

            if (WiFi.status() == WL_CONNECTED) {
                Serial.println("[WiFi] BAGLANTI BASARILI!");
                Serial.print("[WiFi] IP Adresi: "); Serial.println(WiFi.localIP());
                Serial.print("[WiFi] Sinyal Gucu (RSSI): "); Serial.print(WiFi.RSSI()); Serial.println(" dBm");
            } else {
                Serial.println("[WiFi] Baglanti arka planda devam ediyor (handleNetwork)...");
            }
        }
    }

    // WiFi guc tasarrufu (modem sleep) KAPALI: ESP32 varsayilan olarak DTIM araliklarinda
    // (tipik 100-300ms) radyoyu/CPU'yu kisa sureligine uykuya sokar. Bu periyodik kesintiler
    // AFSK paket alimi tam ortasina denk geldiginde bit senkronunu bozup CRC hatasina yol
    // acabilir. Guc tuketimi artar ama demodulasyon kararliligi icin bu cihazda oncelik bu.
    WiFi.setSleep(false);

    // AP SSID her zaman EEPROM'da kayitli cagri isaretiyle yayinlanir (ilk kurulumda "NOCALL-10").
    // Kullanici web arayuzunden gercek cagri isaretini kaydettiginde bir sonraki acilista
    // AP da otomatik olarak o isimle yayin yapar - ayri bir AP SSID alanina gerek kalmaz.
    // Guvenlik agi: ap_ssid bos/gecersiz gelirse (beklenmeyen bir durum), WiFi.softAP()
    // gecersiz SSID'i sessizce reddedip cihazin fabrika varsayilani "ESP_XXXXXX" ile
    // yayin yapmasina neden olur - bu yuzden burada asla bos SSID ile cagrilmaz.
    ap_ssid = (aprs_callsign.length() > 0) ? aprs_callsign : String("NOCALL-10");
    // AP'yi, yukarida taranan ev WiFi'sinin kanalinda ac (bulunamadiysa 1. parametre
    // olarak softAP()'in kendi varsayilanini - kanal 1 - kullanmasi icin 0 birakilamaz,
    // WiFi.softAP() dorduncu parametre olarak kanal ister; homeChannel=0 ise 1 gonderiyoruz).
    int apChannel = (homeChannel > 0) ? homeChannel : 1;
    bool apOk = WiFi.softAP(ap_ssid.c_str(), ap_pass.c_str(), apChannel);
    if (!apOk) {
        Serial.println("[WiFi] softAP baslatma HATASI! Sifre/SSID gecersiz olabilir, varsayilanla tekrar deneniyor.");
        apOk = WiFi.softAP("NOCALL-10", "12345678", apChannel);
    }
    // softAP() ciktiktan hemen sonra AP arayuzunun gercekten IP aldigindan emin ol
    // (bazi ESP32-S3 kartlarinda ilk cagridan sonra kisa bir gecikme gerekebiliyor).
    uint8_t apWait = 0;
    while (WiFi.softAPIP() == IPAddress(0, 0, 0, 0) && apWait < 20) {
        delay(50);
        apWait++;
    }
    Serial.print("[WiFi] AP durumu: ");
    Serial.print(apOk ? "OK" : "HATA");
    Serial.print(" | AP IP: ");
    Serial.println(WiFi.softAPIP());

    setupWeb();

    // TWDT (task watchdog) sistemini, herhangi bir gorev olusturulmadan/kendini
    // kaydetmeden ONCE kur - aksi halde networkTask/modemTask/loraTask'in kendi
    // govdelerinde yapacagi addThisTaskToWatchdog() cagrisi sessizce basarisiz olabilir.
    initWatchdogSystem();

    // Ag/Web/APRS-IS gorevini Core 0'a sabitle - modemTask (Core 1) ile artik
    // ASLA ayni cekirdegi paylasmaz (bkz. networkTask tanimindaki aciklama).
    // networkTask, server.handleClient()'i cagirdigi icin web arayuzunun cevap
    // verebilmesi bu gorevin gercekten baslamis olmasina baglidir.
    xTaskCreatePinnedToCore(networkTask, "networkTask", 8192, NULL, 2, &networkTaskHandle, 0);

    // NTP zaman senkronizasyonu (Turkiye, UTC+3, DST yok) - internet baglantisi kurulunca arka planda senkronize olur
    configTime(3 * 3600, 0, "pool.ntp.org", "time.google.com");

    Serial.println("System Boot Complete! AP is Ready.");
    Serial.print("Connect to WiFi '"); Serial.print(ap_ssid); Serial.print("' pass '"); Serial.print(ap_pass);
    Serial.println("' then open http://192.168.4.1");

    // ============================================================
    // GPS
    // ============================================================
    // GPS: GPIO16=RX (GPS TX'ine bagli), GPIO17=TX (kullanilmiyor)
    gpsSerial.begin(GPS_BAUD, SERIAL_8N1, GPS_RX_PIN, GPS_TX_PIN);

    // Donanim pin cikislari hazirligi
    pinMode(PTT_PIN, OUTPUT);
    digitalWrite(PTT_PIN, LOW);

    // BIRLESIK SKETCH NOTU: Fiziksel olarak TEK bir OLED var ve onu SADECE LoRa
    // tarafinin paylasilan surucusu (Lora_display_ui.cpp / u8g2, bkz. o dosyadaki
    // "PAYLASILAN TEK OLED" notu) yonetiyor - hem AFSK hem LoRa durum sayfalarini
    // (deprem alarmi dahil) kendi rotasyonunda gosteriyor. AFSK'nin eskiden burada
    // bulunan KENDI BAGIMSIZ OLED surucusu (ayri Wire.begin(), ters SDA/SCL pin
    // atamasiyla ayni I2C hattina erisip ekranin hicbir sey gostermemesine yol acan
    // ikinci surucu) TAMAMEN KALDIRILDI - initDisplayHardware()/displayTask() artik
    // sadece opsiyonel Nextion (UART) ekranini ele aliyor, OLED'e hic dokunmuyor.
    initDisplayHardware();

    // ============================================================
    // MODEM DONANIMI (PWM TX, ADC RX, Core1 modemTask, 13.2kHz zamanlayici ISR)
    // Bilerek AP/Web kurulumundan SONRAYA alindi (yukaridaki aciklamaya bakin).
    // SADECE afsk_enabled ise kurulur - AFSK "Pasif" yapildiginda bu donanima
    // (PWM/ADC/13.2kHz ISR/modemTask) hic dokunulmaz, boylece devre disi birakilan
    // alt sistem gercekten hicbir RF/CPU kaynagi tuketmez.
    // ============================================================
    if (afsk_enabled) {
        // PWM TX Setup (Arduino API - Fast and Non-Blocking)
#if ESP_ARDUINO_VERSION >= ESP_ARDUINO_VERSION_VAL(3, 0, 0)
        ledcAttach(PWM_PIN, PWM_FREQ, PWM_RES);
        ledcWrite(PWM_PIN, 128);
#else
        ledcSetup(PWM_CHANNEL, PWM_FREQ, PWM_RES);
        ledcAttachPin(PWM_PIN, PWM_CHANNEL);
        ledcWrite(PWM_CHANNEL, 128);
#endif

        // ADC Setup (default 12 bit, 0-4095) - VBAT (analogReadMilliVolts, farkli ADC1
        // kanali) HALA bu Arduino-katmani ayarini kullaniyor, o yuzden burada kaliyor.
        // RX icin ADC_PIN artik analogRead() ile DEGIL, asagidaki initContinuousAdc()
        // (ESP-IDF adc_continuous/DMA surucusu) ile okunuyor - kendi attenuation ayarini
        // (ADC_ATTEN_DB_11, eski ADC_11db ile AYNI) kendi pattern config'inde yapiyor.
        analogReadResolution(12);

        // Create Modem Task pinned to Core 1 (Priority 10, higher than loop)
        xTaskCreatePinnedToCore(modemTask, "modemTask", 4096, NULL, 10, &modemTaskHandle, 1);

        // Ekran gorevini Core 0'a sabitle - modemTask (Core 1) ile asla ayni cekirdegi
        // paylasmaz, I2C/UART transferleri kesintiye ugramaz (ekran karismasi duzeltmesi)
        if (display_type != DISPLAY_NONE) {
            xTaskCreatePinnedToCore(displayTask, "displayTask", 6144, NULL, 1, &displayTaskHandle, 0);
        }

        // Surekli (DMA) ADC ornekleme baslat - AP/Web zaten ayakta oldugundan bu
        // noktadan itibaren baslayan 13.3kHz'lik DMA akisi WiFi/HTTP kurulumuyla
        // yarismiyor. Eski donanim zamanlayici/ISR (timerBegin/onModemTimer) YERINE
        // gecti - bkz. Afsk_globals.h/config.h'deki detayli aciklama.
        initContinuousAdc();
    } else {
        Serial.println("[AFSK] Alt sistem PASIF (Sistem ayarlarindan kapatilmis) - modem donanimi kurulmadi.");
    }

    Serial.println();
    Serial.println(WELCOME_MSG);

    // ============================================================
    // LORA ALT SISTEMI - sadece Core0'a sabitli loraTask BURADA baslatilir.
    // loraSetup() ARTIK BURADAN (Core1/ana setup() baglaminda) CAGRILMIYOR -
    // saha testinde bunun AFSK'nin Core1 modem timer ISR'iyla (13.2kHz) cakisip
    // RadioLib'in SPI kurulumunu (setFrequency/setBandwidth civari) "Stack canary
    // watchpoint triggered (ipc1)" panik/crash'iyle bozdugu tespit edildi. Duzeltme:
    // loraSetup() artik loraTask'in (Core0) kendi govdesinde, gorev baslar baslamaz
    // cagriliyor (bkz. Lora_main.cpp: loraTask()) - boylece LoRa'nin SPI/RadioLib/OLED
    // kurulumu da AFSK'nin Core1 modem ISR'inden tamamen izole calisir.
    // ============================================================
    startLoraTask();
}

void handleNetwork() {
    // Not: Sadece Digipeater modunda APRS-IS baglantisi yapilmaz ancak WiFi STA
    // baglantisi (statik IP dahil) korunur - web arayuzune LAN uzerinden erisilebilir.
    // APRS-IS kontrolu asagida igate_en degiskeniyle zaten yapiliyor.
    String active_ssid = getActiveSSID();
    String active_pass = getActivePass();
    if (active_ssid == "") return;

    static wl_status_t lastWiFiStatus = (wl_status_t)-1;
    wl_status_t currentStatus = WiFi.status();

    // Sadece durum değiştiğinde serial ekrana bilgi yazdır (Spam'i engeller)
    if (currentStatus != lastWiFiStatus) {
        Serial.print("[WiFi] Status changed: ");
        switch(currentStatus) {
            case WL_IDLE_STATUS: Serial.println("IDLE (Bekliyor)"); break;
            case WL_NO_SSID_AVAIL: Serial.println("NO SSID AVAIL (Ağ bulunamadı)"); break;
            case WL_SCAN_COMPLETED: Serial.println("SCAN COMPLETED (Tarama bitti)"); break;
            case WL_CONNECTED:
                Serial.print("CONNECTED! (Bağlandı) IP: ");
                Serial.println(WiFi.localIP());
                break;
            case WL_CONNECT_FAILED: Serial.println("CONNECT FAILED (Bağlantı hatası - Şifre yanlış olabilir)"); break;
            case WL_CONNECTION_LOST: Serial.println("CONNECTION LOST (Bağlantı koptu)"); break;
            case WL_DISCONNECTED: Serial.println("DISCONNECTED (Bağlantı kesik)"); break;
            default: Serial.println(currentStatus); break;
        }
        lastWiFiStatus = currentStatus;
    }

    if (currentStatus != WL_CONNECTED) {
        isConnectedToAPRS = false;
        aprsVerified = false;
        // Eğer ESP32 kendi kendine 60 saniye boyunca bağlanamazsa, süreci sıfırla ve tekrar dene
        if (millis() - lastWifiCheck > 60000 || lastWifiCheck == 0) {
            if (lastWifiCheck != 0) {
                Serial.print("[WiFi] Hala bağlanamadı (60s). Tekrar deneniyor SSID: ");
                Serial.println(active_ssid);
                WiFi.disconnect();
                delay(100);
                WiFi.begin(active_ssid.c_str(), active_pass.c_str());
                // PMF ayarı
                wifi_config_t staConf = {};
                if (esp_wifi_get_config(WIFI_IF_STA, &staConf) == ESP_OK) {
                    staConf.sta.pmf_cfg.capable = true;
                    staConf.sta.pmf_cfg.required = false;
                    esp_wifi_set_config(WIFI_IF_STA, &staConf);
                }
            }
            lastWifiCheck = millis();
        }
        return;
    } else {
        // Bağlı olduğu sürece zamanlayıcıyı sıfırla ki kopunca hemen 60 saniye beklemeyip auto-reconnect'e şans versin
        lastWifiCheck = millis();
    }

    // WiFi bağlı ama geçerli bir IP adresi almış mı?
    if (WiFi.localIP() == IPAddress(0, 0, 0, 0)) {
        return; // DHCP'nin IP vermesini bekle
    }

    // APRS-IS BAĞLANTISI KONTROLÜ
    bool igate_en = (op_mode == 0 || op_mode == 2);
    if (!igate_en) {
        if (espClient.connected()) {
            espClient.stop();
        }
        isConnectedToAPRS = false;
        aprsVerified = false;
    } else {
        if (!espClient.connected()) {
            if (millis() - lastAprsCheck > 10000 || lastAprsCheck == 0) {
                Serial.print("[APRS] İnternet kontrolü & Sunucuya bağlanılıyor (");
                Serial.print(aprs_server);
                Serial.print(":");
                Serial.print(aprs_port);
                Serial.println(")...");

                espClient.stop(); // Temizlik
                if (espClient.connect(aprs_server.c_str(), aprs_port)) {
                    espClient.setTimeout(2000);
                    espClient.setNoDelay(true); // TCP Nagle algoritmasını kapat: paketleri tamponda bekletmeden ANINDA gönder
                    Serial.println("[APRS] BAĞLANDI!");
                    String login = "user " + aprs_callsign + " pass " + aprs_pass + " vers ESP32_TNC 2.0 filter m/100\r\n";
                    espClient.print(login);
                    isConnectedToAPRS = true;
                    aprsVerified = false; // Sunucunun logresp yanitini bekliyoruz, henuz dogrulanmadi
                    lastRxTime = millis();
                    telemetry_defs_sent = false; // Yeni bağlantıda telemetri tanımlarını tekrar gönder

                    // Bağlantı kurulduğunda hemen haritada görünmesi için beacon süresini 5 saniye sonraya kur
                    lastBeaconTime = millis() - (beacon_interval * 60000) + 5000;
                } else {
                    Serial.println("[APRS] BAĞLANTI HATASI! (İnternet yok veya sunucu kapalı). 10s sonra tekrar denenecek.");
                    isConnectedToAPRS = false;
                    aprsVerified = false;
                }
                lastAprsCheck = millis();
            }
        } else {
            // Gelen verileri oku (Keep-alive). Ust sinir: sunucu anormal derecede hizli/surekli
            // veri gonderirse (yanlis yapilandirilmis filtre, bozuk sunucu vb.) bu dongu tek bir
            // handleNetwork() cagrisinda cok uzun surebilir ve ayni gorevdeki server.handleClient()
            // (web arayuzu) ile TX kuyrugunu geciktirir. Kalan veri bir sonraki turda okunmaya
            // devam eder, o yuzden bu sinir veri kaybina yol acmaz - sadece tek turdaki isi boler.
            uint16_t aprsLinesThisCall = 0;
            while (espClient.available() && aprsLinesThisCall < 100) {
                aprsLinesThisCall++;
                String line = espClient.readStringUntil('\n');
                line.trim();
                if (line.length() > 0) {
                    // Sunucunun login yanitini kontrol et: TCP baglantisi acik olsa bile
                    // passcode yanlissa/eskiyse sunucu "unverified" doner ve gonderdigimiz
                    // hicbir paketi ağa yaymaz - bunu ayirt etmezsek "Bagli" gorunup aslinda
                    // hicbir sey gate edilmiyor olabilir.
                    if (line.startsWith("# logresp")) {
                        aprsVerified = (line.indexOf("unverified") == -1);
                        Serial.println("[APRS] " + line);
                        if (!aprsVerified) {
                            Serial.println("[APRS] UYARI: Sunucu passcode'u DOGRULAYAMADI (unverified)! "
                                            "Gonderdiginiz paketler APRS-IS'e gate EDILMEYECEK. "
                                            "Ayarlar->Istasyon sayfasindan APRS Passcode degerini kontrol edin.");
                        }
                    }
                    if (line.charAt(0) != '#') checkIncomingAprsMessage(line); // '#' ile baslayanlar sunucu yorum/keepalive satirlaridir
                }
                lastRxTime = millis();
            }

            // Timeout kontrolü (90s)
            if (millis() - lastRxTime > 90000) {
                Serial.println("[APRS] ZAMAN AŞIMI! 90 saniyedir veri gelmedi. Yeniden bağlanılıyor...");
                espClient.stop();
                isConnectedToAPRS = false;
                aprsVerified = false;
                lastAprsCheck = millis();
            }
        }
    }
}

// Ag/Web/APRS-IS gorevi: gercekten Core 0'a sabitlenmis.
// ONEMLI: Arduino-ESP32'de loop() VARSAYILAN OLARAK Core 1'de calisir (modemTask ile
// AYNI cekirdek!). Asagidaki ring buffer yorumu eskiden "loop() Core0'da okur" diye
// yanlis varsayiyordu - oysa WiFi/WebServer/APRS-IS TCP/EEPROM gibi agir islemler
// modemTask ile tam surekli cekirdek rekabetine giriyordu. Bu da ISR bildiriminin
// zamaninda islenememesine (yuksek "Kacan Ornek" sayaci), bit senkronunun kaymasina
// ve sonucta yuksek CRC hata oranina sebep oluyordu. Bu gorev artik gercekten Core 0'da
// calisarak Core 1'i tamamen modemTask'a (ve hafif loop() gorevine) birakiyor.
// Calisma suresi (run_duration_hour) restart kontrolu kasten BURAYA (Core0/networkTask) kondu,
// cunku eskiden sadece loop() (Core1) icindeydi. NOT: Daha once burada bir "Core1 donma tespiti"
// (heartbeat sayacina dayali) de vardi, ama saha testinde loop()'un (decode_ax25 loglariyla
// kanitlandigi uzere) aktif calistigi bir anda bile yanlislikla "300 saniyedir donuk" diyerek
// gereksiz restart attigi goruldu - guvenilir olmadigi icin KALDIRILDI. Gercek donma tespiti
// icin daha saglam bir yontem (orn. modemTask'in kendi heartbeat'i + capraz dogrulama) gerekiyor,
// simdilik sadece kullanicinin acikca istedigi sureli restart birakildi.
// Otomatik (run_duration_hour tabanli) restart: kullanici acikca "run_duration_hour
// dolunca kendiliginden restart at" istedi (bkz. web arayuzundeki "Calisma Suresi"
// ayari) - bu yuzden geri getirildi. NOT: run_duration_hour EEPROM'da 720 saate (30
// gun) kadar izin veriyor; millis() ~49 gunde bir tasar (overflow), bu yuzden 30 gun
// sinirinda tasma riski yok - "now < target" karsilastirmasi guvenli.
static void checkRuntimeRestart() {
    if (run_duration_hour < 1) run_duration_hour = 1; // Minimum 1 saat

    uint32_t now = millis();
    uint32_t target = (uint32_t)run_duration_hour * 3600000UL;

    if (now >= target) {
        Serial.println("[RUNTIME] Calisma suresi (" + String(run_duration_hour) + " saat) doldu - "
                        "otomatik yeniden baslatiliyor...");
        delay(500); // Serial cikisi ve bekleyen islemler icin kisa pay
        ESP.restart();
    }

    // Her 60 saniyede bir debug logu bas - istege baglı diagnostik amacli
    static uint32_t lastDebugLog = 0;
    if (now - lastDebugLog >= 60000) {
        uint32_t remainingSec = (target > now) ? (target - now) / 1000 : 0;
        Serial.println("[RUNTIME] uptime=" + String(now/1000) + "s, restart'a kalan=" + String(remainingSec) + "s (hedef: " + String(run_duration_hour) + " saat)");
        lastDebugLog = now;
    }
}

void networkTask(void *pvParameters) {
    addThisTaskToWatchdog("networkTask");
    while (1) {
        feedWatchdog();
        // AFSK'ya ozel islevler SADECE afsk_enabled iken calisir - "Pasif" durumunda
        // GPS okuma, beacon/bulten/test-modu/TX kuyrugu/IS-gate kuyrugu tamamen durur.
        // server.handleClient() (hem AFSK hem LoRa dashboard'u icin) ve genel gorev
        // saglik kontrolleri (checkTaskStacks) HER ZAMAN calismaya devam eder - boylece
        // AFSK "Pasif" iken bile web arayuzunden tekrar "Aktif" yapilabilir.
        // OTA yuklemesi surerken (bkz. Afsk_web_dashboard.cpp: ota_in_progress notu) AFSK'nin
        // agir periyodik isleri atlanir - server.handleClient()'e (upload'u gercekten islleyen
        // cagri) daha fazla CPU zamani/oncelik birakilir ve upload sirasinda GPS/beacon/TX
        // kuyrugu gibi islerin tetikleyecegi ekstra gecikme/yaris riski ortadan kalkar.
        if (afsk_enabled && !ota_in_progress) {
            handleGPS();
            handleNetwork();
            handleDHT11(); // GPIO41'den sicaklik/nem okur (seyrek, bkz. DHT11_READ_INTERVAL_MS) - handleBeacon bunu kullanir
            handleBeacon();
            handleBulletinAuto(); // Kayitli bultenleri belirli periyotta sirayla RF'den yollar
            handleTestMode();   // Test Modu: aktifse 10sn'de bir RF'den test paketi yollar
            handleTxQueue();    // TX Kuyruğunu işle
            handleIsGateQueue(); // Baglanti kopukken bekletilen IS gate paketlerini gonder
            handleWeatherQueue(); // RF'ten gelen "IL ILCE HAVA" komutlarini isleyip APRS mesaji ile cevaplar
            saveMaxBurstIfNeeded(); // En uzun tek donma yeni rekor kirdiysa EEPROM'a kaydet
        }
        // Guvenlik agi: upload yarida kalirsa (baglanti koptu, UPLOAD_FILE_END hic gelmedi)
        // ota_in_progress sonsuza dek takili kalip AFSK islevlerini kalici olarak durdurmasin.
        if (ota_in_progress && (millis() - otaStartMillis) > 120000UL) {
            Serial.println("[OTA] Guvenlik zaman asimi: 120s aktivite yok, normal calismaya donuluyor.");
            ota_in_progress = false;
        }
        checkTaskStacks(); // Gorev yiginlarinin tasmaya yaklasip yaklasmadigini periyodik izle
        checkRuntimeRestart(); // Sadece tanilama logu basar, artik restart tetiklemiyor
        server.handleClient();

        // AFSK ve LoRa artik AYNI blink mekanizmasini (triggerRxLedBlink/GPIO38) paylasiyor,
        // bu yuzden eskisi gibi "hangi kaynak oncelikli" arbitrasyonuna gerek yok - hangisi
        // son tetiklediyse blink dizisi ondan devam eder.
        serviceRxLedBlink();

        vTaskDelay(pdMS_TO_TICKS(2)); // WiFi/TCP yigininin nefes almasi icin kisa yield
    }
}

void loop() {
    // Ekran guncellemesi ayri bir Core 0 gorevinde (bkz. displayTask), ag/web isleri de
    // ayri bir Core 0 gorevinde (bkz. networkTask) - bu sayede loop() (Core 1, modemTask
    // ile ayni cekirdek) sadece hafif/hizli isleri yapar ve modem zamanlamasini bozmaz.

    // OTA yuklemesi sirasinda networkTask'in talep ettigi ADC durdur/baslat islemini
    // BURADA (Arduino'nun ana gorevi, adc_continuous_start()'i ORIJINAL cagiran gorevle
    // AYNI baglam) gerceklestirir - bkz. afsk_modem.cpp pauseContinuousAdc() notu.
    serviceOtaAdcAction();

    // Ring buffer'daki tüm bekleyen paketleri işle (yığılma koruması)
    while (rx_ring_tail != rx_ring_head) {
        decode_ax25(rx_ring[rx_ring_tail].data, rx_ring[rx_ring_tail].len, rx_ring[rx_ring_tail].ai_saved);
        rx_ring_tail = (rx_ring_tail + 1) % RX_RING_SIZE;
        yield(); // WDT tetiklenmesini önlemek için işlemciye nefes aldır
    }

#if defined(ESP_ARDUINO_VERSION_MAJOR) && ESP_ARDUINO_VERSION_MAJOR >= 2
    if (led_is_on && (int32_t)(millis() - led_turn_off_time) >= 0) {
        SAFE_NEOPIXEL_WRITE(0, 0, 0);
        led_is_on = false;
    }
#endif

    // RX LED sondurme islemi networkTask icine tasindi.

    // Calisma suresi (run_duration_hour) restart kontrolu artik networkTask (Core0)
    // icinde - bkz. checkRuntimeRestart().
}
