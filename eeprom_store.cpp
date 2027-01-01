#include "eeprom_store.h"
#include "eeprom_mutex.h"

// NOT: eepromLock()/eepromUnlock() RECURSIVE mutex kullanir - bu fonksiyonlari
// zaten disaridan eepromLock() ile kilitlenmis bir blok (orn. bir web kaydetme
// handler'i) icinden cagirmak guvenlidir, kenetlenme (deadlock) olusmaz.
void eepromWriteStringSafe(uint16_t addr, const char* str, uint8_t maxLen) {
    eepromLock();
    for (uint8_t i = 0; i < maxLen; i++) {
        if (str[i] == '\0') {
            EEPROM.write(addr + i, '\0');
            break;
        } else {
            EEPROM.write(addr + i, str[i]);
        }
    }
    eepromUnlock();
}

void eepromReadStringSafe(uint16_t addr, char* buffer, uint8_t maxLen) {
    eepromLock();
    for (uint8_t i = 0; i < maxLen; i++) {
        buffer[i] = EEPROM.read(addr + i);
        if (buffer[i] == '\0' || (uint8_t)buffer[i] == 0xFF) {
            buffer[i] = '\0';
            break;
        }
    }
    buffer[maxLen] = '\0';
    eepromUnlock();
}

// Bir dizgenin (orn. EEPROM'dan okunan cagri isareti) sadece yazdirilabilir ASCII
// karakterlerden olustugunu dogrular. EEPROM/NVS bolumunde onceki bir sketch'ten
// kalma veya bozuk baytlar varsa (0x00/0xFF olmayan kontrol karakterleri), string
// "bos degil" gorunup WiFi.softAP() SSID olarak reddedip cihazin fabrika varsayilani
// "ESP_XXXXXX" ile yayin yapmasina yol acabiliyordu - bu artik burada yakalanip
// bozuk deger "bos" (gecersiz) sayiliyor, boylece guvenli varsayilana donuluyor.
static bool isPrintableAscii(const char* s) {
    if (s[0] == '\0') return false;
    for (const char* p = s; *p; p++) {
        if ((uint8_t)*p < 0x20 || (uint8_t)*p > 0x7E) return false;
    }
    return true;
}

// Su anda bellekteki wifi_ssid/wifi_pass/wifi_gsm_ssid/wifi_gsm_pass/wifi_sel
// degerlerini AFSK'nin EEPROM alanina yazar. Ayni yazim bloğu AFSK'nin kendi
// "/save" (rt=wifi) POST handler'inda ("Afsk_web_dashboard.cpp") zaten vardi;
// tek WiFi radyosu SADECE bu alanlardan okunan bilgiyle baglaniyor (bkz.
// network.cpp: LoRa tarafi kendi WiFi.begin() cagirmiyor). LoRa'nin web
// arayuzundeki "/lora/config/wifi" sayfasi da ARTIK bu FONKSIYONU (dar/narrow
// extern ile) cagirarak AYNI gercek WiFi/GSM bilgisini gosterip degistiriyor -
// eskiden LoRa'nin kendi ayri (ve fiilen hicbir yerde okunmayan) EEPROM WIFI1/
// WIFI2 alanlarini kullaniyordu, bu da kullaniciyi yaniltiyordu (orada girilen
// bilgi hicbir zaman gercekte baglanmak icin kullanilmiyordu).
void saveAfskWifiSettings() {
    eepromLock(); // tum alanlar + commit TEK atomik islem olarak kilitli (bkz. eeprom_mutex.h)
    eepromWriteStringSafe(EEPROM_ADDR_WIFI1,    wifi_ssid.c_str(),     EEPROM_LEN_WIFI1);
    eepromWriteStringSafe(EEPROM_ADDR_PASS1,    wifi_pass.c_str(),     EEPROM_LEN_PASS1);
    eepromWriteStringSafe(EEPROM_ADDR_WIFI_GSM, wifi_gsm_ssid.c_str(), EEPROM_LEN_WIFI_GSM);
    eepromWriteStringSafe(EEPROM_ADDR_PASS_GSM, wifi_gsm_pass.c_str(), EEPROM_LEN_PASS_GSM);
    char buf[4];
    snprintf(buf, sizeof(buf), "%d", wifi_sel);
    eepromWriteStringSafe(EEPROM_ADDR_WIFI_SEL, buf, EEPROM_LEN_WIFI_SEL);
    eepromCommitSafe();
    eepromUnlock();
}

void loadFromEEPROM() {
    char buf[256];

    eepromReadStringSafe(EEPROM_ADDR_WIFI1, buf, EEPROM_LEN_WIFI1);
    wifi_ssid = String(buf);

    eepromReadStringSafe(EEPROM_ADDR_PASS1, buf, EEPROM_LEN_PASS1);
    wifi_pass = String(buf);

    eepromReadStringSafe(EEPROM_ADDR_CALLSIGN, buf, EEPROM_LEN_CALLSIGN);
    if(isPrintableAscii(buf)) {
        aprs_callsign = String(buf);
    } else {
        // EEPROM'da hic cagri isareti kayitli degil (ilk kurulum) VEYA okunan deger
        // bozuk/gecersiz karakter iceriyor (orn. onceki farkli bir sketch'ten kalma
        // NVS/EEPROM verisi) - her iki durumda da varsayilan NOCALL-10 hem degiskene
        // hem de EEPROM'a kaydedilir, boylece AP SSID'i her acilista tutarli kalir ve
        // kullanici web arayuzunden gercek cagri isaretini girene kadar cihaz
        // "NOCALL-10" adiyla yayin yapar. Gecersiz karakterler WiFi.softAP()'in SSID'i
        // reddedip cihazin fabrika varsayilani "ESP_XXXXXX" ile yayin yapmasina yol acardi.
        aprs_callsign = "NOCALL-10";
        eepromWriteStringSafe(EEPROM_ADDR_CALLSIGN, aprs_callsign.c_str(), EEPROM_LEN_CALLSIGN);
        eepromCommitSafe();
    }

    eepromReadStringSafe(EEPROM_ADDR_PASS, buf, EEPROM_LEN_PASS);
    if(strlen(buf) > 0) aprs_pass = String(buf);

    eepromReadStringSafe(EEPROM_ADDR_SERVER, buf, EEPROM_LEN_SERVER);
    if(strlen(buf) > 0) aprs_server = String(buf);

    eepromReadStringSafe(EEPROM_ADDR_PORT, buf, EEPROM_LEN_PORT);
    if(strlen(buf) > 0) aprs_port = atoi(buf);
    if (aprs_port == 0) aprs_port = 14580;

    eepromReadStringSafe(EEPROM_ADDR_LATI, buf, EEPROM_LEN_LATI);
    if(strlen(buf) > 0) aprs_lat = String(buf);

    eepromReadStringSafe(EEPROM_ADDR_LONG, buf, EEPROM_LEN_LONG);
    if(strlen(buf) > 0) aprs_lon = String(buf);

    eepromReadStringSafe(EEPROM_ADDR_TABLO, buf, EEPROM_LEN_TABLO);
    if(strlen(buf) > 0) aprs_table = String(buf);

    eepromReadStringSafe(EEPROM_ADDR_ICON, buf, EEPROM_LEN_ICON);
    if(strlen(buf) > 0) aprs_symbol = String(buf);

    eepromReadStringSafe(EEPROM_ADDR_COMMENT, buf, EEPROM_LEN_COMMENT);
    if(strlen(buf) > 0) aprs_comment = String(buf);

    eepromReadStringSafe(EEPROM_ADDR_STATUS, buf, EEPROM_LEN_STATUS);
    if(strlen(buf) > 0) aprs_status = String(buf);

    eepromReadStringSafe(EEPROM_ADDR_DIGI, buf, EEPROM_LEN_DIGI);
    if(strlen(buf) > 0) digipeat_en = (atoi(buf) == 1);

    eepromReadStringSafe(EEPROM_ADDR_TIME, buf, EEPROM_LEN_TIME);
    if(strlen(buf) > 0) beacon_interval = atoi(buf);
    if (beacon_interval == 0) beacon_interval = 10;

    eepromReadStringSafe(EEPROM_ADDR_PATH, buf, EEPROM_LEN_PATH);
    if(strlen(buf) > 0) aprs_path = String(buf);

    eepromReadStringSafe(EEPROM_ADDR_WIFI_GSM, buf, EEPROM_LEN_WIFI_GSM);
    wifi_gsm_ssid = String(buf);

    eepromReadStringSafe(EEPROM_ADDR_PASS_GSM, buf, EEPROM_LEN_PASS_GSM);
    wifi_gsm_pass = String(buf);

    eepromReadStringSafe(EEPROM_ADDR_WIFI_SEL, buf, EEPROM_LEN_WIFI_SEL);
    if(strlen(buf) > 0) wifi_sel = atoi(buf);
    else wifi_sel = 0;

    eepromReadStringSafe(EEPROM_ADDR_OP_MODE, buf, EEPROM_LEN_OP_MODE);
    if(strlen(buf) > 0) op_mode = atoi(buf);
    else op_mode = 2;

    // Set digipeat_en based on operation mode
    digipeat_en = (op_mode == 1 || op_mode == 2);

    // Statik IP ayarları
    eepromReadStringSafe(EEPROM_ADDR_STATIC_IP,  buf, EEPROM_LEN_STATIC_IP);
    static_ip = String(buf);
    eepromReadStringSafe(EEPROM_ADDR_STATIC_GW,  buf, EEPROM_LEN_STATIC_IP);
    static_gw = String(buf);
    eepromReadStringSafe(EEPROM_ADDR_STATIC_SN,  buf, EEPROM_LEN_STATIC_IP);
    if(strlen(buf) > 0) static_sn = String(buf); else static_sn = "255.255.255.0";
    eepromReadStringSafe(EEPROM_ADDR_STATIC_DNS, buf, EEPROM_LEN_STATIC_IP);
    if(strlen(buf) > 0) static_dns = String(buf); else static_dns = "8.8.8.8";

    // Calisma suresi (saat, minimum 1)
    eepromReadStringSafe(EEPROM_ADDR_RUNTIME, buf, EEPROM_LEN_RUNTIME);
    run_duration_hour = (strlen(buf) > 0) ? atoi(buf) : 1;
    if (run_duration_hour < 1 || run_duration_hour > 720) run_duration_hour = 1; // 1-720 saat arası geçerli

    // RX Hassasiyeti (AGC taban esigi)
    eepromReadStringSafe(EEPROM_ADDR_RX_THRESH, buf, EEPROM_LEN_RX_THRESH);
    rx_threshold = (strlen(buf) > 0) ? atoi(buf) : 100;
    if (rx_threshold < 1 || rx_threshold > 100) rx_threshold = 100;

    // AGC Orani (esigin sinyal zarfinin yuzde kaci olacagi)
    eepromReadStringSafe(EEPROM_ADDR_AGC_RATIO, buf, EEPROM_LEN_AGC_RATIO);
    agc_ratio = (strlen(buf) > 0) ? atoi(buf) : 35;
    if (agc_ratio < 1 || agc_ratio > 90) agc_ratio = 35;

    // Bit-zamanlama senkron toleransi
    eepromReadStringSafe(EEPROM_ADDR_MAX_SYNC_ERRS, buf, EEPROM_LEN_MAX_SYNC_ERRS);
    max_sync_errs = (strlen(buf) > 0) ? atoi(buf) : 20;
    if (max_sync_errs < 5 || max_sync_errs > 50) max_sync_errs = 20;

    // Tasiyici kaybi (carrier loss) esigi
    eepromReadStringSafe(EEPROM_ADDR_CARRIER_LOSS, buf, EEPROM_LEN_CARRIER_LOSS);
    carrier_loss_samples = (strlen(buf) > 0) ? atoi(buf) : 200;
    if (carrier_loss_samples < 50 || carrier_loss_samples > 250) carrier_loss_samples = 200;

    // Ekran Tipi (0=Yok, 1=OLED, 2=Nextion). OLED ve Nextion karsilikli dislamalidir.
    eepromReadStringSafe(EEPROM_ADDR_DISPLAY_TYPE, buf, EEPROM_LEN_DISPLAY_TYPE);
    display_type = (strlen(buf) > 0) ? atoi(buf) : DISPLAY_OLED;
    if (display_type < DISPLAY_NONE || display_type > DISPLAY_OLED_096) display_type = DISPLAY_OLED;

    // Kara Liste (virgulle ayrilmis cagri isaretleri)
    eepromReadStringSafe(EEPROM_ADDR_BLACKLIST, buf, EEPROM_LEN_BLACKLIST);
    blacklist_calls = String(buf);

    // Kayitli Bulten On-Ayarlari (5 slot). EEPROM hic yazilmamissa (ilk kurulum) .ino'daki
    // varsayilan degerler (slot 1 = hazir metin) korunur, EEPROM'da kayitli veri varsa onunla degistirilir.
    for (uint8_t i = 0; i < BLN_PRESET_COUNT; i++) {
        uint16_t slotAddr = EEPROM_ADDR_BLN_BASE + i * EEPROM_BLN_SLOT_SIZE;
        char numBuf[EEPROM_LEN_BLN_NUM + 1];
        eepromReadStringSafe(slotAddr, numBuf, EEPROM_LEN_BLN_NUM);
        if (strlen(numBuf) > 0) bulletin_slot[i] = String(numBuf);

        eepromReadStringSafe(slotAddr + EEPROM_LEN_BLN_NUM, buf, EEPROM_LEN_BLN_TEXT);
        // EEPROM'da bu slot icin daha once kaydedilmis bos metin ile hic yazilmamis (0xFF) durumunu
        // ayirt edemedigimizden, sadece numara alani da yazilmissa metni (bos dahil) EEPROM'dan al.
        if (strlen(numBuf) > 0) bulletin_text[i] = String(buf);
    }

    eepromReadStringSafe(EEPROM_ADDR_BLN_AUTO_EN, buf, EEPROM_LEN_BLN_AUTO_EN);
    if (strlen(buf) > 0) bulletin_auto_en = (atoi(buf) == 1);

    eepromReadStringSafe(EEPROM_ADDR_BLN_AUTO_INT, buf, EEPROM_LEN_BLN_AUTO_INT);
    bulletin_auto_interval = (strlen(buf) > 0) ? atoi(buf) : 0;
    if (bulletin_auto_interval < 0) bulletin_auto_interval = 0;

    // En uzun tek donma (maxMissedBurst) kalici rekoru: reboot sonrasi sifirlanmasin diye
    // EEPROM'dan yuklenip devam ettirilir (bkz. saveMaxBurstIfNeeded).
    eepromReadStringSafe(EEPROM_ADDR_MAX_BURST, buf, EEPROM_LEN_MAX_BURST);
    maxMissedBurst = (strlen(buf) > 0) ? (uint32_t)atol(buf) : 0;

    // AP (Erisim Noktasi) SSID ve Sifre
    eepromReadStringSafe(EEPROM_ADDR_AP_SSID, buf, EEPROM_LEN_AP_SSID);
    if(strlen(buf) > 0) ap_ssid = String(buf);
    eepromReadStringSafe(EEPROM_ADDR_AP_PASS, buf, EEPROM_LEN_AP_PASS);
    if(strlen(buf) > 0) ap_pass = String(buf);

    // AFSK alt sistemi acik/kapali anahtari: 0xFF (hic yazilmamis/ilk kurulum) veya
    // 1 ise ACIK sayilir - sadece acikca 0 yazilmissa KAPALI olur. Boylece eski
    // firmware'den gecen veya ilk kurulumdaki bir cihaz varsayilan olarak calismaya devam eder.
    {
        uint8_t v = EEPROM.read(EEPROM_ADDR_AFSK_ENABLED);
        afsk_enabled = (v != 0);
    }

    // Hava durumu komutu acik/kapali anahtari: ayni "0xFF/ilk kurulum = acik" mantigi.
    {
        uint8_t v = EEPROM.read(EEPROM_ADDR_WEATHER_CMD_EN);
        weather_cmd_enabled = (v != 0);
    }

    // OLED guc anahtari (SI2302, GPIO15): ayni "0xFF/ilk kurulum = acik" mantigi.
    // setOledPower() pinMode/digitalWrite'i de uygular - sadece oled_power_en degiskenini
    // guncellemek fiziksel pini etkilemez.
    {
        uint8_t v = EEPROM.read(EEPROM_ADDR_OLED_POWER_EN);
        setOledPower(v != 0);
    }

    // KADEMELI ACILIS: Nextion'u OLED'den DISPLAY_POWER_STAGGER_MS kadar sonra ac - EEPROM'da
    // ikisi de varsayilan ACIK oldugu icin (0xFF) ayni anda devreye girselerdi, pil ile
    // calisirken iki SI2302'nin ani akim cekisi ust uste binip ESP32-S3'u brownout'a
    // dusurebilirdi (bkz. config.h AFSK_FIRST_BEACON_DELAY_MS/DISPLAY_POWER_STAGGER_MS notu).
    delay(DISPLAY_POWER_STAGGER_MS);

    // Nextion guc anahtari (SI2302, GPIO17): ayni desen.
    {
        uint8_t v = EEPROM.read(EEPROM_ADDR_NEXTION_POWER_EN);
        setNextionPower(v != 0);
    }

    Serial.println("\n--- EEPROM CONFIGURATION LOADED ---");
    Serial.println("OP MODE: " + String(op_mode == 0 ? "IGATE" : (op_mode == 1 ? "DIGI" : "BOTH")));
    Serial.println("WIFI SEL: " + String(wifi_sel == 1 ? "GSM" : "EV"));
    Serial.println("SSID: " + wifi_ssid);
    Serial.println("PASS: " + wifi_pass);
    Serial.println("GSM SSID: " + wifi_gsm_ssid);
    Serial.println("GSM PASS: " + wifi_gsm_pass);
    Serial.println("STATIC IP: " + (static_ip.length() > 0 ? static_ip : String("DHCP")));
    Serial.println("STATIC GW: " + static_gw);
    Serial.println("CALL: " + aprs_callsign);
    Serial.println("SERVER: " + aprs_server + ":" + String(aprs_port));
    Serial.println("LAT: " + aprs_lat);
    Serial.println("LON: " + aprs_lon);
    Serial.println("TABLE: " + aprs_table);
    Serial.println("SYMBOL: " + aprs_symbol);
    Serial.println("COMMENT: " + aprs_comment);
    Serial.println("STATUS: " + aprs_status);
    Serial.println("PATH: " + aprs_path);
    Serial.println("BEACON: " + String(beacon_interval) + " min");
    Serial.println("DIGI: " + String(digipeat_en ? "ON" : "OFF"));
    Serial.println("CALISMA SURESI: " + String(run_duration_hour) + " saat");
    Serial.println("RX HASSASIYETI (taban): " + String(rx_threshold));
    Serial.println("AGC ORANI: %" + String(agc_ratio));
    Serial.println("EKRAN: " + String(display_type == DISPLAY_NEXTION ? "Nextion (UART)" : (display_type == DISPLAY_OLED ? "OLED (I2C)" : "Yok")));
    Serial.println("KARA LISTE: " + (blacklist_calls.length() > 0 ? blacklist_calls : String("(bos)")));
    Serial.println("EN UZUN TEK DONMA (kayitli rekor): " + String(maxMissedBurst));
    Serial.println("AP SSID: " + ap_ssid);
    Serial.println("AP PASS: " + ap_pass);
    Serial.println("AFSK ALT SISTEMI: " + String(afsk_enabled ? "AKTIF" : "PASIF"));
    Serial.println("-----------------------------------\n");
}

// networkTask (Core 0) icinden her dongude cagrilir. maxMissedBurst yeni bir rekora
// ulastiginda (yeni bir tek seferlik donma onceki en kotu degeri astiginda) EEPROM'a
// yazar, boylece reboot sonrasi da kaybolmaz. Deger degismedigi surece flash'a yazmaz.
//
// COOLDOWN NOTU: ESP32'de EEPROM.commit() degisen TEK bayti degil, emule edilmis
// TUM bloğu (COMBINED_EEPROM_SIZE, 2048 bayt) flash'a yeniden yazar. Gurultulu bir RF
// ortaminda (orn. yeni kurulan/ayarlanmamis bir istasyon) art arda kisa arayla farkli
// "yeni rekor" degerleri gelebilir - her biri ayri bir tam blok yazimi tetiklerse flash'in
// sinirli yazma omrunu (~100k dongu) haftalar/aylar yerine gunler icinde tuketebilir.
// Bu yuzden gercek rekor RAM'de (maxMissedBurst) aninda guncellenir/gosterilir, ama
// EEPROM'a yazim en fazla MIN_BURST_SAVE_INTERVAL_MS'de bir yapilir - teshis amacli bir
// sayac oldugu icin son birkac saniyelik en kotu degerin reboot sonrasi kaybolmasi kabul
// edilebilir bir bedel.
#define MIN_BURST_SAVE_INTERVAL_MS 30000UL
void saveMaxBurstIfNeeded() {
    static uint32_t lastSaved = 0;
    static uint32_t lastSaveTime = 0;
    uint32_t current = maxMissedBurst;
    if (current == lastSaved) return;

    uint32_t now = millis();
    if (lastSaveTime != 0 && (now - lastSaveTime) < MIN_BURST_SAVE_INTERVAL_MS) return;

    char buf[EEPROM_LEN_MAX_BURST];
    snprintf(buf, sizeof(buf), "%lu", (unsigned long)current);
    eepromLock();
    eepromWriteStringSafe(EEPROM_ADDR_MAX_BURST, buf, EEPROM_LEN_MAX_BURST);
    eepromCommitSafe();
    eepromUnlock();
    lastSaved = current;
    lastSaveTime = now;
    Serial.println("[EEPROM] En uzun tek donma rekoru guncellendi: " + String(current));
}
