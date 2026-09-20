#include "afsk_modem.h"
#include <esp_arduino_version.h>
#include "driver/ledc.h"
#include <esp_task_wdt.h>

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
extern volatile bool afskRxDisplayPending;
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
uint8_t last_rawadc = 128;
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

// Kaydedilen slotun index'ini dondurur - cagiran taraf (process_ax25_frame) konum/pusula
// bilgilerini bu index uzerinden ek olarak doldurabilir.
uint8_t addToHistory(const String& tnc2_packet, uint8_t status, bool ai_saved = false) {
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
    rx_history[rx_history_index].hasPos = false; // Konum bilgisi cagiran tarafindan ayrica doldurulur
    rx_history[rx_history_index].callsign[0] = '\0';
    rx_history[rx_history_index].comment[0] = '\0';
    rx_history[rx_history_index].ai_saved = ai_saved;
    uint8_t usedIndex = rx_history_index;
    rx_history_index = (rx_history_index + 1) % HISTORY_SIZE;
    if (rx_history_count < HISTORY_SIZE) rx_history_count++;
    return usedIndex;
}

// Hardware Timer ISR
void IRAM_ATTR onModemTimer() {
    BaseType_t xHigherPriorityTaskWoken = pdFALSE;
    vTaskNotifyGiveFromISR(modemTaskHandle, &xHigherPriorityTaskWoken);
    if (xHigherPriorityTaskWoken) portYIELD_FROM_ISR();
}

// Modem Task (Runs on Core 1)
void modemTask(void *pvParameters) {
    bool current_frame_ai_saved = false;
    while(1) {
        uint32_t missed = ulTaskNotifyTake(pdTRUE, portMAX_DELAY);

        // --- TX ISTEGI VARSA ONCELIKLE ONU ISLE ---
        // Gonderim (send_ax25_frame -> delay_and_tx_bit) artik BURADA, Core1'in kendi
        // baglaminda, WiFi/web sunucusuyla (Core0/networkTask) hic CPU rekabetine girmeden
        // calisiyor - onceden handleTxQueue() (Core0) icinden dogrudan cagriliyordu, bu da
        // WiFi surucusunun araya girmesiyle delay_and_tx_bit()'in mikrosaniye hassasiyetli
        // PWM guncellemesinde ara sira atlama/faz sicramasina (duzensiz decode sorununa) yol
        // aciyordu. send_ax25_frame() birkaç saniyeye kadar surebilen bloklayici bir cagri -
        // bu sure boyunca ISR bildirimleri (asagidaki ulTaskNotifyTake) birikir, gonderim
        // bitip donguye geri donulduğunde tek seferde buyuk bir "missed" degeri olarak
        // gelir; bu zaten asagidaki capping (max 50) ve rx_mute_until penceresi tarafindan
        // guvenle yutulur - ekstra bir islem gerekmez.
        if (txRequestPending) {
            send_ax25_frame(txRequestFrame, txRequestLen);
            txRequestPending = false;
            continue;
        }

        if (missed == 0) continue;
        if (missed > maxMissedBurst) maxMissedBurst = missed; // Kirpilmadan once, gercek en kotu donma suresi
        if (missed > 50) missed = 50; // Watchdog'u tetiklememek için sınırı koru
        if (missed > 1) missedSampleCount += (missed - 1); // Gercek orneklem yerine interpole edilen ornek sayisi

        // --- TX ESNASINDA RX'İ DURDUR (MÜKEMMEL TX İÇİN) ---
        // Gönderme (TX) yaparken sinyal okumaya ve ağır DSP matematiğine gerek yoktur.
        // Bu adımı atlamak, Core 1 işlemcisinin %100 gücünü ses üretmeye ayırmasını sağlar.
        if (transmit) {
            last_rawadc = 128; // Filtre dengesini ortaya sabitle
            continue;
        }

        // --- TEST MODU: RF ALIMINI (DECODE) DURDUR ---
        // Seviye/temizlik testi yaparken gercek trafik decode edilmesin, DCD/CRC sayaclari
        // test paketleriyle kirlenmesin. Test modu kapanir kapanmaz alim otomatik devam eder.
        if (test_mode_en) {
            last_rawadc = 128;
            continue;
        }

        // --- TX SONRASI SAGIRLIK PENCERESI ---
        // PTT birakildiginda telsizin ses hattinda kisa bir sonumlenme/settling kuyrugu kalabilir
        // (sidetone, ramp-down). Bu kalinti sesi decoder hemen "yeni paket" sanip bozuk (CRC hatali)
        // olarak loglamasin diye, TX bitiminden sonra kisa bir sure decode devre disi tutulur.
        if (millis() < rx_mute_until) {
            last_rawadc = 128;
            continue;
        }

        // Sesi bir kere oku
        uint8_t current_adc = analogRead(ADC_PIN) >> 4;

        // ADC Lockup (Donma) Koruması
        static uint8_t last_locked_adc = 0;
        static uint32_t flatline_count = 0;
        if (current_adc == last_locked_adc) {
            flatline_count++;
            if (flatline_count > 10000) { // ~750ms boyunca ADC hiç titremediyse donmuştur!
                analogReadResolution(12); // ADC'yi resetle
#if ESP_ARDUINO_VERSION < ESP_ARDUINO_VERSION_VAL(3, 0, 0)
                adcAttachPin(ADC_PIN);    // Pini tekrar bağla (Sadece eski sürümlerde)
#endif
                flatline_count = 0;
            }
        } else {
            flatline_count = 0;
            last_locked_adc = current_adc;
        }

        // Doğrusal İnterpolasyon (Linear Interpolation)
        // Eğer WiFi görevi geciktirdiyse, arada kaçan sesleri yumuşak bir çizgiyle tamamla.
        // Bu sayede ses dalgasında keskin kırılmalar olmaz ve decoder sağırlaşmaz.
        float step = (float)((int16_t)current_adc - (int16_t)last_rawadc) / missed;
        float interpolated = last_rawadc;

        for (uint32_t m = 0; m < missed; m++) {
            interpolated += step;
            rawadc = (uint8_t)interpolated;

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

    // --- AI Adaptive Noise Floor Tracking ---
    int16_t abs_mult = (mult_sum < 0) ? -mult_sum : mult_sum;
    if (!inaframe) {
        // Kanal bostayken (idle) arka plan gurultusunu (noise floor) yavasca ogrenir.
        // Bu sayede ortam gurultusu artsa bile squelch (esik) otomatik yukari kayar.
        if (ai_noise_floor_sum == 0) ai_noise_floor_sum = abs_mult << 10;
        ai_noise_floor_sum = ai_noise_floor_sum - (ai_noise_floor_sum >> 10) + abs_mult;
        ai_noise_floor = (uint16_t)(ai_noise_floor_sum >> 10);
    }

    // --- Yazilimsal AGC: sinyal zarfini guncelle ve dinamik esigi hesapla ---
    if (abs_mult > signal_envelope) {
        signal_envelope = abs_mult;                              // Ani yukselis: hemen yakala
    } else {
        signal_envelope -= (signal_envelope >> AGC_DECAY_SHIFT) + 1; // Yavas sonum (leaky peak)
        if (signal_envelope < 0) signal_envelope = 0;
    }
    
    // AI Dynamic Threshold: rx_threshold artik sabit bir alt limit degil,
    // ogrenilen gurultu zemininin (ai_noise_floor) uzerine eklenen bir hassasiyet (margin) degeridir.
    int16_t ai_base_threshold = ai_noise_floor + rx_threshold;
    int16_t dynamic_threshold = (int16_t)(((int32_t)signal_envelope * agc_ratio) / 100);
    if (dynamic_threshold < ai_base_threshold) dynamic_threshold = ai_base_threshold; // Dinamik taban
    if (dynamic_threshold > AGC_MAX_THRESHOLD) dynamic_threshold = AGC_MAX_THRESHOLD;

    // AI Adaptive PLL (Sync Tolerance): Sinyal-Gurultu Oranina (SNR) gore PLL toleransini esnet/daralt.
    // Eger sinyal cok gucluyse (gurultunun 4 katisindan fazla), kati davran ve parazitleri hizlica ele.
    // Sinyal zayifsa, toleransi artirarak (gevseterek) gurultulu paketleri kurtarmaya calis.
    if (signal_envelope > (ai_noise_floor * 4)) {
        ai_adaptive_sync_errs = max_sync_errs > 1 ? max_sync_errs - 1 : 1; // Kati (Strict)
    } else {
        ai_adaptive_sync_errs = max_sync_errs + 2; // Gevsek (Tolerate noise)
    }

    // Schmitt Trigger: esik artik AGC ve AI Noise Floor tarafindan dinamik hesaplaniyor
    if (current_symbol == AX25_SPACE) {
        if (mult_sum <= -dynamic_threshold) current_symbol = AX25_MARK;
    } else {
        if (mult_sum >= dynamic_threshold) current_symbol = AX25_SPACE;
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
                    }
                    // Buffer doluysa paket düşürülür (5 slot ile pratikte olmaz)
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
    } // End of interpolation loop
    last_rawadc = current_adc;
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
    if (inaframe) return;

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
        espClient.print(isGateQueue[i].packet);
        espClient.print("\r\n");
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

void process_ax25_frame(uint8_t* frame, uint16_t len, bool ai_saved) {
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
    Serial.println("[RX] " + full_packet);
    rxCount++;

    // Paylasilan OLED'e (Core0/loraTask) bildirim: burada (Core1/modemTask, gercek-zamanli
    // ses decode) DOGRUDAN u8g2/I2C erismek YASAK - onun yerine sabit buffer'a yazip
    // bayragi kaldiriyoruz, gercek cizim loraLoop() icinde (Core0) yapilir.
    strncpy(afskRxDisplayBuf, full_packet.c_str(), sizeof(afskRxDisplayBuf) - 1);
    afskRxDisplayBuf[sizeof(afskRxDisplayBuf) - 1] = '\0';
    afskRxDisplayPending = true;

    // Kara liste kontrolu: buradaki cagri isaretlerinden gelen paketler ne gate ne digipeat edilir.
    bool isBlacklistedSrc = isBlacklisted(src);
    if (isBlacklistedSrc) {
        blacklistBlockedCount++;
        Serial.println("[BLACKLIST] " + src + " kara listede - gate/digipeat edilmeyecek. (Toplam: " + String(blacklistBlockedCount) + ")");
    }

    bool was_gated = false;
    bool igate_en = (op_mode == 0 || op_mode == 2) && !isBlacklistedSrc;
    // Path'te zaten "TCPIP" veya bir q-construct (",qAR", ",qAO" vb.) varsa bu paket
    // daha once internete (APRS-IS) girmis demektir - bazi hatali yapilandirilmis
    // cross-gate/digipeaterlar internetten aldiklarini tekrar RF'ye basiyor. Bu paketi
    // tekrar gate etmek "gate loop" olusturur, standart iGate kurali bunu engeller.
    bool already_gated = (tnc2.indexOf("TCPIP") != -1) || (tnc2.indexOf(",qA") != -1);
    if (igate_en && !already_gated && tnc2.indexOf("TCPXX") == -1 && tnc2.indexOf("NOGATE") == -1 && tnc2.indexOf("RFONLY") == -1) {
        // APRS-IS Kuralı: iGate pakete manuel olarak qAR eklemez! Sunucu (aprs2.net) giriş yapan kullanıcı adına göre bunu otomatik ekler.
        String igate_packet = full_packet; // Sadece duyulan ham TNC2 paketini yolla
        // process_ax25_frame Core1'de (loop() -> decode_ax25 zincirinden) calisir, oysa espClient
        // (WiFiClient) normalde SADECE Core0'daki networkTask tarafindan yonetilir (handleNetwork,
        // handleIsGateQueue, telemetri/beacon gonderimleri). Buradan dogrudan espClient.print()
        // cagirmak iki cekirdekten ayni thread-safe olmayan soket nesnesine eszamanli erisim
        // riski (kararsizlik) tasiyordu. Baglanti acikken de kapaliyken de HER ZAMAN kuyruga
        // alinip gercek gonderim (handleIsGateQueue) tek cekirdekte (Core0) yapiliyor.
        was_gated = enqueue_is_packet(igate_packet); // Kuyruk gercekten doluysa gated sayilmaz
    }

    // Paket geçmişine kaydet (Web Dashboard için)
    addRecentCall(src); // Son 30sn icinde duyulan cagri isaretlerine ekle (uzak digipeater yankı filtresi icin)
    uint8_t histIdx = addToHistory(full_packet, was_gated ? PKT_STATUS_GATED : PKT_STATUS_LOCAL, ai_saved);

    // Pusula ekrani icin: konum, cagri isareti ve yorum metnini ayrica sakla
    strncpy(rx_history[histIdx].callsign, src.c_str(), sizeof(rx_history[histIdx].callsign) - 1);
    rx_history[histIdx].callsign[sizeof(rx_history[histIdx].callsign) - 1] = '\0';
    float posLat, posLon; char posTable, posCode;
    bool hasPos = parseAprsPosition(payload, posLat, posLon, posTable, posCode);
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
    if (digipeat_en && needs_digipeat && !isBlacklistedSrc) {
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
        crc = 0xFFFF;
        for (uint16_t x = 0; x < (len - 2); x++) {
            uint8_t crcbyte = buffer[x];
            for (char y = 0; y < 8; y++) {
                ax25crcBit(crcbyte & 0x01);
                crcbyte >>= 1;
            }
        }
        if (buffer[len - 2] != (lowByte(crc) ^ 0xFF) || buffer[len - 1] != (highByte(crc) ^ 0xFF)) {
            // Gürültü/format filtresi: yakalanan veri hedef+kaynak çağrı işareti, dijipiter path'i,
            // control/PID alanları ve APRS veri tipi tanımlayıcısı dahil gerçek bir AX.25/APRS
            // çerçevesinin yapısına uymuyorsa, bu kesinlikle telsizden gelen beyaz gürültü ya da
            // demodülatör artığıdır (bkz. isPlausibleAx25). crcErrorCount'a SAYILMAZ (istatistigi
            // kirletmesin diye), ama kullanicinin ham yakalamayi denetleyebilmesi icin (bkz. konusma:
            // "ayristirma islemine tabi tutmadan listeleyelim") gecmise yine de PKT_STATUS_NOISE
            // olarak eklenir - digipeat/gate karari hicbir zaman bu asamaya kadar gelmez zaten,
            // bu sadece gorsel/tanisal bir kayittir.
            bool isNoise = !isPlausibleAx25(buffer, len);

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

            bool isEcho = !isNoise && (isOwnCall || isRecentEcho ||
                                        (millis() - lastGoodDecodeTime) < ECHO_SUPPRESS_MS ||
                                        (millis() - lastTxEndTime) < ECHO_SUPPRESS_MS);

            if (!isNoise) {
#if defined(ESP_ARDUINO_VERSION_MAJOR) && ESP_ARDUINO_VERSION_MAJOR >= 2
                SAFE_NEOPIXEL_WRITE(32, 0, 0); // Kırmızı (Red)
                led_turn_off_time = millis() + 200;
                led_is_on = true;
#endif
                if (!isEcho) crcErrorCount++;
            }
            Serial.printf("[RX] %s (%d byte) - Paket duyuldu ama icerik bozuk\n",
                          isNoise ? "Gurultu/Format Disi" : (isEcho ? "Hayalet Yanki" : "CRC Hatasi"), len);

            // Gurultu/format disi paketler web arayuzunu kirletmesin diye gecmise eklenmez;
            // sadece Serial debug loguna yazilir. Gecerli yapili CRC hatalari ve
            // yanki kayitlari yine web'de gorunsun diye eklenmeye devam eder.
            if (!isNoise) {
                String prefix = isEcho ? "[YANKI] " : "[CRC HATA] ";
                uint8_t crcHistIdx = addToHistory(prefix + crcPreview, isEcho ? PKT_STATUS_ECHO : PKT_STATUS_CRC_ERROR);
                if (!isEcho) {
                    lastCrcErrorTime = millis();
                    lastCrcErrorPreview = prefix + crcPreview;
                    lastCrcErrorHistIdx = crcHistIdx;
                    lastCrcErrorHistValid = true;
                }
            }
            return;
        }
    }

#if defined(ESP_ARDUINO_VERSION_MAJOR) && ESP_ARDUINO_VERSION_MAJOR >= 2
    SAFE_NEOPIXEL_WRITE(0, 32, 0); // Yeşil (Green)
    led_turn_off_time = millis() + 200;
    led_is_on = true;
#endif

    // GPIO15 RX LED: gecerli (CRC dogru) paket alindiginda (tam parlaklik)
    rx_led_off_time = millis() + RX_LED_ON_MS;
    rx_led_is_on = true;
    digitalWrite(RX_LED_PIN, HIGH);
    lastGoodDecodeTime = millis(); // Yanki bastirma penceresi icin referans zaman
    
    if (ai_saved) ai_saved_count++;

    // Process frame for iGate / Digipeater
    process_ax25_frame(buffer, len - 2, ai_saved);
}

void mainTransmit(void) {
    transmit = 1;
    phase_accumulator = 0;    // Faz birikimini sıfırla (Temiz sinyal başlangıcı)
    digitalWrite(PTT_PIN, HIGH);
    digitalWrite(TX_LED_PIN, HIGH); // GPIO17 TX LED: verici aktif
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
    digitalWrite(TX_LED_PIN, LOW); // GPIO17 TX LED: verici pasif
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

            int hop_dash = hop.indexOf('-');
            int hop_ssid = 0;
            if (hop_dash > 0) {
                hop_ssid = hop.substring(hop_dash + 1).toInt();
                hop = hop.substring(0, hop_dash);
            }
            while (hop.length() < 6) hop += " ";
            if (len + 7 > sizeof(frame)) break; // Path frame'i tasiramiyor - kalan hop'lar atlanir
            for (int i = 0; i < 6; i++) frame[len++] = hop[i] << 1;

            uint8_t addr_byte = (hop_ssid << 1) | 0x60;
            if (comma == path.length()) {
                addr_byte |= 0x01; // End of address bit for the last hop
            }
            frame[len++] = addr_byte;

            start = comma + 1;
        }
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

    // Analog kanallar (0-255)
    uint8_t v1 = (uint8_t)(rxCount      & 0xFF); // RxPackets
    uint8_t v2 = (uint8_t)(txCount      & 0xFF); // TxPackets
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
                eepromWriteStringSafe(EEPROM_ADDR_WIFI1, wifi_ssid.c_str(), EEPROM_LEN_WIFI1);
                eepromWriteStringSafe(EEPROM_ADDR_PASS1, wifi_pass.c_str(), EEPROM_LEN_PASS1);
                EEPROM.commit();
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
                eepromWriteStringSafe(EEPROM_ADDR_STATIC_IP, static_ip.c_str(), EEPROM_LEN_STATIC_IP);
                eepromWriteStringSafe(EEPROM_ADDR_STATIC_GW, static_gw.c_str(), EEPROM_LEN_STATIC_IP);
                EEPROM.commit();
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
                eepromWriteStringSafe(EEPROM_ADDR_OP_MODE, buf, EEPROM_LEN_OP_MODE);
                snprintf(buf, sizeof(buf), "%d", digipeat_en ? 1 : 0);
                eepromWriteStringSafe(EEPROM_ADDR_DIGI, buf, EEPROM_LEN_DIGI);
                EEPROM.commit();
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

void handleBeacon() {
    if (beacon_interval <= 0) return;

    unsigned long now = millis();
    unsigned long intervalMs = (unsigned long)beacon_interval * 60000UL;

    // 1. Konum (Location) Paketi - GPS fix varsa GPS konumu, yoksa EEPROM'daki sabit konum kullanilir
    if (now - lastBeaconTime > intervalMs || lastBeaconTime == 0) {
        lastBeaconTime = now;

        String loc_payload = "!" + getBeaconLat() + aprs_table + getBeaconLon() + aprs_symbol + aprs_comment;

        // Internet (APRS-IS) baglantisi varsa TCP'den gonder (aprs.fi'de qAC/internet gorunumu icin)
        if (espClient.connected()) {
            String loc_packet_is = aprs_callsign + ">APLIFP,TCPIP*:" + loc_payload;
            espClient.print(loc_packet_is + "\r\n");
            Serial.println("[BEACON IS] " + loc_packet_is);
        }

        // RF (Telsiz) uzerinden gonder (Lokal telsizlerin duyabilmesi icin)
        Serial.println("[BEACON RF] Konum paketi RF'ten gonderiliyor...");
        send_rf_beacon(loc_payload);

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
