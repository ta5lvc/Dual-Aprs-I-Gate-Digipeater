#include "Lora_globals.h"
#include "Lora_aprs_icons.h"
#include "AprsParser.h" // For parseAPRS

// ============================================================
// PAYLASILAN TEK OLED (birlesik sketch): Fiziksel olarak TEK bir OLED var ve
// hem AFSK hem LoRa alt sistemi onu ORTAK kullaniyor. AFSK'nin kendi ayri ekran
// surucusu (Afsk_display_ui.cpp / initDisplayHardware / displayTask) varsayilan
// olarak KAPALI (display_type = DISPLAY_NONE) - bu yuzden gercekte calisan tek
// ekran hatti burasi (LoRa'nin u8g2/SH1106 128x64 surucusu, I2C yazma adresi 0x78).
// AFSK'nin onemli durum
// bilgilerini de bu DONGUYE (rotation) sayfa olarak eklemek icin, Afsk_globals.h'yi
// TAMAMEN INCLUDE ETMEDEN (EEPROM makro cakismasi kuralindan dolayi - bkz. ana .ino'daki
// not), sadece ihtiyac duyulan birkac basit AFSK global degiskeni icin DAR (narrow)
// extern bildirimleri kullaniliyor. Bunlar Afsk_globals.h/.ino'daki GERCEK ayni
// sembollere baglanir (linker seviyesinde tek bir tanim), tip birebir eslesmeli.
extern uint32_t rxCount;
extern uint32_t txCount;
extern uint32_t crcErrorCount;
extern bool isConnectedToAPRS;
extern bool aprsVerified;
extern int op_mode; // AFSK'nin kendi op_mode'u: 0=iGate,1=Digipeat,2=ikisi de
extern String aprs_callsign;

uint8_t loraOledPage = 0;
const uint8_t OLED_PAGE_COUNT = 6; // 4 LoRa sayfasi + 2 paylasilan AFSK sayfasi
const unsigned long OLED_PAGE_MS = 5000;
unsigned long lastOledPageChange = 0;

// Math functions
double loraAprsDegToRad(double deg) { return deg * PI / 180.0; }

float loraAprsDistanceKm(float lat1, float lon1, float lat2, float lon2) {
    const double R = 6371.0; 
    double dLat = loraAprsDegToRad(lat2 - lat1);
    double dLon = loraAprsDegToRad(lon2 - lon1);
    double a = sin(dLat / 2) * sin(dLat / 2) +
               cos(loraAprsDegToRad(lat1)) * cos(loraAprsDegToRad(lat2)) * sin(dLon / 2) * sin(dLon / 2);
    double c = 2 * atan2(sqrt(a), sqrt(1 - a));
    return (float)(R * c);
}

float loraAprsBearingDeg(float lat1, float lon1, float lat2, float lon2) {
    double y = sin(loraAprsDegToRad(lon2 - lon1)) * cos(loraAprsDegToRad(lat2));
    double x = cos(loraAprsDegToRad(lat1)) * sin(loraAprsDegToRad(lat2)) -
               sin(loraAprsDegToRad(lat1)) * cos(loraAprsDegToRad(lat2)) * cos(loraAprsDegToRad(lon2 - lon1));
    double brng = atan2(y, x) * 180.0 / PI;
    return (float)fmod(brng + 360.0, 360.0);
}

// Convert "3723.46N" or "03635.82E" to decimal degrees
float getEepromCoord(uint16_t addr, uint8_t len, bool isLon) {
    char buf[16] = {0};
    loraEepromReadStringSafe(addr, buf, len);
    String s = String(buf);
    s.trim();
    if (s.length() < 7) return 0.0;
    
    char dir = s[s.length() - 1]; // N, S, E, W
    int dot = s.indexOf('.');
    if (dot < 2) return 0.0;
    
    String degStr = s.substring(0, dot - 2);
    String minStr = s.substring(dot - 2, s.length() - 1); // exclude dir char
    
    float deg = degStr.toFloat();
    float mins = minStr.toFloat();
    
    float result = deg + (mins / 60.0);
    if (dir == 'S' || dir == 'W') result = -result;
    return result;
}

// Word wrap helper
void drawWrappedText(int x, int y, const String &text) {
    u8g2.setFont(u8g2_font_6x12_tr);
    int lineHeight = u8g2.getMaxCharHeight();
    int cursorY = y;
    String word, line;
    int16_t w;
    uint16_t idx = 0;
    int maxWidth = 128;

    while (idx < text.length()) {
        int spaceIdx = text.indexOf(' ', idx);
        if (spaceIdx == -1) spaceIdx = text.length();
        word = text.substring(idx, spaceIdx);
        idx = spaceIdx + 1;

        String testLine = line + (line.length() > 0 ? " " : "") + word;
        w = u8g2.getUTF8Width(testLine.c_str());

        if (w > maxWidth) {
            u8g2.setCursor(x, cursorY);
            u8g2.print(line);
            cursorY += lineHeight;
            line = word;
        } else {
            line = testLine;
        }
    }

    if (line.length() > 0 && cursorY + lineHeight <= 64) {
        u8g2.setCursor(x, cursorY);
        u8g2.print(line);
    }
}

void setupOled() {
    Wire.begin(I2C_SDA, I2C_SCL);
    // ONEMLI: Wire.setTimeOut() OLMADAN, bu I2C hattinda HICBIR cihaz ACK vermezse
    // (orn. OLED fiziksel olarak takili degilse - sadece SX1268 LoRa modulu bagliyken)
    // asagidaki u8g2.begin() SONSUZA KADAR bloke olurdu - loraSetup() hic bitmez,
    // setupDashboard() (ve dolayisiyla /lora web rotalari) hic kayit edilmezdi. Saha
    // testinde tam bu sekilde tespit edildi: boot logu "LoRa Aprs I-Gate Baslatiliyor..."
    // satirinda donup kaliyordu. Once kisa bir zaman asimiyla bus'ta cihaz olup olmadigini
    // tara, yoksa donanim erisimini tamamen atla.
    Wire.setTimeOut(50); // ms - varsayilan (cok uzun/sinirsiz) yerine kisa zaman asimi
    Wire.setClock(400000);

    bool found = false;
    for (uint8_t addr = 0x3C; addr <= 0x3D && !found; addr++) { // SH1106 tipik I2C adresleri (0x3C = 0x78 yazma adresi)
        Wire.beginTransmission(addr);
        if (Wire.endTransmission() == 0) found = true;
    }
    loraOledMissing = !found;
    if (!found) {
        Serial.println(F("[OLED] I2C hatinda cihaz bulunamadi (GPIO3=SDA/GPIO2=SCL) - OLED devre disi, LoRa/dashboard normal calisacak."));
        return;
    }

    u8g2.begin();
    u8g2.clearBuffer();

    u8g2.setFont(u8g2_font_7x13B_tr);
    int16_t x1 = (128 - u8g2.getStrWidth("Dual APRS I-Gate")) / 2;
    u8g2.drawStr(x1, 11, "Dual APRS I-Gate");
    u8g2.drawHLine(0, 14, 128);

    u8g2.setFont(u8g2_font_6x10_tr);
    int16_t x2 = (128 - u8g2.getStrWidth("AFSK I-Gate")) / 2;
    u8g2.drawStr(x2, 27, "AFSK I-Gate");

    int16_t x3 = (128 - u8g2.getStrWidth("LoRa APRS I-Gate")) / 2;
    u8g2.drawStr(x3, 40, "LoRa APRS I-Gate");

    int16_t x4 = (128 - u8g2.getStrWidth("Baslatiliyor...")) / 2;
    u8g2.drawStr(x4, 57, "Baslatiliyor...");

    u8g2.sendBuffer();
    delay(1500);
}

void loraDrawAprsSymbolIcon(int x, int y, char table, char code) {
    if (code < 0x21 || code > 0x80) {
        char buf[3] = { table, code, '\0' };
        u8g2.drawStr(x, y + 8, buf);
        return;
    }
    uint8_t idx = code - 0x21;
    const uint8_t* bmp = (table == '\\') ? Icon_TableB[idx] : Icon_TableA[idx];
    for (uint8_t c = 0; c < 16; c++) {
        uint8_t top = bmp[c];
        uint8_t bot = bmp[16 + c];
        for (uint8_t r = 0; r < 8; r++) {
            if (top & (1 << r)) u8g2.drawPixel(x + c, y + r);
        }
        for (uint8_t r = 0; r < 8; r++) {
            if (bot & (1 << r)) u8g2.drawPixel(x + c, y + 8 + r);
        }
    }
}

void loraDrawOledPageDots() {
    for (uint8_t i = 0; i < OLED_PAGE_COUNT; i++) {
        int x = 128 - (OLED_PAGE_COUNT - i) * 8;
        if (i == loraOledPage) u8g2.drawDisc(x, 59, 2);
        else u8g2.drawCircle(x, 59, 2);
    }
}

void loraDrawOledHeader(const char* title) {
    u8g2.setFont(u8g2_font_7x13B_tr);
    u8g2.drawStr(0, 12, title);
    u8g2.drawHLine(0, 15, 128);
    u8g2.setFont(u8g2_font_6x10_tr);
}

void loraDrawOledPageStatus() {
    char call[EEPROM_LEN_CALLSIGN + 1] = {0};
    loraEepromReadStringSafe(EEPROM_ADDR_CALLSIGN, call, EEPROM_LEN_CALLSIGN);
    String callStr = String(call);
    callStr.trim();
    if (callStr.length() == 0) callStr = "NOCALL";
    
    char tb[EEPROM_LEN_TABLO + 1] = {0}, ic[EEPROM_LEN_ICON + 1] = {0};
    loraEepromReadStringSafe(EEPROM_ADDR_TABLO, tb, EEPROM_LEN_TABLO);
    loraEepromReadStringSafe(EEPROM_ADDR_ICON, ic, EEPROM_LEN_ICON);
    if(tb[0] == 0) tb[0] = '/';
    if(ic[0] == 0) ic[0] = '&';

    loraDrawOledHeader(callStr.c_str());
    loraDrawAprsSymbolIcon(110, 0, tb[0], ic[0]);

    bool wok = (WiFi.status() == WL_CONNECTED);
    String l1 = wok ? ("WiFi: " + String(WiFi.RSSI()) + "dB") : "WiFi: YOK";
    u8g2.drawStr(0, 28, l1.c_str());

    String l2 = "APRS-IS: " + String(aprsClient.connected() ? "BAGLI" : "KOPUK");
    u8g2.drawStr(0, 40, l2.c_str());

    uint8_t op = readOpMode();
    String l3 = (op == 0 ? "Mod: I-Gate" : (op == 1 ? "Mod: Digi" : "Mod: I-Gate+Digi"));
    u8g2.drawStr(0, 52, l3.c_str());
}

void loraDrawOledPageCounters() {
    loraDrawOledHeader("Sayaclar");
    u8g2.drawStr(0, 28, ("RX: " + String(loraRxCount) + "  TX: " + String(loraTxCount)).c_str());
    u8g2.drawStr(0, 40, ("DG: " + String(loraDigipeatCount) + "  IS: " + String(aprsIsCount)).c_str());
    u8g2.drawStr(0, 52, ("Uptime: " + loraGetUptimeString()).c_str());
}

// ---- PAYLASILAN AFSK SAYFALARI (tek fiziksel OLED, iki alt sistem ortak kullanir) ----
void loraDrawOledPageAfskStatus() {
    loraDrawOledHeader(aprs_callsign.c_str());
    bool wok = (WiFi.status() == WL_CONNECTED);
    u8g2.drawStr(0, 28, (wok ? ("WiFi: " + String(WiFi.RSSI()) + "dB") : "WiFi: YOK").c_str());
    String isStr = (op_mode == 1) ? "Pasif (Digi Mod)"
                 : (!isConnectedToAPRS) ? "Kopuk"
                 : (aprsVerified ? "Bagli" : "Bagli (Dogrulanmadi)");
    u8g2.drawStr(0, 40, ("APRS-IS: " + isStr).c_str());
    String modeStr = (op_mode == 0 ? "Mod: I-Gate" : (op_mode == 1 ? "Mod: Digi" : "Mod: I-Gate+Digi"));
    u8g2.drawStr(0, 52, modeStr.c_str());
}

void loraDrawOledPageAfskCounters() {
    loraDrawOledHeader("AFSK Sayaclar");
    u8g2.drawStr(0, 28, ("RX: " + String(rxCount)).c_str());
    u8g2.drawStr(0, 40, ("TX: " + String(txCount)).c_str());
    u8g2.drawStr(0, 52, ("CRC Hata: " + String(crcErrorCount)).c_str());
}

void loraDrawOledPageLastPacket() {
    if (lastOledPacketSource.length() > 0) {
        loraDrawOledHeader(("Son Paket: " + lastOledPacketSource).c_str());
    } else {
        loraDrawOledHeader("Son Paket");
    }
    if (lastOledPacketStr.length() == 0) {
        u8g2.drawStr(0, 35, "Henuz paket yok");
    } else {
        drawWrappedText(0, 28, lastOledPacketStr);
    }
}

void loraDrawOledPageCompass() {
    // Find the most recent packet with position data
    int foundIdx = -1;
    ParsedAPRS foundP;
    
    for (uint8_t i = 0; i < lora_rx_history_count; i++) {
        uint8_t idx = (lora_rx_history_index + LORA_HISTORY_SIZE - 1 - i) % LORA_HISTORY_SIZE;
        String rawPacket = String(lora_rx_history[idx].data);
        if (rawPacket.length() > 0) {
            ParsedAPRS p = parseAPRS(rawPacket);
            if (p.pos.valid) {
                foundIdx = idx;
                foundP = p;
                break;
            }
        }
    }

    if (foundIdx < 0) {
        loraDrawOledHeader("Pusula");
        u8g2.drawStr(0, 35, "Konum verisi yok");
        return;
    }

    float ownLat = getEepromCoord(EEPROM_ADDR_LATI, EEPROM_LEN_LATI, false);
    float ownLon = getEepromCoord(EEPROM_ADDR_LONG, EEPROM_LEN_LONG, true);
    
    if (ownLat == 0.0 || ownLon == 0.0) {
        loraDrawOledHeader("Pusula");
        u8g2.drawStr(0, 35, "Kendi konumumuz yok");
        return;
    }

    loraDrawOledHeader(foundP.header.from.c_str());
    loraDrawAprsSymbolIcon(112, 1, foundP.pos.symbolTable, foundP.pos.symbol);

    float dist = loraAprsDistanceKm(ownLat, ownLon, foundP.pos.lat, foundP.pos.lon);
    float brng = loraAprsBearingDeg(ownLat, ownLon, foundP.pos.lat, foundP.pos.lon);

    // 128x64 ekrana sigacak kompakt pusula (AFSK tarafinin drawOledPageCompass() ile
    // ayni tasarim/olcek - bkz. Afsk_display_ui.cpp): sol tarafta kucuk daire, sagda mesaj.
    int cx = 20, cy = 40, r = 18;
    u8g2.drawCircle(cx, cy, r);
    u8g2.drawStr(cx - 3, 22, "N");

    for (int a = 0; a < 360; a += 90) {
        double tRad = a * PI / 180.0;
        double sx = sin(tRad), sy = -cos(tRad);
        int ox = cx + (int)(r * sx), oy = cy + (int)(r * sy);
        int ix = cx + (int)((r - 4) * sx), iy = cy + (int)((r - 4) * sy);
        u8g2.drawLine(ox, oy, ix, iy);
    }

    double rad = brng * PI / 180.0;
    int ex = cx + (int)(r * sin(rad));
    int ey = cy - (int)(r * cos(rad));

    double perpX = cos(rad), perpY = sin(rad);
    int baseW = 4;
    int bx1 = cx + (int)(perpX * baseW);
    int by1 = cy + (int)(perpY * baseW);
    int bx2 = cx - (int)(perpX * baseW);
    int by2 = cy - (int)(perpY * baseW);

    u8g2.drawTriangle(bx1, by1, bx2, by2, ex, ey);
    u8g2.drawDisc(cx, cy, 2);

    char distBuf[16];
    if (dist < 10) snprintf(distBuf, sizeof(distBuf), "%.1f km", dist);
    else snprintf(distBuf, sizeof(distBuf), "%.0f km", dist);
    u8g2.setFont(u8g2_font_5x7_tr);
    u8g2.drawStr(cx - (int)(strlen(distBuf) * 5) / 2, 63, distBuf);
    u8g2.setFont(u8g2_font_6x10_tr);

    String cmt = foundP.pos.comment;
    int x2 = 44;
    for (uint8_t line = 0; line < 4 && cmt.length() > 0; line++) {
        size_t segLen = (cmt.length() < 12) ? cmt.length() : 12;
        String seg = cmt.substring(0, segLen);
        u8g2.drawStr(x2, 28 + line * 11, seg.c_str());
        cmt = cmt.substring(segLen);
    }
}

void updateOledDashboard() {
    if (loraOledMissing) return; // OLED takili degil - Wire/I2C'ye hic dokunma
    if (millis() < packetDisplayUntil) return;

    if (millis() - lastOledPageChange >= OLED_PAGE_MS) {
        loraOledPage = (loraOledPage + 1) % OLED_PAGE_COUNT;
        lastOledPageChange = millis();
    }

    u8g2.clearBuffer();
    
    switch (loraOledPage) {
        case 0: loraDrawOledPageStatus(); break;
        case 1: loraDrawOledPageCounters(); break;
        case 2: loraDrawOledPageLastPacket(); break;
        case 3: loraDrawOledPageCompass(); break;
        case 4: loraDrawOledPageAfskStatus(); break;
        case 5: loraDrawOledPageAfskCounters(); break;
    }
    
    loraDrawOledPageDots();
    u8g2.sendBuffer();
}

// LoRa veya AFSK'tan bir paket alindiginda cagirilir: paylasilan OLED'de kisa sureli
// bir bildirim ekrani gosterir ("LoRa PAKET ALINDI" / "AFSK PAKET ALINDI" + paket icerigi)
// ve rotasyondaki "Son Paket" sayfasinin (lastOledPacketStr) da guncel kalmasini saglar.
// SADECE Core0 (loraTask) baglaminda cagrilmalidir - u8g2/I2C erisimi Core1 (AFSK modemTask,
// gercek-zamanli ses decode) ile asla paylasilmamali (bkz. globals.cpp'deki afskRxDisplayPending
// koprusu, tam bu yuzden var).
void triggerRxPacketFlash(const char* modeLabel, const String& packetStr) {
    lastOledPacketStr = packetStr;
    lastOledPacketSource = modeLabel;

    if (loraOledMissing) return; // OLED takili degil - Wire/I2C'ye hic dokunma
    u8g2.clearBuffer();
    u8g2.setFont(u8g2_font_6x10_tr);

    String title = String(modeLabel) + " PAKET ALINDI";
    int x = (128 - u8g2.getStrWidth(title.c_str())) / 2;
    if (x < 0) x = 0;
    u8g2.drawStr(x, 10, title.c_str());
    u8g2.drawHLine(0, 12, 128);

    drawWrappedText(0, 24, packetStr); // kendi fontunu (6x12) ayarlar, kalan ~40px'e sigan kadari

    u8g2.sendBuffer();

    packetDisplayUntil = millis() + 2000; // 2sn boyunca normal sayfa rotasyonu bu ekranin ustune yazmaz
}

void drawSentMessageOled(const String& sender, const String& recipient, const String& msg) {
    if (loraOledMissing) return; // OLED takili degil - Wire/I2C'ye hic dokunma
    u8g2.clearBuffer();
    u8g2.setFont(u8g2_font_6x10_tr);

    int x = (128 - u8g2.getStrWidth("MESAJ ILETILDI")) / 2;
    u8g2.drawStr(x, 10, "MESAJ ILETILDI");
    u8g2.drawHLine(0, 12, 128);

    u8g2.setCursor(0, 24);
    u8g2.print("G: "); u8g2.print(sender);

    u8g2.setCursor(0, 36);
    u8g2.print("A: "); u8g2.print(recipient);

    drawWrappedText(0, 48, msg); // kalan ~16px'e (48-64) sigan kadari

    u8g2.sendBuffer();

    packetDisplayUntil = millis() + 5000;
}
