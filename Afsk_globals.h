#ifndef GLOBALS_H
#define GLOBALS_H

// Bu proje Arduino IDE'nin coklu-sekme (birden fazla .cpp/.h dosyasi ayni sketch
// klasorunde) yapisini kullanir. Butun paylasilan global degiskenler ve TUM
// fonksiyon prototipleri kasten burada tek yerde toplandi - boylece hangi .cpp
// dosyasinin hangisini once/sonra tanimladigi onemli olmuyor, dosyalar arasi
// cagri sirasi/sirasizligi derleme hatasina yol acmiyor. Gercek tanimlar
// (definition) ilgili .ino/.cpp dosyasinda, davranis DEGISTIRILMEDEN eskisiyle
// birebir ayni sekilde duruyor - sadece dosya konumlari degisti.

#include <Arduino.h>
#include <WiFi.h>
#include <WiFiClient.h>
#include <WebServer.h>
#include <EEPROM.h>
#include <atomic>

#include "config.h"

// ============================================================
// PAYLASILAN VERI YAPILARI
// ============================================================
typedef struct {
    char timeStr[20];   // "gg.aa.yyyy SS:DD:ss" (NTP senkron yoksa uptime "~HH:MM:SS")
    char data[200];     // TNC2 format paket metni
    uint8_t status;     // PKT_STATUS_*
    bool  digipeated;   // Bu cihaz tarafindan RF'den tekrar digipeat edildi mi (status'tan bagimsiz -
                         // ayni paket hem gate hem digipeat edilmis olabilir, status tek basina bunu tasiyamaz)
    char  noGateReason[24]; // Paket gate edilmediyse (was_gated=false) KISA neden metni - bos ise ya
                         // gate edildi ya da gate hic denenmedi (orn. crc_failed, zaten PKT_STATUS_RECOVERED
                         // ile belirgin). Dashboard'da "Digipeat Edildi ama Gate Edilmedi" durumunu
                         // Serial log'a bakmadan teshis etmek icin (bkz. process_ax25_frame).
    bool  hasPos;       // Paket bir APRS konum raporu iceriyor ve basariyla ayristirildi mi
    float lat;          // Ondalik derece (kuzey +, guney -)
    float lon;          // Ondalik derece (dogu +, bati -)
    char  symTable;     // APRS sembol tablo karakteri (orn '/')
    char  symCode;      // APRS sembol kod karakteri (orn '>')
    char  callsign[10]; // Kaynak cagri isareti (SSID dahil)
    char  comment[40];  // Konum sonrasi yorum/mesaj metni (kirpilmis)
    bool  ai_saved;     // AI DSP Tolerant modu sayesinde kurtarilan (normalde CRC/Sync iptal edilecek) paket
    bool  bit_fixed;    // CRC ilk basta tutmadi ama tek/iki-bit hata duzeltmesiyle (trySingleBitCrcFix/
                         // tryDoubleBitCrcFixInPayload) CRC'si dogrulandi - artik matematiksel olarak
                         // GERCEKTEN gecerli sayilir (bkz. afsk_modem.cpp)
} HistoryPacket;

typedef struct {
    uint8_t  data[PACKET_SIZE + 1];
    uint16_t len;
    bool     ai_saved;
} rx_slot_t;

// Bize (aprs_callsign) gelen APRS mesajlari - Web Dashboard'da gosterilir
typedef struct {
    char timeStr[20];
    char from[10];      // Gonderen cagri isareti
    char text[80];       // Mesaj metni (kirpilmis)
    char msgno[8];       // Mesaj sira no (ack icin, bos olabilir)
    bool acked;          // Otomatik ACK gonderildi mi
} MsgHistory;

// ============================================================
// EKRAN SECIMI
// ============================================================
extern int display_type;

// ============================================================
// DEPREM ALARMI
// ============================================================
extern uint32_t eq_alarm_time;
extern String eq_alarm_text;

// ============================================================
// NETWORK & STATION VARIABLES
// ============================================================
extern String wifi_ssid;
extern String wifi_pass;
extern String wifi_gsm_ssid;
extern String wifi_gsm_pass;
extern int wifi_sel;

extern String ap_ssid;
extern String ap_pass;

extern String static_ip;
extern String static_gw;
extern String static_sn;
extern String static_dns;

extern int run_duration_hour;

extern volatile int rx_threshold;
extern volatile int16_t signal_envelope;
extern volatile int agc_ratio;
extern volatile int max_sync_errs;
extern volatile int carrier_loss_samples;

// AI Adaptive DSP (afsk_modem.cpp'de tanimlaniyor)
extern uint16_t ai_noise_floor;
extern uint8_t ai_adaptive_sync_errs;
extern uint32_t ai_saved_count;

extern volatile uint8_t signalPeakLevel;
extern uint32_t signalPeakWindowStart;
extern volatile uint8_t signalPeakLevelLong;
extern uint32_t signalPeakWindowStartLong;
extern volatile uint8_t signalPeakLevel1s;
extern uint32_t signalPeakWindowStart1s;
extern uint8_t sigHistory[SIG_HISTORY_SIZE];
extern uint8_t sigHistoryIdx;

extern String aprs_callsign;
extern String aprs_pass;
extern String aprs_server;
extern int aprs_port;
extern bool digipeat_en;
extern bool afsk_enabled;
extern int op_mode;

// OTA yukleme durumu (bkz. globals.cpp tanimindaki not) - networkTask bu bayragi
// gorunce OTA suresince AFSK'nin agir periyodik islerini (GPS/beacon/TX kuyrugu vb.)
// duraklatir.
extern volatile bool ota_in_progress;
extern uint32_t otaStartMillis;

extern String aprs_lat;
extern String aprs_lon;
extern String aprs_table;
extern String aprs_symbol;
extern String aprs_comment;
extern String aprs_status;
extern String aprs_path;

extern String blacklist_calls;
extern int beacon_interval;

extern WiFiClient espClient;
extern WebServer server;
extern unsigned long lastWifiCheck;
extern unsigned long lastAprsCheck;
extern unsigned long lastBeaconTime;
extern unsigned long lastStatusTime;
extern unsigned long lastRxTime;
extern bool isConnectedToAPRS;
extern bool aprsVerified;

extern volatile bool test_mode_en;
extern unsigned long lastTestTxTime;

extern uint32_t led_turn_off_time;
extern bool led_is_on;

// Paylasilan TX/RX durum LED'i (GPIO38, bkz. config.h STATUS_LED_PIN) - RX (hem AFSK
// hem LoRa) icin kisa-kisa blink tetikleyici/servis cifti. TX, mainTransmit/mainReceive
// icinde dogrudan digitalWrite(STATUS_LED_PIN,...) ile kontrol edilir (tek-uzun-yanma).
void triggerRxLedBlink();
void serviceRxLedBlink();

// OLED guc anahtari (SI2302, GPIO15, bkz. config.h OLED_POWER_PIN). EEPROM'da
// EEPROM_ADDR_OLED_POWER_EN'den yuklenir, web arayuzunden (Ayarlar->Ekran) degistirilebilir.
extern bool oled_power_en;
void setOledPower(bool on); // pinMode/digitalWrite'i uygular VE oled_power_en'i gunceller

// Nextion guc anahtari (SI2302, GPIO17, bkz. config.h NEXTION_POWER_PIN). OLED_POWER_EN
// ile ayni desen - EEPROM_ADDR_NEXTION_POWER_EN'den yuklenir, web arayuzunden degistirilebilir.
extern bool nextion_power_en;
void setNextionPower(bool on);

// Statistics
extern uint32_t rxCount;
extern uint32_t txCount;
extern uint32_t digipeatCount;
extern uint32_t crcErrorCount;
extern uint32_t blacklistBlockedCount;
extern volatile uint32_t audioClipCount;
extern volatile uint32_t syncAbortCount;
extern volatile uint8_t inaframe; // Core1 (modemTask) yazar, Core0 (handleTxQueue, displayTask) okur - kanal bosluk kontrolu icin
extern volatile uint32_t frameAbortCount;
extern volatile uint32_t missedSampleCount;
extern volatile uint32_t maxMissedBurst;
// Ring buffer (rx_ring, RX_RING_SIZE slot) doluyken yeni bir cerceve gelirse artirilir -
// yeni ISR paketi rx_ring_tail (loop() tarafinda) yeterince hizli tuketilmediginde
// sessizce dusuyordu, artik en azindan sayaci gorulebiliyor (bkz. afsk_modem.cpp).
extern volatile uint32_t ringOverflowCount;
// adc_continuous (DMA) ISR'inin kendi halka tamponu (ADC_SAMPLE_RING_SIZE, ~38ms pay)
// doluyken en yeni ornegi sessizce atladigi sayac (bkz. afsk_modem.cpp afskAdcConvDoneCb).
// Normal kosullarda SIFIR kalmali - EEPROM.commit() gibi flash yazimlarinin modemTask'in
// tuketimini geciktirdigi senaryolarda artabilir (bkz. kararlilik denetimi notu).
extern volatile uint32_t adcRingOverflowCount;
// Echo bastirma penceresi SADECE zamana dayanarak (cagri isareti eslesmesi olmadan)
// bir CRC hatasini "yanki" sayip crcErrorCount'a hic yansitmadigi durumlar icin ayri
// tanisal sayac - gercek RF sorunlarinin "yanki" ile maskelenip maskelenmedigini
// izlemeyi saglar (bkz. afsk_modem.cpp: decode_ax25 isEcho mantigi).
extern volatile uint32_t timingOnlyEchoCount;

// Telemetri
extern uint16_t telemetry_seq;
extern bool telemetry_defs_sent;

// RF RX Packet History
extern HistoryPacket rx_history[HISTORY_SIZE];
// volatile: Core1 (process_ax25_frame/addToHistory) yazar, Core0 (displayTask, web
// /api/packets handler'i) okur - derleyicinin bu okumalari onbelleklemesini/yeniden
// siralamasini engeller.
extern volatile uint8_t rx_history_index;
extern volatile uint8_t rx_history_count;

extern MsgHistory msg_history[MSG_HISTORY_SIZE];
extern uint8_t msg_history_index;
extern uint8_t msg_history_count;

// ============================================================
// APRS MESAJI ILE HAVA DURUMU KOMUTU (weather_cmd.cpp)
// ============================================================
// Acik/kapali anahtari (EEPROM_ADDR_WEATHER_CMD_EN'den yuklenir).
extern bool weather_cmd_enabled;

// Core1 (process_ax25_frame/modemTask, RF'ten gelen bir APRS mesaji bize adresliyse VE
// hava durumu komutuna benziyorsa) buraya YAZAR, Core0 (networkTask/handleWeatherQueue,
// HTTP cagrilari yapabilecegi tek yer) OKUYUP islenir - afskRxDisplayPending ile ayni
// tek-uretici/tek-tuketici deseni (bkz. globals.cpp). Tek slotluk kuyruk: onceki istek
// henuz islenmediyse yenisi sessizce atlanir (hava durumu komutu nadir/kullanici tetikli
// oldugundan kabul edilebilir bir bedel).
struct WeatherRequest {
    char fromCall[10];  // Komutu gonderen cagri isareti (cevap buraya gider)
    char query[40];     // Ayiklanmis il/ilce arama terimi
    char msgno[8];       // APRS mesaj sira no (varsa, ack icin)
};
extern WeatherRequest pendingWeatherReq;
extern std::atomic<bool> weatherReqPending;

// RF'ten gelen ve bize adresli bir mesaj govdesini (orn. "ANKARA CANKAYA HAVA{01}")
// inceler; bir hava durumu komutuna benziyorsa pendingWeatherReq'i doldurup true doner
// (Core1'den, non-blocking - hicbir agi/HTTP cagrisi burada YAPILMAZ).
bool tryQueueWeatherCommand(const String& fromCall, const String& msgBody);
// Ortak yardimcilar (AFSK VE LoRa tarafindan paylasilir - bkz. weather_cmd.cpp,
// LoRa tarafindaki narrow-extern bildirimi icin aprs_igate.cpp).
bool extractWeatherQuery(const String& rawText, String& outQuery);
bool lookupWeatherReply(const String& query, String& outReply);
// Core0/networkTask dongusunde her turda cagrilir: pending istek varsa Open-Meteo'dan
// (geocoding + forecast) hava durumunu cekip RF'ten APRS mesaji olarak cevap yollar.
// Bu cagri BLOKE OLABILIR (HTTP timeout'lari toplamda birkac saniye) - kullanici tetikli
// nadir bir islem oldugu icin kabul edilebilir (bkz. connectAprsIs() benzeri tercih).
void handleWeatherQueue();

// ============================================================
// DHT11 SICAKLIK/NEM SENSORU (GPIO41, dht11_sensor.cpp) - SADECE AFSK tarafinda
// ============================================================
// En son basarili okuma (handleDHT11, networkTask dongusunde periyodik). dht_valid
// false ise sensor bagli degil/okunamadi demektir - handleBeacon bu durumda hava
// durumu alanini beacon'a eklemez.
extern float dht_temp_c;
extern float dht_humidity;
extern bool  dht_valid;
void initDHT11();
void handleDHT11();

// Kayitli bulten on-ayarlari (Web'den duzenlenir, EEPROM'a yazilir)
extern String bulletin_text[BLN_PRESET_COUNT];
extern String bulletin_slot[BLN_PRESET_COUNT];
extern bool bulletin_auto_en;
extern int bulletin_auto_interval; // dakika, 0 = kapali
extern unsigned long lastBulletinAutoTime;
extern uint8_t bulletinAutoIdx;

// ESP32 DDS / Modem
extern TaskHandle_t modemTaskHandle;
extern TaskHandle_t networkTaskHandle;
extern TaskHandle_t displayTaskHandle;

extern volatile uint16_t phase_accumulator;
extern volatile uint32_t phase_inc_per_us_scaled;
extern volatile uint8_t transmit;
extern uint32_t next_bit_time;

extern volatile uint32_t rx_mute_until;
extern uint32_t lastTxEndTime;

// Core0 (networkTask/handleTxQueue) bir TX istegini buraya yazar, Core1 (modemTask)
// okuyup gonderimi KENDI baglaminda yapar - boylece hassas AFSK zamanlamasi (delay_and_tx_bit)
// WiFi/web sunucusuyla CPU rekabetine girmez. bkz. modemTask/handleTxQueue tanimlarindaki not.
extern volatile bool txRequestPending;
extern uint8_t txRequestFrame[TX_QUEUE_MAX_PKT_LEN];
extern volatile uint16_t txRequestLen;

// Ring Buffer (loop() bu diziyi dogrudan okur/ilerletir)
extern rx_slot_t rx_ring[RX_RING_SIZE];
extern volatile uint8_t rx_ring_head;
extern volatile uint8_t rx_ring_tail;

// GPS
extern HardwareSerial gpsSerial;
extern bool gps_valid;

// ============================================================
// FONKSIYON PROTOTIPLERI (tum modullerdeki fonksiyonlar - dosyalar
// arasi cagri sirasi onemli olmasin diye hepsi burada)
// ============================================================

// main .ino
String getUptimeString();
String getActiveSSID();
String getActivePass();
bool isBlacklisted(const String& call);
void handleNetwork();
void networkTask(void *pvParameters);
void checkTaskStacks();

// gps_aprs_math.cpp
void handleGPS();
String getBeaconLat();
String getBeaconLon();
bool getOwnPositionDeg(float &lat, float &lon);
// destField: AX.25 hedef adres alaninin TAM 6 karakteri (bit kaydirmasi cozulmus,
// BOSLUK FILTRELENMEMIS ham metin) - SADECE Mic-E paketlerde (DTI ' veya `) kullanilir,
// enlem bu alanda kodludur (bkz. gps_aprs_math.cpp). Diger formatlar icin bos ("")
// gecilebilir, parametre varsayilani da budur.
bool parseAprsPosition(const String& payload, const String& destField, float &lat, float &lon, char &table, char &code);
String extractAprsComment(const String& payload);
float aprsDistanceKm(float lat1, float lon1, float lat2, float lon2);
float aprsBearingDeg(float lat1, float lon1, float lat2, float lon2);

// display_ui.cpp
void initDisplayHardware();
void displayTask(void *pvParameters);

// eeprom_store.cpp
void eepromWriteStringSafe(uint16_t addr, const char* str, uint8_t maxLen);
void eepromReadStringSafe(uint16_t addr, char* buffer, uint8_t maxLen);
void loadFromEEPROM();
// Bellekteki wifi_ssid/wifi_pass/wifi_gsm_ssid/wifi_gsm_pass/wifi_sel degerlerini
// EEPROM'a yazar (bkz. eeprom_store.cpp) - LoRa'nin WiFi ayar sayfasi da bunu
// dar/narrow extern ile cagirir, boylece iki alt sistem AYNI WiFi/GSM bilgisini
// gorup degistirir (fiilen baglanti SADECE bu bilgiyi kullanir).
void saveAfskWifiSettings();
void saveMaxBurstIfNeeded();

// web_dashboard.cpp
void setupWeb();

// afsk_modem.cpp
// RX ornekleme artik ESP-IDF'in adc_continuous (DMA) surucusuyle yapilir - eski
// 13.2kHz donanim zamanlayici/ISR (onModemTimer) KALDIRILDI (bkz. config.h
// AFSK_ADC_SAMPLE_RATE_HZ notu). initContinuousAdc() setup()'ta bir kez cagrilir;
// pause/resumeContinuousAdc() OTA yuklemesi gibi surelerde ornegelemeyi gecici
// durdurup devam ettirmek icin kullanilir (eskiden timerStop/timerStart(modem_timer)).
void initContinuousAdc();
void pauseContinuousAdc();
void resumeContinuousAdc();
void serviceOtaAdcAction(); // loop() icinden her turda cagrilmali - bkz. afsk_modem.cpp
void modemTask(void *pvParameters);
bool isPlausibleAx25(uint8_t* buffer, uint16_t len);
// CRC bit-hata duzeltme (bkz. afsk_modem.cpp tanimlarindaki aciklamalar) - zayif/gurultulu
// RF sinyalinde 1-2 bitlik demodulasyon hatalarini CRC'nin kendisini kullanarak bulup
// duzeltir, boylece normalde tamamen atilacak paketler kurtarilabilir.
bool trySingleBitCrcFix(uint8_t* buffer, uint16_t len);
int findPayloadStart(uint8_t* buffer, uint16_t len);
bool tryDoubleBitCrcFixInPayload(uint8_t* buffer, uint16_t len);
String extractSrcCallFromBuffer(uint8_t* buffer, uint16_t len);
bool isNearOwnCallsign(const String& src);
// crc_failed: CRC gercekten hic dogrulanamadi ama yapisi (isPlausibleAx25) gecerliydi - "kurtarilan"
// paket olarak yerel gecmiste gosterilir, ASLA gate/digipeat edilmez (icerik dogrulanmamis).
// bit_fixed: CRC bit-duzeltme ile GERCEKTEN dogrulandi - tam gecerli paket gibi islenir (gate/digipeat dahil).
void process_ax25_frame(uint8_t* frame, uint16_t len, bool ai_saved = false, bool crc_failed = false, bool bit_fixed = false);
void decode_ax25(uint8_t* buffer, uint16_t len, bool ai_saved = false);
void mainTransmit(void);
void mainReceive(void);
void send_ax25_frame(uint8_t* frame, uint16_t len);
void send_rf_beacon(String payload);
void sendAprsBulletin(String slot, String text, bool viaRF);
void checkIncomingAprsMessage(String line);
void handleBulletinAuto();
void handleBeacon();
void handleTestMode();
void handleTxQueue();
bool enqueue_is_packet(const String& pkt);
void handleIsGateQueue();

#endif // GLOBALS_H
