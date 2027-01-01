#ifndef EEPROM_MUTEX_H
#define EEPROM_MUTEX_H

// Bagimsiz, minimal baslik: Afsk_globals.h / Lora_globals.h HICBIRINI include etmez
// (ikisi ayni ceviri biriminde birlikte include edilemiyor, bkz. config.h notlari).
// Boylece EEPROM erisen TUM dosyalarda (AFSK tarafi, LoRa tarafi, paylasilan
// eeprom_store.cpp/config_store.cpp) cakismasiz kullanilabilir.
//
// NEDEN GEREKLI: Tek fiziksel EEPROM (ESP32'de flash-emule) blob'u, iki ayri
// FreeRTOS gorevi/cekirdegi tarafindan ayni anda degistirilebiliyor - networkTask/
// loraTask (Core0, web dashboard kayit islemleri) ve modemTask (Core1, APRS mesaj
// komutuyla WiFi/IP/mod degistirme, bkz. afsk_modem.cpp). EEPROM kutuphanesinin
// RAM'deki tampon arabellegi kilitsizdir: iki gorev ayni anda write() yapip
// birbirinin alanina mudahale etmese bile, biri commit() cagirdiginda digerinin
// YARIM yazilmis degerini de flash'a basabilir (yaris durumu / veri bozulmasi).
// Recursive mutex kullanilir ki ic ice (orn. bir kaydetme bloğu + onun icinde
// cagirdigi eepromWriteStringSafe) kilitlenmeler birbirini KENETLEMESIN (deadlock).

#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"

extern SemaphoreHandle_t eepromMutex;

// setup() icinde, herhangi bir EEPROM erisiminden ONCE bir kere cagrilmalidir.
void eepromMutexInit();

inline void eepromLock() {
  if (eepromMutex != nullptr) xSemaphoreTakeRecursive(eepromMutex, portMAX_DELAY);
}

inline void eepromUnlock() {
  if (eepromMutex != nullptr) xSemaphoreGiveRecursive(eepromMutex);
}

// EEPROM.commit() dogrudan cagirmak yerine bunu kullanin - commit'i kilit altinda
// yapar, boylece baska bir gorevin o anda yaptigi yarim write() flash'a kopyalanmaz.
void eepromCommitSafe();

#endif // EEPROM_MUTEX_H
