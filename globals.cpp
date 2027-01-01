#include "Lora_globals.h"
#include <esp_task_wdt.h>
#include <atomic>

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

// setupOled() icinde secilen panel tipine (EEPROM_ADDR_OLED_TYPE) gore 'new' ile olusturulur.
U8G2 *u8g2 = nullptr;
bool loraOledMissing = false; // setupOled() I2C taramasinda cihaz bulunamazsa true olur
unsigned long packetDisplayUntil = 0;
String lastOledPacketStr = "";
String lastOledPacketSource = ""; // "LoRa" veya "AFSK" - "Son Paket" sayfasinin basliginda gosterilir

// AFSK paketi alindiginda (Core1/modemTask) PAYLASILAN OLED'e (Core0/loraTask) haber
// vermek icin: Arduino String cross-core paylasimi guvenli degil (heap realloc riski),
// bu yuzden sabit boyutlu buffer + "veri yazildi" bayragi kullanilir. Core1 ONCE buffer'i
// yazar, SONRA bayragi true yapar; Core0 bayragi gorunce buffer'i okuyup false'a ceker -
// tek yazici/tek okuyucu oldugu icin bu sira ekstra kilide gerek birakmaz.
// std::atomic<bool> (release/acquire) KASITLI olarak duz "volatile bool" yerine kullanilir:
// volatile TEK BASINA derleyicinin bu degiskenle ilgili kendi optimizasyonlarini
// engeller ama IKI CEKIRDEK arasinda buffer yazisinin bayrak yazisindan ONCE gercekten
// gorunur olacagini GARANTI ETMEZ (Xtensa cift cekirdek, sira degisebilir/gecikebilir).
// Release/acquire, Core0'in bayragi true okudugu anda buffer'in guncel oldugunu garantiler.
std::atomic<bool> afskRxDisplayPending(false);
char afskRxDisplayBuf[220] = {0};

// Web arayuzundeki "Paket Alma PEAK Ayar" kartina tiklandiginda (Afsk_web_dashboard.cpp,
// Core0/networkTask) true yapilir; loraTask (Lora_main.cpp) bunu gorup paylasilan OLED'de
// bir sureligine "SPK PEAK Ayar" + canli sinyal seviyesi cubugunu zorla gosterir (bkz.
// triggerPeakAdjustOverlay(), Lora_display_ui.cpp) - afskRxDisplayPending ile AYNI tek-
// yazici/tek-okuyucu, release/acquire deseni.
std::atomic<bool> afskPeakAdjustRequested(false);

// Web arayuzunden bir "yeniden baslat" komutu (restart dugmesi, ayar kaydi sonrasi
// otomatik restart, EEPROM sifirlama, yedekten geri yukleme vb. - hem AFSK hem LoRa
// dashboard'u, hepsi networkTask baglaminda calisir) tetiklendiginde, ESP.restart()'tan
// ONCE true yapilir. loraTask (Lora_main.cpp) bunu gorup paylasilan OLED'de "Yeniden
// Baslatiliyor..." yazisini gosterir (bkz. loraShowRebootingScreen(), Lora_display_ui.cpp)
// - afskRxDisplayPending ile AYNI tek-yazici/tek-okuyucu, release/acquire deseni.
std::atomic<bool> rebootDisplayRequested(false);

// Web "LoRa Test Paketi Gonder" dugmesi -> loraTask kopru ucgeni. sendMessage() SX1268/
// RadioLib'i dogrudan SPI uzerinden kullanir ve bu modul SADECE loraTask (Core0) baglaminda
// guvenle erisilebilir (bkz. lora_radio.cpp - RX/TX durumu, transmitting/receivedFlag gibi
// paylasilan degiskenler loraTask'in kendi govdesinde yonetiliyor). Web handler'i ise
// networkTask (Core0) baglaminda calisir (server.handleClient() orada cagriliyor) - FARKLI
// bir FreeRTOS gorevi oldugu icin sendMessage()'i web handler'indan DOGRUDAN cagirmak,
// loraTask'in ayni anda yaptigi RX/TX islemleriyle SPI uzerinde yarisa (race condition)
// yol acar. Bu yuzden web sadece "istek" bayragini set eder, gercek gonderim loraLoop()
// icinde (Lora_main.cpp) yapilir - afskPeakAdjustRequested ile AYNI tek-yazici/tek-okuyucu,
// release/acquire deseni.
std::atomic<bool> loraTestTxRequested(false);
// Web handler'inin "onceki istek hala islemde" kontrolu icin: istek set edilirken true,
// loraLoop() gonderimi (basarili/basarisiz farketmez) bitirince false yapar. Boylece ayni
// butona art arda tiklanmasi bir TX kuyrugu olusturmaz - her tiklamada EN FAZLA bir paket
// kuyruga girer, digerleri "hala islemde" olarak reddedilir.
std::atomic<bool> loraTestTxBusy(false);
// loraLoop()'un son test gonderiminin sonucu: 0=henuz tamamlanmadi, 1=basarili, -1=basarisiz
// (sendMessage() false dondu veya callsign/LoRa alt sistemi gecersizdi). Web sayfasi
// /lora/api/teststatus ile bunu yoklayip kullaniciya gosterir.
std::atomic<int8_t> loraTestTxResult(0);

// AFSK tarafinin web OTA yukleme handler'i (Afsk_web_dashboard.cpp) tarafindan
// UPLOAD_FILE_START'ta true, UPLOAD_FILE_END'de (basarili/basarisiz farketmez) false
// yapilir. networkTask (.ino) ve loraTask (Lora_main.cpp) bu bayragi gorunce kendi
// periyodik agir islerini (GPS/beacon/TX kuyrugu, LoRa APRS-IS okuma/keepalive) gecici
// olarak atlar - boylece OTA suresince Core0'daki CPU rekabeti ve gereksiz APRS-IS
// zaman asimi/reconnect gurultusu azalir. server.handleClient() ve OLED/watchdog gibi
// temel islevler HER ZAMAN calismaya devam eder. otaStartMillis, upload yarida kalirsa
// (UPLOAD_FILE_END hic gelmezse) bayragin sonsuza dek takili kalmamasi icin guvenlik
// zaman asimina referans olarak kullanilir (bkz. networkTask).
volatile bool ota_in_progress = false;
uint32_t otaStartMillis = 0;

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
const uint32_t LORA_FIRST_RF_BEACON_DELAY_MS = 60000;
bool loraAprsVerified = false;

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

// TWDT'nin kendisini (zaman asimi/panik ayari) kurar - sadece BIR KEZ, ve
// herhangi bir gorev esp_task_wdt_add() cagirmadan ONCE calismis olmasi gerekir.
// Bu yuzden setup()'ta, networkTask/modemTask/loraTask DAHA OLUSTURULMADAN
// cagrilir (bkz. kararlilik denetimi notu: eskiden initWatchdog() sadece
// loraTask'in govdesinde cagriliyordu, bu da networkTask/modemTask'in TWDT'ye
// kayit olma denemesinin - kendi govdelerinde yapilsaydi - TWDT henuz
// kurulmadan once gerceklesip sessizce basarisiz olmasina yol acabilirdi).
void initWatchdogSystem() {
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
  Serial.printf("[WDT] Task watchdog sistemi kuruldu (%d sn timeout)\n", WDT_TIMEOUT_SEC);
}

// Cagiran gorevi (NULL = "bu an calisan gorev") TWDT'ye kaydeder - HER gorev
// KENDI govdesinden, baslar baslamaz cagirmali (esp_task_wdt_add bir handle'i
// SADECE o handle'in calistigi gorev baglaminda dogru sekilde izlemeye alir).
void addThisTaskToWatchdog(const char* taskName) {
  esp_task_wdt_add(NULL);
  Serial.printf("[WDT] '%s' gorevi izlemeye alindi\n", taskName);
}

// Geriye donuk uyumluluk: eskiden initWatchdog() TEK BASINA hem sistemi kurup
// hem de cagiran gorevi (loraTask) ekliyordu - loraTask'in cagri yeri
// DEGISTIRILMEDI, sadece ayristirilan iki adimi ayni sirada cagiriyor.
void initWatchdog() {
  initWatchdogSystem();
  addThisTaskToWatchdog("loraTask");
}

void feedWatchdog() {
  esp_task_wdt_reset();
}

// DAR (narrow) extern: VBAT artik AFSK'nin adc_continuous (DMA) surucusune eklendi
// (bkz. afsk_modem.cpp initContinuousAdc() notu) - ADC_UNIT_1'i analogReadMilliVolts
// (oneshot) ile es zamanli kullanip RX ses orneklemesini kesintiye ugratmamak icin.
extern uint32_t getAfskVbatMilliVolts();

float readBatteryVoltage() {
  uint32_t mv = getAfskVbatMilliVolts();
  if (mv == 0) {
    // AFSK pasif/ADC continuous henuz kurulmadiysa (veya kalibrasyon basarisizsa) ADC_UNIT_1
    // zaten bos demektir - eski oneshot yonteme guvenle geri donulebilir.
    mv = analogReadMilliVolts(VBAT_ADC_PIN);
  }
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
