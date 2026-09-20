#include "Lora_globals.h"
#include "AprsParser.h"

/* Telemetri (TX/RX/DIGI/CONN/VBAT) - sadece bu dosya icinde kullaniliyor */
static uint16_t telemetrySeq = 0;
static bool telemetryDefsSent = false;

void sendIGatePosition() {

  /* EEPROM BUFFERLARI */
  char cs[EEPROM_LEN_CALLSIGN + 1] = {0};
  char tr[EEPROM_LEN_TUR + 1]      = {0};
  char lati[EEPROM_LEN_LATI + 1]   = {0};
  char lon[EEPROM_LEN_LONG + 1]    = {0};
  char tb[EEPROM_LEN_TABLO + 1]    = {0};
  char ic[EEPROM_LEN_ICON + 1]     = {0};
  char cm[EEPROM_LEN_COMMENT + 1]  = {0};

  loraEepromReadStringSafe(EEPROM_ADDR_CALLSIGN, cs, EEPROM_LEN_CALLSIGN);
  loraEepromReadStringSafe(EEPROM_ADDR_TUR,      tr, EEPROM_LEN_TUR);
  loraEepromReadStringSafe(EEPROM_ADDR_LATI,     lati, EEPROM_LEN_LATI);
  loraEepromReadStringSafe(EEPROM_ADDR_LONG,     lon,  EEPROM_LEN_LONG);
  loraEepromReadStringSafe(EEPROM_ADDR_TABLO,    tb,   EEPROM_LEN_TABLO);
  loraEepromReadStringSafe(EEPROM_ADDR_ICON,     ic,   EEPROM_LEN_ICON);
  loraEepromReadStringSafe(EEPROM_ADDR_COMMENT,  cm,   EEPROM_LEN_COMMENT);

  /* STRING DÖNÜŞÜM */
  String callsign = String(cs);   callsign.trim();
  String tur      = String(tr);   tur.trim();
  String lat      = String(lati); lat.trim();
  String lonStr   = String(lon);  lonStr.trim();
  String tablo    = String(tb);   tablo.trim();
  String icon     = String(ic);   icon.trim();
  String comment  = String(cm);   comment.trim();

  /* KONTROLLER */
  if (callsign.length() < 3) {
    Serial.println(F("HATA: Callsign gecersiz"));
    return;
  }

  if (lat.length() < 7 || lonStr.length() < 8) {
    Serial.println(F("HATA: Latitude / Longitude gecersiz"));
    return;
  }

  if (tur.length() == 0)   tur = "!";
  if (tablo.length() == 0) tablo = "/";
  if (icon.length() == 0)  icon  = ">";

  /* APRS POSITION PAKETI */
  char msgBuf[256];

  // LoRa RF icin paket (TCPIP* path olmadan). I-Gate aktifken (Sadece I-Gate / I-Gate+Digi)
  // ayni bilgi zaten APRS-IS'e dogrudan TCP ile gonderiliyor - RF'ten duyan BASKA bir
  // i-gate'in bu paketi tekrar internete gate etmesini (cift kayit/duplicate) engellemek
  // icin path'e NOGATE eklenir. Sadece Digipeat modunda (APRS-IS baglantisi yok) gerek yok.
  String rfPathSuffix = (readOpMode() == 1) ? "" : ",NOGATE";
  snprintf(msgBuf, sizeof(msgBuf), "%s>APLIFP%s:%s%s%s%s%s %s",
           callsign.c_str(), rfPathSuffix.c_str(), tur.c_str(), lat.c_str(), tablo.c_str(), lonStr.c_str(), icon.c_str(), comment.c_str());
  String msgRF = msgBuf;

  // APRS-IS icin paket (TCPIP* path ile)
  snprintf(msgBuf, sizeof(msgBuf), "%s>APLIFP,TCPIP*:%s%s%s%s%s %s",
           callsign.c_str(), tur.c_str(), lat.c_str(), tablo.c_str(), lonStr.c_str(), icon.c_str(), comment.c_str());
  String msgIS = msgBuf;

  /* LoRa RF GONDERIMI */
  if (msgRF.length()) {
    if (sendMessage(msgRF)) {
      Serial.println(F("I-Gate konum paketi LoRa'dan gonderildi"));
    }
  }

  /* APRS-IS TCP GONDERIMI */
  if (aprsClient.connected() && msgIS.length()) {
    if (aprsClient.println(msgIS) > 0) {
      aprsIsCount++;
      lastAprsDataMs = millis();
      Serial.println(F("I-Gate konum paketi APRS-IS'e gonderildi"));
    } else {
      Serial.println(F("[APRS-IS] Gonderim basarisiz (0 byte yazildi)."));
    }
  } else {
    Serial.println(F("[APRS-IS] Bagli degil, konum APRS-IS'e gonderilemedi."));
  }
}

void sendIGateStatus() {

  String uptimeStr = loraGetUptimeString();

  /* Serial’a yaz */
  Serial.println("I-Gate Uptime: " + uptimeStr);

  /* EEPROM BUFFERLARI */
  char cs[EEPROM_LEN_CALLSIGN + 1] = {0};
  char st[EEPROM_LEN_STATUS + 1]   = {0};

  loraEepromReadStringSafe(EEPROM_ADDR_CALLSIGN, cs, EEPROM_LEN_CALLSIGN);
  loraEepromReadStringSafe(EEPROM_ADDR_STATUS,   st, EEPROM_LEN_STATUS);

  /* STRING DÖNÜŞÜM */
  String callsign = String(cs); callsign.trim();
  String statu    = String(st); statu.trim();

  /* KONTROLLER */
  if (callsign.length() < 3) {
    Serial.println(F("HATA: Callsign gecersiz"));
    return;
  }

  /* APRS STATUS PAKETI (uptime en sonda) */
  char packetBuf[256];

  // LoRa RF icin paket (TCPIP* path olmadan). Ayni NOGATE mantigi (bkz. sendIGatePosition()).
  String rfPathSuffix = (readOpMode() == 1) ? "" : ",NOGATE";
  snprintf(packetBuf, sizeof(packetBuf), "%s>APLIFP%s:>%s RX:%d TX:%d DG:%d CN:%d UP:%s",
           callsign.c_str(), rfPathSuffix.c_str(), statu.c_str(), loraRxCount, loraTxCount, loraDigipeatCount, connCount, uptimeStr.c_str());
  String packetRF = packetBuf;

  // APRS-IS icin paket (TCPIP* path ile)
  snprintf(packetBuf, sizeof(packetBuf), "%s>APLIFP,TCPIP*:>%s RX:%d TX:%d DG:%d CN:%d UP:%s",
           callsign.c_str(), statu.c_str(), loraRxCount, loraTxCount, loraDigipeatCount, connCount, uptimeStr.c_str());
  String packetIS = packetBuf;

  /* LoRa RF GONDERIMI */
  if (packetRF.length()) {
    if (sendMessage(packetRF)) {
      Serial.println(F("I-Gate STATUS paketi LoRa'dan gonderildi"));
    }
  }

  /* APRS-IS TCP GONDERIMI */
  if (aprsClient.connected() && packetIS.length()) {
    if (aprsClient.println(packetIS) > 0) {
      aprsIsCount++;
      lastAprsDataMs = millis();
      Serial.println(F("I-Gate STATUS paketi APRS-IS'e gonderildi"));
    } else {
      Serial.println(F("[APRS-IS] Gonderim basarisiz (0 byte yazildi)."));
    }
  } else {
    Serial.println(F("[APRS-IS] Bagli degil, STATUS APRS-IS'e gonderilemedi."));
  }
}

/* APRS Telemetri tanim paketleri (PARM./UNIT./EQNS.) - aprs.fi'nin degerleri
 * dogru etiketle/olcekle gostermesi icin bir kere gonderilmesi yeterlidir.
 * Kanallar: 1=TX 2=RX 3=DIGI 4=CONN 5=VBAT(centivolt->volt donusumu EQNS ile) */
void loraSendTelemetryDefinitions() {
  char cs[EEPROM_LEN_CALLSIGN + 1] = {0};
  loraEepromReadStringSafe(EEPROM_ADDR_CALLSIGN, cs, EEPROM_LEN_CALLSIGN);
  String callsign = String(cs); callsign.trim();
  if (callsign.length() < 3) return;

  // Adressee alani APRS spec geregi 9 karaktere bosluk ile tamamlanmali
  String addr = callsign;
  while (addr.length() < 9) addr += ' ';

  char buf[256];

  snprintf(buf, sizeof(buf), "%s>APLIFP::%s:PARM.TX,RX,DIGI,CONN,VBAT",
           callsign.c_str(), addr.c_str());
  String parmPkt = buf;
  snprintf(buf, sizeof(buf), "%s>APLIFP::%s:UNIT.pkt,pkt,pkt,cnt,V",
           callsign.c_str(), addr.c_str());
  String unitPkt = buf;
  snprintf(buf, sizeof(buf), "%s>APLIFP::%s:EQNS.0,1,0,0,1,0,0,1,0,0,1,0,0,0.01,0",
           callsign.c_str(), addr.c_str());
  String eqnsPkt = buf;

  if (aprsClient.connected()) {
    aprsClient.println(parmPkt);
    aprsClient.println(unitPkt);
    aprsClient.println(eqnsPkt);
    Serial.println(F("[Telemetri] Tanim paketleri (PARM/UNIT/EQNS) APRS-IS'e gonderildi."));
  }
}

/* Standart APRS telemetri paketi: "CALL>APLIFP:T#seq,tx,rx,digi,conn,vbat_cV,00000000" */
void sendTelemetry() {
  char cs[EEPROM_LEN_CALLSIGN + 1] = {0};
  loraEepromReadStringSafe(EEPROM_ADDR_CALLSIGN, cs, EEPROM_LEN_CALLSIGN);
  String callsign = String(cs); callsign.trim();
  if (callsign.length() < 3) return;

  if (!telemetryDefsSent) {
    loraSendTelemetryDefinitions();
    telemetryDefsSent = true;
  }

  float vbat = readBatteryVoltage();
  int vbatCenti = (int)(vbat * 100.0f + 0.5f);

  telemetrySeq = (telemetrySeq + 1) % 1000;

  char msgBuf[256];

  // LoRa RF icin paket (TCPIP* path olmadan). Ayni NOGATE mantigi (bkz. sendIGatePosition()).
  String rfPathSuffix = (readOpMode() == 1) ? "" : ",NOGATE";
  snprintf(msgBuf, sizeof(msgBuf), "%s>APLIFP%s:T#%03u,%d,%d,%d,%d,%d,00000000",
           callsign.c_str(), rfPathSuffix.c_str(), telemetrySeq, loraTxCount, loraRxCount, loraDigipeatCount, connCount, vbatCenti);
  String telRF = msgBuf;

  // APRS-IS icin paket (TCPIP* path ile)
  snprintf(msgBuf, sizeof(msgBuf), "%s>APLIFP,TCPIP*:T#%03u,%d,%d,%d,%d,%d,00000000",
           callsign.c_str(), telemetrySeq, loraTxCount, loraRxCount, loraDigipeatCount, connCount, vbatCenti);
  String telIS = msgBuf;

  Serial.print(F("[Telemetri] VBAT: ")); Serial.print(vbat, 2); Serial.println(F(" V"));

  if (telRF.length()) {
    if (sendMessage(telRF)) {
      Serial.println(F("Telemetri paketi LoRa'dan gonderildi"));
    }
  }

  if (aprsClient.connected() && telIS.length()) {
    if (aprsClient.println(telIS) > 0) {
      aprsIsCount++;
      lastAprsDataMs = millis();
      Serial.println(F("Telemetri paketi APRS-IS'e gonderildi"));
    } else {
      Serial.println(F("[APRS-IS] Gonderim basarisiz (0 byte yazildi)."));
    }
  } else {
    Serial.println(F("[APRS-IS] Bagli degil, telemetri APRS-IS'e gonderilemedi."));
  }
}

void handleIGateTx() {
  uint32_t now = millis();

  // Periyodu her seferinde EEPROM'dan oku (web arayuzuyle degistirilirse aninda etki eder)
  uint32_t periodMin = readIGatePeriodMinutes();  // dakika cinsinden, min=1
  uint32_t period    = periodMin * 60UL * 1000UL;

  // Periyodik konum gonderimi
  if ((now - lastIGateTxMillis) >= period) {
    lastIGateTxMillis = now;

    Serial.print(F("IGATE periyot doldu ("));
    Serial.print(periodMin);
    Serial.println(F(" dk), konum paketi gonderiliyor"));
    sendIGatePosition();

    // Status paketini 30 sn sonraya zamanla
    statusScheduled = true;
    statusScheduleMillis = now;
  }

  // Zamanlanmis status paketi
  if (statusScheduled && (now - statusScheduleMillis) >= STATUS_DELAY_MS) {
    statusScheduled = false;
    Serial.println(F("Zamanlanmis I-Gate status paketi gonderiliyor..."));
    sendIGateStatus();
    Serial.println(F("Telemetri paketi gonderiliyor..."));
    sendTelemetry();
  }
}


String addIGateToPacket(const ParsedAPRS& p) {
  char igateCall[EEPROM_LEN_CALLSIGN + 1] = {0};
  loraEepromReadStringSafe(EEPROM_ADDR_CALLSIGN, igateCall, EEPROM_LEN_CALLSIGN);

  String newHeader = String(p.header.from) + ">" + String(p.header.to);

  // qAO: paket RF'ten dogrudan duyuldu ve digipeat edilmeden (path degistirilmeden)
  // APRS-IS'e gate edildi. qAR sadece igate kendisi digipeat ettiginde (kendi call'unu
  // path'e * ile eklediginde) kullanilir - bkz. tryDigipeat().
  if (p.header.path.length() > 0) {
    newHeader += "," + p.header.path + ",qAO," + String(igateCall);
  } else {
    newHeader += ",qAO," + String(igateCall);
  }
  return newHeader + ":" + String(p.header.info);
}

/* APRS-IS'ten gelen ve bize (IGATE callsign) adresli mesaj paketlerini LoRa RF'e ilet.
 * APRS mesaj formati: "SRC>DST,PATH::ADDRESSEE:mesaj metni{seq}"
 * info kismi ":" ile baslar, ardindan 9 karakterlik (bosluk dolgulu) adressee, sonra ":" ve mesaj. */
void tryForwardIsMessage(const String& aprsLine) {
  char myCall[EEPROM_LEN_CALLSIGN + 1] = {0};
  loraEepromReadStringSafe(EEPROM_ADDR_CALLSIGN, myCall, EEPROM_LEN_CALLSIGN);
  if (strlen(myCall) == 0) return;

  int fromEnd = aprsLine.indexOf('>');
  int headerEnd = aprsLine.indexOf(':');
  if (fromEnd == -1 || headerEnd == -1 || headerEnd < fromEnd) return;

  String srcCall = aprsLine.substring(0, fromEnd);
  String info = aprsLine.substring(headerEnd + 1);

  // Mesaj paketi mi? ":ADDRESSEE:msg" -> en az 1(':')+9(addressee)+1(':') = 11 karakter
  if (info.length() < 11 || info[0] != ':' || info[10] != ':') return;

  String addressee = info.substring(1, 10);
  addressee.trim();
  if (!addressee.equalsIgnoreCase(myCall)) return; // bize adresli degil

  // Ayni mesaji tekrar tekrar RF'e basmamak icin basit dedup (APRS-IS bazen ayni paketi
  // birden fazla kez iletebilir - orn. istemci retry)
  if (info == String(lastIsMsgInfo)) return;
  strncpy(lastIsMsgInfo, info.c_str(), sizeof(lastIsMsgInfo) - 1);
  lastIsMsgInfo[sizeof(lastIsMsgInfo) - 1] = '\0';

  String rfPacket = srcCall + ">APLIFP," + String(myCall) + "*:" + info;

  Serial.print(F("[IS->RF] Bana adresli mesaj bulundu, RF'e iletiliyor: "));
  Serial.println(rfPacket);

  if (sendMessage(rfPacket)) {
    Serial.println(F("[IS->RF] Mesaj RF'e iletildi."));
  }
}

void processLoRaPacket() {
  if (!receivedFlag) return;
  receivedFlag = false;

  Serial.println(F("[LoRa] Interrupt tetiklendi, paket okunuyor..."));

  String packet;
  int state = Lora_Module.readData(packet);

  if (state != RADIOLIB_ERR_NONE || packet.isEmpty()) {
    if (state != RADIOLIB_ERR_NONE) {
      Serial.print(F("LoRa read failed, code: "));
      Serial.println(state);
    }
    Lora_Module.startReceive();
    return;
  }

  int idx = packet.indexOf("\x3c\xff\x01");
  if (idx != -1) packet.remove(0, idx + 3);


  loraRxCount++;
  triggerLoraRxLedBlink(); // RX LED (GPIO15): 3 kez kisa kisa yanip soner (AFSK'tan ayirt edilsin diye)

  float rssi = Lora_Module.getRSSI();
  float snr = Lora_Module.getSNR();
  float freqError = Lora_Module.getFrequencyError();
  lastRssi = rssi;
  lastSnr  = snr;

  Serial.printf("[RX#%d] RSSI:%.1fdBm SNR:%.1fdB FreqErr:%.1fHz | %s\n",
                loraRxCount, rssi, snr, freqError, packet.c_str());

  strncpy(lastLoRaPacket, packet.c_str(), sizeof(lastLoRaPacket) - 1);
  lastLoRaPacket[sizeof(lastLoRaPacket) - 1] = '\0';

  ParsedAPRS p = parseAPRS(packet);

  if (!p.ok) {
    Serial.println("[i - Gate] Paket APRS formatında değil veya geçersiz: " + packet);
    digitalWrite(Lora_Tx_Pin, LOW);
    digitalWrite(Lora_Rx_Pin, HIGH);
    Lora_Module.startReceive();
    return;
  }

  Serial.println("Ayrıştırılan APRS Tipi: " + p.type);
  Serial.println("Kaynak: " + p.header.from + " | Hedef: " + p.header.to);

  // Kara listedeki bir istasyondan gelen paket sistemde hicbir sekilde islenmez:
  // digipeat edilmez, APRS-IS'e gonderilmez. Sadece varligi loglanir,
  // paket tamamen yok sayilir (bkz. isCallsignBlacklisted(), config_store.cpp).
  if (isCallsignBlacklisted(p.header.from.c_str())) {
    Serial.println("[i-Gate] Kara listede: " + p.header.from + " - paket tamamen yok sayildi.");
    digitalWrite(Lora_Tx_Pin, LOW);
    digitalWrite(Lora_Rx_Pin, HIGH);
    Lora_Module.startReceive();
    return;
  }

  int digiCountBefore = loraDigipeatCount;
  tryDigipeat(packet);
  bool wasDigipeated = (loraDigipeatCount > digiCountBefore);

  bool gatedToIs = false;

  if (aprsClient.connected()) {
    String isPacket = addIGateToPacket(p);
    if (aprsClient.println(isPacket) > 0) {
      aprsIsCount++;
      lastAprsDataMs = millis(); // FIX: LoRa->IS gonderiminde zaman damgasini guncelle
      Serial.println("✅ Paket APRS-IS'e gönderildi: " + isPacket);
      gatedToIs = true;
    } else {
      Serial.println("[i-Gate] APRS-IS gonderimi basarisiz (0 byte yazildi)");
    }
  } else {
    Serial.println("[i-Gate] APRS-IS bağlantısı yok, paket gönderilemedi");
  }

  // Ring buffer'a kaydet
  {
    LoRaHistoryPacket& slot = lora_rx_history[lora_rx_history_index];
    String upStr = loraGetUptimeString();
    strncpy(slot.timeStr, upStr.c_str(), sizeof(slot.timeStr) - 1);
    slot.timeStr[sizeof(slot.timeStr) - 1] = '\0';
    strncpy(slot.data, packet.c_str(), sizeof(slot.data) - 1);
    slot.data[sizeof(slot.data) - 1] = '\0';
    slot.status = gatedToIs ? 2 : 0;  // 2=gate edildi, 0=lokal
    slot.digipeated = wasDigipeated;
    slot.rssi = rssi;
    slot.snr  = snr;
    lora_rx_history_index = (lora_rx_history_index + 1) % LORA_HISTORY_SIZE;
    if (lora_rx_history_count < LORA_HISTORY_SIZE) lora_rx_history_count++;
  }

  // Paylasilan OLED'de kisa sureli "LoRa PAKET ALINDI" bildirimi (processLoRaPacket()
  // Core0/loraTask baglaminda calisir, u8g2/I2C erisimi burada guvenli).
  triggerRxPacketFlash("LoRa", packet);

  digitalWrite(Lora_Tx_Pin, LOW);
  digitalWrite(Lora_Rx_Pin, HIGH);
  Lora_Module.startReceive();
}

/* Digipeat tekrar/dongu filtresi: son N digipeat edilen paketin (header+info)
 * basit bir hash'ini tutar. RF ortaminda ayni paket birden fazla istasyon
 * tarafindan tekrar tekrar duyulup digipeat edilebilir (paket firtinasi/loop);
 * bu olmadan tryDigipeat() her duydugunda tekrar yayin yapardi. */
#define DIGI_DEDUP_SIZE 16
static uint32_t digiSeenHashes[DIGI_DEDUP_SIZE] = {0};
static uint8_t  digiSeenIdx = 0;

static uint32_t fnv1aHash(const String& s) {
  uint32_t h = 2166136261UL;
  for (size_t i = 0; i < (size_t)s.length(); i++) {
    h ^= (uint8_t)s[i];
    h *= 16777619UL;
  }
  return h;
}

static bool digiAlreadySeen(const String& packet) {
  uint32_t h = fnv1aHash(packet);
  for (uint8_t i = 0; i < DIGI_DEDUP_SIZE; i++) {
    if (digiSeenHashes[i] == h) return true;
  }
  digiSeenHashes[digiSeenIdx] = h;
  digiSeenIdx = (digiSeenIdx + 1) % DIGI_DEDUP_SIZE;
  return false;
}

void tryDigipeat(const String& packet) {

  char myCallsign[EEPROM_LEN_CALLSIGN + 1] = {0};
  loraEepromReadStringSafe(EEPROM_ADDR_CALLSIGN, myCallsign, EEPROM_LEN_CALLSIGN);

  if (packet.startsWith(myCallsign)) return;

  uint8_t opMode = readOpMode();
  if (opMode == 0) return; // 0 = Sadece I-Gate, digipeat yapma

  String newPacket = packet;
  String callWithStar = String(myCallsign) + "*";

  int headerEnd = packet.indexOf(':');
  if (headerEnd == -1) return;
  String header = packet.substring(0, headerEnd);
  String payload = packet.substring(headerEnd);

  String newHeader = header;
  bool digipeated = false;


  if (header.indexOf("WIDE1-1") != -1 && header.indexOf("WIDE1-1*") == -1) {
    newHeader.replace("WIDE1-1", callWithStar);
    Serial.println(F("[Digi] WIDE1-1 bulundu, tekrar yayınlanıyor:"));
    digipeated = true;
  }

  else if (header.indexOf("WIDE2-2") != -1 && header.indexOf("WIDE2-2*") == -1) {
    newHeader.replace("WIDE2-2", "WIDE2-1");
    Serial.println(F("[Digi] WIDE2-2 bulundu, WIDE2-1'e düşürüldü:"));
    digipeated = true;
  }

  else if (header.indexOf("WIDE2-1") != -1 && header.indexOf("WIDE2-1*") == -1) {
    newHeader.replace("WIDE2-1", callWithStar);
    Serial.println(F("[Digi] WIDE2-1 bulundu, tekrar yayınlanıyor:"));
    digipeated = true;
  }

  if (digipeated) {
    // Dedup kontrolu burada, sadece gercekten digipeat edilecek paketler icin
    // yapilir - orijinal (islenmemis) paket hash'lenir. Boylece 16 girisilik
    // dedup tamponu WIDE path'i olmayan sıradan trafikle doldurulup asil
    // amacindan (ayni paketin tekrar tekrar RF'e basilmasini onlemek) sapmaz.
    if (digiAlreadySeen(packet)) {
      Serial.println(F("[Digi] Tekrar eden paket, atlaniyor (dedup)."));
      return;
    }

    newPacket = newHeader + payload;
    Serial.println(newPacket);

    // LoRa RF uzerinden digipeat
    if (sendMessage(newPacket)) {
      loraDigipeatCount++;
    }

    // APRS-IS'e de ilet: digipeated paketi qAR,IGATE formatinda gonder
    // Format: "N0CALL>APRS,MYCALL*,qAR,IGATE:payload"
    if (aprsClient.connected()) {
      String isPacket = newHeader + ",qAR," + String(myCallsign) + payload;
      if (aprsClient.println(isPacket) > 0) {
        aprsIsCount++;
        lastAprsDataMs = millis();
        Serial.print(F("[Digi] Digipeated paket APRS-IS'e gonderildi: "));
        Serial.println(isPacket);
      } else {
        Serial.println(F("[Digi] APRS-IS gonderimi basarisiz (0 byte yazildi)."));
      }
    } else {
      Serial.println(F("[Digi] APRS-IS bagli degil, digipeated paket IS'e gonderilemedi."));
    }
  }
}
