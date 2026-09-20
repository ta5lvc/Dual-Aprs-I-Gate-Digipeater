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
    bool  hasPos;       // Paket bir APRS konum raporu iceriyor ve basariyla ayristirildi mi
    float lat;          // Ondalik derece (kuzey +, guney -)
    float lon;          // Ondalik derece (dogu +, bati -)
    char  symTable;     // APRS sembol tablo karakteri (orn '/')
    char  symCode;      // APRS sembol kod karakteri (orn '>')
    char  callsign[10]; // Kaynak cagri isareti (SSID dahil)
    char  comment[40];  // Konum sonrasi yorum/mesaj metni (kirpilmis)
    bool  ai_saved;     // AI DSP Tolerant modu sayesinde kurtarilan (normalde CRC/Sync iptal edilecek) paket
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
extern volatile uint32_t rx_led_off_time;
extern volatile bool rx_led_is_on;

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

// Kayitli bulten on-ayarlari (Web'den duzenlenir, EEPROM'a yazilir)
extern String bulletin_text[BLN_PRESET_COUNT];
extern String bulletin_slot[BLN_PRESET_COUNT];
extern bool bulletin_auto_en;
extern int bulletin_auto_interval; // dakika, 0 = kapali
extern unsigned long lastBulletinAutoTime;
extern uint8_t bulletinAutoIdx;

// ESP32 DDS / Modem
extern hw_timer_t * modem_timer;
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
bool parseAprsPosition(const String& payload, float &lat, float &lon, char &table, char &code);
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
void IRAM_ATTR onModemTimer();
void modemTask(void *pvParameters);
bool isPlausibleAx25(uint8_t* buffer, uint16_t len);
void process_ax25_frame(uint8_t* frame, uint16_t len, bool ai_saved = false);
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
