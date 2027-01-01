/*Bu I-Gate Kullanılabilir test etmeye devam*/
#include "Lora_globals.h"

// NOT: Otomatik (restartIntervalMs/"Otomatik Restart Suresi" tabanli) zamanli restart
// devre disi birakildi - sistem artik SADECE dashboard'daki "Reboot" butonuna
// tiklandiginda yeniden baslasin isteniyor, arka planda kendiliginden restart olmasin.
#define ENABLE_AUTO_RESTART 0
#define OTA_STUCK_TIMEOUT_MS 180000UL // 3 dk aktivitesiz OTA modu -> otomatik restart

/* Bu dosya artik sadece donanim baslatma (setup) + ana dongu (loop) icerir.
 * Geri kalan her sey Arduino IDE/PlatformIO'nun ayni klasordeki .cpp
 * dosyalarini otomatik derlemeye dahil etmesinden yararlanarak modullere bolundu:
 *  - globals.h/.cpp    : EEPROM adres/uzunluk tanimlari, paylasilan global degiskenler
 *  - config_store.cpp  : EEPROM okuma/yazma yardimcilari, wifi/calisma modu okuma
 *  - network.cpp       : WiFi ve APRS-IS baglanti/reconnect mantigi
 *  - lora_radio.cpp    : SX1268 LoRa modem baslatma ve paket gonderme
 *  - aprs_igate.cpp    : I-Gate konum/status/telemetri gonderimi, digipeat, RX isleme
 *  - web_dashboard.cpp : Durum paneli + Ayarlar sayfasi (HTTP arayuzu)
 *  - ota.cpp           : OTA firmware guncelleme modu
 *
 * BIRLESIK SKETCH NOTU (AFSK + LoRa tek .ino'da): Bu dosya artik bagimsiz bir
 * sketch degil - 1200Baud_AFSK_APRS_I_Gate_Stabil_v1.0.1.ino'nun setup()'i
 * TAMAMLANDIKTAN SONRA cagirilan bir modul. void setup()/void loop() isimleri
 * Arduino'nun kendi entry point'leriyle CAKISACAGI icin loraSetup()/loraLoop()
 * olarak yeniden adlandirildi (prototipler Lora_globals.h'de). loraLoop(),
 * ana .ino'nun kendi loop()'undan degil, ayri bir FreeRTOS gorevinden
 * (loraTask, Core0) tekrar tekrar cagrilir - boylece AFSK'nin Core1 modem
 * ISR/gorev zamanlamasi hicbir sekilde etkilenmez.
 */

// ESP32'de tek bir WiFi radyosu var: AP+STA acilisi (WiFi.mode/softAP/scanNetworks/
// connectWiFi ile ev agina baglanma) artik SADECE ana .ino'nun setup()'inde
// yapiliyor. Bu fonksiyonun eskiden burada olan kendi WiFi.mode/softAP/scanNetworks
// cagrilari KALDIRILDI - ayni radyoyu iki kez AP+STA olarak baslatmaya calismak
// (ikinci cagri ilkini bozar) anlamsiz olurdu. AP SSID/parola artik sadece ana
// projenin softAP()'i tarafindan yayinlanir; LoRa'nin kendi AP SSID/parola EEPROM
// alanlari (EEPROM_ADDR_AP_SSID/AP_PASS) artik KULLANILMIYOR (kayitli deger varsa
// bile okunmuyor/uygulanmiyor) - istenirse ileride "ikinci bir AP" ihtiyaci
// dogarsa buraya geri eklenebilir, simdilik kapsam disi birakildi.
//
// APRS-IS baglantisi (aprsClient/connectAprsIs) ise BAGIMSIZ birakildi: bu,
// AFSK projesinin kendi APRS-IS baglantisindan (espClient) FARKLI bir TCP soketi
// ve potansiyel olarak farkli bir callsign/passcode ile calisir - iki ayri
// APRS-IS uplink'i ayni WiFi/internet baglantisi uzerinden es zamanli calisabilir.
void loraSetup() {
  // NOT (birlesik sketch): Serial.begin() BURADA ARTIK CAGRILMIYOR. Ana AFSK
  // projesi setup()'inin en basinda zaten Serial.begin(19200) yapiyor ve
  // loraSetup() o setup()'in EN SONUNDA cagiriliyor - burada ikinci kez
  // FARKLI bir baud hizinda (115200) Serial.begin() cagirmak, UART'i sessizce
  // 115200'e cevirip terminal/monitor tarafinda "19200 bekleniyor ama 115200
  // geliyor" karisikligina yol acardi. Eskiden bagimsiz sketch oldugu icin
  // sorun degildi, artik oyle degil.
  //
  // NOT: initWatchdog() de BURADAN KALDIRILDI ve loraTask'in kendi govdesine
  // tasindi (bkz. asagidaki loraTask fonksiyonu) - esp_task_wdt_add(NULL) SADECE
  // O ANKI CAGIRAN GOREVI izlemeye alir. Burada (loraSetup, ana setup()'in
  // cagirdigi baglamda) cagrilsaydi, ana Arduino setup/loop gorevini izlemeye
  // alirdi; ama feedWatchdog() (esp_task_wdt_reset()) loraLoop() icinde, yani
  // loraTask baglaminda cagriliyor - FARKLI bir gorev. Sonuc: izlenen gorev hic
  // reset atmadigi icin ~15 saniye sonra WDT panic/reset olurdu. Duzeltme:
  // initWatchdog() artik loraTask'in ICINDE (feedWatchdog() ile AYNI govdede)
  // cagriliyor.

  // ESP32-S3'u maksimum 240MHz'de calistir (en iyi performans - hem LoRa/RadioLib
  // SPI/ISR islerine hem de ayni anda calisan AFSK modem/network/web islerine
  // daha fazla CPU zamani birakir).
  // NOT: Ana AFSK projesi CPU frekansini kendisi ayarlamiyor. Bu cagriyi burada
  // birakiyoruz; loraSetup() ana .ino'nun setup()'inin EN SONUNDA (modemTask/timer
  // ISR zaten kurulduktan sonra) cagiriliyor. 240/160/80MHz secenekleri ARASINDA
  // APB clock SABIT 80MHz kalir (sadece <80MHz secilirse APB de duser) - AFSK'nin
  // 13.2kHz modem timer'i (timerBegin(1000000), yani 1MHz APB-turevi taban) ve
  // PWM/LEDC (PWM_FREQ) APB'ye gore turetildigi icin 240MHz'e cikmak bu
  // zamanlamalari BOZMAZ. Yine de sahada beklenmedik bir CRC hata artisi
  // gorulurse ilk suphelenilecek yer burasi olmali - gerekirse 160'a geri donulebilir.
  setCpuFrequencyMhz(240);

  // Voltaj telemetrisi icin ADC ayarlari
  analogReadResolution(12);
  analogSetPinAttenuation(VBAT_ADC_PIN, ADC_11db);

  Serial.println(F("LoRa Aprs I-Gate Baslatiliyor..."));

  // EEPROM.begin() artik SADECE ana .ino'nun setup()'inde (COMBINED_EEPROM_SIZE ile)
  // TEK SEFER cagriliyor - burada tekrar cagirmiyoruz (bkz. ana .ino).
  //clearEEPROM_512();

  if (display_type == DISPLAY_OLED || display_type == DISPLAY_OLED_096) {
    setupOled();
  }

  printSETTIGATEfromEEPROM();

  // LoRa alt sisteminin ana acik/kapali anahtari - AFSK'nin HER ZAMAN calisan
  // dashboard'undaki Sistem sayfasindan yonetilir (bkz. config.h: EEPROM_ADDR_LORA_ENABLED /
  // Lora_globals.h: AFSK_LORA_ENABLED_EEPROM_ADDR, ikisi de AYNI EEPROM baytina isaret eder).
  // 0xFF (hic yazilmamis) veya 1 ise ACIK sayilir, sadece acikca 0 yazilmissa KAPALI olur.
  lora_enabled = (EEPROM.read(AFSK_LORA_ENABLED_EEPROM_ADDR) != 0);

  if (lora_enabled) {
    SX1268_LoRa_Setup();

    uint8_t opMode = readOpMode();

    // AP SSID/parola EEPROM okumasi ve WiFi.mode/softAP cagrilari KALDIRILDI -
    // yukaridaki nota bakin: tek AP artik ana .ino tarafindan yonetiliyor.
    WiFi.setSleep(false);

    if (opMode != 1) {
      // connectWiFi() artik kendi baglanti girisimi yapmiyor (bkz. network.cpp'deki
      // detayli not) - sadece AFSK'nin ana .ino'sunun ZATEN kurdugu STA baglantisinin
      // durumunu okur. Eger bu noktada henuz baglanmamissa (AFSK hala deniyor
      // olabilir), kisa bir sure bekleyip tekrar kontrol ediyoruz - WiFi'yi biz
      // BASLATMIYORUZ, sadece hazir olmasini bekliyoruz.
      if (!connectWiFi()) {
        Serial.print(F("[WiFi] AFSK'nin baglantisi bekleniyor"));
        uint8_t waitCount = 0;
        while (WiFi.status() != WL_CONNECTED && waitCount < 50) {
          delay(200);
          Serial.print('.');
          waitCount++;
          feedWatchdog();
        }
        Serial.println();
      }
      if (WiFi.status() == WL_CONNECTED) {
        Serial.print(F("[WiFi] IP: "));
        Serial.println(WiFi.localIP());
        connectAprsIs();
      } else {
        Serial.println(F("[WiFi] Henuz baglanilamadi, loop'ta (networkSupervisor) arka planda tekrar denenecek."));
      }
    } else {
      Serial.println(F("[Mod] Sadece Digipeat aktif - WiFi/APRS-IS baglantisi denenmeyecek."));
    }

    // ---- İLK ACILIŞTA KONUM VE STATUS GONDER (Sadece Digipeat modunda atlanir) ----
    if (opMode != 1) {
      Serial.println(F("[BOOT] Ilk konum paketi gonderiliyor..."));
      sendIGatePosition();
      lastIGateTxMillis = millis(); // periyot bu andan itibaren sayilacak

      // Status paketini 30 sn sonraya zamanla
      statusScheduled = true;
      statusScheduleMillis = millis();
    }
  } else {
    Serial.println(F("[LoRa] Alt sistem PASIF (AFSK Sistem ayarlarindan kapatilmis) - SX1268 kurulmadi, WiFi/APRS-IS denenmeyecek."));
  }

  // Acilis ekranini, LoRa'nin kendi APRS-IS baglanti denemesinin GERCEK sonucuyla
  // guncelle (bkz. Lora_display_ui.cpp'deki detayli not) - lora_enabled=false veya
  // Sadece Digipeat modunda (hic denenmedi) aprsClient.connected() zaten false doner.
  // loraAprsVerified eklendi: sadece soket acik degil, login GERCEKTEN dogrulanmis olmali.
  loraShowSplashConnectionResult(lora_enabled && aprsClient.connected() && loraAprsVerified);

  // Durum paneli: LoRa Pasif olsa da (veya WiFi baglantisi henuz kurulmamis olsa da)
  // rotalari kaydedip sunucuyu baslatiyoruz - boylece /lora sayfasindan LoRa'yi
  // tekrar "Aktif" yapabilirsin.
  setupDashboard();

  // Periyot bilgisini oku (artik sadece referans icin, handleIGateTx her seferinde okuyacak)
  igateTxMinute  = readIGatePeriodMinutes();

  char restartBuf[EEPROM_LEN_RESTART + 1] = {0};
  loraEepromReadStringSafe(EEPROM_ADDR_RESTART, restartBuf, EEPROM_LEN_RESTART);
  uint32_t restartHours = atoi(restartBuf);
  if (restartHours > 0) {
    uint32_t tmp = restartHours * 60UL * 60UL * 1000UL;
    if (tmp > 0 && tmp <= 365UL * 24UL * 60UL * 60UL * 1000UL) {
      restartIntervalMs = tmp;
    } else {
      restartIntervalMs = 0;
    }
    Serial.print(F("Otomatik Restart Suresi (Saat): "));
    Serial.println(restartHours);
  } else {
    restartIntervalMs = 0;
    Serial.println(F("Otomatik Restart Kapali (0 saat)."));
  }

  restartStartMillis = millis();
  lastStatusLog = millis();

  Serial.printf("Bos heap: %u byte | MaxAllocHeap: %u byte\n", ESP.getFreeHeap(), ESP.getMaxAllocHeap());
  Serial.print(F("Gonderme periyodu: "));
  Serial.print(igateTxMinute);
  Serial.println(F(" dakika"));
  // ONEMLI: AFSK ve LoRa APRS-IS'e IKI AYRI TCP baglantisiyla (iki ayri callsign
  // alanindan okunarak) login olur. Operator ayni fiziksel istasyon oldugu icin
  // ikisine de AYNI cagri isaretini girebilir - aprsc gibi sunucular ayni
  // callsign ile ikinci login'i reddedip/kicklediginden, bu durumda iki gate'ten
  // biri surekli baglanti kopmasi yasar ("rastgele" gate kesintisi gibi gorunur).
  // Burada sadece uyari basiyoruz (otomatik degistirmiyoruz - hangisinin dogru
  // oldugunu bilemeyiz), operator Sistem/Ayarlar sayfasindan duzeltebilsin.
  {
    extern String aprs_callsign; // AFSK tarafi (ana .ino)
    char loraCall[EEPROM_LEN_CALLSIGN + 1] = {0};
    loraEepromReadStringSafe(EEPROM_ADDR_CALLSIGN, loraCall, EEPROM_LEN_CALLSIGN);
    String loraCallStr = String(loraCall); loraCallStr.trim(); loraCallStr.toUpperCase();
    String afskCallStr = aprs_callsign; afskCallStr.trim(); afskCallStr.toUpperCase();
    if (loraCallStr.length() > 0 && afskCallStr.length() > 0 && loraCallStr == afskCallStr) {
      Serial.println(F("[UYARI] AFSK ve LoRa APRS-IS callsign'lari AYNI! Sunucu ikinci"));
      Serial.println(F("        baglantiyi reddedebilir/kickleyebilir. Lutfen LoRa'ya"));
      Serial.println(F("        farkli bir SSID (orn. -10 yerine -9) verin."));
    }
  }

  Serial.println(F("loraSetup tamamlandi. loraTask basliyor..."));
}

void loraLoop() {
  feedWatchdog();

  // Sadece Digipeat modunda WiFi hic baglanmadigi icin networkSupervisor()
  // (WiFi/APRS-IS reconnect denemeleri) hic cagrilmiyor. lora_enabled=false ise
  // (AFSK Sistem sayfasindan kapatilmis) TUM LoRa operasyonel islevleri durur -
  // sadece dashboard (setupDashboard() zaten kayitli) ve OLED erisilebilir kalir.
  uint8_t opMode = readOpMode();
  bool igateEnabled = lora_enabled && (opMode != 1);

  // FIX: networkSupervisor() zaten checkWiFiReconnect() + checkWiFiAndInternetAndAPRS()
  // çağırıyor. Sonraki satırlarda tekrar çağırmak gereksizdi (çift çağrı kaldırıldı).
  //
  // AFSK tarafinda bir OTA yuklemesi surerken (ota_in_progress, bkz. globals.cpp notu)
  // bu cagri atlanir: networkSupervisor() WiFi/APRS-IS reconnect denemeleri yapabilir,
  // bu da hem Core0'da OTA'nin server.handleClient() cagrisiyla CPU rekabetine girer
  // hem de OTA'nin kullandigi WiFi bant genisligini paylasir. Upload bitince (veya
  // guvenlik zaman asiminda) normal calismaya otomatik doner.
  if (igateEnabled && !ota_in_progress) {
    networkSupervisor();
  }
  // NOT (birlesik sketch): server.handleClient() burada ARTIK cagrilmiyor. Paylasilan
  // "server" nesnesi AFSK'nin networkTask() gorevinde (ana .ino) zaten her loop'ta
  // handleClient() ile servis ediliyor - hem AFSK hem LoRa (/lora) rotalari icin. Ayni
  // WebServer nesnesini iki FreeRTOS gorevinden (networkTask ve loraTask) es zamanli
  // handleClient() ile cagirmak, sunucunun ic durumunda yarisa (race condition) yol acar.

  if (otaModeActive) {
    // Upload baslamadan/yarida kalirsa (baglanti koptu, dosya secilmedi vb.)
    // cihaz sonsuza kadar OTA modunda kilitli kalmasin - belirli sure aktivite
    // yoksa normal moda donmek yerine temiz bir restart ile toparlan.
    if ((millis() - otaLastActivityMillis) > OTA_STUCK_TIMEOUT_MS) {
      Serial.println(F("[OTA] Zaman asimi: upload aktivitesi yok, yeniden baslatiliyor..."));
      delay(200);
      ESP.restart();
    }
    yield();
    return;
  }

  // processLoRaPacket/handleIGateTx de OTA suresince atlanir (yukaridaki networkSupervisor
  // notuyla ayni gerekce) - Core0'i gereksiz mesgul etmesin diye upload bitene kadar
  // duraklatilir. NOT: Bu, OTA penceresinde (tipik birkac saniye-birkac dakika) gelen bir
  // LoRa paketinin islenmesinin GECIKMESI anlamina gelir; RadioLib'in tek paketlik alis
  // tamponu doluyken ikinci bir paket gelirse o paket atlanabilir - kabul edilebilir bir
  // bedel, cunku OTA zaten nadir/kullanici gozetimli kisa bir islem.
  if (lora_enabled && !ota_in_progress) {
    processLoRaPacket();
  }
  if (igateEnabled && !ota_in_progress) {
    handleIGateTx();
  }

  // AFSK'tan (Core1/modemTask) gelen "paket alindi" bildirimini burada (Core0/loraTask)
  // isle - paylasilan OLED'e (I2C) yalniz buradan dokunulur (bkz. afsk_modem.cpp'deki not).
  if (afskRxDisplayPending.load(std::memory_order_acquire)) {
    triggerRxPacketFlash("AFSK", String(afskRxDisplayBuf));
    afskRxDisplayPending.store(false, std::memory_order_release);
  }

  // Web "Paket Alma PEAK Ayar" kartina tiklandi bildirimi - ayni tek-yazici/tek-okuyucu
  // deseni (bkz. globals.cpp'deki afskPeakAdjustRequested tanimi).
  if (afskPeakAdjustRequested.load(std::memory_order_acquire)) {
    triggerPeakAdjustOverlay();
    afskPeakAdjustRequested.store(false, std::memory_order_release);
  }

  // Web'den bir "yeniden baslat" komutu geldi bildirimi - ayni tek-yazici/tek-okuyucu
  // deseni (bkz. globals.cpp'deki rebootDisplayRequested tanimi).
  if (rebootDisplayRequested.load(std::memory_order_acquire)) {
    loraShowRebootingScreen();
    rebootDisplayRequested.store(false, std::memory_order_release);
  }

  // Web "LoRa Test Paketi Gonder" dugmesine tiklandi bildirimi (bkz. globals.cpp'deki
  // loraTestTxRequested notu) - gercek sendMessage() cagrisi SADECE burada, loraTask
  // baglaminda yapilir. OTA surerken (ota_in_progress) atlanir - upload bitince bir
  // sonraki loop turunde islenir, loraTestTxBusy ise web tarafinda "hala islemde"
  // olarak gosterilmeye devam eder (kuyruga girmis istek kaybolmaz, sadece gecikir).
  if (!ota_in_progress && loraTestTxRequested.load(std::memory_order_acquire)) {
    loraTestTxRequested.store(false, std::memory_order_release);
    bool ok = lora_enabled && sendLoraTestPacket();
    loraTestTxResult.store(ok ? (int8_t)1 : (int8_t)-1, std::memory_order_release);
    loraTestTxBusy.store(false, std::memory_order_release);
  }

  // APRS-IS'den gelen satirlari oku ve isle. lora_enabled=false iken aprsClient
  // zaten hic baglanmadigindan (connectAprsIs() cagrilmadi) bu blok dogal olarak
  // hicbir sey yapmaz - yine de acikca kontrol ederek niyeti nettir.
  // Referans proje (richonguzman) gibi readStringUntil kullaniyoruz:
  // - '#' satirlari sunucunun heartbeat/ping'idir → lastAprsDataMs guncelle
  // - Diger satirlar normal trafik (login yaniti, paketler vs.)
  // Yoksa TCP receive buffer (Rx) dolar ve sunucu bizi kickler!
  while (lora_enabled && aprsClient.connected() && aprsClient.available()) {
    String aprsLine = aprsClient.readStringUntil('\n');
    aprsLine.trim();
    if (aprsLine.length() == 0) continue;

    lastAprsDataMs = millis(); // herhangi bir veri alindi = baglanti saglam

    if (aprsLine.startsWith("#")) {
      // Sunucu heartbeat / comment satiri
      // Cok fazla log dolmasin diye sadece debug modda yazdir
      // Serial.print(F("[APRS-IS] Sunucu: ")); Serial.println(aprsLine);
    } else if (aprsLine.length() > 5) {
      // Normal APRS trafigi (nadir - genellikle sadece login yaniti)
      Serial.print(F("[APRS-IS] RX: "));
      Serial.println(aprsLine);

      // IS->RF: bize adresli mesaj varsa RF'e ilet
      tryForwardIsMessage(aprsLine);
    }
  }

  // --- APRS-IS uygulama seviyesi keepalive ---
  // Her APRS_KEEPALIVE_INTERVAL'de (90 sn, globals.cpp) bir sunucuya "# heartbeat" satiri gonder.
  // Bu hem sunucunun baglantimizi kesmesini, hem de NAT timeout'unu engeller.
  if (lora_enabled && aprsClient.connected()) {
    unsigned long nowKa = millis();
    if ((nowKa - lastAprsKeepalive) >= APRS_KEEPALIVE_INTERVAL) {
      lastAprsKeepalive = nowKa;
      // APRS-IS protokolunde '#' ile baslayan satirlar yorum satiridir, sunucu yoksayar
      if (aprsClient.println(F("# heartbeat")) > 0) {
        // NOT: Burada lastAprsDataMs GÜNCELLENMEMELİDİR!
        // TCP buffer'a veri yazmak baglantinin saglam oldugunu garanti etmez (Half-open TCP).
        // Saglamlik sadece karsi taraftan veri (RX) gelmesiyle anlasilir.
        Serial.println(F("[APRS-IS] Keepalive gonderildi: # heartbeat"));
      } else {
        Serial.println(F("[APRS-IS] Keepalive gonderilemedi! Baglanti sorunu olabilir."));
      }
    }
  }

  // --- OLED Dashboard Guncelleme (Saniyede 1 kere) ---
  static unsigned long lastOledUpdate = 0;
  if (display_type == DISPLAY_OLED || display_type == DISPLAY_OLED_096) {
    if (millis() - lastOledUpdate > 1000) {
      lastOledUpdate = millis();
      updateOledDashboard();
    }
  }

  if (Serial.available()) {
    String rxPcData = Serial.readStringUntil('\n');
    rxPcData.trim();
    //handlePcCommand(rxPcData);
  }

  // Periyodik durum logu (her 60 saniyede)
  if ((millis() - lastStatusLog) >= STATUS_LOG_INTERVAL) {
    lastStatusLog = millis();
    Serial.println(F("--- Durum Raporu ---"));
    // MaxAllocHeap (en buyuk bitisik bos blok), getFreeHeap'e ek olarak loglanir: toplam
    // bos RAM dusmeden de heap FRAGMENTE olabilir (String kullaniminin yaygin oldugu bir
    // sketch'te haftalar/aylar suren kesintisiz calismada beklenen bir risk) - bu durumda
    // getFreeHeap() hala "iyi" gorunurken buyuk bir bitisik blok ayirmayi gerektiren bir
    // islem (orn. String birlestirme, WebServer istegi) crash'e yol acabilir. Iki deger
    // arasindaki fark buyudukce fragmentasyon o kadar ciddidir.
    Serial.printf("WiFi: %s | Internet: %s | APRS-IS: %s | Heap: %u byte | MaxAllocHeap: %u byte | Uptime: %s\n",
                  WiFi.status() == WL_CONNECTED ? "Bagli" : "Kopuk",
                  (WiFi.status() == WL_CONNECTED && aprsClient.connected()) ? "Var" : "Yok",
                  !aprsClient.connected() ? "Kopuk" : (loraAprsVerified ? "Bagli" : "Bagli (Dogrulanmadi!)"),
                  ESP.getFreeHeap(),
                  ESP.getMaxAllocHeap(),
                  loraGetUptimeString().c_str());
  }

#if ENABLE_AUTO_RESTART
  // Overflow-safe otomatik restart
  if (restartIntervalMs > 0 && (millis() - restartStartMillis) >= restartIntervalMs) {
    Serial.println(F("Otomatik restart suresi doldu. ESP32 yeniden baslatiliyor..."));
    delay(500);
    ESP.restart();
  }
#endif

  // NOT: eskiden buradaki yield() kaldirildi - loraTask zaten her tur sonunda
  // vTaskDelay(pdMS_TO_TICKS(2)) ile yield ediyor (bkz. asagisi), tekrarli
  // yield() zararsiz olurdu ama gereksiz.
}

// LoRa alt sistemini bagimsiz calistiran FreeRTOS gorevi. AFSK'nin networkTask'i
// (Core0, prio 2) ile ayni cekirdekte, ayni oncelikte calisir - Core1 (AFSK
// modemTask, prio 10) ile ASLA cekirdek paylasmaz.
//
// ONEMLI (saha testinde tespit edilen crash duzeltmesi): loraSetup() ESKIDEN ana
// .ino'nun setup()'inin en sonunda, yani Arduino'nun varsayilan setup()/loop()
// gorevi baglaminda cagriliyordu - bu gorev arduino-esp32'de VARSAYILAN OLARAK
// Core1'de calisir, yani AFSK'nin 13.2kHz'lik (75us periyotlu!) modem timer ISR'i
// ZATEN AKTIFKEN loraSetup() de Core1'de yarisiyordu. Sonuc: SX1268/RadioLib'in
// SPI uzerinden ayar yazdigi hassas zamanlamali kod (setFrequency/setBandwidth
// civari) bu surekli kesme baskisi altinda "Core 1 panic'ed - Stack canary
// watchpoint triggered (ipc1)" ile cokuyordu. Duzeltme: loraSetup() artik BURADA,
// loraTask'in (Core0) kendi govdesinde, gorev baslar baslamaz bir kez cagriliyor -
// boylece LoRa'nin SPI/donanim kurulumu da AFSK'nin Core1 modem ISR'indan tamamen
// izole. Ana .ino'da artik sadece startLoraTask() cagriliyor.
// static DEGIL: ana .ino'daki checkTaskStacks() bu handle'i (dar bir extern ile)
// izleyip loraTask'in stack kullanimini da erken-uyari sistemine dahil edebilsin diye.
TaskHandle_t loraTaskHandle = NULL;

void loraTask(void *pv) {
  (void)pv;
  // TWDT sistemi artik ana .ino'nun setup()'inda (networkTask/modemTask/loraTask
  // DAHA OLUSTURULMADAN ONCE) initWatchdogSystem() ile kuruluyor - bu yuzden
  // burada SADECE loraTask kendini kaydediyor (esp_task_wdt_add(NULL) cagiran
  // GOREV baglaminda calisir). feedWatchdog() (esp_task_wdt_reset()) asagida
  // loraLoop() icinden AYNI gorev baglaminda cagriliyor. bkz. kararlilik
  // denetimi notu: networkTask/modemTask de artik kendi govdelerinde ayni
  // sekilde kayit oluyor (bkz. .ino networkTask / afsk_modem.cpp modemTask).
  addThisTaskToWatchdog("loraTask");
  loraSetup(); // Core0'da - bkz. yukaridaki crash-duzeltme notu
  while (1) {
    loraLoop();
    vTaskDelay(pdMS_TO_TICKS(2)); // AFSK'nin networkTask'indaki yield deseniyle ayni mantik
  }
}

void startLoraTask() {
  xTaskCreatePinnedToCore(loraTask, "loraTask", 8192, NULL, 2, &loraTaskHandle, 0);
}
