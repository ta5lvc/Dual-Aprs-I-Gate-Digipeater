#include "eeprom_mutex.h"
#include <EEPROM.h>

SemaphoreHandle_t eepromMutex = nullptr;

void eepromMutexInit() {
  if (eepromMutex == nullptr) {
    eepromMutex = xSemaphoreCreateRecursiveMutex();
  }
}

void eepromCommitSafe() {
  eepromLock();
  EEPROM.commit();
  eepromUnlock();
}
