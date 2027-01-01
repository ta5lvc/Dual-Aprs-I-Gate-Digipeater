#pragma once

#include <Arduino.h>
#include <stdint.h>
#include <string.h>
#include <ctype.h>
#include <algorithm>

struct Header {
  String from;
  String to;
  String path;
  String info;
  bool valid = false;
};

struct Position {
  bool valid = false;
  float lat = 0.0;
  float lon = 0.0;
  char symbolTable = 0;
  char symbol = 0;
  String comment;
  String timestamp;
  bool compressed = false;
  String objectName;
  bool objectKilled = false;
};

struct Message {
  bool valid = false;
  String toCall;
  String fromCall;
  String id;
  String text;
  bool ack = false;
};

struct Weather {
  bool valid = false;
  String raw;
  float temp = 0.0;
  int humidity = 0;
  float pressure = 0.0;
  int windDir = -1;
  float windSpeed = 0.0;
  float rain1h = 0.0;
};

struct Telemetry {
  bool valid = false;
  uint16_t seq = 0;
  float vals[5] = {0};
  uint8_t digital = 0;
};

struct ParsedAPRS {
  Header header;
  String type;
  Position pos;
  Message msg;
  Weather weather;
  Telemetry telemetry;
  String raw;
  bool ok = false;
};

static String trimStr(const String &s) {
  String t = s;
  t.trim();
  return t;
}

inline Header parseHeader(const String &pkt) {
  Header h;
  h.valid = false;

  int colon = pkt.indexOf(':');
  if (colon < 0) return h;

  String left = pkt.substring(0, colon);
  h.info = pkt.substring(colon + 1);

  int gt = left.indexOf('>');
  if (gt < 0) return h;

  h.from = trimStr(left.substring(0, gt));
  String rest = left.substring(gt + 1);

  int firstComma = rest.indexOf(',');
  if (firstComma < 0) {
    h.to = trimStr(rest);
    h.path = "";
  } else {
    h.to = trimStr(rest.substring(0, firstComma));
    h.path = trimStr(rest.substring(firstComma + 1));
  }

  h.valid = true;
  return h;
}

static long base91(const char *s, int len) {
  long val = 0;
  for (int i = 0; i < len; i++) {
    val = val * 91 + (long)(s[i] - 33);
  }
  return val;
}

inline bool parseCompressedPosition(const String &info, Position &out) {
  // Format: [/\]YYYYCCCCSssssCC
  // idx 0: symbol table
  // idx 1-4: lat
  // idx 5-8: lon
  // idx 12: symbol
  if (info.length() < 13) return false;
  
  out.symbolTable = info.charAt(0);
  
  // YYYY (Base91)
  long latRaw = base91(info.substring(1, 5).c_str(), 4);
  out.lat = 90.0 - (double)latRaw / 380926.0;
  
  // CCCC (Base91)
  long lonRaw = base91(info.substring(5, 9).c_str(), 4);
  out.lon = -180.0 + (double)lonRaw / 190463.0;
  
  out.symbol = info.charAt(9);
  out.compressed = true;
  out.valid = true;
  
  if (info.length() > 13) out.comment = trimStr(info.substring(13));
  
  return true;
}

inline bool parseUncompressedPosition(const String &info, Position &out) {
  out.valid = false;
  int idx = 0;
  if (info.length() == 0) return false;
  char lead = info.charAt(0);
  if (lead=='!'||lead=='='||lead=='/'||lead=='@'||lead=='>') idx = 1;

  if (info.length() >= idx + 7 && 
      isdigit(info.charAt(idx)) && isdigit(info.charAt(idx+1)) &&
      isdigit(info.charAt(idx+2)) && isdigit(info.charAt(idx+3)) &&
      isdigit(info.charAt(idx+4)) && isdigit(info.charAt(idx+5)) &&
      (info.charAt(idx+6) == 'z' || info.charAt(idx+6) == 'h' || info.charAt(idx+6) == '/')) {
    out.timestamp = info.substring(idx, idx+7);
    idx += 7;
  }

  // --- Latitude ---
  int nIndex = -1;
  for (int i = idx; i < std::min(idx+12, (int)info.length()); i++) {
    char c = info.charAt(i);
    if (c == 'N' || c == 'S') { nIndex = i; break; }
  }
  if (nIndex < 0) return false;
  String latField = info.substring(idx, nIndex+1);
  idx = nIndex+1;

  if (idx >= (int)info.length()) return false;
  out.symbolTable = info.charAt(idx);
  idx++;

  // --- Longitude ---
  int eIndex = -1;
  for (int i = idx; i < std::min(idx+13, (int)info.length()); i++) {
    char c = info.charAt(i);
    if (c == 'E' || c == 'W') { eIndex = i; break; }
  }
  if (eIndex < 0) return false;
  String lonField = info.substring(idx, eIndex+1);
  idx = eIndex+1;

  if (idx < (int)info.length()) {
    out.symbol = info.charAt(idx);
    idx++;
  }

  if (idx < (int)info.length()) out.comment = trimStr(info.substring(idx));

  // --- Convert to decimal ---
  char dirLat = latField.charAt(latField.length()-1);
  String latBody = latField.substring(0, latField.length()-1);
  if (latBody.length() < 2) return false;
  String latDegStr = latBody.substring(0,2);
  String latMinStr = latBody.substring(2);
  float latDegF = latDegStr.toFloat() + latMinStr.toFloat() / 60.0;
  if (dirLat == 'S') latDegF = -latDegF;

  char dirLon = lonField.charAt(lonField.length()-1);
  String lonBody = lonField.substring(0, lonField.length()-1);
  if (lonBody.length() < 3) return false;
  String lonDegStr = lonBody.substring(0,3);
  String lonMinStr = lonBody.substring(3);
  float lonDegF = lonDegStr.toFloat() + lonMinStr.toFloat() / 60.0;
  if (dirLon == 'W') lonDegF = -lonDegF;

  out.lat = latDegF;
  out.lon = lonDegF;
  out.valid = true;
  return true;
}

// === Message parser (basic) ===
inline bool parseMessage(const String &info, const Header &h, Message &m) {
  m.valid = false;
  if (!info.startsWith(":")) return false;
  
  String body = info.substring(1);
  int colon = body.indexOf(':');
  if (colon < 0) return false;
  
  m.toCall = trimStr(body.substring(0, colon));
  m.text = trimStr(body.substring(colon + 1));
  
  // Check for ACK
  int ackIdx = m.text.indexOf('{');
  if (ackIdx >= 0) {
    m.id = m.text.substring(ackIdx + 1);
    m.text = m.text.substring(0, ackIdx);
  }
  
  if (m.text.startsWith("ack")) m.ack = true;
  
  m.valid = true;
  return true;
}

// === Status parse ===
inline bool parseStatus(const String &info, Position &posOut, String &statusOut) {
  if (info.length() == 0) return false;
  if (info.charAt(0) == '>') {
    statusOut = trimStr(info.substring(1));
    return true;
  }
  return false;
}

// === Telemetry parse ===
inline bool parseTelemetry(const String &info, Telemetry &t) {
  if (!info.startsWith("T#")) return false;
  int firstComma = info.indexOf(',');
  if (firstComma < 0) return false;
  
  t.seq = info.substring(2, firstComma).toInt();
  String rest = info.substring(firstComma + 1);
  
  for (int i = 0; i < 5; i++) {
    int comma = rest.indexOf(',');
    if (comma < 0) break;
    t.vals[i] = rest.substring(0, comma).toFloat();
    rest = rest.substring(comma + 1);
  }
  t.digital = (uint8_t)strtol(rest.c_str(), NULL, 2);
  t.valid = true;
  return true;
}

// === Objects and Items ===
inline bool parseObject(const String &info, Position &posOut) {
  // Format: ;NAMEabcdefghi*DDHHMMzLLLL.LLn/YYYYY.YYwS...  (name is exactly 9 chars)
  // The 10th char after ';' is the live/killed marker: '*' = live, '_' = killed.
  if (info.length() < 11 || info.charAt(0) != ';') return false;

  posOut.objectName = info.substring(1, 10);
  posOut.objectName.trim();

  char marker = info.charAt(10);
  if (marker == '*') posOut.objectKilled = false;
  else if (marker == '_') posOut.objectKilled = true;
  else return false;

  return parseUncompressedPosition(info.substring(11), posOut);
}

inline bool parseItem(const String &info, Position &posOut) {
  if (info.length() < 20 || info.charAt(0) != ')') return false;
  // Format: )ITEMname!LLLL.LLn/YYYYY.YYwS
  int bang = info.indexOf('!');
  if (bang < 0) bang = info.indexOf('_');
  if (bang < 0) return false;
  return parseUncompressedPosition(info.substring(bang), posOut);
}

// === Weather parse (basic) ===
inline bool parseWeather(const String &info, Weather &w) {
  if (info.length() < 10) return false;
  // Check common indicators
  if (info.indexOf("c") >= 0 || info.indexOf("s") >= 0 || info.indexOf("b") >= 0) {
    w.raw = info;
    w.valid = true;
    return true;
  }
  return false;
}

// === Mic-E ===
// Mic-E karakter->rakam tablosu: standart APRS101 spec'teki Mic-E kodlamasi, Dire Wolf
// projesinin decode_aprs.c::mic_e_digit() fonksiyonuyla BIREBIR dogrulanmistir, afsk
// tarafindaki (gps_aprs_math.cpp) microEDigitValue ile AYNI tablo. '0'-'9' duz rakam,
// 'A'-'J' ve 'P'-'Y' de AYNI rakami (0-9) temsil eder (farklari SADECE mesaj tipi/N-S-E-W
// bayraklarindadir). 'K'/'L'/'Z' bosluk/ambiguity anlamina gelir, digit degeri 0 sayilir.
static int loraMicEDigitValue(char c) {
  if (c >= '0' && c <= '9') return c - '0';
  if (c >= 'A' && c <= 'J') return c - 'A';
  if (c >= 'P' && c <= 'Y') return c - 'P';
  return 0; // K, L, Z ve gecersiz karakterler
}

// Mic-E (DTI ' veya `) paketini ayristirir - standart text/compressed formatlardan TAMAMEN
// FARKLI bir kodlama kullanir: ENLEM hedef cagri isareti alaninda (6 bayt, yukaridaki ozel
// karakter tablosuyla), BOYLAM ise bilgi alaninin DTI'dan sonraki ilk 3 baytinda HAM
// (yazdirilamayan karakterler dahil) bayt degerleriyle kodludur. Algoritma, AFSK tarafindaki
// (gps_aprs_math.cpp) parseMicEPosition() ile AYNI, Dire Wolf'un aprs_mic_e() fonksiyonuyla
// (APRS101 spec Mic-E bolumu) dogrulanmis araliklari kullanir - LoRa paketleri AX.25 HDLC
// uzerinden DEGIL duz TNC2 metni olarak geldigi icin burada AFSK'daki gibi bit-kaydirma
// (>>1) GEREKMEZ, h.to zaten ham/duz ASCII.
//
// ESKIDEN: bu fonksiyon sadece "Mic-E gibi duruyor" tespiti yapiyordu (h.to'nun "AP"/"SPC"
// ile baslamasi + info[0]>=0x1C), out.pos ASLA doldurulmuyordu (out.valid=true satiri
// yorum satirindaydi) - bu yuzden Mic-E (coğu arac/el tipi tracker'in KULLANDIGI format)
// gonderen istasyonlarin konumu/sembolu HICBIR ZAMAN pusula kartina yansimiyordu; pusula
// bunun yerine lora_rx_history'de bulunan bir SONRAKI (eski/farkli) gecerli-pozisyonlu
// paketi gosteriyordu - kullanicinin bildirdigi "yanlis ikon/istasyon gorunuyor" sikayeti.
inline bool parseMicE(const Header &h, Position &out) {
  if (h.info.length() < 9) return false;
  char dti = h.info.charAt(0);
  if (dti != '\'' && dti != '`') return false;
  if (h.to.length() < 6) return false;

  String destField = h.to.substring(0, 6);
  destField.toUpperCase();

  // --- ENLEM: 6 hedef karakterinden DDMM.hh (derece + dakika.yuzde-dakika) ---
  int d0 = loraMicEDigitValue(destField[0]);
  int d1 = loraMicEDigitValue(destField[1]);
  int d2 = loraMicEDigitValue(destField[2]);
  int d3 = loraMicEDigitValue(destField[3]);
  int d4 = loraMicEDigitValue(destField[4]);
  int d5 = loraMicEDigitValue(destField[5]);
  float lat = d0 * 10 + d1 + (d2 * 1000 + d3 * 100 + d4 * 10 + d5) / 6000.0f;

  // 4./5./6. hedef karakterleri AYRICA (digit degerinden BAGIMSIZ, ham karakter araligina
  // gore) K/G (N/S), boylam-100-ofset ve D/B (E/W) bayraklarini tasir.
  char c3 = destField[3], c4 = destField[4], c5 = destField[5];
  bool south     = (c3 >= '0' && c3 <= '9') || c3 == 'L';
  bool lonOffset = (c4 >= 'P' && c4 <= 'Z');
  bool west      = (c5 >= 'P' && c5 <= 'Z');
  if (south) lat = -lat;

  // --- BOYLAM: info[1..3] ham bayt degerleri (yazdirilamayan karakterler de dahil) ---
  uint8_t lonDegByte = (uint8_t)h.info.charAt(1);
  float lonDeg;
  if (lonOffset && lonDegByte >= 118 && lonDegByte <= 127) {
    lonDeg = lonDegByte - 118;
  } else if (!lonOffset && lonDegByte >= 38 && lonDegByte <= 127) {
    lonDeg = (lonDegByte - 38) + 10;
  } else if (lonOffset && lonDegByte >= 108 && lonDegByte <= 117) {
    lonDeg = (lonDegByte - 108) + 100;
  } else if (lonOffset && lonDegByte >= 38 && lonDegByte <= 107) {
    lonDeg = (lonDegByte - 38) + 110;
  } else {
    return false; // gecersiz boylam derecesi baytı - paket bozuk
  }

  uint8_t lonMinByte = (uint8_t)h.info.charAt(2);
  float lonMin;
  if (lonMinByte >= 88 && lonMinByte <= 97) {
    lonMin = (lonMinByte - 88) / 60.0f;
  } else if (lonMinByte >= 38 && lonMinByte <= 87) {
    lonMin = ((lonMinByte - 38) + 10) / 60.0f;
  } else {
    return false;
  }

  uint8_t lonHunByte = (uint8_t)h.info.charAt(3);
  if (lonHunByte < 28 || lonHunByte > 127) return false;
  float lonHun = (lonHunByte - 28) / 6000.0f;

  float lon = lonDeg + lonMin + lonHun;
  if (west) lon = -lon;

  // --- SEMBOL: Mic-E struct'inda SIRA TERS - diger formatlarda "tablo,kod" sirasiyla
  // yazilirken (orn. "/>"), Mic-E'de bayt dizilimi ONCE kod SONRA tablo'dur. ---
  out.symbol = h.info.charAt(7);
  out.symbolTable = h.info.charAt(8);
  out.lat = lat;
  out.lon = lon;
  out.compressed = false;
  if (h.info.length() > 9) {
    String rawComment = h.info.substring(9);
    // Mic-E irtifa eki: yorumun TAM BASINDA, APRS101 spec'teki 3 base-91 bayt (irtifa+10000,
    // metre) + sonlandirici '}' bulunabilir (Dire Wolf decode_aprs.c altitude mantigiyla
    // ayni kural). Bu 4 bayt GERCEK/okunabilir yorum metninin PARCASI DEGILDIR - yanlislikla
    // "4#}439.275MHz..." gibi gosterilmemesi icin, 4. bayt '}' ve ondan ONCEKI 3 bayt
    // yazdirilabilir base-91 araliginda (33-126) ise bu 4 bayt atilir, geriye SADECE
    // '}'den SONRAKI serbest metin yorum olarak birakilir.
    if (rawComment.length() >= 4 && rawComment.charAt(3) == '}') {
      uint8_t a0 = (uint8_t)rawComment.charAt(0);
      uint8_t a1 = (uint8_t)rawComment.charAt(1);
      uint8_t a2 = (uint8_t)rawComment.charAt(2);
      if (a0 >= 33 && a0 <= 126 && a1 >= 33 && a1 <= 126 && a2 >= 33 && a2 <= 126) {
        rawComment.remove(0, 4);
      }
    }
    out.comment = trimStr(rawComment);
  }
  out.valid = true;
  return true;
}

// === Main parser entry ===
inline ParsedAPRS parseAPRS(const String &pkt) {
  ParsedAPRS out;
  out.raw = pkt;
  out.ok = false;

  Header h = parseHeader(pkt);
  out.header = h;
  if (!h.valid) {
    out.type = "invalid";
    return out;
  }

  String info = trimStr(h.info);
  if (info.length() == 0) {
    out.type = "empty";
    return out;
  }

  char c = info.charAt(0);
  
  // Position
  if (c == '!' || c == '=' || c == '/' || c == '@') {
    // Check if compressed (symbol table follows marker, then 4 chars of lat)
    if (info.length() >= 10 && (info.charAt(1) == '/' || info.charAt(1) == '\\')) {
       if (parseCompressedPosition(info.substring(1), out.pos)) {
         out.type = "position";
         out.ok = true;
         return out;
       }
    }
    if (parseUncompressedPosition(info, out.pos)) {
      out.type = "position";
      out.ok = true;
      return out;
    }
  }

  // Mic-E (DTI ' veya `) - BILEREK Weather/diger "catch-all" kontrollerden ONCE yapilir:
  // parseWeather() asagida bilgi alaninda herhangi bir yerde 'c'/'s'/'b' karakteri gecen
  // HER SEYI (>=10 bayt ise) hava durumu sayar - Mic-E'nin rastgele ikili baytlari neredeyse
  // her zaman bu karakterlerden birini icerir ve Mic-E paketi parseMicE'ye hic ulasamadan
  // yanlislikla "weather" tipine kapilirdi (pos hicbir zaman doldurulmazdi). Position DTI'leri
  // (!/=/@/) zaten yukarida ayristirildigi icin, ' ve ` burada kontrol edilmesi gereken TEK
  // pozisyon-tasiyan DTI turudur.
  if (c == '\'' || c == '`') {
    if (parseMicE(h, out.pos)) {
      out.type = "mic-e";
      out.ok = true;
      return out;
    }
  }

  // Message or Bulletin
  if (c == ':') {
    if (parseMessage(info, h, out.msg)) {
      if (out.msg.toCall.startsWith("BLN") || out.msg.toCall.startsWith("ANN")) {
        out.type = "bulletin";
      } else {
        out.type = "message";
      }
      out.ok = true;
      return out;
    }
  }

  // Query
  if (c == '?') {
    out.type = "query";
    out.ok = true;
    return out;
  }

  // Capabilities
  if (c == '<') {
    out.type = "capabilities";
    out.ok = true;
    return out;
  }

  // User-Defined
  if (c == '{') {
    out.type = "user_defined";
    out.ok = true;
    return out;
  }

  // Third-Party
  if (c == '}') {
    out.type = "third_party";
    out.ok = true;
    return out;
  }

  // Telemetry
  if (info.startsWith("T#")) {
    if (parseTelemetry(info, out.telemetry)) {
      out.type = "telemetry";
      out.ok = true;
      return out;
    }
  }


  // Status
  if (c == '>') {
    String statusText;
    if (parseStatus(info, out.pos, statusText)) {
      out.type = "status";
      out.ok = true;
      out.pos.comment = statusText;
      return out;
    }
  }

  // Object
  if (c == ';') {
    if (parseObject(info, out.pos)) {
      out.type = "object";
      out.ok = true;
      return out;
    }
  }

  // Item
  if (c == ')') {
    if (parseItem(info, out.pos)) {
      out.type = "item";
      out.ok = true;
      return out;
    }
  }

  // Weather (can be combined with position) - Mic-E YUKARIDA (Position bloğundan hemen
  // sonra) zaten elendi, buraya ulasan hicbir sey Mic-E olamaz.
  if (parseWeather(info, out.weather)) {
    out.type = "weather";
    out.ok = true;
    return out;
  }

  out.type = "other";
  out.ok = true;
  return out;
}
