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
  if (info.length() < 20 || info.charAt(0) != ';') return false;
  // Format: ;OBJECTname*DDHHMMhLLLL.LLn/YYYYY.YYwS
  // Just use uncompressed logic on the part after name
  int star = info.indexOf('*');
  if (star < 0) return false;
  return parseUncompressedPosition(info.substring(star + 1), posOut);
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

// === Mic-E (detection) ===
inline bool parseMicE(const Header &h, Position &out) {
  // Mic-E is encoded in the destination callsign and info field.
  // This is very complex to decode fully without a large table.
  // For now, we detect it by 'to' field starting with 'AP' or 'SPC' 
  // and info field containing binary data.
  if (h.to.startsWith("AP") || h.to.startsWith("SPC")) {
     if (h.info.length() > 0 && (uint8_t)h.info.charAt(0) >= 0x1C) {
        // out.valid = true; // Mark as valid if we want to gate it raw
        return true;
     }
  }
  return false;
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

  // Weather (can be combined with position)
  if (parseWeather(info, out.weather)) {
    out.type = "weather";
    out.ok = true;
    return out;
  }
  
  // Mic-E
  if (parseMicE(h, out.pos)) {
    out.type = "mic-e";
    out.ok = true;
    return out;
  }

  out.type = "other";
  out.ok = true;
  return out;
}
