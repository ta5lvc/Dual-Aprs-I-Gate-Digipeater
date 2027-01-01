#include "Lora_globals.h"
#include <ctype.h>
#include <string.h>
#include "eeprom_mutex.h"

/* Donus degeri, en az bir byte'in gercekten degistigini (dolayisiyla
 * EEPROM.commit() cagirmaya deger oldugunu) belirtir. EEPROM.write() emulated
 * flash'ta sadece RAM kopyasini kirletir - asil flash asinmasi commit()
 * sirasinda olusur, bu yuzden dirty-check burada (yazimdan once) yapiliyor.
 * Boylece ayni deger tekrar tekrar (orn. web formu her POST'ta) yazilsa bile
 * flash'a gercekten commit edilmez - emulated EEPROM'un sinirli yazma
 * dongusu (~100k) omrunu uzatir. */
bool loraEepromWriteStringSafe(uint16_t addr, const char* str, uint8_t maxLen) {
  eepromLock(); // AFSK tarafinin (eeprom_store.cpp) ayni EEPROM blob'una es zamanli
                // erisimiyle yarisa girmesin (bkz. eeprom_mutex.h)
  bool changed = false;
  for (uint8_t i = 0; i < maxLen; i++) {
    uint8_t newByte = (uint8_t)str[i];
    if (EEPROM.read(addr + i) != newByte) {
      EEPROM.write(addr + i, newByte);
      changed = true;
    }
    if (str[i] == '\0') break;
  }
  eepromUnlock();
  return changed;
}

void loraEepromReadStringSafe(uint16_t addr, char* buffer, uint8_t maxLen) {
  eepromLock();
  for (uint8_t i = 0; i < maxLen; i++) {
    uint8_t val = EEPROM.read(addr + i);
    if (val == 0 || val == 0xFF) {
      buffer[i] = '\0';
      break;
    }
    buffer[i] = (char)val;
  }
  buffer[maxLen] = '\0';
  eepromUnlock();
}

/* Aktif WiFi modunu EEPROM'dan oku: 0=Ev (statik IP destekli), 1=GSM (DHCP).
 * Gecersiz/hic ayarlanmamis deger (0xFF) varsayilan olarak Ev (0) sayilir. */
uint8_t readWifiMode() {
  uint8_t mode = EEPROM.read(EEPROM_ADDR_WIFI_MODE);
  return (mode == 1) ? 1 : 0;
}

/* Calisma modunu EEPROM'dan oku: 0=Sadece I-Gate, 1=Sadece Digipeat, 2=Ikisi de,
 * 3=I-Gate (AFSK Cagrisiyla Gate Et). Gecersiz/hic ayarlanmamis deger (0xFF)
 * varsayilan olarak 2 (Ikisi de) sayilir - eski cihazlarda EEPROM'da bu alan hic
 * yazilmamis olabilir, mevcut davranisi bozmaz. */
uint8_t readOpMode() {
  uint8_t mode = EEPROM.read(EEPROM_ADDR_OPMODE);
  return (mode <= 3) ? mode : 2;
}

/* Basindaki/sonundaki bosluklari kaldirir ve buyuk harfe cevirir - yerinde,
 * ek tahsis yapmadan (her RX paketinde cagrildigindan String tabanli
 * trim/toUpperCase'in tekrarli heap alloc/free yuku onlenir). */
static void normalizeCallToken(char* s) {
  size_t len = strlen(s);
  size_t start = 0;
  while (start < len && isspace((unsigned char)s[start])) start++;
  size_t end = len;
  while (end > start && isspace((unsigned char)s[end - 1])) end--;
  size_t outLen = end - start;
  if (start > 0) memmove(s, s + start, outLen);
  s[outLen] = '\0';
  for (size_t i = 0; i < outLen; i++) s[i] = (char)toupper((unsigned char)s[i]);
}

/* Verilen cagri isaretinin I-Gate kara listesinde olup olmadigini kontrol eder.
 * EEPROM_ADDR_BLACKLIST virgulle ayrilmis girisler tutar (orn. "TA1ABC,TA2XYZ-9").
 * Karsilastirma buyuk/kucuk harf duyarsizdir. SSID'siz girilen bir kayit
 * (orn. "TA1ABC"), o kok cagri isaretinin TUM SSID'lerini de kapsar
 * (TA1ABC-9 "TA1ABC" girisiyle eslesir); SSID'li bir kayit (orn. "TA1ABC-9")
 * sadece tam o SSID ile eslesir. */
static bool matchesBlacklist(char* listBuf, const char* call, size_t callLen) {
  char* saveptr = nullptr;
  char* tok = strtok_r(listBuf, ",", &saveptr);
  while (tok != nullptr) {
    normalizeCallToken(tok);
    if (tok[0] != '\0') {
      if (strcmp(tok, call) == 0) return true;
      // SSID'siz kayit: kok cagri isaretinin herhangi bir SSID'siyle eslesir
      if (strchr(tok, '-') == nullptr) {
        size_t tokLen = strlen(tok);
        if (callLen > tokLen && call[tokLen] == '-' && strncmp(tok, call, tokLen) == 0) {
          return true;
        }
      }
    }
    tok = strtok_r(nullptr, ",", &saveptr);
  }
  return false;
}

/* AFSK tarafinin kendi (ayri EEPROM alaninda/web sayfasinda tutulan) kara listesi -
 * bkz. Afsk_globals.h / 1200Baud_AFSK_LORA_APRS_I_Gate_v1.0.1.ino: isBlacklisted().
 * Tek istasyonda iki radyo oldugundan, operator bir istasyonu bir taraftan
 * engelleyince otomatik olarak diger taraftan da engellenmesini bekler - bu yuzden
 * isCallsignBlacklisted() (LoRa girisi) burada AFSK listesini de kontrol eder. */
extern String blacklist_calls;

bool isCallsignBlacklisted(const char* callsign) {
  if (!callsign || strlen(callsign) == 0) return false;

  char call[EEPROM_LEN_CALLSIGN + 4] = {0};
  strncpy(call, callsign, sizeof(call) - 1);
  normalizeCallToken(call);
  size_t callLen = strlen(call);

  char listBuf[EEPROM_LEN_BLACKLIST + 1] = {0};
  loraEepromReadStringSafe(EEPROM_ADDR_BLACKLIST, listBuf, EEPROM_LEN_BLACKLIST);
  if (strlen(listBuf) > 0 && matchesBlacklist(listBuf, call, callLen)) return true;

  if (blacklist_calls.length() > 0) {
    char afskListBuf[EEPROM_LEN_BLACKLIST + 1] = {0};
    strncpy(afskListBuf, blacklist_calls.c_str(), sizeof(afskListBuf) - 1);
    if (matchesBlacklist(afskListBuf, call, callLen)) return true;
  }

  return false;
}

uint32_t readIGatePeriodMinutes() {
  char timeBuf[EEPROM_LEN_TIME + 1] = {0};
  loraEepromReadStringSafe(EEPROM_ADDR_TIME, timeBuf, EEPROM_LEN_TIME);
  uint32_t minutes = atoi(timeBuf);
  if (minutes == 0) minutes = 5;
  return minutes;
}

uint32_t readEepromUInt(int addr) {
  uint32_t value = 0;
  for (int i = 0; i < 4; ++i) {
    value |= ((uint32_t)EEPROM.read(addr + i)) << (i * 8);
  }
  return value;
}

// DIKKAT (birlesik sketch sonrasi): Bu fonksiyon cagrildiginda EEPROM.begin(1024)
// ile RE-INIT yapmaya CALISIR ve adres 0..1023'u sifirlar - ama artik LoRa'nin
// gercek adresleri LORA_EEPROM_BASE (0x4B0) ile kaydirildigi icin bu satirlar
// AFSK projesinin KENDI EEPROM alanini (0x000-0x4AF) siler, LoRa alanini DEGIL!
// Fonksiyon hicbir yerden otomatik cagrilmiyor (eskiden de .ino'da yorum satiriydi:
// "//clearEEPROM_512();"), yine de bilerek/yanlislikla cagrilirsa veri kaybini
// onlemek icin burada devre disi birakildi - gerekirse LORA_EEPROM_BASE..LORA_EEPROM_BASE+1024
// araligini silecek sekilde elle guncellenmeli.
void clearEEPROM() {
  Serial.println(F("[UYARI] clearEEPROM() birlesik sketch'te devre disi - AFSK EEPROM alanini silmemek icin cagrisi engellendi."));
}

void printSETTIGATEfromEEPROM() {
  char buf[71];

  loraEepromReadStringSafe(EEPROM_ADDR_CALLSIGN, buf, EEPROM_LEN_CALLSIGN);
  Serial.print("CALLSIGN: "); Serial.println(buf);

  loraEepromReadStringSafe(EEPROM_ADDR_LATI, buf, EEPROM_LEN_LATI);
  Serial.print("LATITUDE: "); Serial.println(buf);

  loraEepromReadStringSafe(EEPROM_ADDR_LONG, buf, EEPROM_LEN_LONG);
  Serial.print("LONGITUDE: "); Serial.println(buf);

  loraEepromReadStringSafe(EEPROM_ADDR_TABLO, buf, EEPROM_LEN_TABLO);
  Serial.print("TABLO: "); Serial.println(buf);

  loraEepromReadStringSafe(EEPROM_ADDR_ICON, buf, EEPROM_LEN_ICON);
  Serial.print("ICON: "); Serial.println(buf);

  loraEepromReadStringSafe(EEPROM_ADDR_TUR, buf, EEPROM_LEN_TUR);
  Serial.print("TUR: "); Serial.println(buf);

  loraEepromReadStringSafe(EEPROM_ADDR_COMMENT, buf, EEPROM_LEN_COMMENT);
  Serial.print("COMMENT: "); Serial.println(buf);

  loraEepromReadStringSafe(EEPROM_ADDR_STATUS, buf, EEPROM_LEN_STATUS);
  Serial.print("STATUS: "); Serial.println(buf);

  char digiStr[8]    = {0};
  loraEepromReadStringSafe(EEPROM_ADDR_DIGI, digiStr, EEPROM_LEN_DIGI);
  Serial.print("DIGI: "); Serial.println(digiStr);

  loraEepromReadStringSafe(EEPROM_ADDR_RESTART, buf, EEPROM_LEN_RESTART);
  Serial.print("RESTART: "); Serial.println(buf);

  loraEepromReadStringSafe(EEPROM_ADDR_TIME, buf, EEPROM_LEN_TIME);
  Serial.print("TIME: "); Serial.println(buf);

  loraEepromReadStringSafe(EEPROM_ADDR_PASS, buf, EEPROM_LEN_PASS);
  Serial.print("PASS: "); Serial.println(buf);

  loraEepromReadStringSafe(EEPROM_ADDR_PORT, buf, EEPROM_LEN_PORT);
  Serial.print("PORT: "); Serial.println(buf);

  loraEepromReadStringSafe(EEPROM_ADDR_SERVER, buf, EEPROM_LEN_SERVER);
  Serial.print("SERVER: "); Serial.println(buf);

  loraEepromReadStringSafe(EEPROM_ADDR_WIFI1, buf, EEPROM_LEN_WIFI1);
  Serial.print("WIFI: "); Serial.println(buf);

  loraEepromReadStringSafe(EEPROM_ADDR_PASS1, buf, EEPROM_LEN_PASS1);
  Serial.print("WIFI PASS: "); Serial.println(buf);

  loraEepromReadStringSafe(EEPROM_ADDR_WIFI2, buf, EEPROM_LEN_WIFI2);
  Serial.print("WIFI GSM: "); Serial.println(buf);

  Serial.print("WIFI MODE: "); Serial.println(readWifiMode() == 1 ? "GSM" : "Ev");

  loraEepromReadStringSafe(EEPROM_ADDR_STATIC_IP, buf, EEPROM_LEN_STATIC_IP);
  Serial.print("STATIC IP: "); Serial.println(strlen(buf) > 0 ? buf : "(DHCP)");

  char freqStr[16] = {0};
  char bwStr[16]   = {0};
  char sfStr[8]    = {0};
  char crStr[8]    = {0};

  loraEepromReadStringSafe(EEPROM_ADDR_LORAFREQ,   freqStr, EEPROM_LEN_LORAFREQ);
  loraEepromReadStringSafe(EEPROM_ADDR_BANDWIDTH,  bwStr,   EEPROM_LEN_BANDWIDTH);
  loraEepromReadStringSafe(EEPROM_ADDR_SPREADING,  sfStr,   EEPROM_LEN_SPREADING);
  loraEepromReadStringSafe(EEPROM_ADDR_CODINGRATE, crStr,   EEPROM_LEN_CODINGRATE);

  float freqValue = atof(freqStr);
  if (freqValue > 1000.0f) freqValue /= 1000.0f;

  uint32_t bw_khz    = atol(bwStr);
  uint8_t sf         = atoi(sfStr);
  uint8_t cr         = atoi(crStr);

  if (freqValue < 430.0f || freqValue > 470.0f)
    freqValue = 433.775f;

  if (bw_khz == 0)
    bw_khz = 125;

  if (sf < 5 || sf > 12)
    sf = 12;

  if (cr < 5 || cr > 8)
    cr = 5;

  Serial.println(F(" == = LoRa OKUNAN AYARLAR == = "));
  Serial.print(F("Frequency  : ")); Serial.print(freqValue, 3); Serial.println(F(" MHz"));
  Serial.print(F("Bandwidth  : ")); Serial.print(bw_khz); Serial.println(F(" kHz"));
  Serial.print(F("Spreading  : ")); Serial.println(sf);
  Serial.print(F("CodingRate : ")); Serial.println(cr);
}
