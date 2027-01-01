// DHT11 sicaklik/nem sensoru - minimal bit-bang surucu (harici kutuphane YOK).
// Protokol (DHT11 datasheet): MCU hatti >=18ms LOW'a ceker (start sinyali), sonra
// INPUT_PULLUP'a alir; sensor 80us LOW + 80us HIGH ile cevap verir, ardindan 40 bit
// (5 byte: nem tam, nem kesir(DHT11'de hep 0), sicaklik tam, sicaklik kesir(hep 0),
// checksum) gonderir. Her bit 50us LOW ile baslar, ardindan HIGH suresi bitin 0 (~26-28us)
// mi 1 (~70us) mi oldugunu belirler.
#include "Afsk_globals.h"
#include "dht11_sensor.h"

static unsigned long lastDhtReadMs = 0;

// Hatti verilen seviyede bekler, o seviyede gecen mikrosaniyeyi dondurur. Sure
// timeoutUs'u asarsa -1 doner (sensor yok/bozuk - cagiran taraf bunu hata sayar).
static int pulseLenUs(uint8_t level, uint32_t timeoutUs) {
    uint32_t start = micros();
    while (digitalRead(DHT11_PIN) == level) {
        if ((uint32_t)(micros() - start) > timeoutUs) return -1;
    }
    return (int)(micros() - start);
}

static bool readDHT11Raw(float &tempC, float &humidity) {
    uint8_t data[5] = {0, 0, 0, 0, 0};

    // Start sinyali: hatti en az 18ms LOW'a cek, sonra birakip sensorun cevabini bekle.
    pinMode(DHT11_PIN, OUTPUT);
    digitalWrite(DHT11_PIN, LOW);
    delay(20);
    digitalWrite(DHT11_PIN, HIGH);
    delayMicroseconds(30);
    pinMode(DHT11_PIN, INPUT_PULLUP);

    // Sensorun cevap darbesi: ~80us LOW + ~80us HIGH.
    if (pulseLenUs(HIGH, 100) < 0) return false; // onceki HIGH'in bitmesini bekle (varsa)
    if (pulseLenUs(LOW, 100) < 0) return false;
    if (pulseLenUs(HIGH, 100) < 0) return false;

    // 40 veri biti.
    for (uint8_t i = 0; i < 40; i++) {
        if (pulseLenUs(LOW, 70) < 0) return false;
        int highUs = pulseLenUs(HIGH, 100);
        if (highUs < 0) return false;
        data[i / 8] <<= 1;
        if (highUs > 45) data[i / 8] |= 1; // ~70us => bit 1, ~26-28us => bit 0
    }

    uint8_t checksum = (uint8_t)(data[0] + data[1] + data[2] + data[3]);
    if (checksum != data[4]) return false;

    humidity = (float)data[0];        // DHT11: tam sayi nem (%RH)
    tempC = (float)data[2];           // DHT11: tam sayi sicaklik (C)
    if (data[3] & 0x80) tempC = -tempC; // Bazi DHT11 klonlarinda negatif sicaklik icin kullanilan bit
    return true;
}

void initDHT11() {
    pinMode(DHT11_PIN, INPUT_PULLUP);
    lastDhtReadMs = 0; // Ilk cagrida hemen okunsun
}

void handleDHT11() {
    unsigned long now = millis();
    if (lastDhtReadMs != 0 && (now - lastDhtReadMs) < DHT11_READ_INTERVAL_MS) return;
    lastDhtReadMs = now;

    float t = 0, h = 0;
    if (readDHT11Raw(t, h)) {
        dht_temp_c = t;
        dht_humidity = h;
        dht_valid = true;
    } else {
        dht_valid = false;
        Serial.println("[DHT11] Okuma basarisiz (sensor bagli degil veya zamanlama hatasi).");
    }
}
