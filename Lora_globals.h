#ifndef GLOBALS_H
#define GLOBALS_H

#include <Arduino.h>
#include <RadioLib.h>
#include <EEPROM.h>
#include <WebServer.h>
#include <WiFi.h>
#include <WiFiClient.h>
#include <Wire.h>
#include <U8g2lib.h>
#include <atomic>

/* AprsParser.h burada DAHIL EDILMIYOR: icindeki fonksiyonlar (parseAPRS vb.)
 * "inline" olmadan header'da tanimlanmis - globals.h'yi include eden her .cpp
 * bu tanimlari tekrar uretip "multiple definition" linker hatasina yol acardi.
 * Sadece asagidaki ileri bildirim yeterli; parseAPRS/ParsedAPRS'i gercekten
 * kullanan aprs_igate.cpp kendi icinde "AprsParser.h" dahil eder. */
struct ParsedAPRS;

/* ---- Paket Gecmisi Ring Buffer (web dashboard icin) ----
 * Son LORA_HISTORY_SIZE paketi saklar, /api/packets uzerinden web arayuzune sunar.
 * Referans: 1200Baud_AFSK_APRS_I_Gate_Stabil_v1.0.1 projesindeki lora_rx_history yapisi. */
#define LORA_HISTORY_SIZE 30

typedef struct {
    char timeStr[20];   // Uptime zamani (HH:MM:SS)
    char data[200];     // TNC2 format paket metni
    uint8_t status;     // 0=lokal (sadece duyuldu), 1=gecersiz, 2=APRS-IS'e gate edildi
    bool  digipeated;   // Bu cihaz tarafindan digipeat edildi mi
    float rssi;         // LoRa RSSI (dBm)
    float snr;          // LoRa SNR (dB)
} LoRaHistoryPacket;

extern LoRaHistoryPacket lora_rx_history[LORA_HISTORY_SIZE];
extern volatile uint8_t lora_rx_history_index;
extern volatile uint8_t lora_rx_history_count;

/* ---- EEPROM alan uzunluklari/adresleri (tum modullerde ortak) ---- */
// DIKKAT: Bu proje artik AFSK projesiyle (1200Baud_AFSK_APRS_I_Gate_Stabil) AYNI sketch
// icinde tek bir fiziksel EEPROM/NVS blob'unu paylasiyor. AFSK projesi kendi EEPROM
// alanini 0x000'dan baslatip config.h'deki EEPROM_SIZE (1200 = 0x4B0) kadar kullaniyor.
// Asagidaki EEPROM_SIZE makrosu SADECE bu dosyadaki adres uzunluklarinin ne kadar yer
// kapladigina dair REFERANS/tarihi bir deger - artik gercek EEPROM.begin() cagrisinda
// KULLANILMIYOR (bkz. ana .ino'daki COMBINED_EEPROM_SIZE ve tek EEPROM.begin() cagrisi).
// Gercek adresler LORA_EEPROM_BASE ile kaydiriliyor ki AFSK projesinin 0x000-0x4AF
// araligiyla CAKISMASIN.
#define LORA_EEPROM_BASE 0x4B0   // = AFSK projesinin EEPROM_SIZE'i (config.h: EEPROM_SIZE 1200)
#define EEPROM_SIZE 1024 // Referans/tarihi deger - gercek EEPROM.begin() boyutu icin kullanilmaz, bkz. yukaridaki not

// LoRa alt sisteminin acik/kapali anahtari - BILEREK LORA_EEPROM_BASE'in DISINDA,
// AFSK'nin KENDI EEPROM alaninda (config.h: EEPROM_ADDR_LORA_ENABLED = 1134 = 0x46E)
// tutulur, cunku bu bayragi AFSK'nin HER ZAMAN calisan dashboard'u (Sistem sayfasi)
// yonetir - LoRa devre disiyken bile AFSK'nin kendi EEPROM.read()/write() ile bu
// adrese erisebilmesi gerekir. Deger 0x46E, config.h'deki zincirden HESAPLANMISTIR -
// config.h'deki EEPROM alan sirasi/uzunluklari degisirse bu sabit de ELLE guncellenmeli
// (asagidaki degeri config.h'de EEPROM_ADDR_LORA_ENABLED ile karsilastirarak dogrulayin).
#define AFSK_LORA_ENABLED_EEPROM_ADDR 0x46E

#define EEPROM_LEN_CALLSIGN       9
#define EEPROM_LEN_LATI           9
#define EEPROM_LEN_LONG          10
#define EEPROM_LEN_TABLO          1
#define EEPROM_LEN_ICON           1
#define EEPROM_LEN_TUR            1
#define EEPROM_LEN_COMMENT       70
#define EEPROM_LEN_STATUS        70
#define EEPROM_LEN_DIGI           1
#define EEPROM_LEN_RESTART        2
#define EEPROM_LEN_TIME           2
#define EEPROM_LEN_USER           7
#define EEPROM_LEN_PASS           5
#define EEPROM_LEN_PORT           5
#define EEPROM_LEN_SERVER        45
#define EEPROM_LEN_WIFI1         25
#define EEPROM_LEN_PASS1         25
// WiFi2 alanlari rezerve (kullanilmiyor)
#define EEPROM_LEN_LORAFREQ       6
#define EEPROM_LEN_BANDWIDTH      3
#define EEPROM_LEN_SPREADING      2
#define EEPROM_LEN_CODINGRATE     1

#define EEPROM_ADDR_CALLSIGN     (LORA_EEPROM_BASE + 0x000)
#define EEPROM_ADDR_LATI         (LORA_EEPROM_BASE + 0x009)
#define EEPROM_ADDR_LONG         (LORA_EEPROM_BASE + 0x012)
#define EEPROM_ADDR_TABLO        (LORA_EEPROM_BASE + 0x01C)
#define EEPROM_ADDR_ICON         (LORA_EEPROM_BASE + 0x01D)
#define EEPROM_ADDR_TUR          (LORA_EEPROM_BASE + 0x01E)

#define EEPROM_ADDR_COMMENT      (LORA_EEPROM_BASE + 0x01F)
#define EEPROM_ADDR_STATUS       (LORA_EEPROM_BASE + 0x065)

#define EEPROM_ADDR_DIGI         (LORA_EEPROM_BASE + 0x0AB)
#define EEPROM_ADDR_RESTART      (LORA_EEPROM_BASE + 0x0AC)
#define EEPROM_ADDR_TIME         (LORA_EEPROM_BASE + 0x0AE)

#define EEPROM_ADDR_USER         (LORA_EEPROM_BASE + 0x0B0)
#define EEPROM_ADDR_PASS         (LORA_EEPROM_BASE + 0x0B7)
#define EEPROM_ADDR_PORT         (LORA_EEPROM_BASE + 0x0BC)
#define EEPROM_ADDR_SERVER       (LORA_EEPROM_BASE + 0x0C1)

#define EEPROM_ADDR_WIFI1        (LORA_EEPROM_BASE + 0x0EE)
#define EEPROM_ADDR_PASS1        (LORA_EEPROM_BASE + 0x107)
// 0x120 ve 0x139: eskiden "WiFi2 icin ayrilmisti, kullanilmiyordu" - artik GSM profili icin kullaniliyor.
#define EEPROM_ADDR_WIFI2        (LORA_EEPROM_BASE + 0x120)
#define EEPROM_ADDR_PASS2        (LORA_EEPROM_BASE + 0x139)
#define EEPROM_LEN_WIFI2         25
#define EEPROM_LEN_PASS2         25

#define EEPROM_ADDR_LORAFREQ     (LORA_EEPROM_BASE + 0x152)
#define EEPROM_ADDR_BANDWIDTH    (LORA_EEPROM_BASE + 0x158)
#define EEPROM_ADDR_SPREADING    (LORA_EEPROM_BASE + 0x15B)
#define EEPROM_ADDR_CODINGRATE   (LORA_EEPROM_BASE + 0x15D)

/* WiFi Baglanti Modu: 0=Ev (statik IP destekli), 1=GSM (DHCP) */
#define EEPROM_ADDR_WIFI_MODE    (LORA_EEPROM_BASE + 0x15E)
#define EEPROM_LEN_WIFI_MODE     1

/* Calisma Modu: 0=Sadece I-Gate, 1=Sadece Digipeat (WiFi/APRS-IS'e hic baglanilmaz), 2=Ikisi de */
#define EEPROM_ADDR_OPMODE       (LORA_EEPROM_BASE + 0x15F)
#define EEPROM_LEN_OPMODE        1

/* Ev WiFi Statik IP ayarlari (IP alani bos ise DHCP kullanilir) */
#define EEPROM_ADDR_STATIC_IP    (LORA_EEPROM_BASE + 0x160)
#define EEPROM_ADDR_STATIC_GW    (LORA_EEPROM_BASE + 0x170)
#define EEPROM_ADDR_STATIC_SN    (LORA_EEPROM_BASE + 0x180)
#define EEPROM_ADDR_STATIC_DNS   (LORA_EEPROM_BASE + 0x190)
#define EEPROM_LEN_STATIC_IP     16
#define EEPROM_LEN_STATIC_GW     16
#define EEPROM_LEN_STATIC_SN     16
#define EEPROM_LEN_STATIC_DNS    16

/* I-Gate kara listesi: virgulle ayrilmis cagri isaretleri (orn. "TA1ABC,TA2XYZ-9").
 * Buradaki bir istasyondan gelen paket sistemde hicbir sekilde islenmez - digipeat
 * edilmez, APRS-IS'e gonderilmez (bkz. isCallsignBlacklisted(),
 * processLoRaPacket()). SSID'siz girilen bir kayit (orn. "TA1ABC"), o kok cagri
 * isaretinin TUM SSID'lerini de kapsar (TA1ABC-9 "TA1ABC" girisiyle eslesir). */
#define EEPROM_ADDR_BLACKLIST    (LORA_EEPROM_BASE + 0x1A0)
#define EEPROM_LEN_BLACKLIST     80

/* AP (Erisim Noktasi) ayarlari - web arayuzunden degistirilebilir */
#define EEPROM_LEN_AP_SSID       25
#define EEPROM_ADDR_AP_SSID      (LORA_EEPROM_BASE + 0x1F0)  // 0x1A0 + 80 = 0x1F0
#define EEPROM_LEN_AP_PASS       25
#define EEPROM_ADDR_AP_PASS      (LORA_EEPROM_BASE + 0x209)  // 0x1F0 + 25 = 0x209

/* ---- OLED PANEL TIPI (1.3" SH1106 / 0.96" SSD1306) ---- */
// AFSK'nin Ayarlar->Ekran sayfasindan secilir, config.h'deki AYNI SAYISAL DEGERE sahip
// LORA_OLED_TYPE_EEPROM_ADDR uzerinden dogrudan EEPROM.read()/write() ile yazilir (bkz. o
// dosyadaki not - iki header ayni ceviri biriminde bulusamadigi icin deger elle kopyalandi).
// setupOled() bu deger dogrultusunda dogru U8G2 alt sinifini (SH1106 veya SSD1306) olusturur.
#define EEPROM_LEN_OLED_TYPE 1
#define EEPROM_ADDR_OLED_TYPE (EEPROM_ADDR_AP_PASS + EEPROM_LEN_AP_PASS)  // 0x209+25 = 0x222 (LORA_EEPROM_BASE+0x222 = 0x6D2)
#define OLED_TYPE_SH1106_13   0  // 1.3" 128x64, SH1106 kontrolcu (varsayilan)
#define OLED_TYPE_SSD1306_096 1  // 0.96" 128x64, SSD1306 kontrolcu

// KORUMA: config.h bu adresi (iki header ayni ceviri biriminde bulusamadigindan) 0x6D2
// olarak LORA_OLED_TYPE_EEPROM_ADDR'a ELLE KOPYALAMIS durumda. Yukaridaki zincirdeki
// herhangi bir alan (orn. AP_SSID/AP_PASS) buyur/kucultulurse bu deger sessizce kayar
// ve config.h/AFSK dashboard'u yanlis EEPROM baytini okur/yazar hale gelir (orn. "OLED
// tipi degistirilemiyor" gibi tanisi zor bir hataya yol acar). Bu assert kaymayi
// derleme zamaninda yakalar.
static_assert(EEPROM_ADDR_OLED_TYPE == 0x6D2,
              "EEPROM_ADDR_OLED_TYPE kaydi! config.h'deki LORA_OLED_TYPE_EEPROM_ADDR degerini de guncelleyin.");

/* ---- LoRa TX Gucu / Akim Siniri (web Ayarlar->LoRa sayfasindaki acilir listeler) ----
 * TXPOWER: SX1268'in izin verdigi -9..22 dBm araliginda ("%d" ile yazilir, 3 karakter
 * "-9".."22" icin yeterli). OCP (over-current protection / akim siniri): RadioLib'in
 * setCurrentLimit() ile 0..140 mA araliginda 2.5 mA adimlarla ayarlanabilir donanim
 * siniri - acilir liste 140 mA'i asmayacak secenekler sunar. Her iki alan da bos/gecersiz
 * ise lora_radio.cpp varsayilana (22 dBm / 140 mA) duser. */
#define EEPROM_LEN_TXPOWER      3
#define EEPROM_ADDR_TXPOWER     (EEPROM_ADDR_OLED_TYPE + EEPROM_LEN_OLED_TYPE)
#define EEPROM_LEN_OCP           3
#define EEPROM_ADDR_OCP         (EEPROM_ADDR_TXPOWER + EEPROM_LEN_TXPOWER)

/* ---- I2C / OLED ---- */
// Fiziksel ekran: 128x64 I2C OLED - 1.3" (SH1106) veya 0.96" (SSD1306), yukaridaki
// EEPROM_ADDR_OLED_TYPE ayarina gore setupOled() icinde dinamik olarak olusturulur.
#define I2C_SDA 3
#define I2C_SCL 2

// U8G2 taban sinif isaretcisi: setupOled() icinde secilen panele gore ya
// U8G2_SH1106_128X64_NONAME_F_HW_I2C ya da U8G2_SSD1306_128X64_NONAME_F_HW_I2C olarak
// 'new' ile olusturulur (AFSK'nin eski bagimsiz ekran surucusundeki ayni desen, bkz.
// silinen Afsk_display_ui.cpp koduna dair not).
extern U8G2 *u8g2;
// OLED fiziksel olarak takili degilse (bkz. setupOled() - I2C bus'ta cihaz ACK vermezse)
// true kalir ve updateOledDashboard()/drawSentMessageOled() sessizce hicbir sey yapmaz.
// Boylece OLED'siz bir kartta (sadece SX1268 LoRa modulu takiliyken) boot sirasinda
// sonsuza kadar bloke olan bir I2C beklemesi (Wire/u8g2.begin()) yasanmaz.
extern bool loraOledMissing;
extern unsigned long packetDisplayUntil;
extern String lastOledPacketStr;
extern String lastOledPacketSource;

// AFSK RX -> paylasilan OLED bildirim koprusu (bkz. globals.cpp tanimindaki not).
extern std::atomic<bool> afskRxDisplayPending;
extern char afskRxDisplayBuf[220];

// Web "Paket Alma PEAK Ayar" karti -> paylasilan OLED bildirim koprusu (bkz. globals.cpp
// tanimindaki not). triggerPeakAdjustOverlay() tanimi Lora_display_ui.cpp'de.
extern std::atomic<bool> afskPeakAdjustRequested;
void triggerPeakAdjustOverlay();

// Web "yeniden baslat" komutu -> paylasilan OLED bildirim koprusu (bkz. globals.cpp
// tanimindaki not). loraShowRebootingScreen() tanimi Lora_display_ui.cpp'de.
extern std::atomic<bool> rebootDisplayRequested;
void loraShowRebootingScreen();

// Web "LoRa Test Paketi Gonder" dugmesi -> loraTask kopru ucgeni (bkz. globals.cpp'deki
// detayli not). loraTestTxRequested: web tarafindan set edilir, loraLoop() gorup
// sendLoraTestPacket()'i cagirir. loraTestTxBusy: istek islenene kadar true kalir, web
// handler'i butona art arda tiklanmasina karsi bunu kontrol eder. loraTestTxResult:
// 0=henuz yok, 1=basarili, -1=basarisiz.
extern std::atomic<bool> loraTestTxRequested;
extern std::atomic<bool> loraTestTxBusy;
extern std::atomic<int8_t> loraTestTxResult;

// AFSK OTA yukleme durumu (bkz. globals.cpp tanimindaki not) - loraTask bu bayragi
// gorunce OTA suresince kendi agir periyodik islerini duraklatir.
extern volatile bool ota_in_progress;
extern uint32_t otaStartMillis;

/* ---- LoRa pin tanimlari ---- */
#define Lora_Tx_Pin 42  //ok
#define Lora_Rx_Pin 14  //ok
#define Lora_SCK     9  //ok
#define Lora_MISO    6  //ok
#define Lora_MOSI    8  //ok
#define Lora_CS     11  //ok
#define Lora_DIO1   10  //ok
#define Lora_BUSY   12  //ok
#define Lora_RESET  13  //ok

/* Batarya Voltaj Olcumu (Telemetri) */
#define VBAT_ADC_PIN 1

/* Ekran Secimi (config.h ile uyumlu olmasi icin kopyasi) */
#define DISPLAY_NONE     0
#define DISPLAY_OLED     1
#define DISPLAY_NEXTION  2
#define DISPLAY_OLED_096 3  // 0.96" SSD1306 (1 = 1.3" SH1106/SH1106G)

extern int display_type;

/* ---- Paylasilan global degiskenler (tanimlari globals.cpp'de) ---- */
extern const char* ota_ssid;
extern const char* ota_password;
// NOT (birlesik sketch): Artik ayri bir port 8080 sunucusu yok. Bu, Afsk_web_dashboard.cpp'de
// TANIMLANAN "WebServer server(80);" nesnesinin AYNISI - hem AFSK hem LoRa dashboard'u tek
// bir WebServer'i (port 80) paylasiyor. LoRa kendi rotalarini "/lora" onekiyle bu sunucuya
// kaydediyor (bkz. Lora_web_dashboard.cpp setupDashboard()). WebServer.h zaten yukarida
// include edildigi icin bu extern bildirim tek basina yeterli.
extern WebServer server;

extern const float VBAT_DIVIDER_RATIO;

extern SPIClass spi;
extern SX1268 Lora_Module;
extern int state;
extern volatile bool receivedFlag;
extern volatile bool transmitting;

extern unsigned long lastIGateSend;
extern int loraRxCount;
extern int loraTxCount;
extern int loraDigipeatCount;
extern int aprsIsCount;
extern int connCount;
extern char lastLoRaPacket[256];
extern char lastIsMsgInfo[80];
extern float lastRssi;
extern float lastSnr;

extern uint16_t igateTxMinute;
extern uint32_t lastIGateTxMillis;
extern unsigned long restartStartMillis;
extern unsigned long lastStatusLog;
extern const unsigned long STATUS_LOG_INTERVAL;

extern bool statusScheduled;
extern bool otaModeActive;
// LoRa alt sisteminin acik/kapali durumu (bkz. AFSK_LORA_ENABLED_EEPROM_ADDR yukarida) -
// loraSetup() baslarken EEPROM'dan okunur, loraLoop() boyunca kontrol edilir.
extern bool lora_enabled;
/* OTA modunda son upload aktivitesi (baslangic + her yazilan chunk) - upload
 * yarida takilirsa (baglanti kopmasi vb.) cihaz sonsuza kadar OTA modunda
 * kilitli kalmasin diye kullanilir, bkz. OTA_STUCK_TIMEOUT_MS (.ino). */
extern uint32_t otaLastActivityMillis;
extern uint32_t statusScheduleMillis;
extern const uint32_t STATUS_DELAY_MS;

// LoRa'nin RF'ten kendini "hazirim" diye bildiren ilk konum beacon'i, sistem acildiktan
// sonra bu sure dolmadan gonderilmez (bkz. aprs_igate.cpp sendIGatePosition()/handleIGateTx())
// - pil ile calisirken OLED/Nextion guc anahtarlarinin (AFSK tarafindaki DISPLAY_POWER_STAGGER_MS)
// ve AFSK'nin kendi RF beacon'inin (AFSK_FIRST_BEACON_DELAY_MS) akim cekisiyle CAKISMAMASI
// icin AYNI guvenlik mantigi burada da uygulanir. SADECE RF'i geciktirir - APRS-IS'e giden
// konum, WiFi/APRS-IS baglanti prosedurunun normal bir parcasi olarak bundan BAGIMSIZ,
// sistem acilir acilmaz gider.
extern const uint32_t LORA_FIRST_RF_BEACON_DELAY_MS;

extern uint32_t restartIntervalMs;

extern WiFiClient aprsClient;

// LoRa'nin KENDI APRS-IS baglantisinin login dogrulama durumu - AFSK'nin aprsVerified'i
// ile AYNI amac (bkz. Afsk_globals.h). aprsClient.connected() SADECE TCP soketinin acik
// oldugunu gosterir, sunucunun "logresp ... verified" yanitini GERCEKTEN onaylayip
// onaylamadigini (yanlis passcode, henuz yanit gelmedi vb.) YANSITMAZ - bu bayrak o
// bosluguu kapatir. connectAprsIs() (network.cpp) icinde guncellenir.
extern bool loraAprsVerified;

/* APRS-IS son veri alinan zaman / keepalive - network.cpp ve aprs_igate.cpp arasinda paylasilir */
extern unsigned long lastAprsDataMs;
extern unsigned long lastAprsKeepalive;
extern const unsigned long APRS_KEEPALIVE_INTERVAL;

/* ---- Gercek Task Watchdog (globals.cpp) ----
 * Onceki no-op stublar hicbir sey yapmiyordu; bloklayici WiFi/APRS-IS baglanti
 * bekleme dongulerinde (network.cpp, .ino setup) ESP32'nin kendi idle-task WDT'si
 * disinda hicbir koruma yoktu. Simdi gercek esp_task_wdt kullaniliyor. */
void initWatchdog();
void initWatchdogSystem(); // TWDT kurulumu (BIR KEZ, tum gorevler olusturulmadan ONCE)
void addThisTaskToWatchdog(const char* taskName); // cagiran gorevi TWDT'ye kaydeder
void feedWatchdog();

/* ---- config_store.cpp ---- */
void loraEepromReadStringSafe(uint16_t addr, char* buffer, uint8_t maxLen);
bool loraEepromWriteStringSafe(uint16_t addr, const char* str, uint8_t maxLen);
uint8_t readWifiMode();
uint8_t readOpMode();
bool isCallsignBlacklisted(const char* callsign);
uint32_t readIGatePeriodMinutes();
uint32_t readEepromUInt(int addr);
void clearEEPROM();
void printSETTIGATEfromEEPROM();

/* ---- network.cpp ---- */
bool connectWiFi();
bool connectAprsIs();
void checkWiFiReconnect();
void checkWiFiAndInternetAndAPRS();
void networkSupervisor();

/* ---- lora_radio.cpp ---- */
void SX1268_LoRa_Setup();
bool sendMessage(String &msg);
void IRAM_ATTR onReceive();

/* ---- aprs_igate.cpp ---- */
void sendIGatePosition();
void sendIGateStatus();
void loraSendTelemetryDefinitions();
void sendTelemetry();
String addIGateToPacket(const ParsedAPRS& p);
void tryForwardIsMessage(const String& aprsLine);
void processLoRaPacket();
// Web arayuzunden ("LoRa Test Paketi Gonder" dugmesi) tetiklenir, SADECE loraLoop()
// icinden (loraTestTxRequested bayragi uzerinden) cagrilmalidir - bkz. globals.cpp'deki
// loraTestTxRequested notu. Callsign gecersizse (uzunluk<3) false doner, sendMessage()
// hic cagrilmaz.
bool sendLoraTestPacket();
bool tryDigipeat(const String& packet, String& outNewHeader);
void handleIGateTx();

// Paylasilan RX LED blink tetikleyicisi (GPIO38, bkz. Afsk_globals.h/config.h) - LoRa
// paketi alindiginda da AFSK ile AYNI kisa-kisa blink mekanizmasi kullanilir.
void triggerRxLedBlink();

/* ---- web_dashboard.cpp ---- */
String dashboardCSS();
String loraNavBar(const char* active);
String loraConfigSubNav(const char* active);
String configHead(const char* activeTab, const char* title);
String configFoot();
String loraHtmlAttrEscape(String s);
String selOpt(const String& value, const String& label, const String& current);
void setupDashboard();
void handleDashboardRoot();
void handleApiStats();
void handleApiPackets();
void handleApiTestTx();
void handleApiTestTxStatus();
void handleConfigRedirect();
void handleConfigIstasyonGet();
void handleConfigLoraGet();
void handleConfigAprsisGet();
void handleConfigOpModeGet();
void handleConfigWifiGet();
void handleConfigStationPost();
void handleConfigBlacklistPost();
void handleConfigLoraPost();
void handleConfigAprsisPost();
void handleConfigWifiPost();
void handleConfigWifiModePost();
void handleConfigStaticIpPost();
void handleConfigOpModePost();
void handleRestartPost();
void handleFirmwareUpdateGet();
void handleFirmwareUpdatePost();
void handleFirmwareUpload();

/* ---- oled.cpp ---- */
void setupOled();
void updateOledDashboard();
// OLED'de "Yazilim Yukleniyor" ekranini gosterir - .bin yuklemesi (Lora_web_dashboard.cpp:
// handleFirmwareUpload()) basladiginda DOGRUDAN cagrilir (ayrica ota_in_progress izlendigi
// surece updateOledDashboard() icinden de cagrilabilir).
void loraShowOtaUploadingScreen();
void drawSentMessageOled();
// Paylasilan OLED'de kisa sureli "... PAKET ALINDI" bildirimi gosterir (LoRa ve AFSK
// RX'i icin ortak) ve "Son Paket" rotasyon sayfasinin (lastOledPacketStr) da bu paketi
// yansitmasini saglar. modeLabel orn. "LoRa" veya "AFSK".
void triggerRxPacketFlash(const char* modeLabel, const String& packetStr);
// LoRa'nin kendi APRS-IS baglanti denemesi sonuclandiktan hemen sonra (loraSetup()
// icinden) cagirilir - acilis ekranini, artik bilinen gercek LoRa durumuyla
// yeniden cizer (bkz. Lora_display_ui.cpp'deki detayli not).
void loraShowSplashConnectionResult(bool loraOk);

/* ---- ota.cpp ---- */
void startOTAMode();
void setupOTAServer();

/* ---- Lora_main.cpp (eskiden ana .ino'ydu; artik AFSK projesinin setup()'inden
 * cagirilan bagimsiz bir modul, bkz. Lora_main.cpp basindaki aciklama) ---- */
float readBatteryVoltage();

// Lora_display_ui.cpp'de tanimli: pusula hesaplari (Haversine mesafe + ilk-yon
// bearing) ve EEPROM'daki kendi konumumuzu float'a cevirme - hem OLED pusula
// sayfasi hem de web pusula karti (/lora/api/compass, Lora_web_dashboard.cpp) kullanir.
float loraAprsDistanceKm(float lat1, float lon1, float lat2, float lon2);
float loraAprsBearingDeg(float lat1, float lon1, float lat2, float lon2);
float getEepromCoord(uint16_t addr, uint8_t len, bool isLon);
String loraGetUptimeString();
void loraSetup();          // eskiden setup() - AFSK ana .ino'nun setup()'inin sonunda cagirilir
void loraLoop();           // eskiden loop() - dogrudan cagrilmaz, loraTask icinden donguyle cagrilir
void startLoraTask();      // loraTask'i (Core0, prio 2) olusturup baslatir

#endif // GLOBALS_H
