#include "afsk_modem.h"
#include <esp_arduino_version.h>
#include "driver/ledc.h"
#include <esp_task_wdt.h>
#include <atomic>
#include "eeprom_mutex.h"
// RX ornekleme: ESP-IDF'in DMA tabanli surekli-ADC surucusu (bkz. initContinuousAdc()
// tanimindaki detayli not) - eski analogRead()-in-ISR-notified-task yontemini degistirdi.
#include "esp_adc/adc_continuous.h"
#include "esp_adc/adc_cali.h"
#include "esp_adc/adc_cali_scheme.h"

// Bu dosyaya ozel yardimci fonksiyonlar - tanimlarindan once cagrildiklari icin
// (orn. decode_ax25 -> ax25crcBit) ileri bildirim (forward declaration) gerekiyor.
// Orijinal tek-dosya halindeki forward-declare blogunun ayni mantigi.
void ax25sendByte(uint8_t txbyte);
void ax25crcBit(uint16_t lsb_int);
void ax25sendHeader(void);
void ax25sendFooter(void);

// DAR (narrow) extern: LoRa/AFSK paylasilan fiziksel OLED'e paket alindi bildirimi
// koprusu (bkz. globals.cpp'deki tanim/aciklama). Lora_globals.h'yi TAMAMEN include
// etmiyoruz (EEPROM makro cakismasi kurali, bkz. ana .ino'daki not) - sadece bu iki
// sembole gercek tanimlariyla (globals.cpp) linker seviyesinde baglanan dar bildirim.
extern std::atomic<bool> afskRxDisplayPending;
extern char afskRxDisplayBuf[220];

// ============================================================
// SINE TABLE + MODEM ISR/TASK ICI DURUM (bu dosyaya ozel)
// ============================================================
const uint8_t sine_table[256] = {
  128, 131, 134, 137, 140, 143, 146, 149, 152, 156, 159, 162, 165, 168, 171, 174,
  176, 179, 182, 185, 188, 191, 193, 196, 199, 201, 204, 206, 209, 211, 213, 216,
  218, 220, 222, 224, 226, 228, 230, 232, 234, 236, 237, 239, 240, 242, 243, 245,
  246, 247, 248, 249, 250, 251, 252, 252, 253, 254, 254, 255, 255, 255, 255, 255,
  255, 255, 255, 255, 255, 254, 254, 253, 252, 252, 251, 250, 249, 248, 247, 246,
  245, 243, 242, 240, 239, 237, 236, 234, 232, 230, 228, 226, 224, 222, 220, 218,
  216, 213, 211, 209, 206, 204, 201, 199, 196, 193, 191, 188, 185, 182, 179, 176,
  174, 171, 168, 165, 162, 159, 156, 152, 149, 146, 143, 140, 137, 134, 131, 128,
  127, 124, 121, 118, 115, 112, 109, 106, 103, 99,  96,  93,  90,  87,  84,  81,
  79,  76,  73,  70,  67,  64,  62,  59,  56,  54,  51,  49,  46,  44,  42,  39,
  37,  35,  33,  31,  29,  27,  25,  23,  21,  19,  18,  16,  15,  13,  12,  10,
  9,   8,   7,   6,   5,   4,   3,   3,   2,   1,   1,   0,   0,   0,   0,   0,
  0,   0,   0,   0,   0,   1,   1,   2,   3,   3,   4,   5,   6,   7,   8,   9,
  10,  12,  13,  15,  16,  18,  19,  21,  23,  25,  27,  29,  31,  33,  35,  37,
  39,  42,  44,  46,  49,  51,  54,  56,  59,  62,  64,  67,  70,  73,  76,  79,
  81,  84,  87,  90,  93,  96,  99,  103, 106, 109, 112, 115, 118, 121, 124, 127
};

// ESP32 DDS / TX zamanlama degiskenleri (sadece bu dosyada kullanilir)
volatile uint16_t phase_accumulator = 0;
volatile uint32_t phase_inc_per_us_scaled = 0;
volatile uint8_t transmit = 0;
uint32_t next_bit_time = 0; // Absolute timing for AFSK TX

// TX sonrasi decoder'in tekrar dinlemeye baslamasini geciktiren "sagirlik" penceresi.
// Telsizin PTT birakma sonrasi ses kuyrugu/sidetone'unu kendi paketimiz sanip
// bozuk decode etmesini onler (bkz. modemTask). 250ms yetersiz kaldigi gozlemlendi
// (telsizin ses kuyrugu bu sureden uzun surebiliyor, mute bitince kalan kuyruk
// bozuk paket olarak decode ediliyordu) - 700ms'e cikarildi.
volatile uint32_t rx_mute_until = 0;
uint32_t lastTxEndTime = 0; // Son TX'in bitis zamani (mute penceresi disinda kalan TX-kuyrugu artiklarini "yanki" sayabilmek icin

int8_t adcval;
int16_t mult_cb[7], mult_sum;
uint32_t bias_sum;
uint16_t msg_pos;
uint8_t rawadc, since_last_chg, phase_err, current_symbol, last_symbol, last_symbol_inaframe;
volatile uint8_t inaframe; // Core1 (modemTask) yazar, Core0 (handleTxQueue) okur - kanal bosluk kontrolu icin
uint8_t bittimes, bitqlen, popbits, byteval, cb_pos;
uint8_t msg[PACKET_SIZE + 1];
uint8_t test, bias_cnt, adc_bias;
uint8_t calc_crc = CHECK_CRC_BY_DEFAULT;
uint8_t sync_err_cnt, bit_timer, thesebits;
int8_t adc_delay[6];
uint32_t bitq;
static uint16_t crc;

// --- AI Adaptive DSP Variables ---
uint32_t ai_noise_floor_sum = 0;
uint16_t ai_noise_floor = 0;
uint8_t ai_adaptive_sync_errs = 3;
uint32_t ai_saved_count = 0;

// Ring Buffer: Paket yığılmasında kayıp önlenir (5 slot, lock-free) - loop() (main .ino) tüketir
rx_slot_t rx_ring[RX_RING_SIZE];
volatile uint8_t rx_ring_head = 0; // Modem yazar (Core 1)
volatile uint8_t rx_ring_tail = 0; // loop() okur (Core 0)

// Bir paket dogru cozuldukten sonra bu sure icinde gelen CRC hatalari, ayni transmisyonun
// bozuk "hayalet" ikinci kopyasi sayilir (senkron toleransinin paket kuyrugunda sahte flag yakalamasi).
// Bu sayede crcErrorCount gercek ses/parazit sorunlarini yansitir, yanki ile sisirilmez.
uint32_t lastGoodDecodeTime = 0;

// "ON-YANKI" DUZELTMESI: Bazen bir transmisyonun TXDELAY (on hazirlik flag) kismi sirasinda
// demodulator henuz tam bit senkronuna kilitlenmeden sahte bir cerceve yakalar - bu, hemen
// ardindan gelen GERCEK paketin adreslerinin bozuk/karisik bir on-kopyasi olur ve CRC hatasi
// olarak sayilir. lastGoodDecodeTime'a dayali yanki filtresi bunu YAKALAYAMAZ, cunku o filtre
// sadece iyi bir cozumden SONRA gelen hatalari yankı sayar - burada bozuk kopya iyi cozumden
// ONCE geldigi icin o an gelecekte iyi bir paket olacagini bilemeyiz. Bunun yerine son CRC
// hatasinin onizlemesini kisa sureligine saklayip, hemen ardindan gelen iyi bir paketin kaynak
// cagri isareti bu onizlemede geciyorsa (yani ayni transmisyonun on-kopyasiysa) crcErrorCount'u
// ve gecmis kaydini geriye donuk duzeltiriz.
uint32_t lastCrcErrorTime = 0;
String lastCrcErrorPreview = "";
uint8_t lastCrcErrorHistIdx = 0;
bool lastCrcErrorHistValid = false;

// Uzak Digipeater'ların 8-30 saniye gecikmeyle tekrarladığı zayıf/bozuk yankıları yakalamak için
// son başarıyla çözülen çağrı işaretlerinin zaman damgalı hafızası
#define RECENT_CALL_COUNT 10
struct RecentCall {
    char call[10];
    uint32_t timestamp;
};
static RecentCall recent_calls[RECENT_CALL_COUNT];
static uint8_t recent_call_idx = 0;

void addRecentCall(const String& call) {
    String base = call;
    int dash = base.indexOf('-');
    if (dash > 0) base = base.substring(0, dash);
    base.trim();
    if (base.length() < 3) return;

    strncpy(recent_calls[recent_call_idx].call, base.c_str(), sizeof(recent_calls[recent_call_idx].call) - 1);
    recent_calls[recent_call_idx].call[sizeof(recent_calls[recent_call_idx].call) - 1] = '\0';
    recent_calls[recent_call_idx].timestamp = millis();
    recent_call_idx = (recent_call_idx + 1) % RECENT_CALL_COUNT;
}

bool isRecentCallEcho(const String& crcPreview) {
    uint32_t now = millis();
    for (uint8_t i = 0; i < RECENT_CALL_COUNT; i++) {
        if (recent_calls[i].call[0] != '\0' && (now - recent_calls[i].timestamp < 30000UL)) {
            if (crcPreview.indexOf(recent_calls[i].call) != -1) {
                return true;
            }
        }
    }
    return false;
}

// CRC hatali bir cerceveden kaynak (source) cagri isaretini cikarir (frame[7..13], AX.25
// adres alani - process_ax25_frame'deki ayni mantik). CRC tutmadigi icin bu alan da bit
// hatasi tasiyor olabilir - o yuzden "isNearOwnCallsign" ile SADECE bu amac icin kullanilir.
String extractSrcCallFromBuffer(uint8_t* buffer, uint16_t len) {
    if (len < 14) return "";
    String src = "";
    src.reserve(9);
    for (int i = 7; i < 13; i++) {
        char c = (buffer[i] >> 1) & 0x7F;
        if (c != ' ') src += c;
    }
    int src_ssid = (buffer[13] >> 1) & 0x0F;
    if (src_ssid > 0) src += "-" + String(src_ssid);
    return src;
}

// Kendi TX'imizin (sidetone/yankı/uzak digipeater tekrari) CRC hatali donusunu tespit eder.
// Tam string eslesmesi (src == aprs_callsign) yeterli DEGIL: CRC zaten tutmadigi icin cagri
// isareti alaninin kendisinde de bit hatasi olabilir (orn. "TA5LVC-12" -> "TA5LNC-12", V->N tek
// harf farki) - bu durumda tam esleme hicbir zaman gerceklesmez ve kendi paketimiz "CRC Hatali"/
// "Kurtarildi" olarak gorunmeye devam eder. SSID TAM esmeli (o alan bagimsiz bir bayt, karismasi
// farkli bir hata turudur), ama 6 haneli temel cagri isaretinde EN FAZLA 1 karakter farkina izin
// verilir - bu, baska GERCEK bir istasyonu yanlislikla "ben" sanma riskini pratikte sifira yakin
// tutarken (rastgele bir cagri isaretinin bizimkiyle 5/6 harfi ayni olmasi imkansiza yakin),
// tek bitlik demodulasyon hatalarini yakalar.
bool isNearOwnCallsign(const String& src) {
    if (src.length() == 0 || aprs_callsign.length() == 0) return false;

    String srcBase = src, srcSsid = "";
    int srcDash = srcBase.indexOf('-');
    if (srcDash > 0) { srcSsid = srcBase.substring(srcDash); srcBase = srcBase.substring(0, srcDash); }

    String myBase = aprs_callsign, mySsid = "";
    int myDash = myBase.indexOf('-');
    if (myDash > 0) { mySsid = myBase.substring(myDash); myBase = myBase.substring(0, myDash); }

    if (srcSsid != mySsid) return false;
    if (srcBase.length() != myBase.length()) return false;

    int diffs = 0;
    for (size_t i = 0; i < srcBase.length(); i++) {
        if (srcBase[i] != myBase[i]) diffs++;
    }
    return diffs <= 1;
}

// Kaydedilen slotun index'ini dondurur - cagiran taraf (process_ax25_frame) konum/pusula
// bilgilerini bu index uzerinden ek olarak doldurabilir.
uint8_t addToHistory(const String& tnc2_packet, uint8_t status, bool ai_saved = false, bool bit_fixed = false) {
    time_t now = time(nullptr);
    if (now > 1700000000) { // NTP senkronize olmus (2023'ten sonraki gercekci bir epoch)
        struct tm timeinfo;
        localtime_r(&now, &timeinfo);
        snprintf(rx_history[rx_history_index].timeStr, sizeof(rx_history[rx_history_index].timeStr),
                 "%02d.%02d.%04d %02d:%02d:%02d",
                 timeinfo.tm_mday, timeinfo.tm_mon + 1, timeinfo.tm_year + 1900,
                 timeinfo.tm_hour, timeinfo.tm_min, timeinfo.tm_sec);
    } else {
        // Zaman henuz senkronize degilse (WiFi yok / NTP alinamadi), calisma suresine gore goster
        uint32_t sec = millis() / 1000;
        uint32_t h = (sec % 86400) / 3600;
        uint32_t m = (sec % 3600) / 60;
        uint32_t s = sec % 60;
        snprintf(rx_history[rx_history_index].timeStr, sizeof(rx_history[rx_history_index].timeStr), "~%02d:%02d:%02d", (int)h, (int)m, (int)s);
    }
    strncpy(rx_history[rx_history_index].data, tnc2_packet.c_str(), sizeof(rx_history[rx_history_index].data) - 1);
    rx_history[rx_history_index].data[sizeof(rx_history[rx_history_index].data) - 1] = '\0';
    rx_history[rx_history_index].status = status;
    rx_history[rx_history_index].digipeated = false; // Digipeat edilirse process_ax25_frame ayrica true yapar
    rx_history[rx_history_index].noGateReason[0] = '\0'; // Gate edilmediyse process_ax25_frame ayrica doldurur
    rx_history[rx_history_index].hasPos = false; // Konum bilgisi cagiran tarafindan ayrica doldurulur
    rx_history[rx_history_index].callsign[0] = '\0';
    rx_history[rx_history_index].comment[0] = '\0';
    rx_history[rx_history_index].ai_saved = ai_saved;
    rx_history[rx_history_index].bit_fixed = bit_fixed;
    uint8_t usedIndex = rx_history_index;
    rx_history_index = (rx_history_index + 1) % HISTORY_SIZE;
    if (rx_history_count < HISTORY_SIZE) rx_history_count++;
    return usedIndex;
}

// --- RX ORNEKLEME: DMA TABANLI SUREKLI ADC (bkz. config.h AFSK_ADC_SAMPLE_RATE_HZ notu) ---
// Eski yontem: 13.2kHz donanim zamanlayici -> ISR -> modemTask'i uyandir -> analogRead().
// Bu, HER TEK ORNEK icin CPU'nun aktif olarak ADC'yi okumasini gerektiriyordu; WiFi/web
// gorevleri CPU'yu geciktirirse ornekler kacip dogrusal interpolasyonla tahmin ediliyordu
// (missedSampleCount/maxMissedBurst). Yeni yontemde ornekler ESP-IDF'in adc_continuous
// (DMA) surucusu tarafindan donanim hassasiyetiyle, CPU'nun hic karismasina gerek
// kalmadan toplanir ve bu ring buffer'a yazilir - CPU ne kadar gecikse de GERCEK ornek
// kaybolmaz (ring buffer 512 ornek ~38ms paye tasir, normal kosullarda dolmaz).
static volatile uint16_t adcSampleRing[ADC_SAMPLE_RING_SIZE];
static volatile uint16_t adcRingHead = 0; // ISR (DMA callback) yazar
static volatile uint16_t adcRingTail = 0; // modemTask okur
// Bu halka normal kosullarda dolmaz (~38ms pay), ama EEPROM.commit() gibi flash
// yazimlari sirasinda HER IKI cekirdegin komut onbellegi kisa sureligine durur ve
// modemTask tuketimi gecikebilir (bkz. kararlilik denetimi notu). rx_ring'deki
// ringOverflowCount ile AYNI mantik: dolulukta sessizce en yeni ornek atlanir,
// bu sayac olmadan bu kayip hic fark edilmezdi.
volatile uint32_t adcRingOverflowCount = 0;
static adc_continuous_handle_t afskAdcHandle = NULL;
static adc_channel_t afskAdcChannel; // ISR'de hangi ornegin RX sesi oldugunu ayirt etmek icin

// NOT: LoRa tarafindaki batarya voltaji okumasi (globals.cpp readBatteryVoltage(), pin:
// Lora_globals.h VBAT_ADC_PIN=1) ile bu RX sesi (ADC_PIN=4) AYNI ADC_UNIT_1 donanimini
// paylasiyordu. ESP-IDF'te adc_continuous (DMA/surekli mod) ile klasik analogRead/
// analogReadMilliVolts (oneshot mod) AYNI ADC unitesini es zamanli kullanamaz - web
// arayuzu her batarya durumu sorgusunda (JSON/AJAX) analogReadMilliVolts cagirdiginda
// donanim kisa sureligine oneshot moda gecip DMA'nin o anki ornekleme akisini kesintiye
// ugratiyor, bu da ozellikle web paneli acikken duzensiz paket kaybina/decode hatasina
// yol aciyordu. Cozum: VBAT kanalini da AYNI adc_continuous pattern'ine (round-robin 2.
// kanal olarak) ekleyip tek bir DMA surucusunden okumak - boylece hic çakışma kalmaz.
// Lora_globals.h'yi TAMAMEN include ETMİYORUZ (EEPROM makro cakismasi kurali) - bu yuzden
// pin numarasi burada SABIT olarak tekrarlaniyor; Lora_globals.h'deki VBAT_ADC_PIN
// degistirilirse burasi da guncellenmelidir.
#define AFSK_VBAT_ADC_PIN 1
static adc_channel_t afskVbatAdcChannel;
static bool afskVbatChannelValid = false;
static volatile uint16_t afskVbatRaw12 = 0; // ISR yazar, getAfskVbatMilliVolts() (ana loop) okur
static adc_cali_handle_t afskVbatCaliHandle = NULL;

// DMA'nin bir "conv_frame"i (birden fazla ornek) hazir olunca cagirir (IRAM, ISR baglami).
// ESP32-S3/S2/C3 vb. (orijinal ESP32 haric) adc_digi_output_data_t::type2 birligini kullanir -
// bu proje SADECE ESP32-S3 hedefledigi icin dogrudan type2 kullaniliyor.
static bool IRAM_ATTR afskAdcConvDoneCb(adc_continuous_handle_t handle, const adc_continuous_evt_data_t *edata, void *user_data) {
    for (uint32_t k = 0; k < edata->size; k += SOC_ADC_DIGI_RESULT_BYTES) {
        adc_digi_output_data_t *p = (adc_digi_output_data_t*)&edata->conv_frame_buffer[k];
        if (afskVbatChannelValid && p->type2.channel == afskVbatAdcChannel) {
            afskVbatRaw12 = p->type2.data; // dusuk hizda yeterli, filtresiz son deger
            continue;
        }
        uint16_t nextHead = (adcRingHead + 1) % ADC_SAMPLE_RING_SIZE;
        if (nextHead != adcRingTail) {
            adcSampleRing[adcRingHead] = (uint16_t)p->type2.data;
            adcRingHead = nextHead;
        } else {
            // Ring buffer dolu olsa bile (normal kosullarda olmaz - bkz. yukaridaki not)
            // sessizce en yeni ornegi atlariz; modemTask zaten TX/test/mute pencerelerinde
            // kuyruktaki eski ornekleri hizlica tuketip yetisecektir. Sayac olmadan bu
            // kayip HIC fark edilmezdi (bkz. kararlilik denetimi bulgusu).
            adcRingOverflowCount++;
        }
    }
    BaseType_t mustYield = pdFALSE;
    vTaskNotifyGiveFromISR(modemTaskHandle, &mustYield);
    return (mustYield == pdTRUE);
}

// setup()'tan (afsk_enabled ise) BIR KEZ cagirilir - ADC_PIN'i (GPIO4, ADC1 kanali)
// AFSK_ADC_SAMPLE_RATE_HZ hizinda surekli/DMA modunda okumaya baslar. Attenuation
// (ADC_ATTEN_DB_11) eski analogSetPinAttenuation(ADC_PIN, ADC_11db) ile AYNI deger -
// DC bias/trim-pot kalibrasyonunu bozmamak icin degistirilmemelidir.
void initContinuousAdc() {
    adc_unit_t unit;
    esp_err_t err = adc_continuous_io_to_channel(ADC_PIN, &unit, &afskAdcChannel);
    if (err != ESP_OK || unit != ADC_UNIT_1) {
        Serial.println("[ADC] HATA: ADC_PIN gecerli bir ADC1 pini degil, RX ornekleme baslatilamadi!");
        return;
    }

    // VBAT kanali AYNI ADC_UNIT_1'de mi tespit et - degilse (orn. farkli donanim revizyonu)
    // sessizce atla, readBatteryVoltage() eski oneshot yontemine geri duser.
    adc_unit_t vbatUnit;
    afskVbatChannelValid = (adc_continuous_io_to_channel(AFSK_VBAT_ADC_PIN, &vbatUnit, &afskVbatAdcChannel) == ESP_OK)
                           && (vbatUnit == ADC_UNIT_1);

    adc_continuous_handle_cfg_t handleCfg = {};
    handleCfg.max_store_buf_size = 1024;
    handleCfg.conv_frame_size = 64;
    err = adc_continuous_new_handle(&handleCfg, &afskAdcHandle);
    if (err != ESP_OK) {
        Serial.println("[ADC] adc_continuous_new_handle basarisiz, RX ornekleme baslatilamadi!");
        return;
    }

    static adc_digi_pattern_config_t pattern[2];
    pattern[0].atten = ADC_ATTEN_DB_11;
    pattern[0].channel = afskAdcChannel;
    pattern[0].unit = ADC_UNIT_1;
    pattern[0].bit_width = ADC_BITWIDTH_12;
    uint8_t patternCount = 1;
    if (afskVbatChannelValid) {
        pattern[1].atten = ADC_ATTEN_DB_11;
        pattern[1].channel = afskVbatAdcChannel;
        pattern[1].unit = ADC_UNIT_1;
        pattern[1].bit_width = ADC_BITWIDTH_12;
        patternCount = 2;
    }

    adc_continuous_config_t adcConfig = {};
    adcConfig.pattern_num = patternCount;
    adcConfig.adc_pattern = pattern;
    // Round-robin pattern'de sample_freq_hz TUM kanallar arasinda paylasilir (ESP-IDF semantigi) -
    // RX sesinin (AFSK kanali) gercek hizi AFSK_ADC_SAMPLE_RATE_HZ'de SABIT kalsin diye,
    // VBAT kanali eklendiginde toplam hiz kanal sayisiyla carpiliyor (bit senkronu icin
    // kritik olan AFSK ornekleme orani asla degismez).
    adcConfig.sample_freq_hz = AFSK_ADC_SAMPLE_RATE_HZ * patternCount;
    adcConfig.conv_mode = ADC_CONV_SINGLE_UNIT_1;
    adcConfig.format = ADC_DIGI_OUTPUT_FORMAT_TYPE2;

    err = adc_continuous_config(afskAdcHandle, &adcConfig);
    if (err != ESP_OK) {
        Serial.println("[ADC] adc_continuous_config basarisiz, RX ornekleme baslatilamadi!");
        return;
    }

    if (afskVbatChannelValid && afskVbatCaliHandle == NULL) {
        adc_cali_curve_fitting_config_t caliCfg = {};
        caliCfg.unit_id = ADC_UNIT_1;
        caliCfg.atten = ADC_ATTEN_DB_11;
        caliCfg.bitwidth = ADC_BITWIDTH_12;
        if (adc_cali_create_scheme_curve_fitting(&caliCfg, &afskVbatCaliHandle) != ESP_OK) {
            afskVbatCaliHandle = NULL; // Kalibrasyon desteklenmiyorsa getAfskVbatMilliVolts() 0 doner, readBatteryVoltage() eski yonteme duser
        }
    }

    adc_continuous_evt_cbs_t cbs = {};
    cbs.on_conv_done = afskAdcConvDoneCb;
    adc_continuous_register_event_callbacks(afskAdcHandle, &cbs, NULL);

    err = adc_continuous_start(afskAdcHandle);
    if (err != ESP_OK) {
        Serial.println("[ADC] adc_continuous_start basarisiz, RX ornekleme baslatilamadi!");
        return;
    }

    Serial.println("[ADC] Surekli (DMA) RX ornekleme baslatildi (" + String(AFSK_ADC_SAMPLE_RATE_HZ) + " Hz)" +
                    (afskVbatChannelValid ? ", VBAT ayni surucuye eklendi." : "."));
}

// AFSK'nin DMA surucusune eklenen VBAT kanalindan en son okunan degeri mV olarak dondurur.
// ADC continuous aktif degilse (AFSK pasif/henuz baslamadi) veya kalibrasyon kurulamadiysa
// 0 doner - cagiran taraf (globals.cpp readBatteryVoltage()) bu durumda eski oneshot
// analogReadMilliVolts() yontemine geri duser (o an ADC_UNIT_1 zaten bos oldugu icin cakisma riski yok).
uint32_t getAfskVbatMilliVolts() {
    if (afskAdcHandle == NULL || !afskVbatChannelValid || afskVbatCaliHandle == NULL) return 0;
    int mv = 0;
    if (adc_cali_raw_to_voltage(afskVbatCaliHandle, afskVbatRaw12, &mv) != ESP_OK) return 0;
    return (uint32_t)mv;
}

// OTA yuklemesi gibi surelerde (eskiden timerStop(modem_timer)) ornegelemeyi durdurur -
// bkz. Afsk_web_dashboard.cpp OTA upload handler'i. SADECE adc_continuous_stop() YETERSIZ
// kaldi: OTA sirasinda flash'a yazma (Update.write) da DMA kullaniyor, "durdurulmus" ama
// hala kayitli/tahsisli kalan ADC continuous handle'i bu DMA kaynagiyla cakisip yuklemeyi
// yarida tikiyordu (TNC projesinde saha testinde gozlendi). Cozum: handle'i TAMAMEN
// sokmek (deinit) - donanim/DMA kaynagi OTA suresince tamamen serbest kalir.
//
// KRITIK YARIS DUZELTMESI (2. deneme - modemTask'i askiya almak YETERSIZ cikti):
// adc_continuous_start()/init() ORIJINAL OLARAK .ino'nun setup()'inda, yani Arduino'nun
// ana gorevinde (daha sonra loop()'u da calistiran AYNI gorev) cagriliyor. ESP-IDF'in
// ic ADC kilidi (adc_lock), kilidi OLUSTURAN goreve baglidir - BASKA bir gorevden
// (networkTask, Core0) adc_continuous_stop()/deinit() cagrilirsa, kilidi "capraz
// gorevden" serbest birakma denemesi "assert failed: xTaskPriorityDisinherit" ile
// cokuyor (saha testinde /lora/update uzerinden addr2line ile adc_lock_release()
// izine kadar DOGRULANDI - modemTask'i suspend etmek bu gorev-sahiplik uyumsuzlugunu
// COZMEDI, cunku sorun modemTask ile degil, cagiran gorevin KENDISIYLE ilgili).
// Cozum: gercek stop/deinit/init cagrilarini, kilidin asil sahibi olan gorevde
// (Arduino'nun loop() gorevi, bkz. .ino loop()'taki serviceOtaAdcAction() cagrisi)
// yaptiriyoruz - networkTask sadece bir bayrakla talep edip sonucu kisa sureli
// polling ile bekliyor.
static std::atomic<bool> otaAdcActionPending(false);
static std::atomic<bool> otaAdcActionIsPause(false); // true=durdur, false=yeniden baslat
static std::atomic<bool> otaAdcActionDone(false);

void pauseContinuousAdc() {
    if (modemTaskHandle != NULL) vTaskSuspend(modemTaskHandle); // ADC handle'ina es zamanli erisimi onle
    otaAdcActionDone.store(false, std::memory_order_release);
    otaAdcActionIsPause.store(true, std::memory_order_release);
    otaAdcActionPending.store(true, std::memory_order_release);
    uint32_t waited = 0;
    while (!otaAdcActionDone.load(std::memory_order_acquire) && waited < 3000) {
        delay(5);
        waited += 5;
    }
}

// OTA basarisiz olup normal calismaya donulurse ADC'yi SIFIRDAN yeniden kurar
// (pauseContinuousAdc() handle'i tamamen soktugu icin sadece start() yetmez).
void resumeContinuousAdc() {
    otaAdcActionDone.store(false, std::memory_order_release);
    otaAdcActionIsPause.store(false, std::memory_order_release);
    otaAdcActionPending.store(true, std::memory_order_release);
    uint32_t waited = 0;
    while (!otaAdcActionDone.load(std::memory_order_acquire) && waited < 3000) {
        delay(5);
        waited += 5;
    }
    if (modemTaskHandle != NULL) vTaskResume(modemTaskHandle); // askidaydi (bkz. pauseContinuousAdc)
}

// loop() icinden HER turda cagrilmali (bkz. .ino loop()) - ADC durdur/baslat
// islemini kilidin asil sahibi olan gorev baglaminda gercekten yapan kisim.
void serviceOtaAdcAction() {
    if (!otaAdcActionPending.load(std::memory_order_acquire)) return;
    if (otaAdcActionIsPause.load(std::memory_order_acquire)) {
        if (afskAdcHandle != NULL) {
            adc_continuous_stop(afskAdcHandle);
            adc_continuous_deinit(afskAdcHandle);
            afskAdcHandle = NULL;
        }
    } else {
        initContinuousAdc();
    }
    otaAdcActionPending.store(false, std::memory_order_release);
    otaAdcActionDone.store(true, std::memory_order_release);
}

// DAR (narrow) extern: TWDT kayit/besleme fonksiyonlari globals.cpp'de tanimli
// (Lora_globals.h'yi burada include EDEMEYIZ - ayni isimli farkli-degerli EEPROM
// makrolari AFSK tarafiyla cakisir, bkz. dosya basindaki "narrow extern" notu).
extern void addThisTaskToWatchdog(const char* taskName);
extern void feedWatchdog();

// Modem Task (Runs on Core 1)
void modemTask(void *pvParameters) {
    bool current_frame_ai_saved = false;
    addThisTaskToWatchdog("modemTask");
    while(1) {
        // DMA'nin "conv_frame hazir" bildirimini bekle (bkz. afskAdcConvDoneCb). Gercek
        // ornekler ring buffer'da bekliyor - bildirim sayisi onemli degil, asagidaki
        // while dongusu ring buffer'daki TUM bekleyen ornekleri tuketir. 100ms zaman
        // asimi ile beklenir ki veri gelmese bile TWDT periyodik olarak beslenebilsin.
        feedWatchdog();
        ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(100));

        // --- TX ISTEGI VARSA ONCELIKLE ONU ISLE ---
        // Gonderim (send_ax25_frame -> delay_and_tx_bit) artik BURADA, Core1'in kendi
        // baglaminda, WiFi/web sunucusuyla (Core0/networkTask) hic CPU rekabetine girmeden
        // calisiyor - onceden handleTxQueue() (Core0) icinden dogrudan cagriliyordu, bu da
        // WiFi surucusunun araya girmesiyle delay_and_tx_bit()'in mikrosaniye hassasiyetli
        // PWM guncellemesinde ara sira atlama/faz sicramasina (duzensiz decode sorununa) yol
        // aciyordu.
        if (txRequestPending) {
            Serial.printf("[TX] PTT aciliyor, %u bayt gonderiliyor\n", (unsigned int)txRequestLen);
            send_ax25_frame(txRequestFrame, txRequestLen);
            txRequestPending = false;
            continue;
        }

        // Ring buffer'daki TUM bekleyen ornekleri tuket. Eskiden burada "missed" sayimina
        // dayali DOGRUSAL INTERPOLASYON vardi (CPU gecikince araya tahmini deger
        // uretiliyordu) - artik GEREK YOK: her ornek DMA tarafindan donanim hassasiyetiyle
        // gercekten toplandi, CPU ne kadar gecikse de GERCEK veri kaybolmadi (ring buffer
        // tasmadigi surece - bkz. ADC_SAMPLE_RING_SIZE notu).
        while (adcRingTail != adcRingHead) {
            uint16_t raw12 = adcSampleRing[adcRingTail];
            adcRingTail = (adcRingTail + 1) % ADC_SAMPLE_RING_SIZE;

            // --- TX ESNASINDA RX'İ DURDUR (MÜKEMMEL TX İÇİN) ---
            // Gönderme (TX) yaparken sinyal okumaya ve ağır DSP matematiğine gerek yoktur.
            if (transmit) continue;

            // --- TEST MODU: RF ALIMINI (DECODE) DURDUR ---
            // Seviye/temizlik testi yaparken gercek trafik decode edilmesin, DCD/CRC sayaclari
            // test paketleriyle kirlenmesin. Test modu kapanir kapanmaz alim otomatik devam eder.
            if (test_mode_en) continue;

            // --- TX SONRASI SAGIRLIK PENCERESI ---
            // PTT birakildiginda telsizin ses hattinda kisa bir sonumlenme/settling kuyrugu
            // kalabilir (sidetone, ramp-down). Bu kalinti sesi decoder hemen "yeni paket"
            // sanip bozuk (CRC hatali) olarak loglamasin diye, TX bitiminden sonra kisa bir
            // sure decode devre disi tutulur.
            if (millis() < rx_mute_until) continue;

            // Eski analogRead()>>4 (12-bit -> 8-bit) olcekleme ile AYNI - rx_threshold/AGC/
            // DC-bias kalibrasyonunu bozmamak icin degistirilmemelidir.
            rawadc = (uint8_t)(raw12 >> 4);

            // Clipping Detektörü: Sinyal min/max sınırlara (0 veya 255) vuruyorsa ses çok açıktır
            if (rawadc <= 5 || rawadc >= 250) {
                audioClipCount++;
            }

            // Canli sinyal seviyesi (VU metre): DC bias'tan (adc_bias, ~128) en yuksek sapmayi
            // bir pencere boyunca izler, telsiz ses seviyesi ayarlarken web'de gosterilir.
            {
                uint8_t dev = (rawadc > adc_bias) ? (rawadc - adc_bias) : (adc_bias - rawadc);
                if (dev > signalPeakLevel) signalPeakLevel = dev;
                if (millis() - signalPeakWindowStart > SIGNAL_PEAK_WINDOW_MS) {
                    signalPeakWindowStart = millis();
                    signalPeakLevel = dev; // pencereyi sifirlarken bu orneği kaybetme
                }
                // Uzun pencere (10sn): trim pot ayari yaparken kisa/nadir tepe darbelerini
                // de yakalar, sadece anlik degeri degil gercek en kotu durumu gosterir.
                if (dev > signalPeakLevelLong) signalPeakLevelLong = dev;
                if (millis() - signalPeakWindowStartLong > SIGNAL_PEAK_WINDOW_LONG_MS) {
                    signalPeakWindowStartLong = millis();
                    signalPeakLevelLong = dev;
                }
                // 1sn pencere + waterfall halka tamponu: her pencere kapanisinda o saniyenin
                // tepe degeri (yuzde olarak) sigHistory'ye yazilir. sigHistory sadece web
                // handler tarafindan okunuyor (gosterge amacli, tek byte yazim atomik oldugu
                // icin ek kilitlemeye gerek yok).
                if (dev > signalPeakLevel1s) signalPeakLevel1s = dev;
                if (millis() - signalPeakWindowStart1s > SIGNAL_PEAK_WINDOW_1S_MS) {
                    signalPeakWindowStart1s = millis();
                    int pct1s = ((int)signalPeakLevel1s * 100) / 128;
                    if (pct1s > 100) pct1s = 100;
                    sigHistory[sigHistoryIdx] = (uint8_t)pct1s;
                    sigHistoryIdx = (sigHistoryIdx + 1) % SIG_HISTORY_SIZE;
                    signalPeakLevel1s = dev;
                }
            }

        // Daha yumusak IIR filtre ile DC Bias takibi (Ani ziplamalari onler)
        // bias_sum = bias_sum - (bias_sum / 256) + rawadc
        if (bias_cnt == 0) {
            bias_sum = 128 * 256; // Baslangic degeri (ortada)
            bias_cnt = 1;
        }
        bias_sum = bias_sum - (bias_sum >> 8) + rawadc;
        adc_bias = (uint8_t) (bias_sum >> 8);
        adcval = rawadc - adc_bias;

    if (++cb_pos == 7) cb_pos = 0;
    mult_sum -= mult_cb[cb_pos];
    // Guvenlik: asiri dogmus (clipped) sinyalde adcval*adc_delay carpimi 16000'e yaklasabilir;
    // 7 tapin toplami o zaman int16_t sinirini (32767) asip negatife sarar (overflow), bu da
    // AGC zarfini ve Schmitt Trigger'i guvenilmez hale getirir. Taskmayi KAYNAGINDA (toplamadan
    // once, her bir tap'i) sinirlandirarak 7 tapin toplami hicbir zaman int16_t sinirini asamaz.
    int16_t tap = (int16_t)((int32_t)adcval * adc_delay[5]);
    if (tap > 4000) tap = 4000;
    else if (tap < -4000) tap = -4000;
    mult_cb[cb_pos] = tap;
    mult_sum += mult_cb[cb_pos];

    // --- AI Adaptive Noise Floor Tracking (artik SADECE web dashboard'daki tanisal
    // gostergeler icin hesaplaniyor - asagidaki Schmitt Trigger karari BUNU kullanmiyor) ---
    int16_t abs_mult = (mult_sum < 0) ? -mult_sum : mult_sum;
    if (!inaframe) {
        // Kanal bostayken (idle) arka plan gurultusunu (noise floor) yavasca ogrenir.
        // Bu sayede ortam gurultusu artsa bile squelch (esik) otomatik yukari kayar.
        if (ai_noise_floor_sum == 0) ai_noise_floor_sum = abs_mult << 10;
        ai_noise_floor_sum = ai_noise_floor_sum - (ai_noise_floor_sum >> 10) + abs_mult;
        ai_noise_floor = (uint16_t)(ai_noise_floor_sum >> 10);
    }
    if (abs_mult > signal_envelope) {
        signal_envelope = abs_mult;                              // Ani yukselis: hemen yakala
    } else {
        signal_envelope -= (signal_envelope >> AGC_DECAY_SHIFT) + 1; // Yavas sonum (leaky peak)
        if (signal_envelope < 0) signal_envelope = 0;
    }

    // AI Adaptive PLL (Sync Tolerance): Sinyal-Gurultu Oranina (SNR) gore PLL toleransini esnet/daralt.
    // Eger sinyal cok gucluyse (gurultunun 4 katisindan fazla), kati davran ve parazitleri hizlica ele.
    // Sinyal zayifsa, toleransi artirarak (gevseterek) gurultulu paketleri kurtarmaya calis.
    if (signal_envelope > (ai_noise_floor * 4)) {
        ai_adaptive_sync_errs = max_sync_errs > 1 ? max_sync_errs - 1 : 1; // Kati (Strict)
    } else {
        ai_adaptive_sync_errs = max_sync_errs + 2; // Gevsek (Tolerate noise)
    }

    // SABIT ESIK (Schmitt Trigger): kullanicinin referans aldigi orijinal KI4MCW/N1VG
    // Arduino TNC koduyla birebir ayni mantik - AGC/ogrenilen gurultu tabani tabanli
    // dinamik esik KALDIRILDI. Ham/filtresiz discriminator sesinde (De-emphasis'siz DSUB
    // ciktisi gibi) dinamik esik, sessiz anlardaki kalinti gurultuyu "taban" sanip
    // yukseliyor ve zayif/orta seviye gercek paketleri atlatiyordu - referans koddaki
    // sabit deger (orijinali 100) boyle bir yanlis-ogrenme riski tasimiyor. rx_threshold
    // artik "gurultu tabaninin uzerine eklenen margin" degil, KORELATORUN (mult_sum)
    // DOGRUDAN KARSILASTIRILDIGI SABIT DEGERDIR - web arayuzunden ayarlanabilir (1-100),
    // referans kodun sabit degerine denk gelmesi icin varsayilani 100'e cekildi (bkz.
    // eeprom_store.cpp).
    if (current_symbol == AX25_SPACE) {
        if (mult_sum <= -rx_threshold) current_symbol = AX25_MARK;
    } else {
        if (mult_sum >= rx_threshold) current_symbol = AX25_SPACE;
    }

    if (++since_last_chg > 250) since_last_chg = 250; // ust sinir carrier_loss_samples'in max degeriyle (250) uyumlu
    thesebits = 0;

    for (uint8_t x = 5; x >= 1; x--) adc_delay[x] = adc_delay[x - 1];
    adc_delay[0] = adcval;

    if (inaframe) {
        // Tasiyici kaybi (carrier loss) korumasi: sync_err_cnt SADECE sembol gecisi
        // oldugunda artar (asagidaki blok). Kanal tamamen sessizlesirse (istasyon TX'i
        // birakti / squelch kapandi, artik hic gecis yok) sync_err_cnt hicbir zaman
        // MAX_SYNC_ERRS'e ulasamaz ve inaframe SONSUZA KADAR 1'de takili kalirdi - bu da
        // DCD_PIN'i surekli HIGH'ta birakip handleTxQueue()'nun "kanal mesgul" sanip TX
        // kuyrugunu (RF beacon dahil) kalici olarak bloke etmesine yol aciyordu.
        // since_last_chg (~200 ornek = ~15ms gecissiz sure, normal bit-stuffing'in en
        // uzun gecissiz araligindan - ~55 ornek - fazlasiyla genis) burada tasiyici
        // kaybi olarak yorumlanip dinleme durumuna donulur.
        if (since_last_chg >= carrier_loss_samples) {
            inaframe = 0;
            msg_pos = 0;
            sync_err_cnt = 0;
            bitq = 0;
            bitqlen = 0;
            bit_timer = 0;
            bittimes = 0;
            // digitalWrite(DCD_PIN, LOW);
            continue;
        }
        bit_timer--;
        if (current_symbol != last_symbol) {
            last_symbol = current_symbol;
            since_last_chg = 0;
            if (bit_timer == 11 || bit_timer == 0) {
                sync_err_cnt = 0; // Mükemmel hizalama
            } else if (bit_timer >= 7 && bit_timer <= 10) {
                bit_timer -= 1; // Geç gelmiş (Late), hızlandırarak 0'a daha çabuk ulaş
                sync_err_cnt = 0;
            } else if (bit_timer >= 1 && bit_timer <= 4) {
                bit_timer += 1; // Erken gelmiş (Early), yavaşlatarak 0'a ulaşmayı geciktir
                sync_err_cnt = 0;
            } else {
                // 5 ve 6: Tam ortada geçiş! (Gürültü veya ciddi senkron kaybı)
                sync_err_cnt += 2;
                if (sync_err_cnt > max_sync_errs && sync_err_cnt <= ai_adaptive_sync_errs) {
                    current_frame_ai_saved = true; // AI tolerant mod sayesinde kurtarilan bir bit
                }
                if (sync_err_cnt > ai_adaptive_sync_errs) {
                    sync_err_cnt = 0;
                    msg_pos = 0;
                    inaframe = 0;
                    bitq = 0;
                    bitqlen = 0;
                    bit_timer = 0;
                    bittimes = 0;
                    current_frame_ai_saved = false;
                    // digitalWrite(DCD_PIN, LOW);
                    syncAbortCount++;
                    continue;
                }
            }
        }
        if (bit_timer == 0) {
            bit_timer = 11;
            bittimes++;
            if (current_symbol != last_symbol_inaframe) {
                thesebits = bittimes + 1;
                bittimes = 0;
                last_symbol_inaframe = current_symbol;
            }
        }
    } else {
        phase_err = since_last_chg;
        while (phase_err >= 11) phase_err -= 11;
        bittimes = 0;
        test = since_last_chg + 5;
        while (test > 11) {
            test -= 11;
            bittimes++;
        }
        thesebits = 0;
        if (current_symbol == last_symbol) continue;
        last_symbol = current_symbol;
        since_last_chg = 0;
        if ((phase_err >= 4) && (phase_err <= 7)) {
            bitq = 0;
            bitqlen = 0;
            // digitalWrite(DCD_PIN, LOW);
        }
        thesebits = bittimes + 1;
    }

    if (thesebits == 0) continue;
    else thesebits--;

    switch (thesebits) {
        case 1: break;
        case 2: bitq |= (0x01 << bitqlen); break;
        case 3: bitq |= (0x03 << bitqlen); break;
        case 4: bitq |= (0x07 << bitqlen); break;
        case 5: bitq |= (0x0F << bitqlen); break;
        case 6: bitq |= (0x1F << bitqlen); thesebits = 5; break;
        case 7:
            if ((bitqlen == 1) && (bitq == 0)) {
                bitq = 0x7E; bitqlen = 8;
            } else if (bitqlen < 4) {
                bitq = 0x7E; bitqlen = 8;
            } else if (bitqlen >= 4) {
                bitq = (bitq & 0xFF) | 0x7E00; bitqlen = 16;
            } else {
                bitq = 0x7E; bitqlen = 8;
            }
            thesebits = 0;
            break;
        default:
            msg_pos = 0; inaframe = 0; bitq = 0; bitqlen = 0; thesebits = 0;
            // digitalWrite(DCD_PIN, LOW);
            break;
    }
    bitqlen += thesebits;

    while (bitqlen >= 8) {
        byteval = bitq & 0xFF;
        if (byteval == 0x7E) {
            if (inaframe == 0) {
                inaframe = 1;
                last_symbol_inaframe = current_symbol;
                sync_err_cnt = 0;
                bit_timer = 15;
                bittimes = 0;
                popbits = 8;
                current_frame_ai_saved = false;
            } else if (msg_pos < MIN_PACKET_LEN) {
                // Cok kisa/bozuk bir on-parca (gurultu vb.) - msg_pos SIFIRLANMALI, aksi halde
                // bu artik veriler bir sonraki gercek cercevenin basina "kaynasip" adres
                // alanlarini kaydirir ve CRC hatasina/yanlis decode edilen adreslere yol acar.
                msg_pos = 0;
                popbits = 8;
            } else {
                if (msg_pos > 0) {
                    uint8_t next_head = (rx_ring_head + 1) % RX_RING_SIZE;
                    if (next_head != rx_ring_tail) { // Buffer dolu değilse yaz
                        memcpy(rx_ring[rx_ring_head].data, (void*)msg, msg_pos);
                        rx_ring[rx_ring_head].len = msg_pos;
                        rx_ring[rx_ring_head].ai_saved = current_frame_ai_saved;
                        rx_ring_head = next_head; // Atomik index ilerlet
                    } else {
                        ringOverflowCount++; // Buffer doluydu, paket sessizce degil artik izlenebilir sekilde düşürüldü
                    }
                }
                msg_pos = 0;
                sync_err_cnt = 0;
                bittimes = 0;
                popbits = 8;
                current_frame_ai_saved = false;
            }
        } else if (inaframe == 1) {
            msg[msg_pos] = byteval;
            msg_pos++;
            if (msg_pos > PACKET_SIZE) {
                sync_err_cnt = 0; msg_pos = 0; inaframe = 0; bitq = 0; bitqlen = 0; bit_timer = 0; bittimes = 0;
                current_frame_ai_saved = false;
                // digitalWrite(DCD_PIN, LOW);
                frameAbortCount++;
                continue;
            }
            // if (byteval == 0x03) digitalWrite(DCD_PIN, HIGH);
            popbits = 8;
        } else {
            popbits = 1;
        }
        bitq = (bitq >> popbits);
        bitqlen -= popbits;
    }
    } // End of ring buffer tuketme dongusu
    } // End of while(1)
} // End of modemTask

// --- ANTI-FLOOD BUFFER ---
uint16_t flood_hashes[ANTI_FLOOD_SIZE];
uint32_t flood_times[ANTI_FLOOD_SIZE];
uint8_t flood_index = 0;

uint16_t calculate_hash(uint8_t* data, uint16_t len, uint16_t h = 0) {
    for (uint16_t i = 0; i < len; i++) {
        h = (h << 5) - h + data[i];
    }
    return h;
}

bool is_duplicate(uint16_t hash) {
    uint32_t now = millis();
    for (uint8_t i = 0; i < ANTI_FLOOD_SIZE; i++) {
        if (flood_hashes[i] == hash && (now - flood_times[i]) < 30000) {
            return true;
        }
    }
    flood_hashes[flood_index] = hash;
    flood_times[flood_index] = now;
    flood_index = (flood_index + 1) % ANTI_FLOOD_SIZE;
    return false;
}

// --- TX QUEUE ---
typedef struct {
    uint8_t frame[TX_QUEUE_MAX_PKT_LEN];
    uint16_t len;
    // volatile: Core1 (process_ax25_frame) yazar, Core0 (handleTxQueue) okur - rx_ring_head/tail
    // ile ayni gerekce, derleyicinin bu okuma/yazmalari onbelleklemesini/yeniden siralamasini engeller.
    volatile bool active;
} TxQueueItem;

TxQueueItem txQueue[TX_QUEUE_MAX];
uint32_t lastTxQueueTime = 0;

// TX ses uretimini (send_ax25_frame) Core0/networkTask'tan Core1/modemTask'a devretmek icin
// kullanilan tek-uretici/tek-tuketici arayuz. Core0 frame+len'i YAZAR, SONRA txRequestPending'i
// true yapar (bu sira onemli: Core1 pending=true gorene kadar frame/len tam yazilmis olmali).
// Core1 gonderimi bitirince pending'i false'a ceker.
volatile bool txRequestPending = false;
uint8_t txRequestFrame[TX_QUEUE_MAX_PKT_LEN];
volatile uint16_t txRequestLen = 0;

bool enqueue_tx_packet(uint8_t* frame, uint16_t len) {
    if (len > TX_QUEUE_MAX_PKT_LEN) return false;
    for (int i = 0; i < TX_QUEUE_MAX; i++) {
        if (!txQueue[i].active) {
            memcpy(txQueue[i].frame, frame, len);
            txQueue[i].len = len;
            txQueue[i].active = true;
            return true;
        }
    }
    Serial.println("[TX QUEUE] Queue is full! Dropping packet.");
    return false;
}

void handleTxQueue() {
    // 1 saniye bekleme (CSMA / kanal dinleme arası zaman tanıma)
    if (millis() - lastTxQueueTime < 1000) return;

    // Eğer paket çözülüyorsa (rx) bekle - inaframe volatile olduğu için Core1'den
    // güncel değeri doğrudan okumak güvenlidir ve digitalRead(DCD_PIN)'den daha tutarlıdır.
    if (inaframe) {
        // Tanilama: kuyrukta paket varken kanal surekli mesgul gorunuyorsa seri logda belli olsun.
        static uint32_t lastBusyLog = 0;
        if (millis() - lastBusyLog >= 5000) {
            for (int i = 0; i < TX_QUEUE_MAX; i++) {
                if (txQueue[i].active) {
                    lastBusyLog = millis();
                    Serial.println("[TX QUEUE] Kanal mesgul (inaframe=1), gonderim bekliyor.");
                    break;
                }
            }
        }
        return;
    }

    // Onceki TX istegi Core1'de (modemTask) henuz islenip bitirilmedi - ustune yazma
    if (txRequestPending) return;

    for (int i = 0; i < TX_QUEUE_MAX; i++) {
        if (txQueue[i].active) {
            // Gercek gonderim (send_ax25_frame) artik BURADA (Core0/networkTask) DEGIL,
            // modemTask'in Core1 baglaminda yapiliyor - WiFi/web sunucusuyla CPU rekabetine
            // girmeden, delay_and_tx_bit()'in mikrosaniye hassasiyetli zamanlamasi kesintisiz
            // kalsin diye (bkz. modemTask tanimindaki not). Frame/len ONCE tam yazilir,
            // txRequestPending EN SON true yapilir - Core1 hicbir zaman yarim veri gormez.
            memcpy(txRequestFrame, txQueue[i].frame, txQueue[i].len);
            txRequestLen = txQueue[i].len;
            txQueue[i].active = false;
            lastTxQueueTime = millis();
            txRequestPending = true;
            break; // Bir turda sadece 1 paket yolla
        }
    }
}

// --- IS GATE QUEUE ---
// APRS-IS baglantisi decode anında kopuksa (10sn reconnect penceresi, WiFi kesintisi,
// 90sn timeout sonrasi vb.) gate edilmesi gereken paket eskiden dogrudan atiliyordu.
// Artik kisa sureligine burada bekletilip baglanti geri gelince gonderiliyor.
typedef struct {
    char packet[IS_GATE_QUEUE_PKT_LEN];
    uint32_t queuedAt;
    // volatile: Core1 (process_ax25_frame) yazar, Core0 (handleIsGateQueue) okur.
    volatile bool active;
} IsGateQueueItem;

IsGateQueueItem isGateQueue[IS_GATE_QUEUE_MAX];

bool enqueue_is_packet(const String& pkt) {
    for (int i = 0; i < IS_GATE_QUEUE_MAX; i++) {
        if (!isGateQueue[i].active) {
            strncpy(isGateQueue[i].packet, pkt.c_str(), IS_GATE_QUEUE_PKT_LEN - 1);
            isGateQueue[i].packet[IS_GATE_QUEUE_PKT_LEN - 1] = '\0';
            isGateQueue[i].queuedAt = millis();
            isGateQueue[i].active = true;
            return true;
        }
    }
    Serial.println("[IS GATE QUEUE] Kuyruk dolu! Paket atlandi.");
    return false;
}

void handleIsGateQueue() {
    if (!espClient.connected()) return;
    // Guncelligini yitirmis kayitlari (aktif gonderim denemesi olmadan) her turda temizle -
    // bu asagidaki "bir turda sadece 1 gonderim" siniriyla cakismasin, hepsi taransin.
    for (int i = 0; i < IS_GATE_QUEUE_MAX; i++) {
        if (!isGateQueue[i].active) continue;
        if (millis() - isGateQueue[i].queuedAt > IS_GATE_MAX_AGE_MS) {
            Serial.println("[IS GATE QUEUE] Guncelligini yitirdi, atlandi: " + String(isGateQueue[i].packet));
            isGateQueue[i].active = false;
        }
    }
    // Gercek gonderim: bir turda sadece 1 paket (handleTxQueue ile ayni prensip). espClient.print()
    // artik setTimeout(2000) ile sinirli olsa da, tek cagrida kuyruktaki TUM paketleri (en fazla
    // IS_GATE_QUEUE_MAX*2 print cagrisi) art arda göndermek soket yari-tikaliyken networkTask'i
    // (web arayuzu + TX kuyrugu dahil) onlarca saniye bloke edebilirdi. Kalan paketler bir sonraki
    // turlarda (saniyede onlarca kez cagrildigi icin pratikte gecikme onemsiz) gonderilmeye devam eder.
    for (int i = 0; i < IS_GATE_QUEUE_MAX; i++) {
        if (!isGateQueue[i].active) continue;
        // DONUS DEGERI KONTROLU: espClient.connected() yari-olu (half-open) bir TCP soketi
        // yakalayamayabilir (karsi taraf sessizce kapatmis olabilir, lokal soket hala
        // "bagli" sanabilir). print() gercekte 0 bayt yazdiysa yazim basarisizdir - LoRa
        // tarafindaki aprsClient.println()>0 kontroluyle AYNI mantik. Eskiden burada donus
        // degeri HIC kontrol edilmiyordu: paket kuyruktan HER ZAMAN silinip "gonderildi"
        // sayiliyordu, yari-olu baglantida sessizce kaybolup UI'da "Gate Edildi" gorunen
        // ama asla APRS-IS'e ulasmayan paketlere yol aciyordu.
        size_t w1 = espClient.print(isGateQueue[i].packet);
        size_t w2 = espClient.print("\r\n");
        if (w1 == 0 && w2 == 0) {
            // Yazim basarisiz - soket cökmüş olabilir. Paketi kuyrukta BIRAK, bir sonraki
            // turda (baglanti kendini toparladiysa) tekrar denensin. IS_GATE_MAX_AGE_MS
            // (30sn) dolana kadar denemeler devam eder, sonra yukaridaki "eskimis kayit"
            // temizligi onu zaten atar - sonsuz tekrar riski yok.
            Serial.println("[IS TX] Yazim basarisiz (soket cökmüş olabilir), tekrar denenecek: " + String(isGateQueue[i].packet));
            break;
        }
        Serial.println("[IS TX] (kuyruktan) " + String(isGateQueue[i].packet));
        isGateQueue[i].active = false;
        break;
    }
}

void insert_callsign_in_path(uint8_t* frame, uint16_t* len, int idx, String mycall) {
    if (*len + 7 > PACKET_SIZE) return;

    // Shift data 7 bytes forward
    for (int i = *len - 1; i >= idx; i--) {
        frame[i + 7] = frame[i];
    }
    *len += 7;

    // Parse mycall (e.g. TA5LV-1)
    String call = mycall;
    int ssid = 0;
    int dash = call.indexOf('-');
    if (dash > 0) {
        ssid = call.substring(dash + 1).toInt();
        call = call.substring(0, dash);
    }

    // Pad with spaces
    while (call.length() < 6) call += ' ';

    for (int i = 0; i < 6; i++) {
        frame[idx + i] = call[i] << 1;
    }
    // Set H-bit (0x80) and SSID (without end_of_addr bit)
    frame[idx + 6] = (ssid << 1) | 0x80;
}

void setTone(uint16_t freq) {
    if (freq == 0) {
        phase_inc_per_us_scaled = 0;
#if ESP_ARDUINO_VERSION >= ESP_ARDUINO_VERSION_VAL(3, 0, 0)
        ledcWrite(PWM_PIN, 128);
#else
        ledcWrite(PWM_CHANNEL, 128);
#endif
    } else {
        // Real-Time DDS: (freq * 65536 * 256) / 1000000 simplifies to (freq * 16777216ULL) / 1000000ULL
        phase_inc_per_us_scaled = (uint32_t)((freq * 16777216ULL) / 1000000ULL);
    }
}

// AX.25 FCS (CRC-CCITT, bit-ters) hesaplar - ax25sendByte/ax25crcBit'teki PAYLASILAN global
// `crc` degiskenini KULLANMAZ (kasitli): trySingleBitCrcFix asagida bu fonksiyonu binlerce kez
// art arda cagirabilir ve bu sirada modemTask (Core1, daha yuksek onceliğe sahip) araya girip
// TX yapmaya baslarsa ax25sendByte de ayni paylasilan `crc` degiskenini degistirir - iki thread
// ayni degiskene yazarsa hesaplama bozulur. Tamamen yerel/bagimsiz bir degisken kullanarak bu
// yaris durumunu (race condition) baştan imkansiz kiliyoruz.
static uint16_t calcAx25CrcLocal(uint8_t* buffer, uint16_t len) {
    uint16_t c = 0xFFFF;
    for (uint16_t x = 0; x < len; x++) {
        uint8_t crcbyte = buffer[x];
        for (uint8_t y = 0; y < 8; y++) {
            uint16_t xor_int = c ^ (crcbyte & 0x01);
            c >>= 1;
            if (xor_int & 0x0001) c ^= 0x8408;
            crcbyte >>= 1;
        }
    }
    return c;
}

// TEK-BIT HATA DUZELTME: CRC (FCS) 16-bit oldugu icin, bir cercevede SADECE 1 bit yanlissa,
// o biti bulup duzeltmek matematiksel olarak neredeyse her zaman mumkundur - cercevedeki her
// bit sirayla ters cevrilip CRC yeniden hesaplanir, hangi bit CRC'yi tutturuyorsa GERCEK hata
// odur (rastgele bir bitin "yanlislikla" CRC'yi tutturma ihtimali ~1/65536, ayrica onceden
// isPlausibleAx25 ile yapisal olarak dogrulanmis bir cerceve uzerinde calisildigi icin yanlis
// pozitif riski pratikte ihmal edilebilir). Basarili olursa buffer YERINDE duzeltilmis halde
// birakilir ve fonksiyon true doner - cagiran taraf artik bu paketi CRC'si GERCEKTEN tutan,
// tam gecerli bir paket gibi isleyebilir (gate/digipeat dahil).
// Performans: len*8 bit denemesi * O(len) CRC hesaplama = O(len^2). Gercek APRS paketleri
// (~20-100 bayt) icin bu <1ms surer, PACKET_SIZE ust siniriyla bile ESP32'de ~1ms altinda
// kalir - bu fonksiyon sadece CRC zaten hatali VE yapisal olarak gecerli (nadir) durumda,
// loop() gorevinde (modemTask ile ayni oncelik yarisinda degil) cagrildigi icin modem
// zamanlamasini etkilemez.
bool trySingleBitCrcFix(uint8_t* buffer, uint16_t len) {
    if (len < MIN_PACKET_LEN) return false;
    for (uint32_t bitpos = 0; bitpos < (uint32_t)len * 8; bitpos++) {
        uint16_t bytepos = (uint16_t)(bitpos >> 3);
        uint8_t bitmask = (uint8_t)(1 << (bitpos & 7));
        buffer[bytepos] ^= bitmask; // bu biti dene (ters cevir)
        uint16_t c = calcAx25CrcLocal(buffer, len - 2);
        if (buffer[len - 2] == (uint8_t)(lowByte(c) ^ 0xFF) && buffer[len - 1] == (uint8_t)(highByte(c) ^ 0xFF)) {
            return true; // Bulundu! buffer duzeltilmis halde birakiliyor.
        }
        buffer[bytepos] ^= bitmask; // eslesmedi, geri al ve bir sonraki biti dene
    }
    return false;
}

// Adres alanlarini (hedef+kaynak+path) atlayip payload'in (control+PID'den SONRAKI, yani
// APRS veri tipi tanimlayicisi ve sonrasi - konum/yorum metni) buffer icindeki baslangic
// indeksini dondurur. Cagiran taraf (isPlausibleAx25 zaten gecerli oldugunu dogruladigi icin)
// bu ayrismanin basarili olacagini varsayabilir; yine de savunmaci olarak -1 (basarisizlik)
// dondurebilir.
int findPayloadStart(uint8_t* buffer, uint16_t len) {
    if (len < 16) return -1;
    int idx = 14;
    bool end_of_addr = (buffer[13] & 0x01);
    int hops = 0;
    while (!end_of_addr && hops < 8) {
        if (idx + 7 > len - 2) return -1;
        end_of_addr = (buffer[idx + 6] & 0x01);
        idx += 7;
        hops++;
    }
    if (!end_of_addr) return -1;
    if (idx + 2 > len - 2) return -1;
    return idx + 2; // control (0x03) + PID (0xF0) sonrasi = payload basi
}

// IKI-BIT HATA DUZELTME (SADECE PAYLOAD/YORUM BOLGESINDE): trySingleBitCrcFix tek bitlik
// hatalari cozer, ama bazen (orn. zayif sinyalde) ayni transmisyonda 2 bit birden bozulabilir.
// Adres/cagri isareti/path alanlarina ASLA dokunmuyoruz (kritik alanlara "belki dogrudur" diye
// tahminen mudahale etmek yanlis istasyon/rota bilgisini APRS-IS'e yaymak gibi ciddi bir riske
// yol acar) - arama SADECE payload (APRS veri tipi tanimlayicisi + konum/yorum metni) baytlarinda
// yapilir. Bu sayede:
//   1) Arama uzayi kuculur (payload genelde cerceve nin yarisindan azdir) -> 2-bit brute-force
//      (O(payload_bit_count^2) * O(len) CRC hesabi) pratik surede tamamlanir.
//   2) Adres/path alanlari HICBIR ZAMAN tahmini olarak degistirilmez - yanlis cagri isareti/rota
//      APRS-IS'e asla gitmez, en kotu ihtimalle yorum metninin bir kismi degisir (dusuk risk).
// Basarili olursa buffer YERINDE duzeltilir ve true doner.
bool tryDoubleBitCrcFixInPayload(uint8_t* buffer, uint16_t len) {
    int payloadStart = findPayloadStart(buffer, len);
    if (payloadStart < 0 || payloadStart >= len - 2) return false;

    uint32_t bitStart = (uint32_t)payloadStart * 8;
    uint32_t bitEnd = (uint32_t)(len - 2) * 8; // CRC baytlarina (len-2, len-1) dokunulmaz
    if (bitEnd <= bitStart) return false;
    uint32_t bitCount = bitEnd - bitStart;

    // Guvenlik/performans siniri: cok uzun bir payload'da (orn. uzun bulten metni) C(n,2)
    // kombinasyonu pratik olmayan surelere cikabilir. Eskiden 200 bit (25 bayt) idi - saha
    // testinde bunun gercek 2-bit hatalarini kacirdigi tespit edildi (orn. 41. baytta bir
    // hata, 25 baytlik sinirin disinda kalip hic aranmadan atlanıyordu). 600 bit (75 bayt),
    // tipik APRS yorum metinlerinin (ve en uzun kayitli bulten metni EEPROM_LEN_BLN_TEXT-1
    // = 89 karakter degil, gerceklestirilen TX'te 67 karaktere kirpilir) tamamini kapsar.
    // Bu deger loop() (Core1, modemTask ile ayni oncelik yarisinda DEGIL, dusuk oncelikli)
    // icinde, sadece CRC zaten hatali paketlerde calisir - en kotu durumda (600 bit, ~150 bin
    // kombinasyon) bile ESP32'de tipik olarak birkaç yuz milisaniyeyi gecmez.
    if (bitCount > 600) bitCount = 600;
    uint32_t limitedEnd = bitStart + bitCount;

    // Ek guvenlik agi: yukaridaki 600 bitlik sinir SADECE arama GENISLIGINI sinirlar, ama ic
    // dongudeki calcAx25CrcLocal(buffer, len-2) cagrisinin suresi TUM CERCEVE uzunluguyla
    // (len) olceklenir - uzun path'li (8 hop) + uzun yorumlu bir paket icin C(600,2)~180000
    // kombinasyon * ~140 bayt CRC hesabi saniyenin uzerine cikabilir. Bu sure boyunca loop()
    // (ring buffer tuketicisi) bloke kalir ve tam da RF trafiginin yogun oldugu anda gelen
    // yeni paketler ring buffer'da (5 slot) birikip tasabilir (ringOverflowCount). Kombinasyon
    // sayisindan BAGIMSIZ bir zaman butcesi ekleyerek en kotu durumu sinirliyoruz - arama 50ms'yi
    // gecerse birakilir, paket normal KURTARMA akisina (yerel gecmis, gate/digipeat YOK) duser.
    uint32_t searchStartMs = millis();
    const uint32_t MAX_SEARCH_MS = 50;

    for (uint32_t b1 = bitStart; b1 < limitedEnd; b1++) {
        uint16_t byte1 = (uint16_t)(b1 >> 3);
        uint8_t mask1 = (uint8_t)(1 << (b1 & 7));
        buffer[byte1] ^= mask1;
        for (uint32_t b2 = b1 + 1; b2 < limitedEnd; b2++) {
            if ((b2 & 0xFF) == 0 && (millis() - searchStartMs) > MAX_SEARCH_MS) {
                buffer[byte1] ^= mask1; // b1'i geri al ve vazgec
                return false;
            }
            uint16_t byte2 = (uint16_t)(b2 >> 3);
            uint8_t mask2 = (uint8_t)(1 << (b2 & 7));
            buffer[byte2] ^= mask2;
            uint16_t c = calcAx25CrcLocal(buffer, len - 2);
            if (buffer[len - 2] == (uint8_t)(lowByte(c) ^ 0xFF) && buffer[len - 1] == (uint8_t)(highByte(c) ^ 0xFF)) {
                return true; // Bulundu! buffer duzeltilmis halde birakiliyor.
            }
            buffer[byte2] ^= mask2; // geri al
        }
        buffer[byte1] ^= mask1; // geri al
    }
    return false;
}

// CRC kontrolunden ONCE cagrilir: yakalanan ham veri gercekten bir AX.25/APRS cercevesinin
// yapisina uyuyor mu diye kontrol eder (sadece hedef cagri isaretine degil, kaynak, dijipiter
// path'i, control/PID alanlari ve APRS veri tipi tanimlayicisina kadar). Bu, gurultuden/demodulator
// artiklarindan gelen rastgele bitlerin "CRC Hatasi" olarak sayilip sayaci sisirmesini onler -
// yapisi uymayan veri hic loglanmaz/sayilmaz, sadece gercekten APRS'e benzeyip CRC'de basarisiz
// olan veriler "CRC Hatasi" olarak islenmeye devam eder.
bool isPlausibleAx25(uint8_t* buffer, uint16_t len) {
    if (len < MIN_PACKET_LEN) return false;

    // Hedef (0-6) ve kaynak (7-13) cagri isareti alanlari: sadece A-Z, 0-9 veya bosluk olmali
    for (int f = 0; f < 2; f++) {
        int base = f * 7;
        for (int i = 0; i < 6; i++) {
            char c = (buffer[base + i] >> 1) & 0x7F;
            if (!((c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == ' ')) return false;
        }
    }

    // Dijipiter path (varsa): end-of-address biti gorulene kadar her hop icin ayni kontrol
    int idx = 14;
    bool end_of_addr = (buffer[13] & 0x01);
    int hops = 0;
    while (!end_of_addr && hops < 8) {
        if (idx + 7 > len - 2) return false; // tasma/eksik veri - gecersiz
        for (int i = 0; i < 6; i++) {
            char c = (buffer[idx + i] >> 1) & 0x7F;
            if (!((c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == ' ')) return false;
        }
        end_of_addr = (buffer[idx + 6] & 0x01);
        idx += 7;
        hops++;
    }
    if (!end_of_addr) return false; // 8 hop'ta bile adres zinciri bitmedi - gecersiz yapi

    // Control (0x03, UI frame) + PID (0xF0, no layer 3) - standart APRS cercevesi
    if (idx + 2 > len - 2) return false;
    if (buffer[idx] != 0x03 || buffer[idx + 1] != 0xF0) return false;
    idx += 2;

    // Payload en az 1 bayt olmali ve bilinen bir APRS veri tipi tanimlayicisiyla baslamali
    if (idx >= len - 2) return false;
    static const char validDti[] = "!=/@:;>?)Tt$*_#&`'";
    char dti = (char)buffer[idx];
    for (size_t k = 0; k < sizeof(validDti) - 1; k++) {
        if (dti == validDti[k]) return true;
    }
    return false;
}

void process_ax25_frame(uint8_t* frame, uint16_t len, bool ai_saved, bool crc_failed, bool bit_fixed) {
    if (len < 16) return; // Minimum AX.25 header

    // Decode Destination
    String dest = "";
    dest.reserve(9); // 6 char callsign + "-" + SSID (max 2 haneli)
    for (int i = 0; i < 6; i++) {
        char c = (frame[i] >> 1) & 0x7F;
        if (c != ' ') dest += c;
    }
    int dest_ssid = (frame[6] >> 1) & 0x0F;
    if (dest_ssid > 0) dest += "-" + String(dest_ssid);

    // Decode Source
    String src = "";
    src.reserve(9);
    for (int i = 7; i < 13; i++) {
        char c = (frame[i] >> 1) & 0x7F;
        if (c != ' ') src += c;
    }
    int src_ssid = (frame[13] >> 1) & 0x0F;
    if (src_ssid > 0) src += "-" + String(src_ssid);

    // Kendi gonderdigimiz paketi RF'den tekrar duyarsak (baska bir digi tekrar etmisse veya yankiysa) yok say.
    // Eger yok saymazsak, I-Gate bunlari da alip aprs.fi'ye qAR olarak yollar ve "cift paket" (hem TCP hem RF) karmasasi yasanir.
    if (src == aprs_callsign) {
        return; 
    }

    // "ON-YANKI" DUZELTMESI: az once (ECHO_SUPPRESS_MS icinde) kaydedilen bir CRC hatasi,
    // bu paketin kaynak cagri isaretini iceriyorsa (TXDELAY on hazirligi sirasinda demodulatorun
    // henuz kilitlenmeden yakaladigi bozuk on-kopya), o hata gercek bir sorun degildi - geriye
    // donuk duzelt (bkz. lastCrcErrorTime tanimindaki aciklama).
    if (lastCrcErrorHistValid && (millis() - lastCrcErrorTime) < ECHO_SUPPRESS_MS &&
        lastCrcErrorPreview.indexOf(src) != -1) {
        if (crcErrorCount > 0) crcErrorCount--;
        rx_history[lastCrcErrorHistIdx].status = PKT_STATUS_ECHO;
        lastCrcErrorHistValid = false; // bir kez kullanildi, tekrar eslesmesin
    }

    // Decode Path
    int path_idx = 14;
    String path = "";
    path.reserve(80); // AX.25'te en fazla 8 digipeater adresi (8*10)
    bool end_of_addr = (frame[13] & 0x01);

    bool needs_digipeat = false;
    int digipeat_addr_idx = -1;

    while (!end_of_addr && (path_idx + 7 <= len - 2)) {
        String hop = "";
        hop.reserve(9);
        for (int i = 0; i < 6; i++) {
            char c = (frame[path_idx + i] >> 1) & 0x7F;
            if (c != ' ') hop += c;
        }
        int ssid = (frame[path_idx + 6] >> 1) & 0x0F;
        bool h_bit = (frame[path_idx + 6] & 0x80);

        if (ssid > 0) hop += "-" + String(ssid);
        if (h_bit) hop += "*";

        if (path.length() > 0) path += ",";
        path += hop;

        // Check if we should digipeat this hop
        if (digipeat_en && !h_bit && !needs_digipeat) {
            String check_call = aprs_callsign;
            // Kendi cagri isaretimizle explicit routing, veya New-N paradigmasindaki
            // herhangi bir WIDEn-N hop'u (WIDE1-1..WIDE7-7) - sadece WIDE1/WIDE2 ile sinirlamak
            // digipeat mantiginin zaten genel "WIDE" onekiyle SSID azalttigi kisimla tutarsizdi.
            if (hop == check_call || hop.startsWith("WIDE")) {
                needs_digipeat = true;
                digipeat_addr_idx = path_idx;
            }
        }

        end_of_addr = (frame[path_idx + 6] & 0x01);
        path_idx += 7;
    }

    if (path_idx + 2 > len) return;
    uint8_t ctrl = frame[path_idx];
    uint8_t pid = frame[path_idx + 1];

    if (ctrl != 0x03 || pid != 0xF0) return; // Only UI frames

    int payload_start = path_idx + 2;
    int payload_len = len - payload_start;
    String payload = "";
    payload.reserve(payload_len); // tek seferde ayir - karakter karakter buyurken tekrar tekrar realloc olmasin
    for (int i = 0; i < payload_len; i++) {
        payload += (char)frame[payload_start + i];
    }

    // --- DEPREM ALARMI KONTROLU ---
    String upperPayload = payload;
    upperPayload.toUpperCase();
    String upperSrc = src;
    upperSrc.toUpperCase();
    if (upperPayload.indexOf("DEPREM") != -1 || upperPayload.indexOf("AFAD") != -1 || 
        upperPayload.indexOf("KANDILLI") != -1 || upperPayload.indexOf("YUDUM") != -1 || upperPayload.indexOf("EARTHQUAKE") != -1 || upperSrc.indexOf("YUDUM") != -1) {
        eq_alarm_time = millis();
        if (eq_alarm_time == 0) eq_alarm_time = 1; // millis() 0 denk gelirse
        if (payload.length() > 9 && payload[0] == ';') {
            eq_alarm_text = payload.substring(1, 10);
            eq_alarm_text.trim(); // Eger Obje paketiyse 9 karakterlik Obje ismini al
        } else {
            eq_alarm_text = src; // Duz paketse gonderenin cagrilarini al
        }
    }

    // --- ANTI-FLOOD CHECK ---
    // src+payload birlestirip yeni bir String ayirmak yerine, hash'i src ve payload
    // uzerinden ayri ayri (zincirleme baslangic degeriyle) hesapliyoruz.
    uint16_t pkt_hash = calculate_hash((uint8_t*)src.c_str(), src.length());
    pkt_hash = calculate_hash((uint8_t*)payload.c_str(), payload.length(), pkt_hash);
    if (is_duplicate(pkt_hash)) {
        Serial.println("[ANTI-FLOOD] Duplicate from " + src + " dropped.");
        return;
    }

    // --- APRS MESAJI ILE HAVA DURUMU KOMUTU (RF) ---
    // SADECE crc_failed==false (CRC gercekten tuttu VEYA bit-duzeltmeyle dogrulandi) iken
    // islenir - "kurtarilan" (CRC dogrulanamamis) paketlerin adresi/metni guvenilir degildir,
    // yanlis cagriya cevap gitmesini veya bozuk sorgu string'inin disariya (Open-Meteo'ya)
    // gonderilmesini onlemek icin. Burada SADECE ayristirip kuyruga alinir (non-blocking) -
    // gercek HTTP cagrisi Core0/networkTask'ta (handleWeatherQueue) yapilir (bkz. Afsk_globals.h).
    if (weather_cmd_enabled && !crc_failed && payload.length() >= 11 && payload.charAt(0) == ':') {
        String addressee = payload.substring(1, 10);
        addressee.trim();
        addressee.toUpperCase();
        String myCall = aprs_callsign;
        myCall.toUpperCase();
        if (addressee == myCall && payload.charAt(10) == ':') {
            tryQueueWeatherCommand(src, payload.substring(11));
        }
    }

    // --- 1. iGate logic (Forward to APRS-IS) ---
    // "+" operatoru zincirleme her adimda gecici String ayirir; onun yerine reserve()
    // ile tek seferde yer ayirip += ile ekleyerek gereksiz heap ayirmalarini onluyoruz.
    String tnc2 = "";
    tnc2.reserve(src.length() + 1 + dest.length() + 1 + path.length());
    tnc2 += src;
    tnc2 += '>';
    tnc2 += dest;
    if (path.length() > 0) {
        tnc2 += ',';
        tnc2 += path;
    }

    String full_packet = "";
    full_packet.reserve(tnc2.length() + 1 + payload_len);
    full_packet += tnc2;
    full_packet += ':';
    full_packet += payload;
    Serial.println((crc_failed ? "[RX-KURTARILDI] " : "[RX] ") + full_packet);
    rxCount++;

    // Paylasilan OLED'e (Core0/loraTask) bildirim: burada (Core1/modemTask, gercek-zamanli
    // ses decode) DOGRUDAN u8g2/I2C erismek YASAK - onun yerine sabit buffer'a yazip
    // bayragi kaldiriyoruz, gercek cizim loraLoop() icinde (Core0) yapilir.
    strncpy(afskRxDisplayBuf, full_packet.c_str(), sizeof(afskRxDisplayBuf) - 1);
    afskRxDisplayBuf[sizeof(afskRxDisplayBuf) - 1] = '\0';
    // release: yukaridaki buffer yazisi, Core0'in asagidaki acquire ile bayragi
    // true gordugu anda KESIN olarak gorunur olur (bkz. globals.cpp'deki not).
    afskRxDisplayPending.store(true, std::memory_order_release);

    // Kara liste kontrolu: buradaki cagri isaretlerinden gelen paketler ne gate ne digipeat edilir.
    bool isBlacklistedSrc = isBlacklisted(src);
    if (isBlacklistedSrc) {
        blacklistBlockedCount++;
        Serial.println("[BLACKLIST] " + src + " kara listede - gate/digipeat edilmeyecek. (Toplam: " + String(blacklistBlockedCount) + ")");
    }

    bool was_gated = false;
    // Gate edilmediyse dashboard'da gosterilecek kisa teshis notu - "" kalirsa (crc_failed
    // disinda) normal PKT_STATUS_LOCAL/GATED aciklamasi yeterlidir.
    const char* noGateReason = "";
    // CRC dogrulanamamis (kurtarilmis) paketler APRS-IS'e ASLA gate edilmez: icerigi
    // (ozellikle payload/konum) matematiksel olarak dogrulanmamistir, paylasilan agi
    // yanlis/bozuk veriyle kirletmemek icin sadece yerel RF gecmisinde gosterilir.
    bool igate_en = !crc_failed && (op_mode == 0 || op_mode == 2) && !isBlacklistedSrc;
    // Path'te zaten "TCPIP" veya bir q-construct (",qAR", ",qAO" vb.) varsa bu paket
    // daha once internete (APRS-IS) girmis demektir - bazi hatali yapilandirilmis
    // cross-gate/digipeaterlar internetten aldiklarini tekrar RF'ye basiyor. Bu paketi
    // tekrar gate etmek "gate loop" olusturur, standart iGate kurali bunu engeller.
    bool already_gated = (tnc2.indexOf("TCPIP") != -1) || (tnc2.indexOf(",qA") != -1);
    bool has_tcpxx = tnc2.indexOf("TCPXX") != -1;
    bool has_nogate = tnc2.indexOf("NOGATE") != -1;
    bool has_rfonly = tnc2.indexOf("RFONLY") != -1;
    if (igate_en && !already_gated && !has_tcpxx && !has_nogate && !has_rfonly) {
        // APRS-IS Kuralı: iGate pakete manuel olarak qAR eklemez! Sunucu (aprs2.net) giriş yapan kullanıcı adına göre bunu otomatik ekler.
        String igate_packet = full_packet; // Sadece duyulan ham TNC2 paketini yolla
        // process_ax25_frame Core1'de (loop() -> decode_ax25 zincirinden) calisir, oysa espClient
        // (WiFiClient) normalde SADECE Core0'daki networkTask tarafindan yonetilir (handleNetwork,
        // handleIsGateQueue, telemetri/beacon gonderimleri). Buradan dogrudan espClient.print()
        // cagirmak iki cekirdekten ayni thread-safe olmayan soket nesnesine eszamanli erisim
        // riski (kararsizlik) tasiyordu. Baglanti acikken de kapaliyken de HER ZAMAN kuyruga
        // alinip gercek gonderim (handleIsGateQueue) tek cekirdekte (Core0) yapiliyor.
        was_gated = enqueue_is_packet(igate_packet); // Kuyruk gercekten doluysa gated sayilmaz
        if (!was_gated) noGateReason = "IS Kuyrugu Doluydu";
    } else if (!crc_failed) {
        // igate_en zaten false VEYA yukaridaki loop-onleme isaretlerinden biri var - hangisi
        // oldugunu asama asama (en ozgule en genele) ayirt edip tek bir kisa neden yaz.
        if (isBlacklistedSrc) noGateReason = "Kara Listede";
        else if (op_mode == 1) noGateReason = "Mod: Sadece Digipeater";
        else if (has_nogate) noGateReason = "Kaynak NOGATE Istedi";
        else if (has_rfonly) noGateReason = "Kaynak RFONLY Istedi";
        else if (has_tcpxx) noGateReason = "TCPXX (Gecersiz Giris)";
        else if (already_gated) noGateReason = "Zaten Gate Edilmis (qA/TCPIP)";
    }

    // Paket geçmişine kaydet (Web Dashboard için)
    addRecentCall(src); // Son 30sn icinde duyulan cagri isaretlerine ekle (uzak digipeater yankı filtresi icin)
    uint8_t histIdx = addToHistory(full_packet, crc_failed ? PKT_STATUS_RECOVERED : (was_gated ? PKT_STATUS_GATED : PKT_STATUS_LOCAL), ai_saved, bit_fixed);
    strncpy(rx_history[histIdx].noGateReason, noGateReason, sizeof(rx_history[histIdx].noGateReason) - 1);
    rx_history[histIdx].noGateReason[sizeof(rx_history[histIdx].noGateReason) - 1] = '\0';

    // KURTARMA (crc_failed=true) yoluyla buraya gelindiyse: bu paket aslinda dogrulanamamis
    // (CRC tutmuyor) bir kayittir - bir sonraki gelen GECERLI paket ayni kaynak cagriyi
    // iceriyorsa bu, TXDELAY on-hazirligi sirasinda yakalanan bozuk bir on-kopya olabilir.
    // "ON-YANKI DUZELTMESI" (decode_ax25 basindaki lastCrcErrorHistValid kontrolu) bu
    // bilgiyi kullanip statuyu geriye donuk PKT_STATUS_ECHO'ya cevirir (bkz. yukarida).
    if (crc_failed) {
        lastCrcErrorTime = millis();
        lastCrcErrorPreview = full_packet;
        lastCrcErrorHistIdx = histIdx;
        lastCrcErrorHistValid = true;
    }

    // Pusula ekrani icin: konum, cagri isareti ve yorum metnini ayrica sakla
    strncpy(rx_history[histIdx].callsign, src.c_str(), sizeof(rx_history[histIdx].callsign) - 1);
    rx_history[histIdx].callsign[sizeof(rx_history[histIdx].callsign) - 1] = '\0';
    float posLat, posLon; char posTable, posCode;
    // Mic-E paketlerde (DTI ' veya `) enlem AX.25 HEDEF adres alaninda kodludur - bu alanin
    // TAM 6 karakteri (yukaridaki "dest" degiskeninden FARKLI olarak BOSLUK FILTRELENMEDEN)
    // ayrica hazirlanir (bkz. parseAprsPosition/parseMicEPosition, gps_aprs_math.cpp). Diger
    // formatlar bu parametreyi kullanmaz, hesaplamak her paket icin ihmal edilebilir maliyetli.
    String destField6 = "";
    for (int i = 0; i < 6; i++) destField6 += (char)((frame[i] >> 1) & 0x7F);
    bool hasPos = parseAprsPosition(payload, destField6, posLat, posLon, posTable, posCode);
    rx_history[histIdx].hasPos = hasPos;
    String cmt = hasPos ? extractAprsComment(payload) : payload;
    if (hasPos) {
        rx_history[histIdx].lat = posLat;
        rx_history[histIdx].lon = posLon;
        rx_history[histIdx].symTable = posTable;
        rx_history[histIdx].symCode = posCode;
    }
    strncpy(rx_history[histIdx].comment, cmt.c_str(), sizeof(rx_history[histIdx].comment) - 1);
    rx_history[histIdx].comment[sizeof(rx_history[histIdx].comment) - 1] = '\0';

    // --- 2. Digipeater logic (Transmit via RF) ---
    // CRC dogrulanamamis (kurtarilmis) paketler RF'ye tekrar basilmaz (digipeat edilmez):
    // icerigi dogrulanmamis veriyi baska istasyonlara/aga yaymamak icin.
    if (!crc_failed && digipeat_en && needs_digipeat && !isBlacklistedSrc) {
        int ssid = (frame[digipeat_addr_idx + 6] >> 1) & 0x0F;
        bool is_wide = false;
        String call_str = "";
        for (int i = 0; i < 6; i++) {
            char c = (frame[digipeat_addr_idx + i] >> 1) & 0x7F;
            if (c != ' ') call_str += c;
        }

        if (call_str.startsWith("WIDE") && ssid > 0) {
            ssid--; // WIDE2-2 -> WIDE2-1
            is_wide = true;
        }

        // Insert our callsign in the path for Traceability (New-N Paradigm)
        if (is_wide) {
            insert_callsign_in_path(frame, &len, digipeat_addr_idx, aprs_callsign);
            digipeat_addr_idx += 7; // The WIDE address shifted 7 bytes forward
        }

        if (is_wide) {
            // WIDEn-N hop: azaltilmis (decrement edilmis) SSID'yi cerceveye GERI YAZ (orn.
            // WIDE1-1 -> WIDE1, SSID biti 0 olmali) ve ayni anda H-bitini isaretle. Eskiden
            // ssid==0 durumunda SSID nibble'i hic yazilmiyordu, cikan paket "WIDE1-1*" olarak
            // kaliyordu (standart disi, olmasi gereken "WIDE1*") - path/New-N izlenebilirligini
            // bozuyordu.
            frame[digipeat_addr_idx + 6] = (frame[digipeat_addr_idx + 6] & 0xE1) | (ssid << 1) | 0x80;
        } else {
            frame[digipeat_addr_idx + 6] |= 0x80; // Explicit-routing hop: sadece H bit, SSID degismez
        }

        Serial.println("[DIGI TX] Enqueuing packet for forwarding...");
        enqueue_tx_packet(frame, len); // Kuyruğa ekle
        digipeatCount++;
        txCount++;
        rx_history[histIdx].digipeated = true; // Dashboard'da "Digipeat Edildi" rozeti icin
    }
}

void decode_ax25(uint8_t* buffer, uint16_t len, bool ai_saved) {
    // len < MIN_PACKET_LEN normalde bu fonksiyona ulasmaz (ring buffer'a yazan kod bunu zaten
    // filtreler), ama fonksiyon globals.h'de disaridan da cagrilabilir bir prototip oldugundan,
    // len<2 gelirse asagidaki "len-2" (uint16_t) alt tasmasiyla devasa bir donguye girmesin diye
    // savunmaci bir kontrol.
    if (len < MIN_PACKET_LEN) return;
    if (calc_crc) {
        // YARIS DURUMU DUZELTMESI: eskiden burada paylasilan global `crc` degiskeni +
        // ax25crcBit() kullanilirdi - ama bu AYNI degisken/fonksiyon TX tarafinda da
        // kullaniliyor (ax25sendHeader/ax25sendByte, bkz. asagisi) ve TX artik modemTask
        // icinde (Core1, oncelik 10) calisiyor, bu decode_ax25 ise loop() icinden (Core1,
        // dusuk oncelik) cagriliyor. Aralarinda herhangi bir kritik bolge/kilit YOKTU, ve
        // modemTask (yuksek oncelik) ayni cekirdekte loop()'u HER AN (ADC DMA bildirimiyle
        // ~5ms'de bir uyanip txRequestPending gorunce) kesebilir - tam da asagidaki dongu
        // paylasilan `crc`'yi bit-bit hesaplarken bir TX baslarsa, crc=0xFFFF ile sifirlanip
        // TX boyunca (yuzlerce ms - saniyeler) surekli degistirilir, loop() geri doner donmez
        // yarim kalan hesaplama anlamsiz hale gelir ve GERCEKTEN dogru demodule edilmis bir
        // paket "CRC Hatali" sayilir. calcAx25CrcLocal (trySingleBitCrcFix icin zaten ayni
        // gerekceyle eklenmisti) tamamen yerel/bagimsiz oldugu icin bu yarisi imkansiz kilar.
        uint16_t localCrc = calcAx25CrcLocal(buffer, len - 2);
        if (buffer[len - 2] != (lowByte(localCrc) ^ 0xFF) || buffer[len - 1] != (highByte(localCrc) ^ 0xFF)) {
            // Gürültü/format filtresi: yakalanan veri hedef+kaynak çağrı işareti, dijipiter path'i,
            // control/PID alanları ve APRS veri tipi tanımlayıcısı dahil gerçek bir AX.25/APRS
            // çerçevesinin yapısına uymuyorsa, bu kesinlikle telsizden gelen beyaz gürültü ya da
            // demodülatör artığıdır (bkz. isPlausibleAx25). crcErrorCount'a SAYILMAZ (istatistigi
            // kirletmesin diye), ama kullanicinin ham yakalamayi denetleyebilmesi icin (bkz. konusma:
            // "ayristirma islemine tabi tutmadan listeleyelim") gecmise yine de PKT_STATUS_NOISE
            // olarak eklenir - digipeat/gate karari hicbir zaman bu asamaya kadar gelmez zaten,
            // bu sadece gorsel/tanisal bir kayittir.
            bool isNoise = !isPlausibleAx25(buffer, len);

            // TEK-BIT DUZELTME: yapisal olarak gecerli (isNoise=false) bir cerceve icin, CRC'nin
            // kendisini kullanarak hangi TEK bitin ters dondugunu bulmayi dene (bkz.
            // trySingleBitCrcFix tanimindaki aciklama). Basarili olursa bu paket artik CRC'si
            // GERCEKTEN tutan, matematiksel olarak dogrulanmis bir paket haline gelir - normal
            // basarili-decode yoluna gonderilir, echo/gurultu siniflandirmasina hic girmez.
            if (!isNoise && trySingleBitCrcFix(buffer, len)) {
                Serial.printf("[RX-BIT-DUZELTILDI] Tek bit hatasi CRC ile bulunup duzeltildi (%d byte)\n", len);
#if defined(ESP_ARDUINO_VERSION_MAJOR) && ESP_ARDUINO_VERSION_MAJOR >= 2
                SAFE_NEOPIXEL_WRITE(0, 32, 0); // Yeşil (Green) - artik tam gecerli sayilir
                led_turn_off_time = millis() + 200;
                led_is_on = true;
#endif
                triggerRxLedBlink();
                lastGoodDecodeTime = millis();
                if (ai_saved) ai_saved_count++;
                process_ax25_frame(buffer, len - 2, ai_saved, false, true); // crc_failed=false: artik dogrulandi
                return;
            }

            // IKI-BIT DUZELTME (SADECE YORUM/PAYLOAD BOLGESI): tek bit yetmediyse, adres/cagri
            // isareti/path alanlarina HIC DOKUNMADAN sadece payload (konum/yorum metni) icinde
            // 2 bitlik hata aranir (bkz. tryDoubleBitCrcFixInPayload). Boylece cagri isareti/rota
            // asla tahminen degistirilmez - CRC dogrulamasi hala TUM cerceveyi (adres dahil)
            // kapsiyor, sadece ARAMA alani daraltiliyor. Basarili olursa yine tam gecerli sayilir.
            if (!isNoise && tryDoubleBitCrcFixInPayload(buffer, len)) {
                Serial.printf("[RX-BIT-DUZELTILDI] Iki bit hatasi (yorum bolgesinde) CRC ile bulunup duzeltildi (%d byte)\n", len);
#if defined(ESP_ARDUINO_VERSION_MAJOR) && ESP_ARDUINO_VERSION_MAJOR >= 2
                SAFE_NEOPIXEL_WRITE(0, 32, 0);
                led_turn_off_time = millis() + 200;
                led_is_on = true;
#endif
                triggerRxLedBlink();
                lastGoodDecodeTime = millis();
                if (ai_saved) ai_saved_count++;
                process_ax25_frame(buffer, len - 2, ai_saved, false, true);
                return;
            }

            // Az once (ECHO_SUPPRESS_MS icinde) gecerli bir paket cozulduyse VEYA az once
            // KENDIMIZ TX yaptiysak (lastTxEndTime), bu CRC hatasi buyuk ihtimalle ayni
            // transmisyonun (RX'ten gelen ya da kendi gonderdigimiz) senkron toleransi
            // (MAX_SYNC_ERRS) yuzunden paket kuyrugunda sahte flag yakalanip olusturdugu
            Serial.print("[CRC DEBUG] Icerik: ");
            String crcPreview = "";
            crcPreview.reserve(len + 16);
            for (uint16_t k = 0; k < len - 2; k++) {
                char c = buffer[k];
                if (k < 14) c = (c >> 1) & 0x7F; // Cagri isaretleri 1 bit sola kaydirilmistir
                if (c >= 32 && c <= 126) { Serial.print(c); crcPreview += c; }
                else { Serial.print('.'); crcPreview += '.'; }
            }
            Serial.println();

            // Kendi çağrı işaretimizi VEYA son 30 saniyede duyduğumuz bir çağrı işaretimizi içeriyorsa %100 yankıdır
            String baseCall = aprs_callsign;
            int dashIdx = baseCall.indexOf('-');
            if (dashIdx > 0) baseCall = baseCall.substring(0, dashIdx);
            bool isOwnCall = (baseCall.length() > 2 && crcPreview.indexOf(baseCall) != -1);
            bool isRecentEcho = isRecentCallEcho(crcPreview);
            // CRC'nin kendisi tutmadigi icin kaynak cagri isareti alaninda da bit hatasi
            // olabilir (orn. "TA5LVC-12" -> "TA5LNC-12") - bu durumda yukaridaki tam metin
            // arama (isOwnCall) hicbir zaman eslesmez. Bulanik (<=1 karakter farkli) kontrol
            // bunu yakalar (bkz. isNearOwnCallsign tanimi).
            bool isNearOwnEcho = isNearOwnCallsign(extractSrcCallFromBuffer(buffer, len));

            // Cagri isareti eslesmesiyle DOGRULANMIS yanki (kesin) - kendi cagrimizi veya
            // yakin zamanda duydugumuz bir cagriyi iceriyor. Bu SAYILMAZ (crcErrorCount'a
            // hic girmez), cunku gercekten ayni transmisyonun on-kopyasi oldugu belli.
            bool isCallMatchedEcho = isOwnCall || isNearOwnEcho || isRecentEcho;
            // SADECE zaman penceresine dayali "muhtemel yanki" (cagri eslesmesi YOK) - bu
            // farkli bir istasyondan gelen GERCEK bir CRC hatasi da olabilir, bu yuzden
            // artik crcErrorCount'a normal sekilde SAYILIYOR (istatistigi maskelemesin diye);
            // sadece ayri bir tanisal sayacla (timingOnlyEchoCount) ve gecmiste farkli bir
            // etiketle izleniyor, boylece gercek RF sorunlari "yanki" ile gizlenmiyor.
            bool isTimingOnlyEcho = !isCallMatchedEcho &&
                                     ((millis() - lastGoodDecodeTime) < ECHO_SUPPRESS_MS ||
                                      (millis() - lastTxEndTime) < ECHO_SUPPRESS_MS);

            if (!isNoise) {
#if defined(ESP_ARDUINO_VERSION_MAJOR) && ESP_ARDUINO_VERSION_MAJOR >= 2
                SAFE_NEOPIXEL_WRITE(32, 0, 0); // Kırmızı (Red)
                led_turn_off_time = millis() + 200;
                led_is_on = true;
#endif
                if (!isCallMatchedEcho) crcErrorCount++; // Zaman-bazli "muhtemel yanki" de gercek hata sayilir
                if (isTimingOnlyEcho) timingOnlyEchoCount++;
            }

            // KURTARMA: CRC tutmuyor (ve bit-duzeltme de basarisiz oldu) ama yapisi (callsign/
            // path/DTI) gercek bir APRS cercevesine uyuyor ve bu KESIN bir yanki degil (zaman-
            // bazli "muhtemel yanki" bile olsa - onu zaten yukarida gercek hata saydik, ayni
            // tutarlilikla burada da kurtarma deneriz). Normalde tamamen atilacak bu paketi
            // yine de tam islenmis (konum/yorum/callsign cikarilmis) halde yerel gecmiste ve
            // haritada gosteririz - process_ax25_frame icinde crc_failed=true oldugu icin
            // APRS-IS'e ASLA gate edilmez, RF'ye ASLA digipeat edilmez (icerik dogrulanmamis,
            // sadece yerel gorunurluk).
            if (!isNoise && !isCallMatchedEcho) {
                Serial.printf("[RX-KURTARILDI] CRC hatali ama yapisi gecerli (%d byte), yine de isleniyor\n", len);
                process_ax25_frame(buffer, len - 2, ai_saved, true, false);
                return;
            }

            Serial.printf("[RX] %s (%d byte) - Paket duyuldu ama icerik bozuk\n",
                          isNoise ? "Gurultu/Format Disi" : "Hayalet Yanki", len);

            // Gurultu/format disi paketler web arayuzunu kirletmesin diye gecmise eklenmez;
            // sadece Serial debug loguna yazilir. Kesin yanki kayitlari yine web'de gorunsun
            // diye eklenmeye devam eder (gercek CRC hatalari artik yukarida KURTARMA'ya gidiyor).
            if (!isNoise) {
                String prefix = "[YANKI] ";
                addToHistory(prefix + crcPreview, PKT_STATUS_ECHO);
            }
            return;
        }
    }

#if defined(ESP_ARDUINO_VERSION_MAJOR) && ESP_ARDUINO_VERSION_MAJOR >= 2
    SAFE_NEOPIXEL_WRITE(0, 32, 0); // Yeşil (Green)
    led_turn_off_time = millis() + 200;
    led_is_on = true;
#endif

    // GPIO38 paylasimli RX LED: gecerli (CRC dogru) paket alindiginda kisa-kisa yanip soner
    triggerRxLedBlink();
    lastGoodDecodeTime = millis(); // Yanki bastirma penceresi icin referans zaman
    
    if (ai_saved) ai_saved_count++;

    // Process frame for iGate / Digipeater
    process_ax25_frame(buffer, len - 2, ai_saved);
}

void mainTransmit(void) {
    transmit = 1;
    phase_accumulator = 0;    // Faz birikimini sıfırla (Temiz sinyal başlangıcı)
    digitalWrite(PTT_PIN, HIGH);
    digitalWrite(STATUS_LED_PIN, HIGH); // GPIO38 paylasimli LED: verici aktif (tek uzun yanma)
    delay(100);               // PTT aktif olana kadar telsizin 100ms beklemesi (TX ramping)
    setTone(MARK_FREQ);
    next_bit_time = micros(); // Başlangıç zamanını kaydet
    ax25sendHeader();
}

void mainReceive(void) {
    ax25sendFooter();
    transmit = 0;
    setTone(0);
    digitalWrite(PTT_PIN, LOW);
    digitalWrite(STATUS_LED_PIN, LOW); // GPIO38 paylasimli LED: verici pasif
    rx_mute_until = millis() + RX_MUTE_AFTER_TX_MS; // Telsizin sonumlenmesine zaman tani
    lastTxEndTime = millis(); // Yanki tespiti icin: bu TX'in hemen ardindan gelen CRC hatalari kendi kuyrugumuz olabilir
}

void send_ax25_frame(uint8_t* frame, uint16_t len) {
    mainTransmit();
    uint32_t tx_start_time = millis();
    for (int i = 0; i < len; i++) {
        ax25sendByte(frame[i]);
        if (millis() - tx_start_time > 4000) { // 4 saniye TOT koruması
            Serial.println("[TX ERROR] 4-second TOT Triggered! Stopping TX.");
            break;
        }
    }
    mainReceive();
}

void ax25sendHeader(void) {
    crc = 0xFFFF;
    for (uint8_t loop_delay = 0; loop_delay < TXDELAY; loop_delay++) {
        ax25sendByte(0x7E);
    }
}

void ax25sendFooter(void) {
    uint8_t crchi = (crc >> 8) ^ 0xFF;
    ax25sendByte(crc ^ 0xFF);
    ax25sendByte(crchi);
    ax25sendByte(0x7E);
}

void delay_and_tx_bit() {
    uint32_t bit_end = next_bit_time + BIT_DELAY_US;
    uint32_t last_sample_time = micros();

    while ((int32_t)(micros() - bit_end) < 0) {
        uint32_t now = micros();
        uint32_t delta = now - last_sample_time;

        if (delta >= 25) { // Max 40kHz update rate
            last_sample_time = now;

            // Gerçek Zamanlı Faz Hesaplama (Real-Time DDS)
            // Döngü yavaşlasa bile frekansın düşmesini (1000 Hz altına inmesini) engeller.
            phase_accumulator += (uint16_t)((delta * phase_inc_per_us_scaled) >> 8);

            uint8_t duty = sine_table[phase_accumulator >> 8];

#if ESP_ARDUINO_VERSION >= ESP_ARDUINO_VERSION_VAL(3, 0, 0)
            ledcWrite(PWM_PIN, duty);
#else
            ledcWrite(PWM_CHANNEL, duty);
#endif
        }
    }
    next_bit_time += BIT_DELAY_US;
}

void ax25sendByte(uint8_t txbyte) {
    if (millis() - signalPeakWindowStart1s > SIGNAL_PEAK_WINDOW_1S_MS) {
        signalPeakWindowStart1s = millis();
        sigHistory[sigHistoryIdx] = 0;
        sigHistoryIdx = (sigHistoryIdx + 1) % SIG_HISTORY_SIZE;
    }
    static uint16_t txtone = MARK_FREQ;  // AFSK başlangıç tonu MARK (1200 Hz)
    static uint8_t sequential_ones = 0;
    // İlk byte (0x7E header flag) gönderilmeden önce tonu/sayacı sıfırla
    if (txbyte == 0x7E && transmit == 1 && sequential_ones == 0 && txtone != MARK_FREQ) {
        txtone = MARK_FREQ;
        sequential_ones = 0;
    }
    uint8_t bitbyte = txbyte;

    for (uint8_t mloop = 0; mloop < 8; mloop++) {
        uint8_t bit_zero = bitbyte & 0x01;
        if (txbyte == 0x7E) {
            sequential_ones = 0;
        } else {
            ax25crcBit(bit_zero);
        }

        if (!(bit_zero)) {
            sequential_ones = 0;
            txtone = (txtone == MARK_FREQ) ? SPACE_FREQ : MARK_FREQ;
            setTone(txtone);
        } else {
            if (++sequential_ones == 5) {
                delay_and_tx_bit(); // Stuffed bit süresini bekle ve PWM üret

                // Stuffed (doldurulmuş) 0 biti gönder
                txtone = (txtone == MARK_FREQ) ? SPACE_FREQ : MARK_FREQ;
                setTone(txtone);
                sequential_ones = 0;
            }
        }
        bitbyte >>= 1;

        delay_and_tx_bit(); // Normal bit süresini bekle ve PWM üret
    }
}

void ax25crcBit(uint16_t lsb_int) {
    uint16_t xor_int = crc ^ lsb_int;
    crc >>= 1;
    if (xor_int & 0x0001) crc ^= 0x8408;
}

void send_rf_beacon(String payload) {
    uint8_t frame[256];
    uint16_t len = 0;
    // dest/src/PID/control icin sabit ~16 bayt ayrildiktan sonra, degisken uzunluktaki path
    // (aprs_path, web'den serbest metin) ve payload (yorum/durum/bulten metni) frame[256]'yi
    // asarsa stack tasmasi/corruption olusurdu - hicbir yerde sinir kontrolu yoktu. Path
    // hop'lari ve payload baytlari artik tasmayi engellemek icin ayri ayri kirpiliyor.

    // Dest: APLIFP
    const char* dest = "APLIFP";
    for (int i = 0; i < 6; i++) frame[len++] = dest[i] << 1;
    frame[len++] = (0 << 1) | 0xE0; // SSID 0

    // Source: aprs_callsign
    String src = aprs_callsign;
    int dash = src.indexOf('-');
    int ssid = 0;
    if (dash > 0) {
        ssid = src.substring(dash + 1).toInt();
        src = src.substring(0, dash);
    }
    while (src.length() < 6) src += " ";
    for (int i = 0; i < 6; i++) frame[len++] = src[i] << 1;
    frame[len++] = (ssid << 1) | 0x60; // SSID

    // Check if we have a path
    String path = aprs_path;
    path.trim();
    
    // Kullanici istegi: Eger iGate + Digipeat modundaysak (op_mode == 2) RF uzerinden
    // gonderilen beacon'in internetteki orijinal qAC paketini bozmamasi ve diger
    // i-Gate'ler tarafindan tekrar (qAR) yuklenmemesi icin path'e "NOGATE" ekliyoruz.
    if (op_mode == 0 || op_mode == 2) {
        if (path.length() > 0) path += ",NOGATE";
        else path = "NOGATE";
    }

    if (path.length() == 0) {
        // No path, Source is end of address
        frame[len - 1] |= 0x01;
    } else {
        // Source is NOT end of address
        frame[len - 1] &= ~0x01;

        // Parse comma separated path (e.g. WIDE1-1,WIDE2-1)
        int start = 0;
        while (start < path.length()) {
            int comma = path.indexOf(',', start);
            if (comma == -1) comma = path.length();

            String hop = path.substring(start, comma);
            hop.trim();
            if (hop.length() == 0) { // Sondaki/art arda virgulden kalan bos hop'u adres sanma
                start = comma + 1;
                continue;
            }

            int hop_dash = hop.indexOf('-');
            int hop_ssid = 0;
            if (hop_dash > 0) {
                hop_ssid = hop.substring(hop_dash + 1).toInt();
                hop = hop.substring(0, hop_dash);
            }
            while (hop.length() < 6) hop += " ";
            if (len + 7 > sizeof(frame)) break; // Path frame'i tasiramiyor - kalan hop'lar atlanir
            for (int i = 0; i < 6; i++) frame[len++] = hop[i] << 1;

            frame[len++] = (hop_ssid << 1) | 0x60;

            start = comma + 1;
        }
        // Adres sonu biti, gercekten yazilan SON adrese konur. Eskiden "son hop" metindeki
        // konuma gore belirleniyordu: path "WIDE1-1,WIDE2-1," gibi virgulle bitince bu bit
        // hic konmuyor, cerceve gecersiz oluyordu (op_mode 0/2'de ",NOGATE" eki bunu gizliyordu).
        frame[len - 1] |= 0x01;
    }

    // Control & PID
    if (len + 2 > sizeof(frame)) return; // Adres alani zaten frame'i doldurdu, gonderilecek bir sey kalmadi
    frame[len++] = 0x03; // UI Frame
    frame[len++] = 0xF0; // No layer 3

    // Payload - kalan bosluk kadar kirpilir (frame[256] tasmasini onler)
    unsigned int maxPayload = sizeof(frame) - len;
    for (unsigned int i = 0; i < payload.length() && i < maxPayload; i++) {
        frame[len++] = payload[i];
    }

    enqueue_tx_packet(frame, len);
}

// ============================================================
// APRS TELEMETRY
// ============================================================

// aprs.fi'nin I-Gate telemetri istatistiklerini göstermesi için
// PARM (parametre isimleri), UNIT (birimleri) ve EQNS (dönüşüm katsayıları)
// paketleri bir kez gönderilir. T# paketi her beacon döngüsünde tekrarlanır.
void sendTelemetryDefinitions() {
    if (!espClient.connected()) return;

    // APRS mesaj formatı için callsign 9 karaktere tamamlanır
    String call9 = aprs_callsign;
    while ((int)call9.length() < 9) call9 += " ";
    String prefix = aprs_callsign + ">APLIFP,TCPIP*::" + call9 + ":";

    // Parametre isimleri
    String parm = prefix + "PARM.RxPackets,TxPackets,RxDrop,RSSI,Voltage";
    espClient.print(parm + "\r\n");
    Serial.println("[TELEM] " + parm);
    delay(150);

    // Birimler
    String unit = prefix + "UNIT.Pkts,Pkts,Pkts,dBm,V";
    espClient.print(unit + "\r\n");
    Serial.println("[TELEM] " + unit);
    delay(150);

    // Dönüşüm denklemleri (actual = a*x^2 + b*x + c)
    // RxPackets, TxPackets, RxDrop: doğrudan (0,1,0)
    // RSSI: ham = RSSI+200, geri dönüşüm = ham-200  → (0,1,-200)
    // Voltage: ham = 33 → 33*0.1 = 3.3V              → (0,0.1,0)
    String eqns = prefix + "EQNS.0,1,0,0,1,0,0,1,0,0,1,-200,0,0.1,0";
    espClient.print(eqns + "\r\n");
    Serial.println("[TELEM] " + eqns);
}

void sendTelemetryPacket() {
    if (!espClient.connected()) return;

    if (++telemetry_seq > 999) telemetry_seq = 1;

    // Analog kanallar (0-255): APRS telemetri formati her kanal icin TEK BAYT (0-255)
    // tasir, bu protokol siniri degistirilemez. "& 0xFF" ile MASKELEMEK yerine constrain()
    // ile DOYURUYORUZ (saturate) - rxCount/txCount 256'yi her astiginda (orn. 256, 512, 300...)
    // maskeleme gercek sayiyi "sarip" kucuk/sifir gibi YANLIS bir deger gosteriyordu (bu
    // yuzden RX telemetrisi 0 gorunuyordu). constrain() ile 0-255 arasi HER ZAMAN gercek
    // sayiyi birebir yansitir, 255'in uzerinde ise (255+ paket) sabit 255'te kalir - bu,
    // yanlislikla dusuk/sifir gormekten kat kat daha dogru bir temsildir.
    uint8_t v1 = (uint8_t)constrain(rxCount, (uint32_t)0, (uint32_t)255); // RxPackets
    uint8_t v2 = (uint8_t)constrain(txCount, (uint32_t)0, (uint32_t)255); // TxPackets
    uint8_t v3 = 0;                              // RxDrop (Always 0)
    // RSSI: -200..+55 dBm → ham = RSSI + 200 → 0..255 (bağlı değilse 0)
    uint8_t v4 = (WiFi.status() == WL_CONNECTED)
                 ? (uint8_t)constrain(WiFi.RSSI() + 200, 0, 255)
                 : 0;
    uint8_t v5 = 33; // ~3.3 V (EQNS katsayısı 0.1 ile çarpılır → 3.3 V)

    char buf[80];
    snprintf(buf, sizeof(buf), "T#%03d,%03d,%03d,%03d,%03d,%03d,00000000",
             telemetry_seq, v1, v2, v3, v4, v5);

    String pkt = aprs_callsign + ">APLIFP,TCPIP*:" + String(buf);
    espClient.print(pkt + "\r\n");
    Serial.println("[TELEM] " + pkt);
}

// ============================================================
// APRS BULLETIN (Web arayuzunden manuel bulten mesaji gonderimi)
// ============================================================

// slot: "1".."9" veya "A".."Z" (BLN1..BLN9 / BLNA..BLNZ genel bulten adresleri)
void sendAprsBulletin(String slot, String text, bool viaRF) {
    slot.trim();
    if (slot.length() != 1) slot = "1";
    slot.toUpperCase();

    String addressee = "BLN" + slot;
    while (addressee.length() < 9) addressee += " ";

    if (text.length() > 67) text = text.substring(0, 67);

    String payload = ":" + addressee + ":" + text;

    if (espClient.connected()) {
        String pkt = aprs_callsign + ">APLIFP:" + payload;
        espClient.print(pkt + "\r\n");
        Serial.println("[BULLETIN IS] " + pkt);
    }

    if (viaRF) {
        Serial.println("[BULLETIN RF] Transmitting Bulletin...");
        send_rf_beacon(payload);
        txCount++;
    }
}

// Kayitli bultenleri (bulletin_text[]) belirli bir periyotta, SIRAYLA (round-robin)
// RF (ve baglanti varsa APRS-IS) uzerinden otomatik gonderir. 
// Ayni anda tum bultenleri yollamak YERINE, her periyotta (orn. 10 dakikada bir) SADECE 1 ADET
// siradaki dolu slotu gonderir. Boylece 5 bulten 10'ar dakika arayla sirayla yayinlanir.
void handleBulletinAuto() {
    if (!bulletin_auto_en || bulletin_auto_interval <= 0) return;

    // Ilk acilista (lastBulletinAutoTime == 0) cihaz acilis beacon'i ile RF cakismamasi icin
    // zamanlayiciyi baslatir, ilk bulteni belirlenen periyot sonra yollar.
    if (lastBulletinAutoTime == 0) {
        lastBulletinAutoTime = millis();
        return;
    }

    if (millis() - lastBulletinAutoTime < (unsigned long)bulletin_auto_interval * 60000UL) return;
    lastBulletinAutoTime = millis();

    // Sıradaki tek bir dolu slotu bul ve SADECE O SLOTU gönder (Round-Robin)
    for (uint8_t tries = 0; tries < BLN_PRESET_COUNT; tries++) {
        uint8_t idx = bulletinAutoIdx;
        bulletinAutoIdx = (bulletinAutoIdx + 1) % BLN_PRESET_COUNT;
        if (bulletin_text[idx].length() > 0) {
            Serial.println("[BULLETIN AUTO] Slot " + String(idx + 1) + " (BLN" + bulletin_slot[idx] + ") gonderiliyor (" + String(bulletin_auto_interval) + " dk periyot)...");
            sendAprsBulletin(bulletin_slot[idx], bulletin_text[idx], true);
            break; // SADECE 1 MESAJ GONDERILIR VE DONGUDEN CIKILIR
        }
    }
}

// Alinan mesaji msg_history dizisine kaydeder (Web Dashboard icin)
void addToMsgHistory(const String& from, const String& text, const String& msgno, bool acked) {
    time_t now = time(nullptr);
    if (now > 1700000000) {
        struct tm timeinfo;
        localtime_r(&now, &timeinfo);
        snprintf(msg_history[msg_history_index].timeStr, sizeof(msg_history[msg_history_index].timeStr),
                 "%02d.%02d.%04d %02d:%02d:%02d",
                 timeinfo.tm_mday, timeinfo.tm_mon + 1, timeinfo.tm_year + 1900,
                 timeinfo.tm_hour, timeinfo.tm_min, timeinfo.tm_sec);
    } else {
        uint32_t sec = millis() / 1000;
        uint32_t h = (sec % 86400) / 3600, m = (sec % 3600) / 60, s = sec % 60;
        snprintf(msg_history[msg_history_index].timeStr, sizeof(msg_history[msg_history_index].timeStr), "~%02d:%02d:%02d", (int)h, (int)m, (int)s);
    }
    strncpy(msg_history[msg_history_index].from, from.c_str(), sizeof(msg_history[msg_history_index].from) - 1);
    msg_history[msg_history_index].from[sizeof(msg_history[msg_history_index].from) - 1] = '\0';
    strncpy(msg_history[msg_history_index].text, text.c_str(), sizeof(msg_history[msg_history_index].text) - 1);
    msg_history[msg_history_index].text[sizeof(msg_history[msg_history_index].text) - 1] = '\0';
    strncpy(msg_history[msg_history_index].msgno, msgno.c_str(), sizeof(msg_history[msg_history_index].msgno) - 1);
    msg_history[msg_history_index].msgno[sizeof(msg_history[msg_history_index].msgno) - 1] = '\0';
    msg_history[msg_history_index].acked = acked;
    msg_history_index = (msg_history_index + 1) % MSG_HISTORY_SIZE;
    if (msg_history_count < MSG_HISTORY_SIZE) msg_history_count++;
}

// APRS-IS'den gelen ham (TNC2 format) bir satiri inceler: eger bize (aprs_callsign)
// yollanmis bir APRS mesaji ise gecmise kaydeder ve mesaj numarasi (msgno) varsa
// otomatik olarak ACK gonderir. Diger tum satirlar (konum raporlari, sunucu durumu vb.) yok sayilir.
void checkIncomingAprsMessage(String line) {
    int hdrColon = line.indexOf(':');
    int gt = line.indexOf('>');
    if (hdrColon < 0 || gt < 0 || gt > hdrColon) return;

    String info = line.substring(hdrColon + 1);
    if (info.length() < 11 || info.charAt(0) != ':') return; // Mesaj tipi degil

    String addressee = info.substring(1, 10);
    addressee.trim();
    addressee.toUpperCase();

    String myCall = aprs_callsign;
    myCall.toUpperCase();
    if (addressee != myCall) return; // Bize degil

    if (info.charAt(10) != ':') return; // Beklenmeyen format
    String body = info.substring(11);

    // ack/rej mesajlarina tekrar ack gonderilmez (sonsuz dongu onlemi)
    if (body.startsWith("ack") || body.startsWith("rej")) return;

    String source = line.substring(0, gt);
    source.trim();

    String msgno = "";
    String text = body;
    int brace = body.indexOf('{');
    if (brace >= 0) {
        text = body.substring(0, brace);
        msgno = body.substring(brace + 1);
    }

    bool acked = false;
    if (msgno.length() > 0 && espClient.connected()) {
        String call9 = source;
        while (call9.length() < 9) call9 += " ";
        String ackPkt = aprs_callsign + ">APLIFP::" + call9 + ":ack" + msgno;
        espClient.print(ackPkt + "\r\n");
        Serial.println("[MSG ACK] " + ackPkt);
        acked = true;
    }

    Serial.println("[MSG RX] " + source + " -> " + text);

    // Ozel komut kontrolu: WiFi guncelleme (Orn: PASSCODE:12345 WFNAME:mySSID WFPASS:myPass)
    int wfNameIdx = text.indexOf("WFNAME");
    int wfPassIdx = text.indexOf("WFPASS");
    int passCodeIdx = text.indexOf("PASSCODE");
    
    if (wfNameIdx >= 0 && wfPassIdx >= 0 && passCodeIdx >= 0) {
        String newWifi = "";
        String newPass = "";
        String incomingPassCode = "";
        
        int nameStart = wfNameIdx + 6;
        while (nameStart < text.length() && (text.charAt(nameStart) == ':' || text.charAt(nameStart) == '=' || text.charAt(nameStart) == ' ')) nameStart++;
        int nameEnd = text.length();
        if (wfPassIdx > nameStart && wfPassIdx < nameEnd) nameEnd = wfPassIdx;
        if (passCodeIdx > nameStart && passCodeIdx < nameEnd) nameEnd = passCodeIdx;
        newWifi = text.substring(nameStart, nameEnd);
        
        int passStart = wfPassIdx + 6;
        while (passStart < text.length() && (text.charAt(passStart) == ':' || text.charAt(passStart) == '=' || text.charAt(passStart) == ' ')) passStart++;
        int passEnd = text.length();
        if (wfNameIdx > passStart && wfNameIdx < passEnd) passEnd = wfNameIdx;
        if (passCodeIdx > passStart && passCodeIdx < passEnd) passEnd = passCodeIdx;
        newPass = text.substring(passStart, passEnd);
        
        int codeStart = passCodeIdx + 8;
        while (codeStart < text.length() && (text.charAt(codeStart) == ':' || text.charAt(codeStart) == '=' || text.charAt(codeStart) == ' ')) codeStart++;
        int codeEnd = text.length();
        if (wfNameIdx > codeStart && wfNameIdx < codeEnd) codeEnd = wfNameIdx;
        if (wfPassIdx > codeStart && wfPassIdx < codeEnd) codeEnd = wfPassIdx;
        incomingPassCode = text.substring(codeStart, codeEnd);
        
        newWifi.trim();
        if (newWifi.endsWith(",")) newWifi = newWifi.substring(0, newWifi.length() - 1);
        newWifi.trim();
        if (newWifi.length() > EEPROM_LEN_WIFI1 - 1) newWifi = newWifi.substring(0, EEPROM_LEN_WIFI1 - 1);
        
        newPass.trim();
        if (newPass.endsWith(",")) newPass = newPass.substring(0, newPass.length() - 1);
        newPass.trim();
        if (newPass.length() > EEPROM_LEN_PASS1 - 1) newPass = newPass.substring(0, EEPROM_LEN_PASS1 - 1);
        
        incomingPassCode.trim();
        if (incomingPassCode.endsWith(",")) incomingPassCode = incomingPassCode.substring(0, incomingPassCode.length() - 1);
        incomingPassCode.trim();

        if (incomingPassCode == aprs_pass) {
            if (newWifi.length() > 0) {
                wifi_ssid = newWifi;
                wifi_pass = newPass;
                eepromLock(); // web dashboard'un es zamanli kaydiyla yarisa girmesin (bkz. eeprom_mutex.h)
                eepromWriteStringSafe(EEPROM_ADDR_WIFI1, wifi_ssid.c_str(), EEPROM_LEN_WIFI1);
                eepromWriteStringSafe(EEPROM_ADDR_PASS1, wifi_pass.c_str(), EEPROM_LEN_PASS1);
                eepromCommitSafe();
                eepromUnlock();
                Serial.println("[MSG CMD] WiFi ayarlari guncellendi. Yeni SSID: " + wifi_ssid);
            }
        } else {
            Serial.println("[MSG CMD] WiFi guncelleme reddedildi! Hatali PASSCODE: " + incomingPassCode);
        }
    }

    // Ozel komut kontrolu: Statik IP guncelleme (Orn: PASSCODE:12345 IP:192.168.1.50 GW:192.168.1.1)
    int ipIdx = text.indexOf("IP:");
    if (ipIdx < 0) ipIdx = text.indexOf("IP=");
    int gwIdx = text.indexOf("GW:");
    if (gwIdx < 0) gwIdx = text.indexOf("GW=");
    
    if (ipIdx >= 0 && gwIdx >= 0 && passCodeIdx >= 0) {
        String newIp = "";
        String newGw = "";
        String incomingPassCode = "";
        
        int ipStart = ipIdx + 3;
        while (ipStart < text.length() && (text.charAt(ipStart) == ' ')) ipStart++;
        int ipEnd = text.length();
        if (gwIdx > ipStart && gwIdx < ipEnd) ipEnd = gwIdx;
        if (passCodeIdx > ipStart && passCodeIdx < ipEnd) ipEnd = passCodeIdx;
        if (wfNameIdx > ipStart && wfNameIdx < ipEnd) ipEnd = wfNameIdx;
        if (wfPassIdx > ipStart && wfPassIdx < ipEnd) ipEnd = wfPassIdx;
        newIp = text.substring(ipStart, ipEnd);
        
        int gwStart = gwIdx + 3;
        while (gwStart < text.length() && (text.charAt(gwStart) == ' ')) gwStart++;
        int gwEnd = text.length();
        if (ipIdx > gwStart && ipIdx < gwEnd) gwEnd = ipIdx;
        if (passCodeIdx > gwStart && passCodeIdx < gwEnd) gwEnd = passCodeIdx;
        if (wfNameIdx > gwStart && wfNameIdx < gwEnd) gwEnd = wfNameIdx;
        if (wfPassIdx > gwStart && wfPassIdx < gwEnd) gwEnd = wfPassIdx;
        newGw = text.substring(gwStart, gwEnd);
        
        int codeStart = passCodeIdx + 8;
        while (codeStart < text.length() && (text.charAt(codeStart) == ':' || text.charAt(codeStart) == '=' || text.charAt(codeStart) == ' ')) codeStart++;
        int codeEnd = text.length();
        if (ipIdx > codeStart && ipIdx < codeEnd) codeEnd = ipIdx;
        if (gwIdx > codeStart && gwIdx < codeEnd) codeEnd = gwIdx;
        if (wfNameIdx > codeStart && wfNameIdx < codeEnd) codeEnd = wfNameIdx;
        if (wfPassIdx > codeStart && wfPassIdx < codeEnd) codeEnd = wfPassIdx;
        incomingPassCode = text.substring(codeStart, codeEnd);
        
        newIp.trim();
        if (newIp.endsWith(",")) newIp = newIp.substring(0, newIp.length() - 1);
        newIp.trim();
        if (newIp.length() > EEPROM_LEN_STATIC_IP - 1) newIp = newIp.substring(0, EEPROM_LEN_STATIC_IP - 1);
        
        newGw.trim();
        if (newGw.endsWith(",")) newGw = newGw.substring(0, newGw.length() - 1);
        newGw.trim();
        if (newGw.length() > EEPROM_LEN_STATIC_IP - 1) newGw = newGw.substring(0, EEPROM_LEN_STATIC_IP - 1);
        
        incomingPassCode.trim();
        if (incomingPassCode.endsWith(",")) incomingPassCode = incomingPassCode.substring(0, incomingPassCode.length() - 1);
        incomingPassCode.trim();

        if (incomingPassCode == aprs_pass) {
            if (newIp.length() > 0) {
                static_ip = newIp;
                static_gw = newGw;
                eepromLock();
                eepromWriteStringSafe(EEPROM_ADDR_STATIC_IP, static_ip.c_str(), EEPROM_LEN_STATIC_IP);
                eepromWriteStringSafe(EEPROM_ADDR_STATIC_GW, static_gw.c_str(), EEPROM_LEN_STATIC_IP);
                eepromCommitSafe();
                eepromUnlock();
                Serial.println("[MSG CMD] IP ayarlari guncellendi. Yeni IP: " + static_ip + " GW: " + static_gw);
            }
        } else {
            Serial.println("[MSG CMD] IP guncelleme reddedildi! Hatali PASSCODE.");
        }
    }

    // Ozel komut kontrolu: Cihaz modu degistirme (Orn: PASSCODE:12345 MODE:IGATE)
    int modeIgateIdx = text.indexOf("MODE:IGATE");
    int modeDigiIdx = text.indexOf("MODE:DIGI");
    int modeBothIdx = text.indexOf("MODE:BOTH");
    
    if ((modeIgateIdx >= 0 || modeDigiIdx >= 0 || modeBothIdx >= 0) && passCodeIdx >= 0) {
        String incomingPassCode = "";
        
        int codeStart = passCodeIdx + 8;
        while (codeStart < text.length() && (text.charAt(codeStart) == ':' || text.charAt(codeStart) == '=' || text.charAt(codeStart) == ' ')) codeStart++;
        int codeEnd = text.length();
        if (modeIgateIdx > codeStart && modeIgateIdx < codeEnd) codeEnd = modeIgateIdx;
        if (modeDigiIdx > codeStart && modeDigiIdx < codeEnd) codeEnd = modeDigiIdx;
        if (modeBothIdx > codeStart && modeBothIdx < codeEnd) codeEnd = modeBothIdx;
        
        int nextSpace = text.indexOf(' ', codeStart);
        if (nextSpace > 0 && nextSpace < codeEnd) codeEnd = nextSpace;
        int nextComma = text.indexOf(',', codeStart);
        if (nextComma > 0 && nextComma < codeEnd) codeEnd = nextComma;
        
        incomingPassCode = text.substring(codeStart, codeEnd);
        incomingPassCode.trim();

        if (incomingPassCode == aprs_pass) {
            int newMode = -1;
            if (modeIgateIdx >= 0) newMode = 0;
            else if (modeDigiIdx >= 0) newMode = 1;
            else if (modeBothIdx >= 0) newMode = 2;
            
            if (newMode >= 0) {
                op_mode = newMode;
                digipeat_en = (op_mode == 1 || op_mode == 2);
                char buf[16];
                snprintf(buf, sizeof(buf), "%d", op_mode);
                eepromLock();
                eepromWriteStringSafe(EEPROM_ADDR_OP_MODE, buf, EEPROM_LEN_OP_MODE);
                snprintf(buf, sizeof(buf), "%d", digipeat_en ? 1 : 0);
                eepromWriteStringSafe(EEPROM_ADDR_DIGI, buf, EEPROM_LEN_DIGI);
                eepromCommitSafe();
                eepromUnlock();
                String modeName = (op_mode == 0) ? "IGATE" : ((op_mode == 1) ? "DIGI" : "IGATE+DIGI");
                Serial.println("[MSG CMD] Cihaz modu guncellendi. Yeni Mod: " + modeName);
            }
        } else {
            Serial.println("[MSG CMD] Mod guncelleme reddedildi! Hatali PASSCODE.");
        }
    }

    // Ozel komut kontrolu: Uzaktan Yeniden Baslatma (Orn: PASSCODE:12345 CMD:RESTART)
    int restartIdx = text.indexOf("CMD:RESTART");
    
    if (restartIdx >= 0 && passCodeIdx >= 0) {
        String incomingPassCode = "";
        
        int codeStart = passCodeIdx + 8;
        while (codeStart < text.length() && (text.charAt(codeStart) == ':' || text.charAt(codeStart) == '=' || text.charAt(codeStart) == ' ')) codeStart++;
        int codeEnd = text.length();
        if (restartIdx > codeStart && restartIdx < codeEnd) codeEnd = restartIdx;
        
        int nextSpace = text.indexOf(' ', codeStart);
        if (nextSpace > 0 && nextSpace < codeEnd) codeEnd = nextSpace;
        int nextComma = text.indexOf(',', codeStart);
        if (nextComma > 0 && nextComma < codeEnd) codeEnd = nextComma;
        
        incomingPassCode = text.substring(codeStart, codeEnd);
        incomingPassCode.trim();

        if (incomingPassCode == aprs_pass) {
            Serial.println("[MSG CMD] Cihaz uzaktan yeniden baslatiliyor...");
            delay(500); // Serinin basilmasi ve ACK paketinin gitmesi icin kisa bekleme
            ESP.restart();
        } else {
            Serial.println("[MSG CMD] Yeniden baslatma reddedildi! Hatali PASSCODE.");
        }
    }

    addToMsgHistory(source, text, msgno, acked);
}

// Konum (+ varsa DHT11 hava durumu alani + aprs_comment) iceren beacon govdesini
// olusturur - handleBeacon() icinde IS ve RF gonderimleri (farkli zamanlarda
// tetiklenebildikleri icin) AYNI payload'u paylasmak istedigi icin ayri fonksiyon.
static String buildPositionBeaconPayload() {
    String loc_payload = "!" + getBeaconLat() + aprs_table + getBeaconLon() + aprs_symbol;

    // DHT11'den (GPIO41) gecerli bir okuma varsa standart APRS hava durumu alanini
    // (ruzgar yon/hiz bilinmedigi icin "..." ile) konum paketine ekle - aprs.fi gibi
    // istemciler bunu otomatik olarak sicaklik/nem grafigi olarak gosterir.
    // Format: ".../...t<sicaklik F, 3 hane>h<nem %, 2 hane, 00=100%>"
    if (dht_valid) {
        int tempF = (int)round(dht_temp_c * 9.0 / 5.0 + 32.0);
        int humid = (int)round(dht_humidity);
        if (humid >= 100) humid = 0; // APRS spektrumunda 00 = %100 nem
        char wxBuf[16];
        snprintf(wxBuf, sizeof(wxBuf), ".../...t%03dh%02d", tempF, humid);
        loc_payload += String(wxBuf);
    }

    loc_payload += aprs_comment;
    return loc_payload;
}

// Sistem acildiktan sonra AFSK'nin ilk RF beacon'ini (kendini "hazirim" diye RF'ten
// bildirmesi) bir kez gonderir - IS/baglanti dongusunden TAMAMEN BAGIMSIZ, sadece
// AFSK_FIRST_BEACON_DELAY_MS (1 dakika) dolunca tetiklenir. Boylece normal beacon
// dongusu (asagida, IS'e HEMEN baglanti prosedurunun bir parcasi olarak gonderir)
// uzun bir beacon_interval'da uzun sure bekletilmeden, RF sadece kendi 1 dakikalik
// guvenlik gecikmesini bekler.
static bool firstRfBeaconSent = false;

void handleBeacon() {
    if (beacon_interval <= 0) return;

    unsigned long now = millis();
    unsigned long intervalMs = (unsigned long)beacon_interval * 60000UL;

    // Bu cagridan ONCE RF'in zaten "hazir" olup olmadigini yakala - asagidaki iki blok
    // (tek-seferlik 1-dakika tetikleyicisi ve normal periyodik dongu) AYNI cagrida ikisi de
    // true olabilir (orn. beacon_interval=1 dakika ise); bu durumda RF'in AYNI TURDA IKI
    // KEZ gonderilmesini onlemek icin normal dongu SADECE bu cagridan once zaten hazirsa
    // kendi RF'ini gonderir - yeni hazir olduysa onu zaten yukaridaki tek-seferlik blok yollar.
    bool rfWasReadyBeforeThisCall = firstRfBeaconSent;

    // AFSK'nin RF'ten kendini "hazirim" diye bildirmesi - sistem acildiktan sonra
    // en az AFSK_FIRST_BEACON_DELAY_MS (1 dakika) gecmeden gonderilmez (pil ile
    // calisirken ekran guc anahtarlarinin akim cekisiyle cakismamasi icin, bkz.
    // config.h notu). APRS-IS'e giden normal beacon dongusu BUNDAN ETKILENMEZ -
    // IS, WiFi/APRS-IS baglanti prosedurunun normal bir parcasi olarak HEMEN gider.
    if (!firstRfBeaconSent && now >= AFSK_FIRST_BEACON_DELAY_MS) {
        firstRfBeaconSent = true;
        Serial.println("[BEACON RF] Ilk 'hazirim' beacon'i RF'ten gonderiliyor (acilistan 1 dakika sonra)...");
        send_rf_beacon(buildPositionBeaconPayload());
        txCount++;
    }

    // 1. Konum (Location) Paketi - GPS fix varsa GPS konumu, yoksa EEPROM'daki sabit konum kullanilir
    if (now - lastBeaconTime > intervalMs || lastBeaconTime == 0) {
        lastBeaconTime = now;

        String loc_payload = buildPositionBeaconPayload();

        // Internet (APRS-IS) baglantisi varsa TCP'den gonder (aprs.fi'de qAC/internet gorunumu icin) -
        // sistem acilir acilmaz baglanti kurulur kurulmaz HEMEN gider (bkz. handleNetwork()'teki
        // "lastBeaconTime = millis() - (beacon_interval*60000) + 5000" baglanti-sonrasi tetikleyici).
        if (espClient.connected()) {
            String loc_packet_is = aprs_callsign + ">APLIFP,TCPIP*:" + loc_payload;
            espClient.print(loc_packet_is + "\r\n");
            Serial.println("[BEACON IS] " + loc_packet_is);
        }

        // RF (Telsiz) uzerinden gonder - ilk RF beacon'i yukarida ayrica ele alindigi icin,
        // burada normal periyodik dongu SADECE bu cagridan ONCE RF zaten hazirsa gonderir
        // (yoksa 1 dakikadan once RF'e erken cikardi VEYA yukaridaki tek-seferlik blokle
        // AYNI turda ikinci bir RF gonderimine sebep olurdu).
        if (rfWasReadyBeforeThisCall) {
            Serial.println("[BEACON RF] Konum paketi RF'ten gonderiliyor...");
            send_rf_beacon(loc_payload);
            txCount++;
        }

        // Telemetri Paketi (sadece APRS-IS üzerinden)
        if (espClient.connected()) {
            if (!telemetry_defs_sent) {
                sendTelemetryDefinitions();
                telemetry_defs_sent = true;
            }
            sendTelemetryPacket();
        }
    }

    // 2. Durum (Status) Paketi - Cihaz acildiginda hemen gonderilmez, beacon araligi suresi doldugunda gonderilir
    if (aprs_status.length() > 0) {
        if (lastStatusTime == 0) {
            // Ilk baslatmada lastStatusTime'i simdiki zamana ayarla, boylece hemen degil beacon_interval sure sonra gonderilir
            lastStatusTime = now;
        } else if (now - lastStatusTime >= intervalMs) {
            lastStatusTime = now;

            String uptimeStr = getUptimeString();
            String stat_payload = ">" + aprs_status +  " UP:" + uptimeStr;

            if (espClient.connected()) {
                String stat_packet_is = aprs_callsign + ">APLIFP,TCPIP*:" + stat_payload;
                espClient.print(stat_packet_is + "\r\n");
                Serial.println("[STATUS IS] " + stat_packet_is);
            }

            Serial.println("[STATUS RF] Durum paketi RF'ten gonderiliyor...");
            send_rf_beacon(stat_payload);
            txCount++;
        }
    }
}

void handleTestMode() {
    if (!test_mode_en) return;
    if (millis() - lastTestTxTime < TEST_TX_INTERVAL && lastTestTxTime != 0) return;
    lastTestTxTime = millis();

    String test_payload = ">TEST MODU - RF TX Testi #" + String(txCount + 1);
    Serial.println("[TEST MODE] RF TX gonderiliyor: " + test_payload);
    send_rf_beacon(test_payload);
    txCount++;
}
