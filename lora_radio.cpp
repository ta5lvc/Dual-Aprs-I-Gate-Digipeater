#include "Lora_globals.h"

void IRAM_ATTR onReceive() {
  if (!transmitting) {
    receivedFlag = true;
  }
}

void SX1268_LoRa_Setup() {

  pinMode(Lora_Tx_Pin, OUTPUT);
  pinMode(Lora_Rx_Pin, OUTPUT);

  spi.begin(Lora_SCK, Lora_MISO, Lora_MOSI, Lora_CS);

  state = Lora_Module.begin();
  if (state == RADIOLIB_ERR_NONE) {
    Serial.println(F("LoRa başlatıldı!"));
  } else {
    Serial.print(F("LoRa başlatılamadı, Hata: "));
    Serial.println(state);
    return;
  }

  char freqStr[16] = {0};
  char bwStr[16]   = {0};
  char sfStr[8]    = {0};
  char crStr[8]    = {0};
  char txpStr[8]   = {0};
  char ocpStr[8]   = {0};

  loraEepromReadStringSafe(EEPROM_ADDR_LORAFREQ,   freqStr, EEPROM_LEN_LORAFREQ);
  loraEepromReadStringSafe(EEPROM_ADDR_BANDWIDTH,  bwStr,   EEPROM_LEN_BANDWIDTH);
  loraEepromReadStringSafe(EEPROM_ADDR_SPREADING,  sfStr,   EEPROM_LEN_SPREADING);
  loraEepromReadStringSafe(EEPROM_ADDR_CODINGRATE, crStr,   EEPROM_LEN_CODINGRATE);
  loraEepromReadStringSafe(EEPROM_ADDR_TXPOWER,    txpStr,  EEPROM_LEN_TXPOWER);
  loraEepromReadStringSafe(EEPROM_ADDR_OCP,        ocpStr,  EEPROM_LEN_OCP);

  float freqValue = atof(freqStr);
  if (freqValue > 1000.0f) freqValue /= 1000.0f;

  uint32_t bw_khz    = atol(bwStr);
  uint8_t sf         = atoi(sfStr);
  uint8_t cr         = atoi(crStr);
  int8_t  txPower    = (int8_t)atoi(txpStr);
  uint8_t ocpMa       = (uint8_t)atoi(ocpStr);

  if (freqValue < 430.0f || freqValue > 470.0f)
    freqValue = 433.775f;

  if (bw_khz == 0)
    bw_khz = 125;

  if (sf < 5 || sf > 12)
    sf = 12;

  if (cr < 5 || cr > 8)
    cr = 5;

  // SX1268 donanim siniri: -9..22 dBm. 0 dBm GECERLI bir deger oldugu icin "bos EEPROM"
  // durumunu araligin disinda olmasina degil, dogrudan bos string'e (strlen==0) bakarak
  // ayirt ediyoruz - aksi halde ilk acilista (EEPROM 0xFF -> txpStr="") atoi("")==0,
  // 0 da -9..22 arasinda oldugundan fallback hic tetiklenmez ve cihaz sessizce 0 dBm'de
  // (beklenen 22 dBm yerine) yayina baslar.
  if (strlen(txpStr) == 0 || txPower < -9 || txPower > 22)
    txPower = 22;

  // RadioLib setCurrentLimit() donanim siniri: 0..140 mA. Gecersiz/bos EEPROM degerinde
  // varsayilana (140 mA) don.
  if (ocpMa == 0 || ocpMa > 140)
    ocpMa = 140;

  Lora_Module.setFrequency(freqValue);
  Lora_Module.setBandwidth(bw_khz);
  Lora_Module.setSpreadingFactor(sf);
  Lora_Module.setCodingRate(cr);
  Lora_Module.setRxBoostedGainMode(true);
  Lora_Module.setOutputPower(txPower);
  Lora_Module.setCurrentLimit((float)ocpMa);
  // Donanim CRC'sini ACIKCA ayarla - kutuphanenin (RadioLib) varsayilanina guvenmek yerine.
  // SX126x'te varsayilan zaten acik olsa da, bir kutuphane guncellemesinde bu davranis
  // sessizce degisirse hatali paketlerin gecerli sayilmasi riskini burada bastan onluyoruz.
  Lora_Module.setCRC(true);

  Serial.println(F(" == = LoRa UYGULANAN AYARLAR == = "));
  Serial.print(F("Frekans    : ")); Serial.print(freqValue, 3); Serial.println(F(" MHz"));
  Serial.print(F("Bant Gen.  : ")); Serial.print(bw_khz); Serial.println(F(" kHz"));
  Serial.print(F("Yayılma (SF): ")); Serial.println(sf);
  Serial.print(F("Kod. Oranı : ")); Serial.println(cr);
  Serial.print(F("TX Gucu    : ")); Serial.print(txPower); Serial.println(F(" dBm"));
  Serial.print(F("Akim Siniri: ")); Serial.print(ocpMa); Serial.println(F(" mA"));
  Serial.println(F(" == == == == == == == == == == == == == == == = "));

  digitalWrite(Lora_Tx_Pin, LOW);
  digitalWrite(Lora_Rx_Pin, HIGH);

  Lora_Module.setPacketReceivedAction(onReceive);

  Serial.println(F("LoRa Alıcı (RX) moduna geçti. Dinleniyor..."));
  Lora_Module.startReceive();
}

bool sendMessage(String &msg)
{
  if (msg.isEmpty())
    return false;

  transmitting = true;
  // DAR YARIS PENCERESI DUZELTMESI: transmitting=true atanmasi ile buraya kadar gecen
  // surede (veya standby() cagirilana kadar RX modu hala aktifken) bir DIO1 IRQ'su
  // onReceive()'i tetikleyip receivedFlag'i true yapmis olabilir (check-then-act yarisi).
  // standby()'a gecmeden hemen once bu olasi hayalet bayragi temizleyerek, TX sonrasi
  // startReceive() ile yeniden RX'e gecildiginde processLoRaPacket()'in eski/gecersiz
  // bir FIFO icerigini gecerli bir paket sanip okumasini onluyoruz.
  receivedFlag = false;

  Serial.print(F("[TX] "));
  Serial.println(msg);

  digitalWrite(Lora_Tx_Pin, HIGH);
  digitalWrite(Lora_Rx_Pin, LOW);
  delay(10); // RF swith'in konum almasi icin kucuk bir gecikme

  feedWatchdog(); // Uzun suren SF12 gonderimlerinden once WDT'yi besle
  Lora_Module.standby(); // SX1268'i bekleyen RX/IRQ durumlarindan cikar
  receivedFlag = false; // standby() sirasinda da tetiklenmis olabilecek herhangi bir bayragi temizle
  int state = Lora_Module.transmit(msg);
  feedWatchdog();

  bool ok = (state == RADIOLIB_ERR_NONE);
  if (ok) {
    loraTxCount++;
  } else {
    Serial.print(F("Transmit failed, code: "));
    Serial.println(state);
  }

  transmitting = false;

  digitalWrite(Lora_Tx_Pin, LOW);
  digitalWrite(Lora_Rx_Pin, HIGH);

  Lora_Module.startReceive();

  return ok;
}
