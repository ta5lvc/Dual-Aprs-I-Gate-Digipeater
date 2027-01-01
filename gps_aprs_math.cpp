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

// Mic-E karakter->rakam tablosu: standart APRS101 spec'teki Mic-E kodlamasi, Dire Wolf
// projesinin decode_aprs.c::mic_e_digit() fonksiyonuyla BIREBIR dogrulanmistir (polarite/
// isaret hatasi riskini sifira indirmek icin referans alinmistir). '0'-'9' duz rakam,
// 'A'-'J' ve 'P'-'Y' de AYNI rakami (0-9) temsil eder (farklari SADECE mesaj tipi/N-S-E-W
// bayraklarindadir, digerleri ayrica kontrol edilir - asagidaki parseMicEPosition'a bak).
// 'K'/'L'/'Z' bosluk/ambiguity anlamina gelir, digit degeri 0 sayilir. Gecersiz karakterler
// icin de guvenli varsayilan olarak 0 dondurulur (Dire Wolf da ayni sekilde davranir).
static int microEDigitValue(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'A' && c <= 'J') return c - 'A';
    if (c >= 'P' && c <= 'Y') return c - 'P';
    return 0; // K, L, Z ve gecersiz karakterler
}

// Mic-E (DTI ' veya `) paketini ayristirir - standart text/compressed formatlardan
// TAMAMEN FARKLI bir kodlama kullanir: ENLEM, konum payload'inda DEGIL, AX.25 HEDEF
// cagri isareti alaninda (6 bayt, yukaridaki ozel karakter tablosuyla) saklanir; BOYLAM
// ise payload'un DTI'dan sonraki ilk 3 baytinda HAM (yazdirilamayan karakterler dahil)
// bayt degerleriyle kodludur. Algoritma Dire Wolf'un aprs_mic_e() fonksiyonuyla (APRS101
// spec Mic-E bolumu) birebir dogrulanmis araliklar kullanir - bkz. microEDigitValue notu.
// destField: hedef adres alaninin TAM 6 karakteri (bosluk FILTRELENMEMIS ham metin).
static bool parseMicEPosition(const String& destField, const String& payload, float &lat, float &lon, char &table, char &code) {
    if (destField.length() < 6) return false;
    // Minimum uzunluk: dti(1) + boylam derece/dakika/yuzde-dakika(3) + hiz/yon(3, kullanilmiyor
    // ama alan atlanmasi gerekiyor) + sembol kodu(1) + sembol tablosu(1) = 9 bayt.
    if (payload.length() < 9) return false;

    // --- ENLEM: 6 hedef karakterinden DDMM.hh (derece + dakika.yuzde-dakika) ---
    int d0 = microEDigitValue(destField[0]);
    int d1 = microEDigitValue(destField[1]);
    int d2 = microEDigitValue(destField[2]);
    int d3 = microEDigitValue(destField[3]);
    int d4 = microEDigitValue(destField[4]);
    int d5 = microEDigitValue(destField[5]);
    lat = d0 * 10 + d1 + (d2 * 1000 + d3 * 100 + d4 * 10 + d5) / 6000.0f;

    // 4./5./6. hedef karakterleri AYRICA (digit degerinden BAGIMSIZ, ham karakter
    // araligina gore) K/G (N/S), boylam-100-ofset ve D/B (E/W) bayraklarini tasir.
    char c3 = destField[3], c4 = destField[4], c5 = destField[5];
    bool south     = (c3 >= '0' && c3 <= '9') || c3 == 'L'; // 'P'-'Z' ise Kuzey (negatiflenmez)
    bool lonOffset = (c4 >= 'P' && c4 <= 'Z');               // '0'-'9'/'L' ise ofset yok
    bool west      = (c5 >= 'P' && c5 <= 'Z');               // '0'-'9'/'L' ise Dogu
    if (south) lat = -lat;

    // --- BOYLAM: payload[1..3] ham bayt degerleri (yazdirilamayan karakterler de dahil) ---
    uint8_t lonDegByte = (uint8_t)payload[1];
    float lonDeg;
    if (lonOffset && lonDegByte >= 118 && lonDegByte <= 127) {
        lonDeg = lonDegByte - 118;               // 0-9 derece
    } else if (!lonOffset && lonDegByte >= 38 && lonDegByte <= 127) {
        lonDeg = (lonDegByte - 38) + 10;         // 10-99 derece
    } else if (lonOffset && lonDegByte >= 108 && lonDegByte <= 117) {
        lonDeg = (lonDegByte - 108) + 100;       // 100-109 derece
    } else if (lonOffset && lonDegByte >= 38 && lonDegByte <= 107) {
        lonDeg = (lonDegByte - 38) + 110;        // 110-179 derece
    } else {
        return false; // gecersiz boylam derecesi baytı - paket bozuk
    }

    uint8_t lonMinByte = (uint8_t)payload[2];
    float lonMin;
    if (lonMinByte >= 88 && lonMinByte <= 97) {
        lonMin = (lonMinByte - 88) / 60.0f;              // 0-9 dakika
    } else if (lonMinByte >= 38 && lonMinByte <= 87) {
        lonMin = ((lonMinByte - 38) + 10) / 60.0f;       // 10-59 dakika
    } else {
        return false;
    }

    uint8_t lonHunByte = (uint8_t)payload[3];
    if (lonHunByte < 28 || lonHunByte > 127) return false;
    float lonHun = (lonHunByte - 28) / 6000.0f;          // 0-99 yuzde-dakika

    lon = lonDeg + lonMin + lonHun;
    if (west) lon = -lon;

    // --- SEMBOL: Mic-E struct'inda SIRA TERS - diger formatlarda "tablo,kod" sirasiyla
    // yazilirken (orn. "/>"), Mic-E'de bayt dizilimi ONCE kod SONRA tablo'dur (bkz. Dire
    // Wolf struct aprs_mic_e_s: symbol_code hemen hiz/yon'dan sonra, sym_table_id en sonda). ---
    code = payload[7];
    table = payload[8];
    return true;
}

// AX.25 payload'undan APRS konum raporunu ayristirir - "uncompressed" (DDMM.MM harf metin
// formati), "compressed" (13 baytlik Base91 ikili format) VE Mic-E (DTI ' veya `, enlem
// AX.25 hedef adresinde kodlu) desteklenir. Desteklenen tipler: '!' / '=' (zaman damgasiz),
// '@' / '/' (7 karakterlik zaman damgali), '\'' / '`' (Mic-E). destField, Mic-E disindaki
// tipler icin kullanilmaz, bos ("") gecilebilir. Basarili olursa lat/lon/table/code
// doldurulur ve true doner.
bool parseAprsPosition(const String& payload, const String& destField, float &lat, float &lon, char &table, char &code) {
    if (payload.length() < 1) return false;
    char t = payload[0];

    if (t == '\'' || t == '`') {
        return parseMicEPosition(destField, payload, lat, lon, table, code);
    }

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
    // Mic-E: sabit 9 baytlik (dti+boylam+hiz/yon+sembol) basligi atla, kalan METNE
    // dokunulmadan (status/yorum, bazen altitude eki icerir) dondurulur. Bu baslik
    // ham/yazdirilamayan baytlar icerebildigi icin diger dallardaki genel mantiga
    // (idx+bodyLen hesabi) sokulmuyor, ayri ele alinir.
    if (t == '\'' || t == '`') {
        if (payload.length() <= 9) return "";
        String rawComment = payload.substring(9);
        // Mic-E irtifa eki: yorumun TAM BASINDA APRS101 spec'teki 3 base-91 bayt
        // (irtifa+10000, metre) + sonlandirici '}' bulunabilir (bkz. AprsParser.h'deki
        // parseMicE() ile AYNI kural/yorum - orada LoRa tarafi icin ayni duzeltme yapildi).
        // Bu 4 bayt GERCEK/okunabilir yorum metninin PARCASI DEGILDIR - yanlislikla
        // "4#}439.275MHz..." gibi gosterilmemesi icin, 4. bayt '}' ve ondan ONCEKI 3 bayt
        // yazdirilabilir base-91 araliginda (33-126) ise bu 4 bayt atilir.
        if (rawComment.length() >= 4 && rawComment[3] == '}') {
            uint8_t a0 = (uint8_t)rawComment[0];
            uint8_t a1 = (uint8_t)rawComment[1];
            uint8_t a2 = (uint8_t)rawComment[2];
            if (a0 >= 33 && a0 <= 126 && a1 >= 33 && a1 <= 126 && a2 >= 33 && a2 <= 126) {
                rawComment.remove(0, 4);
            }
        }
        return rawComment;
    }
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
