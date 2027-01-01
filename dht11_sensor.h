#ifndef DHT11_SENSOR_H
#define DHT11_SENSOR_H

// DHT11 sicaklik/nem sensoru - GPIO41, SADECE AFSK tarafinda kullanilir (bkz. config.h
// DHT11_PIN). Harici kutuphane (Adafruit DHT vb.) gerektirmeyen minimal bit-bang surucu -
// tek pin uzerinden DHT11'in kendi zamanlamali protokolunu dogrudan okur.

void initDHT11();
// networkTask dongusunde periyodik cagrilir (Core0, non-blocking kontrol - sadece
// DHT11_READ_INTERVAL_MS doldugunda gercek okuma yapar). Basarili okuma globals'daki
// dht_temp_c/dht_humidity/dht_valid'i gunceller.
void handleDHT11();

#endif // DHT11_SENSOR_H
