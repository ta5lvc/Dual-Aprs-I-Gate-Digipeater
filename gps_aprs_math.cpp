#include "gps_aprs_math.h"
#include <math.h>      // Pusula ekrani icin mesafe/yon hesabi (sin/cos/atan2)

// ============================================================
// GPS (NMEA) - GPIO16 (RX) <- GPS TX  |  GPIO17 kullanilmiyor
// ============================================================
HardwareSerial gpsSerial(1); // UART1 (UART0 = USB Serial, UART2 kullanilmadi ama fark etmez)

bool     gps_valid = false;      // En az bir kez gecerli fix alindi mi
uint32_t gps_last_fix_time = 0;  // Son gecerli fix zamani (millis)
String   gps_lat = "";           // APRS formatinda: ddmm.mmN
String   gps_lon = "";           // APRS formatinda: dddmm.mmE
char     gps_line[128];
uint8_t  gps_line_pos = 0;

// "4903.50" (ddmm.mmmm) -> "4903.50" APRS icin ondalik 2 haneye yuvarla, yon harfi eklenir
String nmeaToAprsLat(const String& raw, const String& dir) {
    if (raw.length() < 4) return "";
    // raw: ddmm.mmmm  -> APRS: ddmm.mmN (4 hane derece+dakika tam, 2 hane ondalik)
    int dotIdx = raw.indexOf('.');
    if (dotIdx < 2) return "";
    String degMin = raw.substring(0, dotIdx);      // "4903"
    String frac    = raw.substring(dotIdx + 1);     // "5000..."
    while (frac.length() < 2) frac += "0";
    frac = frac.substring(0, 2);
    while (degMin.length() < 4) degMin = "0" + degMin;
    return degMin + "." + frac + dir;
}

String nmeaToAprsLon(const String& raw, const String& dir) {
    if (raw.length() < 5) return "";
    // raw: dddmm.mmmm -> APRS: dddmm.mmE (5 hane derece+dakika tam, 2 hane ondalik)
    int dotIdx = raw.indexOf('.');
    if (dotIdx < 3) return "";
    String degMin = raw.substring(0, dotIdx);      // "03251"
    String frac    = raw.substring(dotIdx + 1);
    while (frac.length() < 2) frac += "0";
    frac = frac.substring(0, 2);
    while (degMin.length() < 5) degMin = "0" + degMin;
    return degMin + "." + frac + dir;
}

// $GPRMC / $GNRMC cumlesini ayristir: ...,status(A/V),lat,N/S,lon,E/W,...
void parseGpRmc(const String& line) {
    // Alanlari virgullerle boler
    int fields_idx[16];
    uint8_t nf = 0;
    fields_idx[nf++] = 0;
    for (int i = 0; i < (int)line.length() && nf < 16; i++) {
        if (line[i] == ',') fields_idx[nf++] = i + 1;
    }
    if (nf < 7) return;

    auto field = [&](uint8_t idx) -> String {
        if (idx + 1 >= nf) return "";
        int start = fields_idx[idx];
        int end = fields_idx[idx + 1] - 1;
        if (end <= start) return "";
        return line.substring(start, end);
    };

    String status = field(2); // A = gecerli, V = gecersiz
    if (status != "A") { gps_valid = false; return; }

    String rawLat = field(3);
    String dirLat = field(4);
    String rawLon = field(5);
    String dirLon = field(6);
    if (rawLat.length() == 0 || rawLon.length() == 0) return;

    String lat = nmeaToAprsLat(rawLat, dirLat);
    String lon = nmeaToAprsLon(rawLon, dirLon);
    if (lat.length() == 0 || lon.length() == 0) return;

    gps_lat = lat;
    gps_lon = lon;
    gps_valid = true;
    gps_last_fix_time = millis();
}

// GPS seri portundan gelen karakterleri satir satir toplayip NMEA cumlesi tamamlaninca isler
void handleGPS() {
    while (gpsSerial.available()) {
        char c = gpsSerial.read();
        if (c == '\n' || c == '\r') {
            if (gps_line_pos > 0) {
                gps_line[gps_line_pos] = '\0';
                String line = String(gps_line);
                if (line.startsWith("$GPRMC") || line.startsWith("$GNRMC")) {
                    parseGpRmc(line);
                }
                gps_line_pos = 0;
            }
        } else if (gps_line_pos < sizeof(gps_line) - 1) {
            gps_line[gps_line_pos++] = c;
        } else {
            gps_line_pos = 0; // Tasma: satiri at
        }
    }
    // Uzun sure gecerli cumle gelmezse fix'i kaybettik say (konum sabit ayarlara doner)
    if (gps_valid && (millis() - gps_last_fix_time > GPS_FIX_TIMEOUT_MS)) {
        gps_valid = false;
    }
}

// Beacon icin kullanilacak enlem/boylami dondurur: GPS fix varsa GPS, yoksa EEPROM'daki sabit konum
String getBeaconLat() { return gps_valid ? gps_lat : aprs_lat; }
String getBeaconLon() { return gps_valid ? gps_lon : aprs_lon; }

// ============================================================
// APRS KONUM AYRISTIRMA VE MESAFE/YON HESABI (Pusula ekrani icin)
// ============================================================

// "DDMM.MM" (enlem, 7 karakter) veya "DDDMM.MM" (boylam, 8 karakter) formatindaki
// APRS koordinat gövdesini (yon harfi haric) ondalik dereceye cevirir.
float aprsCoordBodyToDeg(const String& body, bool isLon) {
    uint8_t degLen = isLon ? 3 : 2;
    if (body.length() < degLen) return 0;
    int deg = body.substring(0, degLen).toInt();
    float minutes = body.substring(degLen).toFloat(); // "MM.MM"
    return (float)deg + minutes / 60.0f;
}

// EEPROM/GPS'teki "DDMM.MMN" / "DDDMM.MME" formatli kendi istasyon konumumuzu ondalik dereceye cevirir.
bool getOwnPositionDeg(float &lat, float &lon) {
    String latS = getBeaconLat();
    String lonS = getBeaconLon();
    if (latS.length() < 8 || lonS.length() < 9) return false;
    char latDir = latS[7];
    char lonDir = lonS[8];
    if ((latDir != 'N' && latDir != 'S') || (lonDir != 'E' && lonDir != 'W')) return false;
    lat = aprsCoordBodyToDeg(latS.substring(0, 7), false);
    lon = aprsCoordBodyToDeg(lonS.substring(0, 8), true);
    if (latDir == 'S') lat = -lat;
    if (lonDir == 'W') lon = -lon;
    return true;
}

// APRS "compressed" konum govdesindeki 4 karakterlik Base91 alani (deger 33-124 arasi
// yazdirilabilir ASCII, her karakter -33 kaydirilip 91 tabaninda birlestirilir) sayiya cevirir.
static long decodeAprsBase91(const String& body4) {
    long v = 0;
    for (uint8_t i = 0; i < 4; i++) {
        uint8_t c = (uint8_t)body4[i];
        if (c < 33 || c > 126) return -1; // gecersiz karakter
        v = v * 91 + (c - 33);
    }
    return v;
}

// AX.25 payload'undan APRS konum raporunu ayristirir - hem "uncompressed" (DDMM.MM harf
// metin formati) hem de "compressed" (13 baytlik Base91 ikili format) desteklenir.
// Desteklenen tipler: '!' / '=' (zaman damgasiz), '@' / '/' (7 karakterlik zaman damgali).
// Basarili olursa lat/lon/table/code doldurulur ve true doner.
bool parseAprsPosition(const String& payload, float &lat, float &lon, char &table, char &code) {
    if (payload.length() < 1) return false;
    char t = payload[0];
    int idx;
    if (t == '!' || t == '=') idx = 1;
    else if (t == '@' || t == '/') idx = 8; // 1 tip karakteri + 7 karakter zaman damgasi (orn "231525z")
    else return false;

    if ((int)payload.length() <= idx) return false;

    // Ayrim kurali (Dire Wolf/aprs.fi gibi gercek dunya cozucularinin de kullandigi standart
    // sezgi): uncompressed formatta konum govdesi her zaman bir rakamla ("DDMM.MM") baslar;
    // compressed formatta ise ilk bayt sembol tablosu karakteridir (pratikte neredeyse hic
    // rakam olmaz). Rakam degilse compressed olarak ayristirilir.
    if (isDigit(payload[idx])) {
        // ---- UNCOMPRESSED FORMAT ----
        if ((int)payload.length() < idx + 19) return false; // lat(8)+table(1)+lon(9)+code(1)

        String latStr = payload.substring(idx, idx + 8);       // "DDMM.MMX"
        char tbl = payload[idx + 8];
        String lonStr = payload.substring(idx + 9, idx + 18);  // "DDDMM.MMX"
        char cod = payload[idx + 18];

        if (latStr.length() < 8 || lonStr.length() < 9) return false;
        char latDir = latStr[7];
        char lonDir = lonStr[8];
        if ((latDir != 'N' && latDir != 'S') || (lonDir != 'E' && lonDir != 'W')) return false;

        lat = aprsCoordBodyToDeg(latStr.substring(0, 7), false);
        lon = aprsCoordBodyToDeg(lonStr.substring(0, 8), true);
        if (latDir == 'S') lat = -lat;
        if (lonDir == 'W') lon = -lon;
        table = tbl;
        code = cod;
        return true;
    } else {
        // ---- COMPRESSED FORMAT ----
        // Govde (13 bayt): tablo(1) + lat_base91(4) + lon_base91(4) + kod(1) + hiz/yon veya
        // aralik(2) + sikistirma tipi(1). Biz sadece konum/tablo/kod ile ilgileniyoruz.
        if ((int)payload.length() < idx + 13) return false;

        char tbl = payload[idx];
        long latVal = decodeAprsBase91(payload.substring(idx + 1, idx + 5));
        long lonVal = decodeAprsBase91(payload.substring(idx + 5, idx + 9));
        char cod = payload[idx + 9];
        if (latVal < 0 || lonVal < 0) return false;

        lat = 90.0f - (float)latVal / 380926.0f;
        lon = -180.0f + (float)lonVal / 190463.0f;
        table = tbl;
        code = cod;
        return true;
    }
}

// Konum alanindan sonraki yorum/mesaj kismini dondurur (pusula ekraninda gosterilecek metin)
String extractAprsComment(const String& payload) {
    if (payload.length() < 1) return "";
    char t = payload[0];
    int idx;
    if (t == '!' || t == '=') idx = 1;
    else if (t == '@' || t == '/') idx = 8;
    else return payload;
    if ((int)payload.length() <= idx) return "";

    // Konum govdesinin uzunlugu formata gore degisir: uncompressed 19 bayt, compressed 13 bayt.
    int bodyLen = isDigit(payload[idx]) ? 19 : 13;
    int commentStart = idx + bodyLen;
    if (commentStart >= (int)payload.length()) return "";
    return payload.substring(commentStart);
}

double aprsDegToRad(double deg) { return deg * PI / 180.0; }

// Haversine formulu ile iki nokta arasi buyuk daire mesafesi (km)
float aprsDistanceKm(float lat1, float lon1, float lat2, float lon2) {
    const double R = 6371.0; // Dunya yaricapi (km)
    double dLat = aprsDegToRad(lat2 - lat1);
    double dLon = aprsDegToRad(lon2 - lon1);
    double a = sin(dLat / 2) * sin(dLat / 2) +
               cos(aprsDegToRad(lat1)) * cos(aprsDegToRad(lat2)) * sin(dLon / 2) * sin(dLon / 2);
    double c = 2 * atan2(sqrt(a), sqrt(1 - a));
    return (float)(R * c);
}

// Nokta 1'den nokta 2'ye baslangic yonu (derece, 0=Kuzey, saat yonunde)
float aprsBearingDeg(float lat1, float lon1, float lat2, float lon2) {
    double y = sin(aprsDegToRad(lon2 - lon1)) * cos(aprsDegToRad(lat2));
    double x = cos(aprsDegToRad(lat1)) * sin(aprsDegToRad(lat2)) -
               sin(aprsDegToRad(lat1)) * cos(aprsDegToRad(lat2)) * cos(aprsDegToRad(lon2 - lon1));
    double brng = atan2(y, x) * 180.0 / PI;
    return (float)fmod(brng + 360.0, 360.0);
}
