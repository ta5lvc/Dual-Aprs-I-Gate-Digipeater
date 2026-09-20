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

// EEPROM.begin() artik TUM sketch icin BURADA TEK SEFER cagriliyor (asagida,
// mevcut EEPROM.begin(EEPROM_SIZE) yerine). AFSK projesi 0x000-0x4AF (EEPROM_SIZE=1200)
// araligini kullaniyor, LoRa projesi ise kendi adreslerini LORA_EEPROM_BASE (0x4B0)
// ile kaydirip 0x4B0'dan itibaren kullaniyor (bkz. Lora_globals.h EEPROM_ADDR_* tanimlari).
// Toplam alan: LORA_EEPROM_BASE + LoRa'nin en yuksek adresi (EEPROM_ADDR_AP_PASS+LEN = 0x222)
// = 0x4B0 + 0x222 = 0x6D2 (1746 bayt). Bolluk payiyla 2048'e yuvarlandi.
#define COMBINED_EEPROM_SIZE 2048

// ============================================================
// EKRAN SECIMI (Web arayuzunden ayarlanir)
// ============================================================
int display_type = DISPLAY_NONE; // Varsayilan: ekransiz, EEPROM'dan yuklenir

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

// RX Hassasiyeti: AGC'nin inemeyecegi TABAN esik degeri (gurultude yanlis tetiklemeyi engeller).
// Dusuk deger = daha hassas taban ama gurultuye karsi tolerans azalir.
// Yuksek deger = daha az hassas taban ama daha temiz. Varsayilan 20, ayarlanabilir (1-100 arasi mantikli).
volatile int rx_threshold = 20;

// --- YAZILIMSAL AGC (Otomatik Kazanc Kontrolu) ---
// Donanimsal AGC yerine: sinyal genligini (mult_sum zarfini) surekli izleyip, gercek
// esigi bu zarfin bir yuzdesi olarak dinamik hesaplar. Boylece ses seviyesi/radyo
// degistiginde rx_threshold'u elle yeniden ayarlama ihtiyaci buyuk olcude azalir.
// (Not: Bu ADC'ye giren sinyal zaten kirpilmis/dogmussa duzeltemez - o donanimsal seviye sorunudur.)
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

// RX LED (GPIO15): gecerli paket alindiginda kisa sure yanar
// volatile: Core1 (decode_ax25/loop) yazar, Core0 (networkTask) okur/yazar
volatile uint32_t rx_led_off_time = 0;
volatile bool rx_led_is_on = false;

// LoRa RX LED blink durumu: AFSK'nin tek-uzun-yanma mantigindan ayri, kisa kisa
// birkac kez yanip sonme icin toggle sayaci tutar. volatile: loraTask (Core0) yazar,
// networkTask (Core0) servis eder - farkli gorevler oldugu icin volatile gerekli.
volatile uint8_t lora_rx_blink_toggles_left = 0;
volatile uint32_t lora_rx_blink_next_toggle = 0;

// LoRa paketi alindiginda cagirilir: RX LED'i BLINK_COUNT kez kisa kisa yakip sondurmek
// icin toggle sayacini baslatir - gercek yanip sonme serviceLoraRxLedBlink() icinde,
// non-blocking sekilde (delay() YOK) networkTask dongusunde yapilir.
void triggerLoraRxLedBlink() {
    lora_rx_blink_toggles_left = LORA_RX_LED_BLINK_COUNT * 2; // her blink = ON + OFF (2 toggle)
    lora_rx_blink_next_toggle = millis();
}

// networkTask dongusunde her turda cagirilir. Kalan toggle sayisi CIFT ise LED'i yakar,
// TEK ise sondurur - boylece 6 toggle = 3 tam yanip-sonme dongusu tamamlanir.
void serviceLoraRxLedBlink() {
    if (lora_rx_blink_toggles_left == 0) return;
    if (millis() < lora_rx_blink_next_toggle) return;

    bool turnOn = (lora_rx_blink_toggles_left % 2) == 0;
    digitalWrite(RX_LED_PIN, turnOn ? HIGH : LOW);
    lora_rx_blink_toggles_left--;
    lora_rx_blink_next_toggle = millis() + LORA_RX_LED_BLINK_MS;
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
    "Ey insanlar yakıtı taş ve ates olan cehennem atesinden kendinizi koruyun.",
    "", "", "", ""
};
String bulletin_slot[BLN_PRESET_COUNT] = {"1", "2", "3", "4", "5"};
bool bulletin_auto_en = false;
int bulletin_auto_interval = 0; // dakika, 0 = otomatik gonderim kapali
unsigned long lastBulletinAutoTime = 0;
uint8_t bulletinAutoIdx = 0;

// ESP32 DDS / Modem Timer
hw_timer_t * modem_timer = NULL;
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
    // --- ACILIS SELAMLAMA (GPIO15 RX LED & GPIO17 TX LED 2 kez yanip soner) ---
    pinMode(RX_LED_PIN, OUTPUT);
    pinMode(TX_LED_PIN, OUTPUT);
    digitalWrite(RX_LED_PIN, LOW);
    digitalWrite(TX_LED_PIN, LOW);

    for (uint8_t i = 0; i < 2; i++) {
        digitalWrite(RX_LED_PIN, HIGH);
        digitalWrite(TX_LED_PIN, HIGH);
        delay(250);
        digitalWrite(RX_LED_PIN, LOW);
        digitalWrite(TX_LED_PIN, LOW);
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

    // Tum sketch (AFSK + LoRa) icin TEK EEPROM.begin() cagrisi - bkz. COMBINED_EEPROM_SIZE
    // tanimindaki not. LoRa tarafi (Lora_main.cpp: loraSetup()) artik KENDI EEPROM.begin()'ini
    // cagirmiyor.
    EEPROM.begin(COMBINED_EEPROM_SIZE);
    loadFromEEPROM();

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

    // BIRLESIK SKETCH NOTU: Fiziksel olarak TEK bir OLED var ve onu artik SADECE
    // LoRa tarafinin paylasilan surucusu (Lora_display_ui.cpp / u8g2, bkz. o dosyadaki
    // "PAYLASILAN TEK OLED" notu) yonetiyor - hem AFSK hem LoRa durum sayfalarini kendi
    // rotasyonunda gosteriyor. AFSK'nin KENDI BAGIMSIZ ekran surucusu (bu dosya,
    // initDisplayHardware()/displayTask()) EEPROM'da display_type=OLED kayitliysa
    // (web arayuzundeki eski "Ekran" ayari) hala devreye girip AYNI I2C hattina FARKLI/
    // TERS SDA-SCL pin atamasiyla (config.h: OLED_SDA_PIN/OLED_SCL_PIN) erismeye
    // calisirdi - iki bagimsiz surucu es zamanli olarak ayni fiziksel OLED'i/I2C
    // hattini zit pin atamasiyla yonetmeye calisinca ekran hicbir sey gostermiyordu
    // (saha testinde dogrulandi: iki taraf da Wire.begin() cagiriyor ama SDA/SCL
    // pinleri ters). display_type'i burada zorla DISPLAY_NONE yaparak bu ikinci
    // surucunun asla aktif olmamasini garanti ediyoruz.
    display_type = DISPLAY_NONE;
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

        // ADC Setup (default 12 bit, 0-4095)
        analogReadResolution(12);
        // Donanimsal ses devresi DC Bias burada 1.65V (3.3V beslemenin tam yarisi, direnc bolucu ile).
        // ADC_2_5db'nin dogrusal tam skalasi ~0-1.25V'dir - 1.65V bias bu araligin UZERINDE kalip
        // ADC'yi surekli doygunluga (clipping) itiyordu, bu da zayif/degisken genlikli sinyallerde
        // (orn. FT2D gibi el telsizleri) kararsiz decode'a yol aciyordu.
        // 11dB araligi ~0-3.3V oldugundan 1.65V bias tam ortada kalir, iki yonde de maksimum headroom saglanir.
        analogSetPinAttenuation(ADC_PIN, ADC_11db);

        // Create Modem Task pinned to Core 1 (Priority 10, higher than loop)
        xTaskCreatePinnedToCore(modemTask, "modemTask", 4096, NULL, 10, &modemTaskHandle, 1);

        // Ekran gorevini Core 0'a sabitle - modemTask (Core 1) ile asla ayni cekirdegi
        // paylasmaz, I2C/UART transferleri kesintiye ugramaz (ekran karismasi duzeltmesi)
        if (display_type != DISPLAY_NONE) {
            xTaskCreatePinnedToCore(displayTask, "displayTask", 6144, NULL, 1, &displayTaskHandle, 0);
        }

        // Setup Single Hardware Timer (1MHz base) - AP/Web zaten ayakta oldugundan
        // bu noktadan itibaren baslayan 13.2kHz'lik kesme artik WiFi/HTTP kurulumuyla
        // yarismiyor.
#if ESP_ARDUINO_VERSION >= ESP_ARDUINO_VERSION_VAL(3, 0, 0)
        modem_timer = timerBegin(1000000);
        timerAttachInterrupt(modem_timer, &onModemTimer);
        timerAlarm(modem_timer, 75, true, 0); // Start in RX mode (13.2kHz)
#else
        modem_timer = timerBegin(0, 80, true);
        timerAttachInterrupt(modem_timer, &onModemTimer, true);
        timerAlarmWrite(modem_timer, 75, true);
        timerAlarmEnable(modem_timer);
#endif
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
// NOT: Otomatik (run_duration_hour tabanli) restart tetiklemesi KALDIRILDI - kullanici
// artik sistemin SADECE dashboard'daki "Reboot" butonuna tiklandiginda yeniden
// baslamasini istiyor, arka planda kendiliginden/sebepsiz restart istemiyor. Fonksiyon
// (ve run_duration_hour ayari/EEPROM alani/web arayuzu) geriye donuk uyumluluk icin
// oldugu gibi birakildi - sadece periyodik tanılama logu basmaya devam ediyor, ESP.restart()
// cagrisi yapmiyor.
static void checkRuntimeRestart() {
    if (run_duration_hour < 1) run_duration_hour = 1; // Minimum 1 saat

    uint32_t now = millis();
    uint32_t target = (uint32_t)run_duration_hour * 3600000UL;
    (void)target; // artik restart tetiklemek icin kullanilmiyor, sadece log mesajinda

    // Her 60 saniyede bir debug logu bas - istege baglı diagnostik amacli, restart YOK
    static uint32_t lastDebugLog = 0;
    if (now - lastDebugLog >= 60000) {
        Serial.println("[RUNTIME] uptime=" + String(now/1000) + "s (otomatik restart devre disi, sadece manuel Reboot butonu ile yeniden baslar)");
        lastDebugLog = now;
    }
}

void networkTask(void *pvParameters) {
    while (1) {
        // AFSK'ya ozel islevler SADECE afsk_enabled iken calisir - "Pasif" durumunda
        // GPS okuma, beacon/bulten/test-modu/TX kuyrugu/IS-gate kuyrugu tamamen durur.
        // server.handleClient() (hem AFSK hem LoRa dashboard'u icin) ve genel gorev
        // saglik kontrolleri (checkTaskStacks) HER ZAMAN calismaya devam eder - boylece
        // AFSK "Pasif" iken bile web arayuzunden tekrar "Aktif" yapilabilir.
        if (afsk_enabled) {
            handleGPS();
            handleNetwork();
            handleBeacon();
            handleBulletinAuto(); // Kayitli bultenleri belirli periyotta sirayla RF'den yollar
            handleTestMode();   // Test Modu: aktifse 10sn'de bir RF'den test paketi yollar
            handleTxQueue();    // TX Kuyruğunu işle
            handleIsGateQueue(); // Baglanti kopukken bekletilen IS gate paketlerini gonder
            saveMaxBurstIfNeeded(); // En uzun tek donma yeni rekor kirdiysa EEPROM'a kaydet
        }
        checkTaskStacks(); // Gorev yiginlarinin tasmaya yaklasip yaklasmadigini periyodik izle
        checkRuntimeRestart(); // Sadece tanilama logu basar, artik restart tetiklemiyor
        server.handleClient();

        // LoRa RX LED blink servisi oncelikli: aktifken AFSK'nin tek-atim sondurme
        // mantigi devre disi kalir, boylece ikisi ayni pini (GPIO15) yarismaz.
        if (lora_rx_blink_toggles_left > 0) {
            serviceLoraRxLedBlink();
        } else if (rx_led_off_time > 0 && millis() >= rx_led_off_time) {
            // Timer tabanli RX LED sondurme (AFSK paket alimi sonrasi)
            digitalWrite(RX_LED_PIN, LOW);
            rx_led_off_time = 0;
        }

        vTaskDelay(pdMS_TO_TICKS(2)); // WiFi/TCP yigininin nefes almasi icin kisa yield
    }
}

void loop() {
    // Ekran guncellemesi ayri bir Core 0 gorevinde (bkz. displayTask), ag/web isleri de
    // ayri bir Core 0 gorevinde (bkz. networkTask) - bu sayede loop() (Core 1, modemTask
    // ile ayni cekirdek) sadece hafif/hizli isleri yapar ve modem zamanlamasini bozmaz.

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
