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

  Lora_Module.setFrequency(freqValue);
  Lora_Module.setBandwidth(bw_khz);
  Lora_Module.setSpreadingFactor(sf);
  Lora_Module.setCodingRate(cr);
  Lora_Module.setRxBoostedGainMode(true);
  Lora_Module.setOutputPower(22);

  Serial.println(F(" == = LoRa UYGULANAN AYARLAR == = "));
  Serial.print(F("Frekans    : ")); Serial.print(freqValue, 3); Serial.println(F(" MHz"));
  Serial.print(F("Bant Gen.  : ")); Serial.print(bw_khz); Serial.println(F(" kHz"));
  Serial.print(F("Yayılma (SF): ")); Serial.println(sf);
  Serial.print(F("Kod. Oranı : ")); Serial.println(cr);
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

  Serial.print(F("[TX] "));
  Serial.println(msg);

  digitalWrite(Lora_Tx_Pin, HIGH);
  digitalWrite(Lora_Rx_Pin, LOW);
  delay(10); // RF swith'in konum almasi icin kucuk bir gecikme

  feedWatchdog(); // Uzun suren SF12 gonderimlerinden once WDT'yi besle
  Lora_Module.standby(); // SX1268'i bekleyen RX/IRQ durumlarindan cikar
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
