#include "display_ui.h"
#include <math.h>

// --- NEXTION EKRAN (UART - GPIO18=RX, GPIO21=TX) ---
// Nextion 3.2" (400x240) ekran icin tam implementasyon.
// HMI tarafinda olusturulmasi gereken component'ler icin asagidaki
// updateNextionPageX() fonksiyonlarindaki aciklamalara bakin.
//
// NOT: AFSK'nin eskiden burada bulunan kendi bagimsiz OLED surucusu TAMAMEN
// KALDIRILDI. Fiziksel olarak TEK bir OLED var ve onu artik SADECE LoRa'nin
// paylasilan surucusu (Lora_display_ui.cpp / u8g2) yonetiyor.
HardwareSerial nextionSerial(2); // UART2

// ============================================================
// LORA ALT SISTEMI DEGISKENLERI (dar/narrow extern)
// ============================================================
// Lora_globals.h INCLUDE EDILEMIYOR (EEPROM makro cakismasi), ihtiyac
// duyulan birkac degisken icin dar extern bildirimler kullaniliyor.
// Bunlar globals.cpp / Lora_main.cpp'deki gercek sembollere baglanir.
extern int loraRxCount;
extern int loraTxCount;
extern int loraDigipeatCount;
extern int aprsIsCount;
extern float lastRssi;
extern float lastSnr;
extern char lastLoRaPacket[256];
extern WiFiClient aprsClient;      // LoRa'nin kendi APRS-IS TCP istemcisi
extern bool lora_enabled;
extern volatile bool receivedFlag;

// ============================================================
// NEXTION YARDIMCI FONKSIYONLARI
// ============================================================
// Nextion protokolu her komuttan sonra 3 adet 0xFF bayti ister.
void nextionSendEnd() {
    nextionSerial.write(0xFF);
    nextionSerial.write(0xFF);
    nextionSerial.write(0xFF);
}

// Nextion text component'ine deger gonder: t0.txt="metin"
void nextionSetText(const char* component, const String& value) {
    nextionSerial.print(component);
    nextionSerial.print(".txt=\"");
    nextionSerial.print(value);
    nextionSerial.print("\"");
    nextionSendEnd();
}

// Nextion numerik component'ine (progress bar / number) deger gonder: j0.val=50
void nextionSetValue(const char* component, int value) {
    nextionSerial.print(component);
    nextionSerial.print(".val=");
    nextionSerial.print(value);
    nextionSendEnd();
}

// Nextion renk degistir: t0.pco=RED (565 RGB formatinda)
void nextionSetColor(const char* component, const char* attr, uint16_t color) {
    nextionSerial.print(component);
    nextionSerial.print(".");
    nextionSerial.print(attr);
    nextionSerial.print("=");
    nextionSerial.print(color);
    nextionSendEnd();
}

// Nextion sayfa degistir: page 0
void nextionSetPage(uint8_t pageNum) {
    nextionSerial.print("page ");
    nextionSerial.print(pageNum);
    nextionSendEnd();
}

// Nextion 565-RGB renk kodlari (Nextion editorde de ayni degerler)
#define NX_RED      63488   // 0xF800
#define NX_GREEN    2016    // 0x07E0
#define NX_YELLOW   65504   // 0xFFE0
#define NX_WHITE    65535   // 0xFFFF
#define NX_CYAN     2047    // 0x07FF
#define NX_ORANGE   64512   // 0xFC00
#define NX_GRAY     33840   // 0x8430

// ============================================================
// SAYFA YAPISINI (4 sayfa, otomatik rotasyon)
// ============================================================
// page0: AFSK Durumu (callsign, WiFi, APRS-IS, mod, sinyal seviyesi)
// page1: LoRa Durumu (callsign, WiFi, APRS-IS, RSSI/SNR, son paket)
// page2: Sayaclar & Istatistikler (AFSK RX/TX/CRC + LoRa RX/TX/DG/IS + uptime)
// page3: Son Paket (tam TNC2 metin, zaman, kaynak)
//
// DEPREM ALARMI: Herhangi bir sayfadayken eq_alarm_time aktifse (30sn icinde)
// tum sayfalar gecici olarak alarm moduna gecer.

static uint8_t  nextionPage = 0;
static const uint8_t NEXTION_PAGE_COUNT = 4;
static const uint32_t NEXTION_PAGE_ROTATE_MS = 5000; // Her sayfa 5 saniye
static uint32_t lastNextionPageChange = 0;
static bool     nextionEqAlarmShown = false; // Alarm gecisinde sayfa degisti mi

// ============================================================
// SAYFA 0: AFSK DURUMU
// ============================================================
// HMI Component'ler (page0):
//   t0  - Baslik   (orn. "AFSK I-Gate")
//   t1  - Callsign (orn. "TA5LVC-10")
//   t2  - WiFi durumu
//   t3  - APRS-IS durumu
//   t4  - Calisma modu
//   t5  - Sinyal seviyesi (metin)
//   t6  - GPS durumu
//   t7  - Uptime
//   j0  - Sinyal progress bar (0-100)
void updateNextionPage0() {
    nextionSetText("t0", "AFSK I-Gate");

    nextionSetText("t1", aprs_callsign);

    // WiFi durumu
    if (WiFi.status() == WL_CONNECTED) {
        int rssi = WiFi.RSSI();
        nextionSetText("t2", "WiFi: " + String(rssi) + " dBm");
        nextionSetColor("t2", "pco", (rssi > -60) ? NX_GREEN : (rssi > -75) ? NX_YELLOW : NX_ORANGE);
    } else {
        nextionSetText("t2", "WiFi: Bagli degil");
        nextionSetColor("t2", "pco", NX_RED);
    }

    // APRS-IS durumu
    if (!afsk_enabled) {
        nextionSetText("t3", "APRS-IS: AFSK Pasif");
        nextionSetColor("t3", "pco", NX_GRAY);
    } else if (op_mode == 1) {
        nextionSetText("t3", "APRS-IS: Pasif (Digi Mod)");
        nextionSetColor("t3", "pco", NX_GRAY);
    } else if (!isConnectedToAPRS) {
        nextionSetText("t3", "APRS-IS: Kopuk");
        nextionSetColor("t3", "pco", NX_RED);
    } else if (aprsVerified) {
        nextionSetText("t3", "APRS-IS: Bagli (Dogrulandi)");
        nextionSetColor("t3", "pco", NX_GREEN);
    } else {
        nextionSetText("t3", "APRS-IS: Bagli (Dogrulanmadi)");
        nextionSetColor("t3", "pco", NX_YELLOW);
    }

    // Calisma modu
    String modeStr = (op_mode == 0) ? "Mod: I-Gate"
                   : (op_mode == 1) ? "Mod: Digipeater"
                   :                  "Mod: I-Gate + Digi";
    nextionSetText("t4", modeStr);

    // Sinyal seviyesi (canli VU metre)
    int peakPct = map(constrain(signalPeakLevel, 0, 128), 0, 128, 0, 100);
    nextionSetValue("j0", peakPct);
    nextionSetText("t5", "Sinyal: " + String(signalPeakLevel) + "/128");
    // Kirpilma uyarisi (120+ tehlikeli bolge)
    if (signalPeakLevel > 120) {
        nextionSetColor("j0", "pco", NX_RED);
    } else if (signalPeakLevel > 90) {
        nextionSetColor("j0", "pco", NX_YELLOW);
    } else {
        nextionSetColor("j0", "pco", NX_GREEN);
    }

    // GPS durumu
    nextionSetText("t6", gps_valid ? "GPS: Fix var" : "GPS: Fix yok");
    nextionSetColor("t6", "pco", gps_valid ? NX_GREEN : NX_GRAY);

    // Uptime
    nextionSetText("t7", "Uptime: " + getUptimeString());
}

// ============================================================
// SAYFA 1: LORA DURUMU
// ============================================================
// HMI Component'ler (page1):
//   t0  - Baslik   ("LoRa APRS")
//   t1  - LoRa durumu (Aktif/Pasif)
//   t2  - WiFi durumu
//   t3  - LoRa APRS-IS durumu
//   t4  - Son RSSI/SNR
//   t5  - Son LoRa paket (kirpilmis)
//   t6  - LoRa sayaclar ozet
//   t7  - Uptime
void updateNextionPage1() {
    nextionSetText("t0", "LoRa APRS");

    // LoRa aktif/pasif
    if (!lora_enabled) {
        nextionSetText("t1", "LoRa: Devre disi");
        nextionSetColor("t1", "pco", NX_RED);
    } else {
        nextionSetText("t1", "LoRa: Aktif");
        nextionSetColor("t1", "pco", NX_GREEN);
    }

    // WiFi (LoRa da ayni WiFi'yi kullaniyor)
    if (WiFi.status() == WL_CONNECTED) {
        nextionSetText("t2", "WiFi: " + WiFi.localIP().toString());
        nextionSetColor("t2", "pco", NX_GREEN);
    } else {
        nextionSetText("t2", "WiFi: Bagli degil");
        nextionSetColor("t2", "pco", NX_RED);
    }

    // LoRa APRS-IS durumu
    if (!lora_enabled) {
        nextionSetText("t3", "APRS-IS: LoRa pasif");
        nextionSetColor("t3", "pco", NX_GRAY);
    } else if (aprsClient.connected()) {
        nextionSetText("t3", "APRS-IS: Bagli");
        nextionSetColor("t3", "pco", NX_GREEN);
    } else {
        nextionSetText("t3", "APRS-IS: Kopuk");
        nextionSetColor("t3", "pco", NX_RED);
    }

    // Son LoRa paket RSSI/SNR
    if (lastRssi != 0 || lastSnr != 0) {
        char rssiSnr[40];
        snprintf(rssiSnr, sizeof(rssiSnr), "RSSI: %.0f dBm  SNR: %.1f dB", lastRssi, lastSnr);
        nextionSetText("t4", String(rssiSnr));
    } else {
        nextionSetText("t4", "RSSI/SNR: Henuz paket yok");
    }

    // Son LoRa paket (ilk 60 karakter)
    String lastPkt = String(lastLoRaPacket);
    if (lastPkt.length() > 60) lastPkt = lastPkt.substring(0, 60) + "...";
    if (lastPkt.length() == 0) lastPkt = "Henuz paket yok";
    nextionSetText("t5", lastPkt);

    // LoRa sayaclar ozet
    char cntBuf[50];
    snprintf(cntBuf, sizeof(cntBuf), "RX:%d TX:%d DG:%d IS:%d",
             loraRxCount, loraTxCount, loraDigipeatCount, aprsIsCount);
    nextionSetText("t6", String(cntBuf));

    // Uptime
    nextionSetText("t7", "Uptime: " + getUptimeString());
}

// ============================================================
// SAYFA 2: SAYACLAR & ISTATISTIKLER
// ============================================================
// HMI Component'ler (page2):
//   t0  - Baslik ("Sayaclar")
//   t1  - AFSK RX/TX
//   t2  - AFSK CRC Hata / Digipeat
//   t3  - AFSK Sync/Frame Abort
//   t4  - LoRa RX/TX
//   t5  - LoRa Digipeat / IS Gate
//   t6  - Uptime
//   t7  - Calisma suresi kalan
void updateNextionPage2() {
    nextionSetText("t0", "Sayaclar & Istatistikler");

    // AFSK sayaclar
    char buf[80];
    snprintf(buf, sizeof(buf), "AFSK RX: %lu   TX: %lu", (unsigned long)rxCount, (unsigned long)txCount);
    nextionSetText("t1", String(buf));

    snprintf(buf, sizeof(buf), "CRC Hata: %lu   Digipeat: %lu", (unsigned long)crcErrorCount, (unsigned long)digipeatCount);
    nextionSetText("t2", String(buf));

    snprintf(buf, sizeof(buf), "Sync Iptal: %lu   Frame Iptal: %lu", (unsigned long)syncAbortCount, (unsigned long)frameAbortCount);
    nextionSetText("t3", String(buf));

    // LoRa sayaclar
    snprintf(buf, sizeof(buf), "LoRa RX: %d   TX: %d", loraRxCount, loraTxCount);
    nextionSetText("t4", String(buf));

    snprintf(buf, sizeof(buf), "LoRa Digi: %d   IS Gate: %d", loraDigipeatCount, aprsIsCount);
    nextionSetText("t5", String(buf));

    // Uptime
    nextionSetText("t6", "Uptime: " + getUptimeString());

    // Kalan calisma suresi
    uint32_t nowMs = millis();
    uint32_t targetMs = (uint32_t)run_duration_hour * 3600000UL;
    if (nowMs < targetMs) {
        uint32_t remainSec = (targetMs - nowMs) / 1000;
        uint32_t rH = remainSec / 3600;
        uint32_t rM = (remainSec % 3600) / 60;
        snprintf(buf, sizeof(buf), "Restart'a kalan: %luh %lum", (unsigned long)rH, (unsigned long)rM);
    } else {
        snprintf(buf, sizeof(buf), "Restart bekleniyor...");
    }
    nextionSetText("t7", String(buf));
}

// ============================================================
// SAYFA 3: SON PAKETLER
// ============================================================
// HMI Component'ler (page3):
//   t0  - Baslik ("Son Paketler")
//   t1  - Son AFSK paket (zaman + kaynak + icerik)
//   t2  - Son AFSK paket devami
//   t3  - Son LoRa paket
//   t4  - Son LoRa paket devami
//   t5  - Paket durumu (status ikonu/metin)
//   t6  - (bos/yedek)
//   t7  - (bos/yedek)
void updateNextionPage3() {
    nextionSetText("t0", "Son Paketler");

    // Son AFSK paketi - rx_history[] ring buffer'indan en yeni olanini bul
    if (rx_history_count > 0) {
        uint8_t lastIdx = (rx_history_index + HISTORY_SIZE - 1) % HISTORY_SIZE;
        String afskPkt = String(rx_history[lastIdx].timeStr) + " " + String(rx_history[lastIdx].data);

        // Ilk 80 karakter t1'e, devami t2'ye
        if (afskPkt.length() > 80) {
            nextionSetText("t1", "AFSK: " + afskPkt.substring(0, 80));
            nextionSetText("t2", afskPkt.substring(80, min((int)afskPkt.length(), 160)));
        } else {
            nextionSetText("t1", "AFSK: " + afskPkt);
            nextionSetText("t2", "");
        }

        // Durum rengi
        uint8_t st = rx_history[lastIdx].status;
        if (st == PKT_STATUS_GATED) {
            nextionSetText("t5", "APRS-IS'e iletildi");
            nextionSetColor("t5", "pco", NX_GREEN);
        } else if (st == PKT_STATUS_CRC_ERROR) {
            nextionSetText("t5", "CRC Hatasi");
            nextionSetColor("t5", "pco", NX_RED);
        } else if (st == PKT_STATUS_LOCAL) {
            nextionSetText("t5", "Yerel (iletilmedi)");
            nextionSetColor("t5", "pco", NX_CYAN);
        } else if (st == PKT_STATUS_ECHO) {
            nextionSetText("t5", "Yanki (echo)");
            nextionSetColor("t5", "pco", NX_GRAY);
        } else {
            nextionSetText("t5", "Diger");
            nextionSetColor("t5", "pco", NX_WHITE);
        }
    } else {
        nextionSetText("t1", "AFSK: Henuz paket yok");
        nextionSetText("t2", "");
        nextionSetText("t5", "");
    }

    // Son LoRa paketi
    String loraPkt = String(lastLoRaPacket);
    if (loraPkt.length() > 0) {
        if (loraPkt.length() > 80) {
            nextionSetText("t3", "LoRa: " + loraPkt.substring(0, 80));
            nextionSetText("t4", loraPkt.substring(80, min((int)loraPkt.length(), 160)));
        } else {
            nextionSetText("t3", "LoRa: " + loraPkt);
            nextionSetText("t4", "");
        }
    } else {
        nextionSetText("t3", "LoRa: Henuz paket yok");
        nextionSetText("t4", "");
    }
}

// ============================================================
// DEPREM ALARMI SAYFASI (gecici override)
// ============================================================
// Herhangi bir sayfadayken eq_alarm_time aktifse (son 30 saniye) 
// ekranin tamamini alarm mesajiyla kaplar, sonra normal rotasyona doner.
// HMI'da page4 olarak bir alarm sayfasi olusturun:
//   t0 - "! DEPREM ALARMI !" (buyuk font, kirmizi)
//   t1 - Alarm metni (eq_alarm_text)
//   t2 - "ACIL DURUM" (yanip sonen - Nextion timer ile)
void updateNextionEqAlarm() {
    if (!nextionEqAlarmShown) {
        nextionSetPage(4);
        nextionEqAlarmShown = true;
    }
    nextionSetText("t0", "! DEPREM ALARMI !");
    nextionSetColor("t0", "pco", NX_RED);
    nextionSetText("t1", eq_alarm_text);
    nextionSetText("t2", "ACIL DURUM ALARMI");
}

// ============================================================
// ANA GUNCELLEME FONKSIYONU
// ============================================================
void updateNextion() {
    // DEPREM ALARMI KONTROLU (30 saniye boyunca tum sayfalarin onunde)
    if (eq_alarm_time > 0 && millis() - eq_alarm_time < 30000) {
        updateNextionEqAlarm();
        return; // Normal rotasyonu atla
    }

    // Alarm bittiyse normal sayfaya don
    if (nextionEqAlarmShown) {
        nextionEqAlarmShown = false;
        nextionSetPage(nextionPage);
    }

    // Otomatik sayfa rotasyonu
    if (millis() - lastNextionPageChange >= NEXTION_PAGE_ROTATE_MS) {
        nextionPage = (nextionPage + 1) % NEXTION_PAGE_COUNT;
        lastNextionPageChange = millis();
        nextionSetPage(nextionPage);
        delay(50); // Nextion'un sayfa degistirmesi icin kisa bekleme
    }

    // Aktif sayfayi guncelle
    switch (nextionPage) {
        case 0: updateNextionPage0(); break;
        case 1: updateNextionPage1(); break;
        case 2: updateNextionPage2(); break;
        case 3: updateNextionPage3(); break;
    }
}

// ============================================================
// DONANIM BASLATMA
// ============================================================
// setup() icinde cagrilir: SADECE Nextion (varsa) donanimini baslatir. OLED artik
// burada hic ele alinmiyor - paylasilan tek OLED'i LoRa'nin loraSetup()/setupOled()'i
// baslatiyor (bkz. Lora_main.cpp).
void initDisplayHardware() {
    if (display_type == DISPLAY_NEXTION) {
        // Nextion Ekran (UART2): RX=GPIO18, TX=GPIO21
        nextionSerial.begin(NEXTION_BAUD, SERIAL_8N1, NEXTION_RX_PIN, NEXTION_TX_PIN);
        delay(500); // Nextion'un boot etmesi icin bekle

        // Baslangicta ilk sayfaya git ve hosgeldin mesaji goster
        nextionSetPage(0);
        delay(100);
        nextionSetText("t0", "DUAL APRS I-Gate");
        nextionSetText("t1", aprs_callsign);
        nextionSetText("t2", "Baslatiliyor...");
        nextionSetText("t3", "");
        nextionSetText("t4", "");
        nextionSetText("t5", "");
        nextionSetText("t6", "");
        nextionSetText("t7", "FW: " + String(FIRMWARE_VERSION));

        Serial.println("[NEXTION] Ekran baslatildi (UART2, GPIO18/21, 9600baud)");
    }
}

// ============================================================
// EKRAN GOREVI (FreeRTOS task - Core 0)
// ============================================================
// Sadece Nextion icin var - OLED guncellemesi paylasilan surucude (loraTask/
// updateOledDashboard) yapiliyor.
void displayTask(void *pvParameters) {
    uint32_t lastNextionUpdate = 0;
    while (1) {
        if (display_type == DISPLAY_NEXTION) {
            if (millis() - lastNextionUpdate > NEXTION_UPDATE_MS) {
                lastNextionUpdate = millis();
                updateNextion();
            }
        }
        vTaskDelay(pdMS_TO_TICKS(50)); // Gereksiz CPU tuketimini onle
    }
}
