#include "display_ui.h"
#include <math.h>
#include <Wire.h>
#include <U8g2lib.h>   // OLED icin: Arduino IDE Kutuphane Yoneticisi'nden "U8g2" (oliver) kurulmali
#include "Afsk_aprs_icons.h" // APRS sembol bitmap tablolari (16x16, nakhonthai/ESP32APRS_Audio kaynakli)

// --- OLED EKRAN (1.3" ve 0.96", I2C) ---
// 1.3" icin SH1106, 0.96" icin SSD1306 surucusu kullanilir.
// Nesne initDisplayHardware() icinde dinamik olarak olusturulur - boylece
// yalnizca secilen ekranin ~1.2KB frame buffer'i bellek tuketir.
// NOT: "#define u8g2" KULLANILMAMALI! U8G2 sinifinin dahili "u8g2_t u8g2" uye degiskeniyle
// catisir ve ESP32'yi surekli restart dongusune sokar.
U8G2 *oled = nullptr;

// --- NEXTION EKRAN (UART - GPIO18=RX, GPIO21=TX) ---
// Nextion HMI tasarimi henuz hazir degil - bu sadece iskelet. HMI proje dosyasi
// hazirlaninca updateNextion() icine gercek component (t0.txt=... gibi) komutlari yazilacak.
HardwareSerial nextionSerial(2); // UART2

// ============================================================
// OLED EKRAN (1.3" ve 0.96", I2C - GPIO8=SCL, GPIO9=SDA)
// Butonsuz, coklu sayfa: OLED_PAGE_MS surede bir otomatik sayfa degistirir.
// ============================================================
uint8_t oledPage = 0;

// Asagida tanimli (bkz. drawAprsSymbolIcon) - drawOledPageStatus'tan da kullanilabilmesi icin ileri bildirim
void drawAprsSymbolIcon(int x, int y, char table, char code);

// Alt bilgi satiri: hangi sayfada oldugumuzu gosteren nokta gostergesi
void drawOledPageDots() {
    for (uint8_t i = 0; i < OLED_PAGE_COUNT; i++) {
        int x = 128 - (OLED_PAGE_COUNT - i) * 8;
        if (i == oledPage) oled->drawDisc(x, 59, 2);
        else oled->drawCircle(x, 59, 2);
    }
}

void drawOledHeader(const char* title) {
    oled->setFont(u8g2_font_7x13B_tr);
    oled->drawStr(0, 12, title);
    oled->drawHLine(0, 15, 128);
    oled->setFont(u8g2_font_6x10_tr);
}

// Sayfa 0: Callsign + baglanti durumu
void drawOledPageStatus() {
    bool wok = (WiFi.status() == WL_CONNECTED);
    drawOledHeader(aprs_callsign.c_str());
    // Cagri isaretinin sag tarafina APRS Digipeater sembolu ("/#")
    drawAprsSymbolIcon(110, 0, '/', '#');
    String l1 = wok ? (WiFi.localIP().toString() + " " + String(WiFi.RSSI()) + "dB") : "WiFi:YOK";
    oled->drawStr(0, 28, l1.c_str());
    String l2 = "IS:" + String(!isConnectedToAPRS ? "Kopuk" : (aprsVerified ? "Bagli" : "Bagli!")) +
                "  GPS:" + String(gps_valid ? "Fix" : "Yok");
    oled->drawStr(0, 40, l2.c_str());
    String l3 = String(op_mode == 0 ? "Sadece iGate" : (op_mode == 1 ? "Sadece Digi" : "iGate+Digi"));
    oled->drawStr(0, 52, l3.c_str());
}

// Sayfa 1: Paket sayaclari + uptime
void drawOledPageCounters() {
    drawOledHeader("Sayaclar");
    oled->drawStr(0, 28, ("RX: " + String(rxCount)).c_str());
    oled->drawStr(0, 40, ("TX: " + String(txCount) + "  DG: " + String(digipeatCount)).c_str());
    oled->drawStr(0, 52, ("Uptime: " + getUptimeString()).c_str());
}

// Sayfa 2: Son alinan paket
void drawOledPageLastPacket() {
    drawOledHeader("Son Paket");
    if (rx_history_count == 0) {
        oled->drawStr(0, 32, "Henuz paket yok");
    } else {
        uint8_t lastIdx = (rx_history_index + HISTORY_SIZE - 1) % HISTORY_SIZE;
        oled->drawStr(0, 28, rx_history[lastIdx].timeStr);
        // 128px genislige sigmasi icin veriyi kirp (yaklasik 21 karakter/satir)
        String d1 = String(rx_history[lastIdx].data).substring(0, 21);
        String d2 = String(rx_history[lastIdx].data).substring(21, 42);
        oled->drawStr(0, 40, d1.c_str());
        oled->drawStr(0, 52, d2.c_str());
    }
}

// APRS sembollerini OLED'de gercek APRS ikon bitmaplariyla cizer (nakhonthai/ESP32APRS_Audio
// projesinden alinan 16x16 Icon_TableA/B - bkz. aprs_icons.h). table=='/' icin Icon_TableA,
// table=='\\' icin Icon_TableB kullanilir. Kod, tablodaki ilk sembolun ASCII kodu olan
// 0x21'e gore indekslenir. Tanimsiz/araligi asan kodlarda eski metin (tablo+kod) gosterimine
// geri doner. Format "Y-bitmap": ilk 16 bayt sutunlarin ust 8 satirini (bit0=en ust piksel),
// sonraki 16 bayt alt 8 satirini tutar - Adafruit_GFX drawYBitmap ile ayni duzen, burada u8g2
// ile uyumlu olmasi icin piksel piksel drawPixel'e cevriliyor.
void drawAprsSymbolIcon(int x, int y, char table, char code) {
    if (code < 0x21 || code > 0x80) {
        char buf[3] = { table, code, '\0' };
        oled->drawStr(x, y + 8, buf);
        return;
    }
    uint8_t idx = code - 0x21;
    const uint8_t* bmp = (table == '\\') ? Icon_TableB[idx] : Icon_TableA[idx];
    for (uint8_t c = 0; c < 16; c++) {
        uint8_t top = bmp[c];
        uint8_t bot = bmp[16 + c];
        for (uint8_t r = 0; r < 8; r++) {
            if (top & (1 << r)) oled->drawPixel(x + c, y + r);
        }
        for (uint8_t r = 0; r < 8; r++) {
            if (bot & (1 << r)) oled->drawPixel(x + c, y + 8 + r);
        }
    }
}

// Sayfa 4: Pusula - en son konumu bilinen istasyona mesafe/yon
// Sol: dairesel pusula (mesafe altta), Sag: mesaj metni. Ust: cagri isareti + sembol karakterleri.
void drawOledPageCompass() {
    // En yeniden en eskiye dogru, konum bilgisi olan ilk gecmis kaydini bul
    int foundIdx = -1;
    for (uint8_t i = 0; i < rx_history_count; i++) {
        uint8_t idx = (rx_history_index + HISTORY_SIZE - 1 - i) % HISTORY_SIZE;
        if (rx_history[idx].hasPos) { foundIdx = idx; break; }
    }
    if (foundIdx < 0) {
        drawOledHeader("Pusula");
        oled->drawStr(0, 32, "Konum verisi yok");
        return;
    }

    float ownLat, ownLon;
    if (!getOwnPositionDeg(ownLat, ownLon)) {
        drawOledHeader("Pusula");
        oled->drawStr(0, 32, "Kendi konumumuz yok");
        return;
    }

    // Ust satir: cagri isareti (baslik) + sag ust kosede APRS sembol ikonu
    drawOledHeader(rx_history[foundIdx].callsign);
    drawAprsSymbolIcon(112, 1, rx_history[foundIdx].symTable, rx_history[foundIdx].symCode);

    float dist = aprsDistanceKm(ownLat, ownLon, rx_history[foundIdx].lat, rx_history[foundIdx].lon);
    float brng = aprsBearingDeg(ownLat, ownLon, rx_history[foundIdx].lat, rx_history[foundIdx].lon);

    // Sol: kucuk dairesel pusula, ekranin solunda
    int cx = 20, cy = 40, r = 18;
    oled->drawCircle(cx, cy, r);
    oled->drawStr(cx - 3, 22, "N"); // Kuzey isareti
    // Ana yonler (K/D/G/B) icin daire kenarindan ice dogru kucuk tik cizgileri
    for (int a = 0; a < 360; a += 90) {
        double tRad = a * PI / 180.0;
        double sx = sin(tRad), sy = -cos(tRad);
        int ox = cx + (int)(r * sx), oy = cy + (int)(r * sy);
        int ix = cx + (int)((r - 4) * sx), iy = cy + (int)((r - 4) * sy);
        oled->drawLine(ox, oy, ix, iy);
    }
    double rad = brng * PI / 180.0;
    int ex = cx + (int)(r * sin(rad));
    int ey = cy - (int)(r * cos(rad));
    // Ok (ucgen): merkezde genis taban, daire kenarinda dar uc - yon cizgisinden daha belirgin
    double perpX = cos(rad), perpY = sin(rad); // yon vektorune dik birim vektor
    int baseW = 4; // taban yari genisligi (px)
    int bx1 = cx + (int)(perpX * baseW);
    int by1 = cy + (int)(perpY * baseW);
    int bx2 = cx - (int)(perpX * baseW);
    int by2 = cy - (int)(perpY * baseW);
    oled->drawTriangle(bx1, by1, bx2, by2, ex, ey);
    oled->drawDisc(cx, cy, 2);

    // Mesafe, pusulanin hemen altinda
    char distBuf[12];
    if (dist < 10) snprintf(distBuf, sizeof(distBuf), "%.1fkm", dist);
    else snprintf(distBuf, sizeof(distBuf), "%.0fkm", dist);
    oled->setFont(u8g2_font_5x7_tr);
    oled->drawStr(cx - (int)(strlen(distBuf) * 5) / 2, 63, distBuf);
    oled->setFont(u8g2_font_6x10_tr);

    // Sag: mesaj/yorum metni, pusulanin hemen yaninda (yaklasik 12 karakter/satir, 4 satir)
    String cmt = String(rx_history[foundIdx].comment);
    int x2 = 44;
    for (uint8_t line = 0; line < 4 && cmt.length() > 0; line++) {
        size_t segLen = (cmt.length() < 12) ? cmt.length() : 12;
        String seg = cmt.substring(0, segLen);
        oled->drawStr(x2, 28 + line * 11, seg.c_str());
        cmt = cmt.substring(segLen);
    }
}

void updateOLED() {
    // Modem aktif olarak paket cozuyorsa (inaframe=1) ekran guncellemesini ertele:
    // I2C sendBuffer() ~20-25ms boyunca bus'i mesgul tutar, bu surede ADC1 paylasmali
    // GPIO matrisinde gecikme/hata olusabilir ve AFSK bit senkronu bozulabilir.
    if (inaframe) return;

    oled->clearBuffer();
    switch (oledPage) {
        case 0: drawOledPageStatus(); break;
        case 1: drawOledPageCounters(); break;
        case 2: drawOledPageLastPacket(); break;
        case 3: drawOledPageCompass(); break;
    }
    drawOledPageDots();
    oled->sendBuffer();
}

// ============================================================
// NEXTION EKRAN (UART - GPIO18=RX, GPIO21=TX)
// ============================================================
// Nextion HMI dosyasi henuz hazirlanmadi. Bu fonksiyon simdilik bos - HMI proje
// tamamlandiginda buraya gercek component guncelleme komutlari (orn:
// nextionSerial.print("t0.txt=\"" + aprs_callsign + "\""); nextionSendEnd();) eklenecek.
void nextionSendEnd() {
    // Nextion protokolu her komuttan sonra 3 adet 0xFF bayti ister.
    nextionSerial.write(0xFF); nextionSerial.write(0xFF); nextionSerial.write(0xFF);
}

void updateNextion() {
    // TODO: HMI tasarimi hazir olunca doldurulacak.
}

// Acilis (splash) ekrani: cerceveli baslik + istasyon cagri isareti + firmware versiyonu.
// Referans: nakhonthai ESP32APRS_Audio'nun OLED acilis ekrani (baslik + versiyon + "2 Sec").
// Baslik iki yaninda (uydu solda, araba sagda) drawAprsSymbolIcon() ile gercek APRS bitmap
// ikonlari kullanilir - bkz. aprs_icons.h (nakhonthai/ESP32APRS_Audio Icon_TableA/B).
void drawOledSplashScreen() {
    oled->clearBuffer();
    oled->drawFrame(0, 0, 128, 64);
    oled->drawHLine(2, 24, 124);

    drawAprsSymbolIcon(4, 3, '\\', 'S');   // Uydu (alternatif tablo, "\S")
    drawAprsSymbolIcon(108, 3, '/', '>');  // Araba (primer tablo, "/>")

    oled->setFont(u8g2_font_7x13B_tr);
    int titleW = oled->getStrWidth("APRS I-GATE");
    oled->drawStr((128 - titleW) / 2, 16, "APRS I-GATE");

    oled->setFont(u8g2_font_6x10_tr);
    String call = aprs_callsign.length() > 0 ? aprs_callsign : String("(cagri isareti yok)");
    int callW = oled->getStrWidth(call.c_str());
    oled->drawStr((128 - callW) / 2, 38, call.c_str());

    String fw = "FW v" FIRMWARE_VERSION;
    int fwW = oled->getStrWidth(fw.c_str());
    oled->drawStr((128 - fwW) / 2, 50, fw.c_str());

    int loadW = oled->getStrWidth("Baslatiliyor...");
    oled->drawStr((128 - loadW) / 2, 60, "Baslatiliyor...");

    oled->sendBuffer();
}

// setup() icinde cagrilir: secilen ekrana gore ilgili donanimi baslatir (yalnizca
// secilen ekran init edilir). OLED nesnesi burada dinamik olarak olusturulur -
// boylece kullanilmayan surucu bellekte yer kaplamaz (~1.2KB frame buffer tasarrufu).
void initDisplayHardware() {
    if (display_type == DISPLAY_OLED || display_type == DISPLAY_OLED_096) {
        // Sadece secilen ekranin U8G2 nesnesini olustur (diger hic olusturulmaz)
        if (display_type == DISPLAY_OLED_096) {
            oled = new U8G2_SSD1306_128X64_NONAME_F_HW_I2C(U8G2_R0, /* reset=*/ U8X8_PIN_NONE);
        } else {
            oled = new U8G2_SH1106_128X64_NONAME_F_HW_I2C(U8G2_R0, /* reset=*/ U8X8_PIN_NONE);
        }
        // OLED Ekran (I2C): SCL=GPIO8, SDA=GPIO9
        Wire.begin(OLED_SDA_PIN, OLED_SCL_PIN);
        Wire.setClock(400000); // I2C Fast Mode (varsayilan 100kHz yerine) - ekran guncellemesinin
                                // blokladigi sureyi kisaltarak modemTask/web ile rekabeti azaltir
        oled->begin();
        drawOledSplashScreen();
        delay(2000); // Acilis ekranini sabit sure goster (referans: "2 Sec"), sonra normal sayfalara gecilir
    } else if (display_type == DISPLAY_NEXTION) {
        // Nextion Ekran (UART2): RX=GPIO18, TX=GPIO21
        nextionSerial.begin(NEXTION_BAUD, SERIAL_8N1, NEXTION_RX_PIN, NEXTION_TX_PIN);
    }
}

// Ekran gorevi: Core 0'a sabitlenmis, modemTask'tan (Core 1) tamamen bagimsiz.
// Boylece I2C (OLED) / UART (Nextion) transferleri modemTask tarafindan asla
// yarida kesilmez - onceden loop() icinde calisirken Core1 rekabeti ekran
// gecislerinin "karismasina" (yarim yazilmis GRAM) sebep oluyordu.
void displayTask(void *pvParameters) {
    uint32_t lastOledUpdate = 0;
    uint32_t lastOledPageChange = 0;
    uint32_t lastNextionUpdate = 0;
    while (1) {
        if (display_type == DISPLAY_OLED || display_type == DISPLAY_OLED_096) {
            // --- DEPREM ALARMI OVERRIDE ---
            if (eq_alarm_time > 0 && millis() - eq_alarm_time < 30000) {
                if (!inaframe) { // I2C mesguliyeti senkronu bozmasin
                    oled->clearBuffer();
                    if ((millis() / 500) % 2 == 0) { // Yari saniyede bir yanip sonme
                        oled->setFont(u8g2_font_7x13B_tr);
                        oled->drawStr(10, 20, "! DEPREM !");
                        oled->setFont(u8g2_font_6x10_tr);
                        oled->drawStr(5, 40, eq_alarm_text.c_str());
                        oled->drawStr(10, 60, "ACIL DURUM ALARMI");
                    }
                    oled->sendBuffer();
                }
                vTaskDelay(pdMS_TO_TICKS(100)); // Hizli guncelleme (yanip sonme icin)
                continue; // Normal ekran guncellemesini atla
            }

            if (millis() - lastOledPageChange > OLED_PAGE_MS) {
                lastOledPageChange = millis();
                oledPage = (oledPage + 1) % OLED_PAGE_COUNT;
            }
            if (millis() - lastOledUpdate > OLED_UPDATE_MS) {
                lastOledUpdate = millis();
                updateOLED();
            }
        } else if (display_type == DISPLAY_NEXTION) {
            if (millis() - lastNextionUpdate > NEXTION_UPDATE_MS) {
                lastNextionUpdate = millis();
                updateNextion();
            }
        }
        vTaskDelay(pdMS_TO_TICKS(50)); // Gereksiz CPU tuketimini onle
    }
}
