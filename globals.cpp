#include "Lora_globals.h"
#include <esp_task_wdt.h>

// OTA Access Point credentials (used in startOTAMode)
const char* ota_ssid = "APRS_IGATE_OTA";
const char* ota_password = "12345678";
// NOT (birlesik sketch): Port 8080'de ayri bir WebServer nesnesi ARTIK YOK - LoRa dashboard'u
// AFSK'nin Afsk_web_dashboard.cpp'de tanimladigi paylasilan "server" (port 80) nesnesini
// kullaniyor, kendi rotalarini "/lora" onekiyle ayni sunucuya kaydediyor (bkz. Lora_globals.h
// "extern WebServer server;" ve Lora_web_dashboard.cpp setupDashboard()).

// Voltaj bolucu orani: ADC pinindeki gerilim = Vbat / VBAT_DIVIDER_RATIO
// Direnc bolucu degerlerine gore ayarlanmali (varsayilan 2.0 = esit dirençli bolucu).
const float VBAT_DIVIDER_RATIO = 2.0f;

SPIClass spi = SPIClass(FSPI);
SX1268 Lora_Module = new Module(Lora_CS, Lora_DIO1, Lora_RESET, Lora_BUSY, spi);
int state;
volatile bool receivedFlag = false;
volatile bool transmitting = false;

U8G2_SH1106_128X64_NONAME_F_HW_I2C u8g2(U8G2_R0, /* reset=*/ U8X8_PIN_NONE, /* clock=*/ I2C_SCL, /* data=*/ I2C_SDA);
bool loraOledMissing = false; // setupOled() I2C taramasinda cihaz bulunamazsa true olur
unsigned long packetDisplayUntil = 0;
String lastOledPacketStr = "";
String lastOledPacketSource = ""; // "LoRa" veya "AFSK" - "Son Paket" sayfasinin basliginda gosterilir

// AFSK paketi alindiginda (Core1/modemTask) PAYLASILAN OLED'e (Core0/loraTask) haber
// vermek icin: Arduino String cross-core paylasimi guvenli degil (heap realloc riski),
// bu yuzden sabit boyutlu buffer + "veri yazildi" bayragi kullanilir. Core1 ONCE buffer'i
// yazar, SONRA bayragi true yapar; Core0 bayragi gorunce buffer'i okuyup false'a ceker -
// tek yazici/tek okuyucu oldugu icin bu sira ekstra kilide gerek birakmaz.
volatile bool afskRxDisplayPending = false;
char afskRxDisplayBuf[220] = {0};

/*I-Gate TX Periyodu*/
unsigned long lastIGateSend = 0;
int loraRxCount = 0;
int loraTxCount = 0;
int loraDigipeatCount = 0;
int aprsIsCount = 0;
int connCount = 0;
char lastLoRaPacket[256] = {0};  // statik buffer, String yerine
char lastIsMsgInfo[80] = {0};    // IS->RF: son iletilen mesajin tekrar RF'e basilmasini onlemek icin
float lastRssi = 0;              // Son alinan LoRa paketinin RSSI'si (dashboard icin)
float lastSnr  = 0;              // Son alinan LoRa paketinin SNR'si (dashboard icin)

/* Paket gecmisi ring buffer (web dashboard paket tablosu icin) */
LoRaHistoryPacket lora_rx_history[LORA_HISTORY_SIZE];
volatile uint8_t lora_rx_history_index = 0;
volatile uint8_t lora_rx_history_count = 0;

/*Tx Zamanı*/
uint16_t igateTxMinute = 0;
uint32_t lastIGateTxMillis = 0;
unsigned long restartStartMillis = 0; // millis at boot for restart timer
unsigned long lastStatusLog = 0; // last time status was logged
const unsigned long STATUS_LOG_INTERVAL = 60000; // 60 s interval for status logging

bool statusScheduled = false;
bool otaModeActive = false;
bool lora_enabled = true; // loraSetup() basinda EEPROM'dan okunup gercek degerine kavusur
uint32_t otaLastActivityMillis = 0;
uint32_t statusScheduleMillis = 0;
const uint32_t STATUS_DELAY_MS = 30000;

/*Restart Zamanlayici*/
uint32_t restartIntervalMs = 0;

/* APRS-IS TCP istemcisi */
WiFiClient aprsClient;

/* APRS-IS son veri alinan zaman (half-open TCP tespiti) */
unsigned long lastAprsDataMs   = 0;

/* APRS-IS uygulama seviyesi keepalive */
unsigned long lastAprsKeepalive = 0;
// FIX: 3 dak -> 90 sn. Bircok NAT router TCP oturumunu 2 dak'tan kisa surede dusuruyor.
const unsigned long APRS_KEEPALIVE_INTERVAL = 90000; // 90 sn'de bir # heartbeat gonder

/* ---- Gercek Task Watchdog ----
 * arduino-esp32 core 2.x ve 3.x arasinda esp_task_wdt API'si degisti (3.x'te
 * esp_task_wdt_config_t struct ile init ediliyor). Ikisini de derlenebilir
 * kilmak icin ESP_ARDUINO_VERSION_MAJOR makrosuna gore dallaniyoruz. */
#ifndef WDT_TIMEOUT_SEC
#define WDT_TIMEOUT_SEC 15
#endif

void initWatchdog() {
#if defined(ESP_ARDUINO_VERSION_MAJOR) && ESP_ARDUINO_VERSION_MAJOR >= 3
  esp_task_wdt_config_t wdtConfig = {
    .timeout_ms = WDT_TIMEOUT_SEC * 1000,
    .idle_core_mask = 0,
    .trigger_panic = true
  };
  esp_task_wdt_reconfigure(&wdtConfig);
#else
  esp_task_wdt_init(WDT_TIMEOUT_SEC, true);
#endif
  esp_task_wdt_add(NULL); // ana (loop) task'i izlemeye al
  Serial.printf("[WDT] Task watchdog aktif (%d sn timeout)\n", WDT_TIMEOUT_SEC);
}

void feedWatchdog() {
  esp_task_wdt_reset();
}

float readBatteryVoltage() {
  uint32_t mv = analogReadMilliVolts(VBAT_ADC_PIN);
  return (mv / 1000.0f) * VBAT_DIVIDER_RATIO;
}

String loraGetUptimeString() {

  unsigned long totalSeconds = millis() / 1000;
  unsigned long hours   = totalSeconds / 3600;
  unsigned long minutes = (totalSeconds % 3600) / 60;
  unsigned long seconds = totalSeconds % 60;

  char buf[20];
  snprintf(buf, sizeof(buf), "%lu:%02lu:%02lu",
           hours, minutes, seconds);

  return String(buf);
}
