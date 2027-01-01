#include "Lora_globals.h"
#include "Lora_aprs_icons.h"
#include "AprsParser.h" // For parseAPRS

// ============================================================
// PAYLASILAN TEK OLED (birlesik sketch): Fiziksel olarak TEK bir OLED var ve
// hem AFSK hem LoRa alt sistemi onu ORTAK kullaniyor. AFSK'nin kendi ayri ekran
// surucusu (Afsk_display_ui.cpp / initDisplayHardware / displayTask) varsayilan
// olarak KAPALI (display_type = DISPLAY_NONE) - bu yuzden gercekte calisan tek
// ekran hatti burasi (LoRa'nin u8g2/SH1106 128x64 surucusu, I2C yazma adresi 0x78).
// AFSK'nin onemli durum
// bilgilerini de bu DONGUYE (rotation) sayfa olarak eklemek icin, Afsk_globals.h'yi
// TAMAMEN INCLUDE ETMEDEN (EEPROM makro cakismasi kuralindan dolayi - bkz. ana .ino'daki
// not), sadece ihtiyac duyulan birkac basit AFSK global degiskeni icin DAR (narrow)
// extern bildirimleri kullaniliyor. Bunlar Afsk_globals.h/.ino'daki GERCEK ayni
// sembollere baglanir (linker seviyesinde tek bir tanim), tip birebir eslesmeli.
extern uint32_t rxCount;
extern uint32_t txCount;
extern uint32_t crcErrorCount;
extern bool isConnectedToAPRS;
extern bool aprsVerified;
extern int op_mode; // AFSK'nin kendi op_mode'u: 0=iGate,1=Digipeat,2=ikisi de
extern String aprs_callsign;
extern bool afsk_enabled; // AFSK Sistem sayfasindan acilip kapatilabilir
// Statik IP ayarlari: AFSK'nin GERCEK degiskenleri (WiFi.config() burada, ana .ino'da
// uygulanir) - LoRa'nin kendi ayri/kullanilmayan STATIC_IP EEPROM alanlari degil
// (bkz. aynı mantik WiFi/GSM icin daha once uygulanmisti).
extern String static_ip;
extern String static_gw;
extern String static_sn;
extern String static_dns;
// Deprem alarmi (bkz. afsk_modem.cpp: MMI/EEW paket algilamasi) - eskiden AFSK'nin kendi
// (artik olu kod olan) ekran surucusunde gosteriliyordu, paylasilan tek OLED'e tasindi.
extern uint32_t eq_alarm_time;
extern String eq_alarm_text;
extern volatile uint8_t inaframe; // I2C mesguliyeti AFSK bit senkronunu bozmasin diye kontrol edilir
// Canli sinyal seviyesi (VU metre, 0-128 arasi) - "Sinyal Seviyesi" rotasyon sayfasi ve
// "SPK PEAK Ayar" overlay'i (triggerPeakAdjustOverlay) bunu okur, bkz. .ino tanimi.
extern volatile uint8_t signalPeakLevel;

uint8_t loraOledPage = 0;
const uint8_t OLED_PAGE_COUNT = 8; // 5 LoRa sayfasi + 3 paylasilan AFSK sayfasi (durum/sayaclar/sinyal)
const unsigned long OLED_PAGE_MS = 5000;
unsigned long lastOledPageChange = 0;

// Web "Paket Alma PEAK Ayar" kartina tiklandiginda bu zamana kadar (bkz. triggerPeakAdjustOverlay)
// normal sayfa rotasyonunun ONUNE gecip "SPK PEAK Ayar" + canli sinyal cubugunu surekli
// gosterir - operator telsizin ses trim potunu ayarlarken telefona/web'e bakmadan OLED'den
// anlik seviyeyi takip edebilsin diye. Paket-flash overlay'inden (packetDisplayUntil, 2-5sn)
// FARKLI olarak kasitli olarak UZUN (60sn) tutulur VE paket-flash'in bile ONUNE gecer -
// aksi halde ayar sirasinda gelen her RF paketi ekrani 2-5sn'ligine "Son Paket" goruntusune
// kaydirip asil amaci (surekli canli izleme) bozardi.
unsigned long peakAdjustUntil = 0;

void triggerPeakAdjustOverlay() {
    peakAdjustUntil = millis() + 60000;
}

// Web'den bir "yeniden baslat" komutu geldiginde (restart dugmesi, ayar kaydi sonrasi
// otomatik restart, EEPROM sifirlama, yedekten geri yukleme - bkz. Lora_globals.h:
// rebootDisplayRequested) loraLoop() tarafindan cagirilir. SADECE loraTask baglaminda
// cagrilmalidir (u8g2/I2C erisimi networkTask ile asla paylasilmamali, bkz. globals.cpp'deki
// afskRxDisplayPending koprusu notu - ayni kisit burada da gecerli). Cihaz saniyeler
// icinde zaten yeniden baslayacagi icin bu ekranin ustune baska bir sey cizilmeyecek.
void loraShowRebootingScreen() {
    if (u8g2 == nullptr || loraOledMissing) return; // OLED baslatilmamis veya takili degil
    if (inaframe) return; // I2C mesguliyeti AFSK bit senkronunu bozmasin
    u8g2->clearBuffer();
    u8g2->setFont(u8g2_font_7x13B_tr);
    const char *title = "Yeniden Baslatiliyor";
    int16_t tx = (128 - u8g2->getStrWidth(title)) / 2;
    if (tx < 0) tx = 0;
    u8g2->drawStr(tx, 34, title);
    u8g2->sendBuffer();
}

// Math functions
double loraAprsDegToRad(double deg) { return deg * PI / 180.0; }

float loraAprsDistanceKm(float lat1, float lon1, float lat2, float lon2) {
    const double R = 6371.0; 
    double dLat = loraAprsDegToRad(lat2 - lat1);
    double dLon = loraAprsDegToRad(lon2 - lon1);
    double a = sin(dLat / 2) * sin(dLat / 2) +
               cos(loraAprsDegToRad(lat1)) * cos(loraAprsDegToRad(lat2)) * sin(dLon / 2) * sin(dLon / 2);
    double c = 2 * atan2(sqrt(a), sqrt(1 - a));
    return (float)(R * c);
}

float loraAprsBearingDeg(float lat1, float lon1, float lat2, float lon2) {
    double y = sin(loraAprsDegToRad(lon2 - lon1)) * cos(loraAprsDegToRad(lat2));
    double x = cos(loraAprsDegToRad(lat1)) * sin(loraAprsDegToRad(lat2)) -
               sin(loraAprsDegToRad(lat1)) * cos(loraAprsDegToRad(lat2)) * cos(loraAprsDegToRad(lon2 - lon1));
    double brng = atan2(y, x) * 180.0 / PI;
    return (float)fmod(brng + 360.0, 360.0);
}

// Convert "3723.46N" or "03635.82E" to decimal degrees
float getEepromCoord(uint16_t addr, uint8_t len, bool isLon) {
    char buf[16] = {0};
    loraEepromReadStringSafe(addr, buf, len);
    String s = String(buf);
    s.trim();
    if (s.length() < 7) return 0.0;
    
    char dir = s[s.length() - 1]; // N, S, E, W
    int dot = s.indexOf('.');
    if (dot < 2) return 0.0;
    
    String degStr = s.substring(0, dot - 2);
    String minStr = s.substring(dot - 2, s.length() - 1); // exclude dir char
    
    float deg = degStr.toFloat();
    float mins = minStr.toFloat();
    
    float result = deg + (mins / 60.0);
    if (dir == 'S' || dir == 'W') result = -result;
    return result;
}

// Word wrap helper
void drawWrappedText(int x, int y, const String &text) {
    u8g2->setFont(u8g2_font_6x12_tr);
    int lineHeight = u8g2->getMaxCharHeight();
    int cursorY = y;
    String word, line;
    int16_t w;
    uint16_t idx = 0;
    int maxWidth = 128;

    while (idx < text.length()) {
        int spaceIdx = text.indexOf(' ', idx);
        if (spaceIdx == -1) spaceIdx = text.length();
        word = text.substring(idx, spaceIdx);
        idx = spaceIdx + 1;

        String testLine = line + (line.length() > 0 ? " " : "") + word;
        w = u8g2->getUTF8Width(testLine.c_str());

        if (w > maxWidth) {
            u8g2->setCursor(x, cursorY);
            u8g2->print(line);
            cursorY += lineHeight;
            line = word;
        } else {
            line = testLine;
        }
    }

    if (line.length() > 0 && cursorY + lineHeight <= 64) {
        u8g2->setCursor(x, cursorY);
        u8g2->print(line);
    }
}

// Basit check ("v") isareti - kisa asagi-sag cizgi + uzun yukari-sag cizgi.
// Acilis ekraninda, WiFi'ye gercekten baglanarak baslatilan alt sistemin
// yaninda gosterilir (bkz. setupOled()).
void loraDrawCheckmark(int x, int y) {
    u8g2->drawLine(x, y + 3, x + 3, y + 6);
    u8g2->drawLine(x + 3, y + 6, x + 9, y - 3);
}

// En ilk acilista, loraDrawIntroScreen()'den (logo ekrani) ONCE bir kez
// gosterilen marka ekrani: ilk satir "SAYHA APRS", ikinci satir
// "I-GATE - DIGIPEATER" - ikisi de yatayda ortalanir.
void loraDrawBrandScreen() {
    u8g2->clearBuffer();

    u8g2->setFont(u8g2_font_7x13B_tr);
    const char* line1 = "SAYHA APRS";
    int16_t x1 = (128 - u8g2->getStrWidth(line1)) / 2;
    u8g2->drawStr(x1, 30, line1);

    u8g2->setFont(u8g2_font_6x10_tr);
    const char* line2 = "I-GATE - DIGIPEATER";
    int16_t x2 = (128 - u8g2->getStrWidth(line2)) / 2;
    u8g2->drawStr(x2, 46, line2);

    u8g2->sendBuffer();
    delay(3000);
}

// Basit elips DIS HATTI - u8g2'nin kendi drawEllipse()'ina BAGIMLI degil (bazi
// U8g2 surumlerinde/derleme ayarlarinda sorunlu/kararsiz oldugu goruldu - saha
// testinde acilis logosu tam bu cizim sirasinda resetleniyordu). Standart elips
// orta nokta (midpoint) algoritmasi, sadece guvenli drawPixel() kullanir.
void loraDrawEllipseOutline(int cx, int cy, int rx, int ry) {
    long rx2 = (long)rx * rx, ry2 = (long)ry * ry;
    long twoRx2 = 2 * rx2, twoRy2 = 2 * ry2;
    long x = 0, y = ry;
    long px = 0, py = twoRx2 * y;

    auto plot = [&](long dx, long dy) {
        u8g2->drawPixel(cx + dx, cy + dy);
        u8g2->drawPixel(cx - dx, cy + dy);
        u8g2->drawPixel(cx + dx, cy - dy);
        u8g2->drawPixel(cx - dx, cy - dy);
    };

    // Bolge 1 (egim < 1)
    long p1 = ry2 - rx2 * ry + rx2 / 4;
    while (px < py) {
        plot(x, y);
        x++; px += twoRy2;
        if (p1 < 0) {
            p1 += ry2 + px;
        } else {
            y--; py -= twoRx2;
            p1 += ry2 + px - py;
        }
    }

    // Bolge 2 (egim >= 1)
    long p2 = (long)(ry2 * (x + 0.5) * (x + 0.5) + rx2 * (y - 1) * (y - 1) - rx2 * ry2);
    while (y >= 0) {
        plot(x, y);
        y--; py -= twoRx2;
        if (p2 > 0) {
            p2 += rx2 - py;
        } else {
            x++; px += twoRy2;
            p2 += rx2 - py + px;
        }
    }
}

// Ilk acilista, metin dolu splash ekranindan (loraDrawSplashScreen()) ONCE bir
// kez gosterilen "logo" ekrani: iki alt sistemi (AFSK+LoRa) temsil eden ic ice
// gecmis iki elips (Venn diyagrami) - "ikisi birlikte/DUAL" fikrini 128x64'e
// sigacak sade bir grafikle anlatir. Metin agir splash'tan farkli, sadece
// gorsel bir marka/logo ekrani.
void loraDrawIntroScreen() {
    u8g2->clearBuffer();

    // Tam daire yerine yatay elips (rx > ry) - iki alt sistemi temsil eden
    // sekiller daha "kapsul/oval" gorunsun diye.
    int cy = 26, rx = 26, ry = 18;
    int cx1 = 46, cx2 = 82;
    loraDrawEllipseOutline(cx1, cy, rx, ry);
    loraDrawEllipseOutline(cx2, cy, rx, ry);

    // Etiketler kalin (Bold) font ile, ortadaki kesisim bolgesinden kacinip
    // kendi elipslerinin DIS kenarina yakin cizilir: AFSK sol elipsin SOL
    // kenarina, LoRa sag elipsin SAG kenarina yaslanir.
    u8g2->setFont(u8g2_font_7x13B_tr);
    int loraW = u8g2->getStrWidth("LoRa");
    u8g2->drawStr(cx1 - rx + 4, cy + 4, "AFSK");
    u8g2->drawStr(cx2 + rx - 4 - loraW, cy + 4, "LoRa");

    u8g2->setFont(u8g2_font_7x13B_tr);
    const char* title = "DUAL I-GATE";
    int16_t tx = (128 - u8g2->getStrWidth(title)) / 2;
    u8g2->drawStr(tx, 58, title);

    u8g2->sendBuffer();
    delay(3000);
}

// Acilis ekranini (baslik + AFSK/LoRa satirlari + "Baslatiliyor...") cizer.
// loraKnown=false iken LoRa satirinda henuz hicbir isaret gosterilmez (baglanti
// denemesi henuz SONUCLANMADI - bkz. asagidaki cagri sirasi notu); loraKnown=true
// oldugunda loraOk'a gore check ya da "x" gosterilir.
void loraDrawSplashScreen(bool loraKnown, bool loraOk) {
    u8g2->clearBuffer();

    u8g2->setFont(u8g2_font_7x13B_tr);
    int16_t x1 = (128 - u8g2->getStrWidth("Dual APRS I-Gate")) / 2;
    u8g2->drawStr(x1, 11, "Dual APRS I-Gate");
    u8g2->drawHLine(0, 14, 128);

    // AFSK'nin kendi APRS-IS baglantisi (espClient/isConnectedToAPRS) ana .ino'nun
    // setup()'inde, loraSetup() (ve dolayisiyla bu fonksiyon) cagrilmadan ONCE
    // tamamlanmis olur - bu yuzden AFSK check'i HER ZAMAN o anki gercek durumu
    // yansitir. LoRa'nin KENDI APRS-IS baglantisi (aprsClient) ise loraSetup()
    // icinde, bu ekran ILK cizildikten SONRA denenir (bkz. Lora_main.cpp) - bu
    // yuzden LoRa satiri icin ayri bir "loraKnown" parametresi var: ilk cagride
    // (henuz denenmemisken) hicbir isaret gosterilmez, baglanti denemesi
    // sonuclandiktan sonra loraSetup() bu fonksiyonu tekrar (loraKnown=true ile)
    // cagirip gercek sonucu gosterir.
    bool afskOk = afsk_enabled && isConnectedToAPRS && aprsVerified;
    const int16_t textX = 14, checkX = 114;

    u8g2->setFont(u8g2_font_6x10_tr);
    u8g2->drawStr(textX, 27, "AFSK I-Gate");
    if (afskOk) loraDrawCheckmark(checkX, 27);

    u8g2->drawStr(textX, 40, "LoRa APRS I-Gate");
    if (loraKnown && lora_enabled && loraOk) loraDrawCheckmark(checkX, 40);

    int16_t x4 = (128 - u8g2->getStrWidth("Baslatiliyor...")) / 2;
    u8g2->drawStr(x4, 57, "Baslatiliyor...");

    u8g2->sendBuffer();
}

// loraSetup() icinde LoRa'nin kendi APRS-IS baglanti denemesi (basarili/basarisiz,
// devre disi vb.) SONUCLANDIKTAN HEMEN SONRA cagirilir - acilis ekranini, artik
// bilinen gercek LoRa durumuyla YENIDEN cizer, sonra kisa bir sure ekranda tutar.
void loraShowSplashConnectionResult(bool loraOk) {
    if (u8g2 == nullptr || loraOledMissing) return; // OLED baslatilmamis veya takili degil
    loraDrawSplashScreen(true, loraOk);
    delay(1200);
}

// I2C veri yolu "asili" kalirsa (bir slave SDA'yi dusukte tutup orta iste donup
// kaliyorsa) sadece Wire.begin()'i tekrar cagirmak BUNU COZMEZ - Wire kutuphanesi
// pin modlarini yeniden ayarlar ama hatta zaten dusuk tutulan SDA'yi serbest
// BIRAKTIRMAZ. Standart I2C "bus recovery" yontemi: SCL'yi GPIO olarak elle 9 kez
// (bir byte'lik en uzun olasi islemi tamamlatacak kadar) tiklatmak - kilitli slave
// bu sayede yaptigi islemi bitirip SDA'yi serbest birakir, sonra bir STOP sinyali
// gonderilir. Referans: E:\...\02-LORA IGATE-TRACKER\...\display_ui.cpp
// (i2cBusRecovery()) - orada ayni board/panel ailesinde kanitlanmis cozum.
static void loraI2cBusRecovery() {
    pinMode(I2C_SDA, INPUT_PULLUP);
    pinMode(I2C_SCL, OUTPUT);
    for (int i = 0; i < 9; i++) {
        digitalWrite(I2C_SCL, HIGH);
        delayMicroseconds(5);
        digitalWrite(I2C_SCL, LOW);
        delayMicroseconds(5);
    }
    // STOP sinyali: SCL yuksekken SDA'yi dusukten yuksege cek.
    pinMode(I2C_SDA, OUTPUT);
    digitalWrite(I2C_SDA, LOW);
    delayMicroseconds(5);
    digitalWrite(I2C_SCL, HIGH);
    delayMicroseconds(5);
    digitalWrite(I2C_SDA, HIGH);
    delayMicroseconds(5);
}

// Charge Pump / DC-DC baslat - u8g2->begin()'DEN ONCE gonderilmeli. Bazi
// SH1106/SSD1306 modulleri dahili DC-DC boost donusturucuyu acik baslatmiyor;
// bu komutlar olmadan ekran I2C'de cihaz olarak GORUNUR (ACK verir, bu yuzden
// "found" tespiti BASARILI olur) ama piksel surmek icin gereken yuksek gerilimi
// uretemez - sonuc: ekran kapali kalir YA DA (bazi klonlarda charge pump kismi
// calisirken yanlis durumda kalirsa) rastgele/anlamsiz piksellerle "bozuk
// goruntu" olusur. Her iki komut da gonderilir (SSD1306 icin 0x8D+0x14, SH1106
// icin 0xAD+0x8B) - chipset hangisi olursa olsun biri is gorur, digeri sessizce
// yok sayilir. Referans: ayni cozumun kanitlandigi 02-LORA IGATE-TRACKER projesi
// (display_ui.cpp: reinitOledHardware()).
static void loraOledChargePumpInit(uint8_t addr) {
    Wire.beginTransmission(addr);
    Wire.write((uint8_t)0x00); // komut modu
    Wire.write((uint8_t)0x8D); // SSD1306 charge pump
    Wire.write((uint8_t)0x14); // ON
    Wire.endTransmission();

    Wire.beginTransmission(addr);
    Wire.write((uint8_t)0x00);
    Wire.write((uint8_t)0xAD); // SH1106 DC-DC
    Wire.write((uint8_t)0x8B); // ON
    Wire.endTransmission();
    delay(10);
}

void setupOled() {
    loraI2cBusRecovery();
    Wire.begin(I2C_SDA, I2C_SCL);
    // ONEMLI: Wire.setTimeOut() OLMADAN, bu I2C hattinda HICBIR cihaz ACK vermezse
    // (orn. OLED fiziksel olarak takili degilse - sadece SX1268 LoRa modulu bagliyken)
    // asagidaki u8g2->begin() SONSUZA KADAR bloke olurdu - loraSetup() hic bitmez,
    // setupDashboard() (ve dolayisiyla /lora web rotalari) hic kayit edilmezdi. Saha
    // testinde tam bu sekilde tespit edildi: boot logu "LoRa Aprs I-Gate Baslatiliyor..."
    // satirinda donup kaliyordu. Once kisa bir zaman asimiyla bus'ta cihaz olup olmadigini
    // tara, yoksa donanim erisimini tamamen atla.
    Wire.setTimeOut(50); // ms - varsayilan (cok uzun/sinirsiz) yerine kisa zaman asimi
    // Tarama/charge-pump asamasinda bilerek DAHA YAVAS (100kHz) - 400kHz'de bazi OLED
    // klonlari bit hatalarina maruz kalabiliyor. u8g2->begin()'den SONRA 400kHz'e
    // yukseltilir (ayni referans projedeki gibi).
    Wire.setClock(100000);

    bool found = false;
    uint8_t foundAddr = 0;
    for (uint8_t addr = 0x3C; addr <= 0x3D && !found; addr++) { // SH1106/SSD1306 tipik I2C adresleri (0x3C = 0x78 yazma adresi)
        Wire.beginTransmission(addr);
        if (Wire.endTransmission() == 0) { found = true; foundAddr = addr; }
    }
    loraOledMissing = !found;
    if (!found) {
        Serial.println(F("[OLED] I2C hatinda cihaz bulunamadi (GPIO3=SDA/GPIO2=SCL) - OLED devre disi, LoRa/dashboard normal calisacak."));
        return;
    }

    loraOledChargePumpInit(foundAddr); // bkz. yukaridaki fonksiyon yorumu - u8g2->begin()'den ONCE sart

    // Panel tipi: EEPROM'daki manuel secime (display_type, web: Ayarlar->Ekran) gore
    // U8G2 alt sinifi olusturulur - 02-LORA IGATE-TRACKER referans projesindeki gibi
    // u8g2->begin() DISINDA baska hicbir hizalama/yon ayari yapilmaz (bu kart/panel
    // ailesinde kanitlanmis sade yaklasim: otomatik tespit ve ekstra x-offset denemeleri
    // saha testinde sorunu cozmek yerine yeni sorunlar - yanlis surucu secimi, ayna
    // goruntu, beyaz sutun - uretti).
    bool useSsd1306 = (display_type == DISPLAY_OLED_096);
    if (useSsd1306) {
        u8g2 = new U8G2_SSD1306_128X64_NONAME_F_HW_I2C(U8G2_R0, /* reset=*/ U8X8_PIN_NONE, /* clock=*/ I2C_SCL, /* data=*/ I2C_SDA);
        Serial.println(F("[OLED] Panel tipi: 0.96\" (SSD1306)"));
    } else {
        u8g2 = new U8G2_SH1106_128X64_NONAME_F_HW_I2C(U8G2_R0, /* reset=*/ U8X8_PIN_NONE, /* clock=*/ I2C_SCL, /* data=*/ I2C_SDA);
        Serial.println(F("[OLED] Panel tipi: 1.3\" (SH1106)"));
    }
    Wire.setClock(400000); // charge-pump tamamlandi, normal hiza don
    u8g2->begin();
    loraDrawBrandScreen(); // "SAYHA APRS" / "I-GATE - DIGIPEATER" marka ekrani, logo ekranindan once bir kez
    loraDrawIntroScreen(); // kisa logo ekrani, metinli splash'tan once bir kez

    // LoRa henuz kendi APRS-IS baglantisini denemedi (bkz. loraShowSplashConnectionResult()
    // notu) - bu ilk cizimde LoRa satirinda hicbir isaret yok, sadece AFSK'nin (zaten
    // bilinen) gercek durumu gosterilir.
    loraDrawSplashScreen(false, false);
}

void loraDrawAprsSymbolIcon(int x, int y, char table, char code) {
    if (code < 0x21 || code > 0x80) {
        char buf[3] = { table, code, '\0' };
        u8g2->drawStr(x, y + 8, buf);
        return;
    }
    // APRS overlay kurali: table '/' = birincil tablo, '\' = ikincil (alternate)
    // tablo. table BASKA herhangi bir karakterse (orn. "W#" paketindeki 'W' gibi
    // bir rakam/harf) bu bir OVERLAY karakteridir - asil ikon HER ZAMAN ikincil
    // tablodan (Icon_TableB) cizilir, table karakteri de ikonun UZERINE kucuk bir
    // harf/rakam olarak eklenir (aprs.fi'deki overlay gosterimiyle ayni mantik).
    bool isOverlay = (table != '/' && table != '\\');
    uint8_t idx = code - 0x21;
    const uint8_t* bmp = (table == '\\' || isOverlay) ? Icon_TableB[idx] : Icon_TableA[idx];
    for (uint8_t c = 0; c < 16; c++) {
        uint8_t top = bmp[c];
        uint8_t bot = bmp[16 + c];
        for (uint8_t r = 0; r < 8; r++) {
            if (top & (1 << r)) u8g2->drawPixel(x + c, y + r);
        }
        for (uint8_t r = 0; r < 8; r++) {
            if (bot & (1 << r)) u8g2->drawPixel(x + c, y + 8 + r);
        }
    }

    if (isOverlay) {
        // Overlay karakteri ikonun TAM ORTASINA, YUVARLAK (dairesel) bir rozetin
        // icine cizilir - web arayuzundeki cpovl rozetiyle (border-radius:50%) AYNI
        // gorsel dil: once arkasi temizlenmis (setDrawColor(0)) dolu bir daire, sonra
        // ince bir cerceve (drawCircle), en ustte de harf.
        u8g2->setFont(u8g2_font_4x6_tr);
        int cx = x + 8, cy = y + 8, rad = 5;
        u8g2->setDrawColor(0);
        u8g2->drawDisc(cx, cy, rad);
        u8g2->setDrawColor(1);
        u8g2->drawCircle(cx, cy, rad);
        char buf[2] = { table, '\0' };
        int lw = u8g2->getStrWidth(buf);
        u8g2->drawStr(cx - lw / 2, cy + 3, buf);
        u8g2->setFont(u8g2_font_6x10_tr); // cagiranin varsayilan fontuna geri don
    }
}

// LoRa istasyonuna ozel marka ikonu: 16x16 elmas (diamond) cercevesi, ortasinda
// bir harf. Ekran monokrom (SH1106) oldugu icin renk (kirmizi) gosterilemez -
// bunun yerine dolu/kalin bir elmas cizilir, aprs.fi gibi renkli haritalarda
// zaten aprs_symbol/aprs_table EEPROM ayarindan (bkz. /lora/config/istasyon)
// istenen renkli sembol secilebilir; bu sadece YEREL ekrandaki gorunum.
void loraDrawDiamondIcon(int x, int y, char letter) {
    int cx = x + 8, cy = y + 8, r = 8;
    // Kalin gorunmesi icin ic ice birkac elmas cizgisi (basit "dolgu" efekti)
    for (int i = 0; i < 2; i++) {
        int rr = r - i;
        u8g2->drawLine(cx, cy - rr, cx + rr, cy);
        u8g2->drawLine(cx + rr, cy, cx, cy + rr);
        u8g2->drawLine(cx, cy + rr, cx - rr, cy);
        u8g2->drawLine(cx - rr, cy, cx, cy - rr);
    }
    u8g2->setFont(u8g2_font_5x7_tr);
    char buf[2] = { letter, '\0' };
    int lw = u8g2->getStrWidth(buf);
    u8g2->setDrawColor(0); // harf, elmasin ustunde negatif (zemin rengi) gorunsun diye once alani temizle
    u8g2->drawBox(cx - lw / 2 - 1, cy - 4, lw + 2, 8);
    u8g2->setDrawColor(1);
    u8g2->drawStr(cx - lw / 2, cy + 3, buf);
    u8g2->setFont(u8g2_font_6x10_tr);
}

void loraDrawOledPageDots() {
    for (uint8_t i = 0; i < OLED_PAGE_COUNT; i++) {
        int x = 128 - (OLED_PAGE_COUNT - i) * 8;
        if (i == loraOledPage) u8g2->drawDisc(x, 59, 2);
        else u8g2->drawCircle(x, 59, 2);
    }
}

void loraDrawOledHeader(const char* title) {
    u8g2->setFont(u8g2_font_7x13B_tr);
    u8g2->drawStr(0, 12, title);
    u8g2->drawHLine(0, 15, 128);
    u8g2->setFont(u8g2_font_6x10_tr);
}

void loraDrawOledPageStatus() {
    char call[EEPROM_LEN_CALLSIGN + 1] = {0};
    loraEepromReadStringSafe(EEPROM_ADDR_CALLSIGN, call, EEPROM_LEN_CALLSIGN);
    String callStr = String(call);
    callStr.trim();
    if (callStr.length() == 0) callStr = "NOCALL";
    
    loraDrawOledHeader(callStr.c_str());
    // LoRa istasyonunun OLED'deki marka ikonu: ortasinda "L" olan elmas (bkz.
    // loraDrawDiamondIcon()) - EEPROM'daki aprs_table/aprs_symbol (gercek APRS
    // paketinde/aprs.fi'de kullanilan sembol) burada ARTIK gosterilmiyor, sadece
    // yerel ekranda LoRa'yi AFSK'tan gorsel olarak ayirt etmek icin kullanilir.
    loraDrawDiamondIcon(110, 0, 'L');

    bool wok = (WiFi.status() == WL_CONNECTED);
    String l1 = wok ? ("WiFi: " + String(WiFi.RSSI()) + "dB") : "WiFi: YOK";
    u8g2->drawStr(0, 28, l1.c_str());

    // aprsClient.connected() sadece TCP soketinin acik oldugunu gosterir - sunucunun
    // login'i GERCEKTEN dogruladigini (loraAprsVerified) de ayirt ederek AFSK'nin
    // kendi APRS-IS durum gosteriminde (bkz. asagidaki drawOledPageAfskStatus) oldugu
    // gibi "bilinmiyor/yaniltici Bagli" durumunu ortadan kaldiriyoruz.
    String isStr = !aprsClient.connected() ? "KOPUK" : (loraAprsVerified ? "BAGLI" : "BAGLI (DOGRULANMADI)");
    String l2 = "APRS-IS: " + isStr;
    u8g2->drawStr(0, 40, l2.c_str());

    uint8_t op = readOpMode();
    String l3 = (op == 0 ? "Mod: I-Gate" : (op == 1 ? "Mod: Digi" : (op == 3 ? "Mod: IG(AFSK)" : "Mod: I-Gate+Digi")));
    u8g2->drawStr(0, 52, l3.c_str());
}

void loraDrawOledPageCounters() {
    loraDrawOledHeader("Sayaclar");
    u8g2->drawStr(0, 28, ("RX: " + String(loraRxCount) + "  TX: " + String(loraTxCount)).c_str());
    u8g2->drawStr(0, 40, ("DG: " + String(loraDigipeatCount) + "  IS: " + String(aprsIsCount)).c_str());
    u8g2->drawStr(0, 52, ("Uptime: " + loraGetUptimeString()).c_str());
}

// ---- PAYLASILAN AFSK SAYFALARI (tek fiziksel OLED, iki alt sistem ortak kullanir) ----
void loraDrawOledPageAfskStatus() {
    loraDrawOledHeader(aprs_callsign.c_str());
    // Cagri isaretinin sag tarafina APRS Digipeater sembolu ("/#" - alti koseli
    // yildiz icinde "D") - AFSK'nin kendi (kapali) drawOledPageStatus()'undaki
    // ayni ikonla birebir ayni (bkz. Afsk_display_ui.cpp).
    loraDrawAprsSymbolIcon(110, 0, '/', '#');
    bool wok = (WiFi.status() == WL_CONNECTED);
    u8g2->drawStr(0, 28, (wok ? ("WiFi: " + String(WiFi.RSSI()) + "dB") : "WiFi: YOK").c_str());
    String isStr = (op_mode == 1) ? "Pasif (Digi Mod)"
                 : (!isConnectedToAPRS) ? "Kopuk"
                 : (aprsVerified ? "Bagli" : "Bagli (Dogrulanmadi)");
    u8g2->drawStr(0, 40, ("APRS-IS: " + isStr).c_str());
    String modeStr = (op_mode == 0 ? "Mod: I-Gate" : (op_mode == 1 ? "Mod: Digi" : "Mod: I-Gate+Digi"));
    u8g2->drawStr(0, 52, modeStr.c_str());
}

void loraDrawOledPageAfskCounters() {
    loraDrawOledHeader("AFSK Sayaclar");
    u8g2->drawStr(0, 28, ("RX: " + String(rxCount)).c_str());
    u8g2->drawStr(0, 40, ("TX: " + String(txCount)).c_str());
    u8g2->drawStr(0, 52, ("CRC Hata: " + String(crcErrorCount)).c_str());
}

// AFSK'nin canli sinyal seviyesini (web dashboard'daki "Canli Sinyal Seviyesi (Telsiz
// Ses Ayari)" karti ile AYNI olcum, bkz. .ino signalPeakLevel) 0-100 araliginda, 10'luk
// adimlarla (0,10,20...100) yuvarlanmis bir ilerleme cubugu (progress bar) olarak cizer.
// Hem normal rotasyon sayfasinda ("Sinyal Seviyesi") HEM de web'den tetiklenen PEAK Ayar
// overlay'inde ("SPK PEAK Ayar", bkz. triggerPeakAdjustOverlay) AYNI cizim kullanilir -
// sadece baslik farklidir. 10 adimlik gorsel bolme, kucuk OLED'de tam yuzdeyi okumaya
// calismak yerine kaba/hizli bir "ne kadar dolu" gorsel referansi vermek icin yeterlidir.
void loraDrawOledPageSignalLevel(const char* title) {
    loraDrawOledHeader(title);

    uint8_t lvl = signalPeakLevel; // 0-128, merkezden sapma
    int pct = (int)((lvl * 100L) / 128);
    if (pct > 100) pct = 100;
    int steppedPct = ((pct + 5) / 10) * 10; // en yakin 10'a yuvarla
    if (steppedPct > 100) steppedPct = 100;

    String pctStr = "Sinyal: %" + String(steppedPct);
    u8g2->drawStr(0, 30, pctStr.c_str());

    // Cubuk cercevesi: x=0..127, 10 esit dilime bolunmus (her dilim ~12.7px)
    const int barX = 0, barY = 40, barW = 128, barH = 14;
    u8g2->drawFrame(barX, barY, barW, barH);
    int fillW = (barW - 2) * steppedPct / 100;
    if (fillW > 0) u8g2->drawBox(barX + 1, barY + 1, fillW, barH - 2);
    // 10 dilimi ayiran kisa centikler - cubugun ALTINDA (ICINDE degil, aksi halde dolgu
    // ile AYNI renkte oldugundan dolu kisimda gorunmez olurdu) cizilir.
    for (uint8_t i = 1; i < 10; i++) {
        int tx = barX + (barW * i) / 10;
        u8g2->drawVLine(tx, barY + barH, 3);
    }
}

void loraDrawOledPageLastPacket() {
    if (lastOledPacketSource.length() > 0) {
        loraDrawOledHeader(("Son Paket: " + lastOledPacketSource).c_str());
    } else {
        loraDrawOledHeader("Son Paket");
    }
    if (lastOledPacketStr.length() == 0) {
        u8g2->drawStr(0, 35, "Henuz paket yok");
    } else {
        drawWrappedText(0, 28, lastOledPacketStr);
    }
}

void loraDrawOledPageStaticIp() {
    loraDrawOledHeader("Static IP");
    u8g2->setFont(u8g2_font_5x7_tr); // 5 satirin 64px'e sigmasi icin daha kucuk font
    String ipDisp = (static_ip.length() > 0) ? static_ip : "DHCP (Otomatik)";
    u8g2->drawStr(0, 24, ("IP:  " + ipDisp).c_str());
    u8g2->drawStr(0, 33, ("GW:  " + (static_gw.length() > 0 ? static_gw : String("-"))).c_str());
    u8g2->drawStr(0, 42, ("SN:  " + static_sn).c_str());
    u8g2->drawStr(0, 51, ("DNS: " + static_dns).c_str());
    String activeIp = (WiFi.status() == WL_CONNECTED) ? WiFi.localIP().toString() : String("Bagli degil");
    u8g2->drawStr(0, 60, ("Aktif: " + activeIp).c_str());
    u8g2->setFont(u8g2_font_6x10_tr);
}

void loraDrawOledPageCompass() {
    // Find the most recent packet with position data
    int foundIdx = -1;
    ParsedAPRS foundP;
    
    for (uint8_t i = 0; i < lora_rx_history_count; i++) {
        uint8_t idx = (lora_rx_history_index + LORA_HISTORY_SIZE - 1 - i) % LORA_HISTORY_SIZE;
        String rawPacket = String(lora_rx_history[idx].data);
        if (rawPacket.length() > 0) {
            ParsedAPRS p = parseAPRS(rawPacket);
            if (p.pos.valid) {
                foundIdx = idx;
                foundP = p;
                break;
            }
        }
    }

    if (foundIdx < 0) {
        loraDrawOledHeader("Pusula");
        u8g2->drawStr(0, 35, "Konum verisi yok");
        return;
    }

    float ownLat = getEepromCoord(EEPROM_ADDR_LATI, EEPROM_LEN_LATI, false);
    float ownLon = getEepromCoord(EEPROM_ADDR_LONG, EEPROM_LEN_LONG, true);
    
    if (ownLat == 0.0 || ownLon == 0.0) {
        loraDrawOledHeader("Pusula");
        u8g2->drawStr(0, 35, "Kendi konumumuz yok");
        return;
    }

    loraDrawOledHeader(foundP.header.from.c_str());
    loraDrawAprsSymbolIcon(112, 1, foundP.pos.symbolTable, foundP.pos.symbol);

    float dist = loraAprsDistanceKm(ownLat, ownLon, foundP.pos.lat, foundP.pos.lon);
    float brng = loraAprsBearingDeg(ownLat, ownLon, foundP.pos.lat, foundP.pos.lon);

    // 128x64 ekrana sigacak kompakt pusula (AFSK tarafinin drawOledPageCompass() ile
    // ayni tasarim/olcek - bkz. Afsk_display_ui.cpp): sol tarafta kucuk daire, sagda mesaj.
    int cx = 20, cy = 40, r = 18;
    u8g2->drawCircle(cx, cy, r);
    u8g2->drawStr(cx - 3, 22, "N");

    for (int a = 0; a < 360; a += 90) {
        double tRad = a * PI / 180.0;
        double sx = sin(tRad), sy = -cos(tRad);
        int ox = cx + (int)(r * sx), oy = cy + (int)(r * sy);
        int ix = cx + (int)((r - 4) * sx), iy = cy + (int)((r - 4) * sy);
        u8g2->drawLine(ox, oy, ix, iy);
    }

    double rad = brng * PI / 180.0;
    int ex = cx + (int)(r * sin(rad));
    int ey = cy - (int)(r * cos(rad));

    double perpX = cos(rad), perpY = sin(rad);
    int baseW = 4;
    int bx1 = cx + (int)(perpX * baseW);
    int by1 = cy + (int)(perpY * baseW);
    int bx2 = cx - (int)(perpX * baseW);
    int by2 = cy - (int)(perpY * baseW);

    u8g2->drawTriangle(bx1, by1, bx2, by2, ex, ey);
    u8g2->drawDisc(cx, cy, 2);

    char distBuf[16];
    if (dist < 10) snprintf(distBuf, sizeof(distBuf), "%.1f km", dist);
    else snprintf(distBuf, sizeof(distBuf), "%.0f km", dist);
    u8g2->setFont(u8g2_font_5x7_tr);
    u8g2->drawStr(cx - (int)(strlen(distBuf) * 5) / 2, 63, distBuf);
    u8g2->setFont(u8g2_font_6x10_tr);

    String cmt = foundP.pos.comment;
    int x2 = 44;
    for (uint8_t line = 0; line < 4 && cmt.length() > 0; line++) {
        size_t segLen = (cmt.length() < 12) ? cmt.length() : 12;
        String seg = cmt.substring(0, segLen);
        u8g2->drawStr(x2, 28 + line * 11, seg.c_str());
        cmt = cmt.substring(segLen);
    }
}

// Firmware (OTA) yukleme ekrani: hem buradan (ota_in_progress izleyerek) hem de
// DOGRUDAN Lora_web_dashboard.cpp: handleFirmwareUpload()'dan UPLOAD_FILE_START'ta
// cagrilir. Dogrudan cagri gerekli - cunku WebServer'in multipart upload isleyicisi
// handleClient() icinde BLOKE eder; yukleme bitene kadar ana loraTask dongusu (ve
// dolayisiyla updateOledDashboard()'un periyodik cagrisi) calismaz. Bu fonksiyon
// olmadan upload bitene kadar OLED'de HICBIR degisiklik gorunmezdi.
void loraShowOtaUploadingScreen() {
    if (u8g2 == nullptr || loraOledMissing) return; // OLED baslatilmamis veya takili degil
    if (inaframe) return; // I2C mesguliyeti AFSK bit senkronunu bozmasin
    u8g2->clearBuffer();
    u8g2->setFont(u8g2_font_7x13B_tr);
    const char *title = "Yazilim Yukleniyor";
    int16_t tx = (128 - u8g2->getStrWidth(title)) / 2;
    if (tx < 0) tx = 0;
    u8g2->drawStr(tx, 28, title);
    u8g2->setFont(u8g2_font_6x10_tr);
    const char *sub = "Lutfen bekleyin...";
    int16_t sx = (128 - u8g2->getStrWidth(sub)) / 2;
    if (sx < 0) sx = 0;
    u8g2->drawStr(sx, 44, sub);
    u8g2->sendBuffer();
}

void updateOledDashboard() {
    if (u8g2 == nullptr || loraOledMissing) return; // OLED baslatilmamis veya takili degil

    // --- FIRMWARE (OTA) YUKLEME OVERRIDE --- (bkz. Lora_web_dashboard.cpp: handleFirmwareUpload()
    // ota_in_progress'i set eder). Yukleme bitene/hata verene kadar TUM diger sayfalarin
    // (deprem alarmi dahil) ONUNE gecer. Bu SADECE goruntuyu durdurur; APRS alma/kayit/digipeat
    // islemleri (loraTask/networkTask) bu sirada normal devam eder - Lora_main.cpp'deki
    // ota_in_progress kontrolleri sadece agir/RF gonderim islerini atlar, paket ALMA ve kayit
    // etkilenmez. (Pratikte upload sirasinda bu dongu zaten BLOKE olur - bkz.
    // loraShowOtaUploadingScreen() yorumu - ama yield eden kisa aralarda yine de dogru ekrani
    // gostermeye devam etsin diye burada da kontrol ediliyor.)
    if (ota_in_progress) {
        loraShowOtaUploadingScreen();
        return; // Normal sayfa rotasyonunu/overlay'leri atla
    }

    // --- DEPREM ALARMI OVERRIDE --- (30 saniye boyunca, yanip sonerek, tum sayfalarin onunde)
    if (eq_alarm_time > 0 && millis() - eq_alarm_time < 30000) {
        if (!inaframe) { // I2C mesguliyeti AFSK bit senkronunu bozmasin
            u8g2->clearBuffer();
            if ((millis() / 500) % 2 == 0) { // Yari saniyede bir yanip sonme
                u8g2->setFont(u8g2_font_7x13B_tr);
                u8g2->drawStr(10, 20, "! DEPREM !");
                u8g2->setFont(u8g2_font_6x10_tr);
                u8g2->drawStr(5, 40, eq_alarm_text.c_str());
                u8g2->drawStr(10, 60, "ACIL DURUM ALARMI");
            }
            u8g2->sendBuffer();
        }
        return; // Normal sayfa rotasyonunu/paket-flash ekranini atla
    }

    // --- PEAK AYAR OVERLAY --- (web'den tetiklenir, 60sn - bkz. triggerPeakAdjustOverlay).
    // Paket-flash overlay'inin (packetDisplayUntil) BILE ONUNE gecer: ayar sirasinda gelen
    // RF paketleri ekrani "Son Paket" goruntusune kaydirip canli izlemeyi bolmesin diye.
    if (millis() < peakAdjustUntil) {
        u8g2->clearBuffer();
        loraDrawOledPageSignalLevel("SPK PEAK Ayar");
        u8g2->sendBuffer();
        return;
    }

    if (millis() < packetDisplayUntil) return;

    if (millis() - lastOledPageChange >= OLED_PAGE_MS) {
        loraOledPage = (loraOledPage + 1) % OLED_PAGE_COUNT;
        lastOledPageChange = millis();
    }

    u8g2->clearBuffer();

    switch (loraOledPage) {
        case 0: loraDrawOledPageStatus(); break;
        case 1: loraDrawOledPageCounters(); break;
        case 2: loraDrawOledPageLastPacket(); break;
        case 3: loraDrawOledPageCompass(); break;
        case 4: loraDrawOledPageStaticIp(); break;
        case 5: loraDrawOledPageAfskStatus(); break;
        case 6: loraDrawOledPageAfskCounters(); break;
        case 7: loraDrawOledPageSignalLevel("Sinyal Seviyesi"); break;
    }

    loraDrawOledPageDots();
    u8g2->sendBuffer();
}

// LoRa veya AFSK'tan bir paket alindiginda cagirilir: paylasilan OLED'de kisa sureli
// bir bildirim ekrani gosterir ("LoRa PAKET ALINDI" / "AFSK PAKET ALINDI" + paket icerigi)
// ve rotasyondaki "Son Paket" sayfasinin (lastOledPacketStr) da guncel kalmasini saglar.
// SADECE Core0 (loraTask) baglaminda cagrilmalidir - u8g2/I2C erisimi Core1 (AFSK modemTask,
// gercek-zamanli ses decode) ile asla paylasilmamali (bkz. globals.cpp'deki afskRxDisplayPending
// koprusu, tam bu yuzden var).
void triggerRxPacketFlash(const char* modeLabel, const String& packetStr) {
    lastOledPacketStr = packetStr;
    lastOledPacketSource = modeLabel;

    if (u8g2 == nullptr || loraOledMissing) return; // OLED baslatilmamis veya takili degil
    u8g2->clearBuffer();
    u8g2->setFont(u8g2_font_6x10_tr);

    String title = String(modeLabel) + " PAKET ALINDI";
    int x = (128 - u8g2->getStrWidth(title.c_str())) / 2;
    if (x < 0) x = 0;
    u8g2->drawStr(x, 10, title.c_str());
    u8g2->drawHLine(0, 12, 128);

    drawWrappedText(0, 24, packetStr); // kendi fontunu (6x12) ayarlar, kalan ~40px'e sigan kadari

    u8g2->sendBuffer();

    packetDisplayUntil = millis() + 2000; // 2sn boyunca normal sayfa rotasyonu bu ekranin ustune yazmaz
}

void drawSentMessageOled(const String& sender, const String& recipient, const String& msg) {
    if (u8g2 == nullptr || loraOledMissing) return; // OLED baslatilmamis veya takili degil
    u8g2->clearBuffer();
    u8g2->setFont(u8g2_font_6x10_tr);

    int x = (128 - u8g2->getStrWidth("MESAJ ILETILDI")) / 2;
    u8g2->drawStr(x, 10, "MESAJ ILETILDI");
    u8g2->drawHLine(0, 12, 128);

    u8g2->setCursor(0, 24);
    u8g2->print("G: "); u8g2->print(sender);

    u8g2->setCursor(0, 36);
    u8g2->print("A: "); u8g2->print(recipient);

    drawWrappedText(0, 48, msg); // kalan ~16px'e (48-64) sigan kadari

    u8g2->sendBuffer();

    packetDisplayUntil = millis() + 5000;
}
