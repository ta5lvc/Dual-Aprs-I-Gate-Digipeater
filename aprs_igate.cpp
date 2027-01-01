#include "Lora_globals.h"
#include "AprsParser.h"

// DAR (narrow) extern: AFSK ile paylasilan hava durumu sorgu yardimcilari (weather_cmd.cpp,
// bkz. Afsk_globals.h). Lora_globals.h ile Afsk_globals.h AYNI ceviri biriminde birlikte
// include EDILEMEZ (EEPROM_ADDR_*/EEPROM_LEN_* makro cakismasi kurali, bkz. config.h'deki
// notlar) - o yuzden burada sadece bu iki fonksiyonun/degiskenin bildirimi narrow-extern
// ile alinir, linker seviyesinde gercek tanimlarina (weather_cmd.cpp) baglanir.
extern bool weather_cmd_enabled;
bool extractWeatherQuery(const String& rawText, String& outQuery);
bool lookupWeatherReply(const String& query, String& outReply);
// op_mode==3 ("I-Gate: AFSK Cagrisiyla"): LoRa'dan duyulan paketler kendi APRS-IS
// baglantisi/callsign'iyla DEGIL, AFSK'nin zaten acik olan baglantisina (AFSK'nin
// cagri isaretiyle login olmus) kuyruklanarak gate edilir - bkz. afsk_modem.cpp.
bool enqueue_is_packet(const String& pkt);

/* Telemetri (TX/RX/DIGI/CONN/VBAT) - sadece bu dosya icinde kullaniliyor */
static uint16_t telemetrySeq = 0;
static bool telemetryDefsSent = false;

// LoRa'nin RF'ten kendini "hazirim" diye bildiren ilk beacon'i gidene kadar false -
// sendIGatePosition() RF gonderimini bu bayrak VE LORA_FIRST_RF_BEACON_DELAY_MS ile
// kapilar (bkz. Lora_globals.h notu), APRS-IS gonderimi bundan HER ZAMAN bagimsizdir.
static bool firstLoraRfBeaconSent = false;

// Konum paketinin RF (NOGATE suffixli) govdesini olusturur - sendIGatePosition() ve
// handleIGateTx()'teki tek-seferlik 1-dakikalik RF anonsu AYNI insa mantigini paylasir.
static bool buildIGateRfPositionPayload(String& outMsgRF) {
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

  String callsign = String(cs);   callsign.trim();
  String tur      = String(tr);   tur.trim();
  String lat      = String(lati); lat.trim();
  String lonStr   = String(lon);  lonStr.trim();
  String tablo    = String(tb);   tablo.trim();
  String icon     = String(ic);   icon.trim();
  String comment  = String(cm);   comment.trim();

  if (callsign.length() < 3 || lat.length() < 7 || lonStr.length() < 8) return false;

  if (tur.length() == 0)   tur = "!";
  if (tablo.length() == 0) tablo = "/";
  if (icon.length() == 0)  icon  = ">";

  char msgBuf[256];
  String rfPathSuffix = (readOpMode() == 1) ? "" : ",NOGATE";
  snprintf(msgBuf, sizeof(msgBuf), "%s>APLIFP%s:%s%s%s%s%s %s",
           callsign.c_str(), rfPathSuffix.c_str(), tur.c_str(), lat.c_str(), tablo.c_str(), lonStr.c_str(), icon.c_str(), comment.c_str());
  outMsgRF = msgBuf;
  return true;
}

// Sistem acildiktan sonra LoRa'nin ilk RF "hazirim" beacon'ini bir kez gonderir - normal
// periyodik dongudan (handleIGateTx, EEPROM'daki dakika degerine gore) TAMAMEN BAGIMSIZ,
// sadece LORA_FIRST_RF_BEACON_DELAY_MS (1 dakika) dolunca tetiklenir. SADECE RF'e gider,
// APRS-IS'e TEKRAR gondermez (o zaten loraSetup()'ta baglanti kurulur kurulmaz gitmisti).
static void sendFirstLoraRfBeaconIfDue() {
  if (firstLoraRfBeaconSent || millis() < LORA_FIRST_RF_BEACON_DELAY_MS) return;
  firstLoraRfBeaconSent = true;

  String msgRF;
  if (!buildIGateRfPositionPayload(msgRF) || msgRF.length() == 0) return;
  Serial.println(F("[BEACON RF] LoRa ilk 'hazirim' beacon'i gonderiliyor (acilistan 1 dakika sonra)..."));
  if (sendMessage(msgRF)) {
    Serial.println(F("I-Gate konum paketi LoRa'dan gonderildi"));
  }
}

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

  /* LoRa RF GONDERIMI - sistem acildiktan sonra ilk RF beacon'i en az
     LORA_FIRST_RF_BEACON_DELAY_MS (1 dakika) gecmeden gonderilmez (pil ile calisirken
     ekran guc anahtarlarinin akim cekisiyle cakismamasi icin, bkz. Lora_globals.h notu).
     Bu fonksiyon boot'ta (loraSetup) VE periyodik dongude (handleIGateTx) cagrildigi icin,
     boot anindaki ilk cagrida RF burada atlanir - gercek ilk RF anonsu sendFirstLoraRfBeaconIfDue()
     tarafindan tam 1 dakikada, bu periyodik dongudan BAGIMSIZ olarak yapilir. */
  if (msgRF.length() && (firstLoraRfBeaconSent || millis() >= LORA_FIRST_RF_BEACON_DELAY_MS)) {
    firstLoraRfBeaconSent = true;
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

/* Web "LoRa Test Paketi Gonder" dugmesi icin: SADECE RF'ten (LoRa) tek seferlik bir
 * test paketi yollar - APRS-IS'e hicbir sey gondermez (saf RF/menzil testi amacli).
 * Callsign eksik/gecersizse sendMessage() hic cagrilmadan false doner. SADECE loraLoop()
 * icinden (loraTestTxRequested bayragi uzerinden) cagrilmalidir - bkz. Lora_globals.h'deki
 * notu (sendMessage() SX1268/RadioLib SPI'sini kullanir, bu da SADECE loraTask baglaminda
 * guvenlidir). */
bool sendLoraTestPacket() {
  char cs[EEPROM_LEN_CALLSIGN + 1] = {0};
  loraEepromReadStringSafe(EEPROM_ADDR_CALLSIGN, cs, EEPROM_LEN_CALLSIGN);
  String callsign = String(cs); callsign.trim();

  if (callsign.length() < 3) {
    Serial.println(F("[TEST TX] HATA: Callsign gecersiz, test paketi gonderilemedi."));
    return false;
  }

  // Ayni NOGATE mantigi (bkz. sendIGatePosition()/sendIGateStatus()): Sadece Digipeat
  // modu disinda, bu test paketinin baska bir I-Gate tarafindan yanlislikla APRS-IS'e
  // gate edilmemesi icin NOGATE eklenir (zaten bu fonksiyon kendisi APRS-IS'e hicbir
  // sey gondermiyor, sadece RF'teki digerlerinin davranisini kontrol eder).
  String rfPathSuffix = (readOpMode() == 1) ? "" : ",NOGATE";

  char buf[100];
  snprintf(buf, sizeof(buf), "%s>APLIFP%s:>Test Paketi - LoRa I-Gate #%d",
           callsign.c_str(), rfPathSuffix.c_str(), loraTxCount + 1);
  String packet = buf;

  Serial.println("[TEST TX] Test paketi gonderiliyor: " + packet);
  bool ok = sendMessage(packet);
  Serial.println(ok ? F("[TEST TX] Basarili.") : F("[TEST TX] Basarisiz!"));
  return ok;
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

  // LoRa'nin RF'ten kendini "hazirim" diye bildirmesi - normal periyodik dongudan
  // (yukarida, EEPROM'daki dakika degerine gore) TAMAMEN BAGIMSIZ, sadece acilistan
  // 1 dakika sonra bir kez tetiklenir (bkz. Lora_globals.h LORA_FIRST_RF_BEACON_DELAY_MS notu).
  // ONEMLI: BILEREK yukaridaki periyodik bloktan SONRA cagriliyor - periodMin=1 (minimum
  // izin verilen deger) ayarliysa, ilk periyodik dongu TAM OLARAK 1 dakikada ayni tikte
  // tetiklenebilir; sendIGatePosition() kendi icinde zaten "millis()>=LORA_FIRST_RF_BEACON_DELAY_MS"
  // kontrolu yaptigi icin o durumda RF'i KENDISI gonderip firstLoraRfBeaconSent'i true yapar -
  // asagidaki cagri bu bayragi gorup atlar, boylece ayni tikte CIFT RF gonderimi onlenir
  // (sira ONEMLI: eger bu cagri yukarida olsaydi o, firstLoraRfBeaconSent'i ONCE true yapar,
  // sonra yukaridaki periyodik blok da ayni bayragi "zaten hazir" sanip IKINCI kez gonderirdi).
  sendFirstLoraRfBeaconIfDue();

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
  triggerRxLedBlink(); // RX LED (GPIO38): RX_LED_BLINK_COUNT kez kisa kisa yanip soner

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

  if (p.type == "object") {
    Serial.println("[Obje] Ad: " + p.pos.objectName +
                    " | Durum: " + String(p.pos.objectKilled ? "SILINDI" : "AKTIF") +
                    " | Konum: " + String(p.pos.lat, 5) + "," + String(p.pos.lon, 5));
  }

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

  // --- APRS MESAJI ILE HAVA DURUMU KOMUTU (LoRa) ---
  // AFSK'nin aksine LoRa tarafinin ayri bir gercek-zamanli ses-isleme cekirdegi
  // (Core1/modemTask) yok - processLoRaPacket() zaten Core0/loraTask'in kendi
  // baglaminda, dogrudan (senkron) calisiyor. Bu yuzden AFSK'daki gibi bir cross-core
  // kuyruk gerekmiyor - HTTP cagrisi burada dogrudan yapilabilir. Bedel: cagri suren
  // birkac saniye boyunca (SX1268'in tek paketlik RX tamponu nedeniyle) ikinci bir
  // LoRa paketi kaybolabilir - nadir/kullanici tetikli bir komut oldugundan kabul
  // edilebilir (bkz. network.cpp: connectAprsIs() ayni sinif tercih).
  if (weather_cmd_enabled && p.type == "message" && p.msg.valid) {
    char myCall[EEPROM_LEN_CALLSIGN + 1] = {0};
    loraEepromReadStringSafe(EEPROM_ADDR_CALLSIGN, myCall, EEPROM_LEN_CALLSIGN);
    String addressee = p.msg.toCall; addressee.toUpperCase();
    String myCallUp = String(myCall); myCallUp.toUpperCase();

    String query;
    if (addressee == myCallUp && !p.msg.ack && extractWeatherQuery(p.msg.text, query)) {
      Serial.println("[HAVA] LoRa komutu alindi: " + p.header.from + " -> " + query);

      String reply;
      lookupWeatherReply(query, reply);

      String call9 = p.header.from;
      while (call9.length() < 9) call9 += " ";

      // Mesaj numarasi varsa ONCE ack gonderilir - gonderen istasyonun ayni komutu
      // tekrar tekrar retry etmesini onler (standart APRS mesajlasma kurali).
      // NOT: sendMessage() parametresi "String&" (const degil) - bir rvalue/gecici
      // String'i dogrudan baglayamaz, bu yuzden once adlandirilmis degiskenlere atanir
      // (bkz. tryForwardIsMessage() ayni sekilde yapiyor).
      if (p.msg.id.length() > 0) {
        String ackPkt = String(myCall) + ">APLIFP::" + call9 + ":ack" + p.msg.id;
        sendMessage(ackPkt);
      }
      String replyPkt = String(myCall) + ">APLIFP::" + call9 + ":" + reply;
      sendMessage(replyPkt);

      Serial.println("[HAVA] Cevap gonderildi -> " + p.header.from + ": " + reply);

      digitalWrite(Lora_Tx_Pin, LOW);
      digitalWrite(Lora_Rx_Pin, HIGH);
      Lora_Module.startReceive();
      return; // Hava komutu islendi - normal digipeat/gate akisina hic girmesin
    }
  }

  String digipeatedHeader;
  bool wasDigipeated = tryDigipeat(packet, digipeatedHeader);

  bool gatedToIs = false;

  // op_mode==3 ("I-Gate: AFSK Cagrisiyla"): LoRa kendi APRS-IS baglantisini/callsign'ini
  // KULLANMAZ - duyulan ham paket AFSK'nin zaten acik olan baglantisina kuyruklanir, server
  // qAR/qAO'yu AFSK'nin login call'una gore kendisi ekler (bkz. afsk_modem.cpp process_ax25_frame
  // ayni prensip). LoRa'nin kendi aprsClient baglantisi bu modda SADECE kendi konum/status/
  // telemetri beacon'u icin kullanilmaya devam eder (sendIGatePosition/Status/Telemetry).
  if (readOpMode() == 3) {
    gatedToIs = enqueue_is_packet(packet);
    if (gatedToIs) {
      Serial.println("✅ Paket AFSK I-Gate kuyruguna eklendi (AFSK cagrisiyla gate edilecek): " + packet);
    } else {
      Serial.println("[i-Gate] AFSK IS kuyrugu dolu, paket gonderilemedi");
    }
  } else if (aprsClient.connected()) {
    // IS'e gate edilen paket, RF'te digipeat edilip edilmedigine bakilmaksizin
    // HER ZAMAN orijinal (degistirilmemis) path + qAO + kendi call ile gider -
    // digipeat sirasinda path'te yapilan WIDEn-N->CALL* degisimi (tryDigipeat())
    // SADECE RF'e tekrar gonderilen kopyayi etkiler, APRS-IS'e giden kopyayi
    // etkilemez. Kullanici talebi: WIDE1-1/WIDE2-1 gibi aliaslar APRS-IS'teki
    // paketlerde oldugu gibi gorunsun (eskiden digipeat edilmisse qAR + path'teki
    // alias yerine CALL* kullaniliyordu, bu davranis kaldirildi).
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

/* Path'teki ilk kullanilmamis (yildizsiz) bilinen alias'i bulur: WIDEn-N ve
 * TRACEn-N (n=1..7, N=1..n) ile tek kullanimlik RELAY. Path soldan saga
 * islendigi icin segmentler arasinda ilk eslesen (en soldaki) alias secilir -
 * bu, gercek APRS digipeater davranisiyla ayni (alias'lar sirayla tuketilir).
 * N>1 ise sadece bir eksigine dusurulur (kendi call eklenmez); N==1 ise (veya
 * RELAY ise) alias kendi CALL* ile degistirilir ve hop tamamen tuketilir. */
static bool findDigipeatAlias(const String& header, String& outAlias, String& outReplacement, bool& outConsumed) {
  int searchFrom = header.indexOf('>');
  if (searchFrom == -1) return false;

  int pos = header.indexOf(',', searchFrom);
  while (pos != -1) {
    int segEnd = header.indexOf(',', pos + 1);
    String seg = (segEnd == -1) ? header.substring(pos + 1) : header.substring(pos + 1, segEnd);

    if (seg.length() > 0 && seg[seg.length() - 1] != '*') {
      if (seg == "RELAY") {
        outAlias = seg;
        outConsumed = true;
        return true;
      }
      const char* prefixes[] = {"WIDE", "TRACE"};
      for (uint8_t pi = 0; pi < 2; pi++) {
        String prefix = prefixes[pi];
        if (seg.startsWith(prefix) && seg.length() == prefix.length() + 3 && seg[prefix.length() + 1] == '-') {
          char nc = seg[prefix.length()];
          char Nc = seg[prefix.length() + 2];
          if (isDigit(nc) && isDigit(Nc)) {
            int n = nc - '0';
            int N = Nc - '0';
            if (n >= 1 && n <= 7 && N >= 1 && N <= n) {
              outAlias = seg;
              if (N == 1) {
                outConsumed = true;
              } else {
                outConsumed = false;
                outReplacement = prefix + String(n) + "-" + String(N - 1);
              }
              return true;
            }
          }
        }
      }
    }

    if (segEnd == -1) break;
    pos = segEnd;
  }
  return false;
}

bool tryDigipeat(const String& packet, String& outNewHeader) {

  char myCallsign[EEPROM_LEN_CALLSIGN + 1] = {0};
  loraEepromReadStringSafe(EEPROM_ADDR_CALLSIGN, myCallsign, EEPROM_LEN_CALLSIGN);

  if (packet.startsWith(myCallsign)) return false;

  uint8_t opMode = readOpMode();
  if (opMode == 0 || opMode == 3) return false; // 0/3 = digipeat yapilmayan I-Gate modlari

  String newPacket = packet;
  String callWithStar = String(myCallsign) + "*";

  int headerEnd = packet.indexOf(':');
  if (headerEnd == -1) return false;
  String header = packet.substring(0, headerEnd);
  String payload = packet.substring(headerEnd);

  String newHeader = header;
  bool digipeated = false;

  String alias, replacement;
  bool consumed = false;
  if (findDigipeatAlias(header, alias, replacement, consumed)) {
    if (consumed) {
      newHeader.replace(alias, callWithStar);
      Serial.println("[Digi] " + alias + " bulundu, tekrar yayınlanıyor:");
    } else {
      newHeader.replace(alias, replacement);
      Serial.println("[Digi] " + alias + " bulundu, " + replacement + "'e düşürüldü:");
    }
    digipeated = true;
  }

  if (digipeated) {
    // Dedup kontrolu burada, sadece gercekten digipeat edilecek paketler icin
    // yapilir - orijinal (islenmemis) paket hash'lenir. Boylece 16 girisilik
    // dedup tamponu WIDE path'i olmayan sıradan trafikle doldurulup asil
    // amacindan (ayni paketin tekrar tekrar RF'e basilmasini onlemek) sapmaz.
    if (digiAlreadySeen(packet)) {
      Serial.println(F("[Digi] Tekrar eden paket, atlaniyor (dedup)."));
      return false;
    }

    newPacket = newHeader + payload;
    Serial.println(newPacket);

    // LoRa RF uzerinden digipeat
    if (sendMessage(newPacket)) {
      loraDigipeatCount++;
    }

    // APRS-IS iletimi artik processLoRaPacket icerisinde wasDigipeated
    // bayragina gore merkezi olarak yapilmaktadir (cift gonderimi engellemek
    // ve path icermeyen qAR formatina uymak adina). Path'te kendi call*'imizin
    // yer aldigi GUNCELLENMIS header'i geri dondururuz ki qAR paketi standart
    // APRS-IS konvansiyonuna uygun sekilde gercek digipeat path'ini gostersin
    // (bkz. addIGateToPacket()/processLoRaPacket() - eskiden path tamamen atiliyordu).
    outNewHeader = newHeader;
    return true;
  }
  return false;
}
