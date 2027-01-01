#include "web_dashboard.h"
#include "eeprom_mutex.h"
#include <LittleFS.h>

WebServer server(80);

// DAR (narrow) extern: LoRa/AFSK paylasilan fiziksel OLED'e "Paket Alma PEAK Ayar"
// kartina tiklandi bildirimi koprusu - afskRxDisplayPending ile AYNI gerekceyle
// (bkz. afsk_modem.cpp'deki ayni desen notu) Lora_globals.h TAMAMEN include edilmiyor,
// sadece bu sembolun gercek tanimina (globals.cpp) linker seviyesinde baglanan dar
// bildirim kullaniliyor.
extern std::atomic<bool> afskPeakAdjustRequested;

// DAR (narrow) extern: web'den bir "yeniden baslat" komutu geldiginde ESP.restart()'tan
// ONCE true yapilir, loraTask bunu gorup paylasilan OLED'de "Yeniden Baslatiliyor..."
// yazisini gosterir - afskPeakAdjustRequested ile AYNI gerekceyle dar bildirim kullanilir.
extern std::atomic<bool> rebootDisplayRequested;

// ============================================================
// WEB ARAYUZU KIMLIK DOGRULAMASI (HTTP Basic Auth)
// ============================================================
// Eskiden web arayuzunde HIC auth yoktu: AP'ye veya ev WiFi agina baglanan HERKES
// callsign/APRS-IS sifresi gibi ayarlari degistirebilir, OTA ile keyfi firmware
// yukleyebilirdi. Ayri bir "web sifresi" alani/ayar sayfasi eklemeye gerek kalmadan,
// zaten var olan "AP WiFi Sifresi" (ap_pass) kullanici adi "admin" ile yeniden
// kullanilir. ap_pass 8 karakterden kisaysa (WiFi.softAP() zaten boyle bir sifreyi
// reddeder, gecersiz/varsayilan durum sayilir) cihazin kilitlenmesini onlemek icin
// auth devre disi birakilir.
static bool checkWebAuth() {
    if (ap_pass.length() < 8) return true;
    if (!server.authenticate("admin", ap_pass.c_str())) {
        server.requestAuthentication();
        return false;
    }
    return true;
}

// Upload (multipart) callback'lerinde server.requestAuthentication() guvenilir calismaz
// (yanit govdesi akis ortasinda gonderilemez) - bu yuzden sessizce (401 gondermeden)
// sadece true/false donen bir varyant kullanilir, bkz. /api/icon_upload.
static bool checkWebAuthSilent() {
    if (ap_pass.length() < 8) return true;
    return server.authenticate("admin", ap_pass.c_str());
}

// /api/icon_upload icin paylasilan durum: upload (parca parca) callback'i ile tamamlanma
// callback'i ARASINDA bilgi tasimak icin (ikisi de ayri lambda, state paylasmaz).
static bool iconUploadError = false;
static bool iconAltUploadError = false; // Alternatif tablo ('\') sprite yuklemesi icin - bkz. /api/icon_alt_upload

// ============================================================
// WEB HELPER FUNCTIONS
// ============================================================
String commonCSS() {
    return "<link href='https://fonts.googleapis.com/css2?family=Inter:wght@400;500;600;700&display=swap' rel='stylesheet'>"
           "<style>"
           "*{box-sizing:border-box;margin:0;padding:0}"
           "body{font-family:Inter,sans-serif;background:linear-gradient(135deg,#f8fafc 0%,#f1f5f9 100%);color:#1e293b;min-height:100vh}"
           "nav{background:rgba(255,255,255,0.85);backdrop-filter:blur(12px);-webkit-backdrop-filter:blur(12px);border-bottom:2px solid #cbd5e1;padding:0 20px;display:flex;align-items:center;justify-content:space-between;height:56px;position:sticky;top:0;z-index:100}"
           ".brand{font-size:17px;font-weight:700;color:#2563eb;text-decoration:none;display:flex;align-items:center;gap:6px}"
           ".nl{display:flex;gap:4px}"
           ".nl a{color:#64748b;text-decoration:none;padding:7px 11px;border-radius:6px;font-size:15px;font-weight:500;transition:all .2s}"
           ".nl a:hover,.nl a.on{background:#eff6ff;color:#2563eb}"
           ".w{max-width:800px;margin:0 auto;padding:24px 16px}"
           "h1{font-size:22px;font-weight:700;color:#0f172a;margin-bottom:20px}"
           ".g4{display:grid;grid-template-columns:repeat(auto-fit,minmax(160px,1fr));gap:12px;margin-bottom:16px}"
           ".card{background:#ffffff;border:2px solid #94a3b8;border-radius:12px;padding:18px;box-shadow:0 4px 6px -1px rgba(0,0,0,0.05),0 2px 4px -1px rgba(0,0,0,0.03);transition:transform .2s,box-shadow .2s}"
           ".card:hover{transform:translateY(-1px);box-shadow:0 6px 10px -1px rgba(0,0,0,0.06),0 3px 6px -1px rgba(0,0,0,0.04)}"
           ".sv{font-size:32px;font-weight:700;color:#2563eb;text-align:center}"
           ".sl{font-size:12px;color:#64748b;text-align:center;margin-top:4px;text-transform:uppercase;letter-spacing:.5px;font-weight:600}"
           ".ir{display:flex;justify-content:space-between;align-items:center;padding:10px 0;border-bottom:1px solid #f1f5f9}"
           ".ir:last-child{border-bottom:none}"
           ".ik{font-size:15px;color:#64748b;font-weight:500}"
           ".iv{font-size:15px;color:#0f172a;font-weight:600}"
           ".badge{display:inline-flex;align-items:center;padding:3px 10px;border-radius:20px;font-size:13.5px;font-weight:600}"
           ".ok{background:#d1fae5;color:#065f46}"
           ".er{background:#fee2e2;color:#991b1b}"
           ".wn{background:#fef3c7;color:#92400e}"
           "fieldset{border:2px solid #94a3b8;border-radius:10px;padding:16px;margin-bottom:14px}"
           "legend{color:#64748b;font-size:13px;font-weight:700;text-transform:uppercase;letter-spacing:.8px;padding:0 8px}"
           "label{display:block;font-size:15px;color:#64748b;margin-bottom:4px;font-weight:500}"
           "input[type=text],input[type=password],input[type=number],select{width:100%;padding:9px 12px;background:#ffffff;border:2px solid #94a3b8;border-radius:8px;color:#0f172a;font-size:16px;margin-bottom:12px;transition:all .2s}"
           ".frow{display:flex;align-items:center;gap:12px;margin-bottom:12px}"
           ".frow label{flex:0 0 190px;margin-bottom:0}"
           ".frow input[type=text],.frow input[type=password],.frow input[type=number],.frow select{flex:1;margin-bottom:0;min-width:0}"
           "@media (max-width:520px){.frow{flex-direction:column;align-items:stretch;gap:4px}.frow label{flex:none}}"
           "input:focus,select:focus{outline:none;border-color:#2563eb;box-shadow:0 0 0 3px rgba(37,99,235,0.15)}"
           ".btn{width:100%;padding:11px;border:none;border-radius:8px;font-size:16px;font-weight:600;cursor:pointer;margin-bottom:8px;transition:all .2s}"
           ".blue{background:#2563eb;color:#fff;box-shadow:0 2px 4px rgba(37,99,235,0.2)}"
           ".blue:hover{background:#1d4ed8;box-shadow:0 4px 6px rgba(37,99,235,0.3)}"
           ".red2{background:#dc2626;color:#fff;box-shadow:0 2px 4px rgba(220,38,38,0.2)}"
           ".red2:hover{background:#b91c1c;box-shadow:0 4px 6px rgba(220,38,38,0.3)}"
           ".uz{border:2px dashed #94a3b8;border-radius:12px;padding:36px 20px;text-align:center;cursor:pointer;transition:all .2s;margin-bottom:14px}"
           ".uz:hover{border-color:#2563eb;background:#f8fafc}"
           ".uz p{color:#64748b;font-size:16px}"
           ".fn{color:#2563eb;font-size:15px;font-weight:600;margin-top:8px;min-height:20px}"
           ".pw{background:#e2e8f0;border-radius:6px;overflow:hidden;height:8px;margin-top:14px;display:none}"
           "#pb{height:8px;width:0;background:linear-gradient(90deg,#3b82f6,#2563eb);border-radius:6px;transition:width .3s}"
           ".msg{text-align:center;padding:30px 20px}"
           ".msg .ic{font-size:52px}"
           ".msg h2{margin:10px 0 6px;font-size:22px;color:#0f172a}"
           ".msg p{color:#64748b;font-size:16px}"
           "</style>";
}

// HTML ozniteligi (attribute) icine gomulecek metinleri guvenli hale getirir (XSS / bozuk HTML onlemi)
String htmlAttrEscape(String s) {
    s.replace("&", "&amp;");
    s.replace("\"", "&quot;");
    s.replace("'", "&#39;");
    s.replace("<", "&lt;");
    s.replace(">", "&gt;");
    return s;
}

// JavaScript tek-tirnakli string literaline gomulecek metinleri guvenli hale getirir
String jsStrEscape(String s) {
    s.replace("\\", "\\\\");
    s.replace("'", "\\'");
    s.replace("\n", " ");
    return s;
}

String navBar(String active) {
    String h = "<nav><a class='brand' href='/'>&#128225; SAYHA Dual Aprs I-Gate</a><div class='nl'>";
    h += "<a href='/'"; if(active=="dash") h += " class='on'"; h += ">Dashboard</a>";
    h += "<a href='/bulletin'"; if(active=="bln") h += " class='on'"; h += ">Bulten</a>";
    h += "<a href='/config'"; if(active=="cfg") h += " class='on'"; h += ">Ayarlar</a>";
    h += "<a href='/lora/update'>Firmware</a>";
    h += "<a href='/reboot' onclick='return confirm(\"Yeniden basla?\")' style='color:#dc2626'>Reboot</a>";
    h += "<a href='/lora'>&#128225; LoRa Dashboard</a>";
    h += "</div></nav>";
    return h;
}

// Ayarlar sayfasindaki sekmeler (Ag / Istasyon / Ekran / Kara Liste / Sistem)
String configSubNav(String active) {
    String h = "<div style='display:flex;gap:6px;flex-wrap:wrap;margin-bottom:16px'>";
    auto tab = [&](String slug, String label) {
        String cls = (active == slug) ? "background:#2563eb;color:#fff" : "background:#ffffff;color:#334155;border:2px solid #94a3b8";
        h += "<a href='/config/" + slug + "' style='padding:8px 14px;border-radius:8px;text-decoration:none;font-size:14px;font-weight:600;" + cls + "'>" + label + "</a>";
    };
    tab("network", "&#127760; Ag");
    tab("station", "&#128225; Istasyon");
    tab("aprsis", "&#128246; APRS-IS");
    tab("display", "&#128421; Ekran");
    tab("rf", "&#128266; RF/AGC");
    tab("blacklist", "&#128683; Kara Liste");
    tab("system", "&#9881; Sistem");
    h += "</div>";
    return h;
}

void setupWeb() {

    // ---- PUSULA IKONLARI (statik dosya sunumu) ----
    // data/icons/*.png (32x32, LittleFS'e onceden yuklenmis - bkz. .ino LittleFS.begin() notu).
    // Auth gerektirmez (statik gorsel, hassas veri degil) - checkWebAuth() ile korunan
    // diger rotalardan farkli olarak dogrudan serveStatic kullanilir.
    server.serveStatic("/icons/", LittleFS, "/icons/");

    // ---- DASHBOARD ----
    server.on("/", HTTP_GET, []() {
        if (!checkWebAuth()) return;
        bool wok = (WiFi.status() == WL_CONNECTED);
        uint32_t totalRxCrc = rxCount + crcErrorCount;
        // ONEMLI: Bu iki yuzde AYNI payda (totalRxCrc = rx+crc) uzerinden hesaplanmali, aksi
        // halde toplamda %100 etmeyip web arayuzunde tutarsiz gorunuyorlar (eskiden crcOfRxPct
        // sadece rxCount'a bolunuyordu - orn. rx=100,crc=50 iken Basari=%66.7 + CRC Orani=%50
        // = %116.7 gibi anlamsiz bir toplam veriyordu). Simdi ikisi de totalRxCrc'ye bolunuyor,
        // boylece rxSuccessPct + crcOfRxPct HER ZAMAN %100 eder.
        float crcOfRxPct = (totalRxCrc > 0) ? ((float)crcErrorCount / (float)totalRxCrc * 100.0f) : 0.0f;
        float rxSuccessPct = (totalRxCrc > 0) ? ((float)rxCount / (float)totalRxCrc * 100.0f) : 100.0f;
        // RX paket orani (dakika basina): calisma suresi 1 dk'dan kisaysa (yeni acilmis
        // cihaz) 1 dk'ya sabitlenir, aksi halde ilk dakikalarda anlamsiz sekilde yuksek
        // (orn. "60 pk/dk") bir oran gosterilir.
        uint32_t upMinutes = millis() / 60000;
        if (upMinutes < 1) upMinutes = 1;
        float rxRatePerMin = (float)rxCount / (float)upMinutes;
        // Hata Ayiklama (Debug) kartlari sadece gelistiricinin kendi istasyonunda
        // gorunsun istendi: EEPROM'daki cagri isareti "TA5LVC-12" gibi tire+SSID ile
        // kayitli oldugundan, tire'den ONCEKI kisim ("TA5LVC") buyuk/kucuk harf
        // duyarsiz karsilastirilir. Eslesme yoksa Test Modu ve Bos Heap DISINDAKI
        // tum debug kartlari gizlenir (kullaniciya gosterilmez).
        String callsignBase = aprs_callsign;
        int dashIdx = callsignBase.indexOf('-');
        if (dashIdx != -1) callsignBase = callsignBase.substring(0, dashIdx);
        callsignBase.trim();
        callsignBase.toUpperCase();
        bool showDebugCards = (callsignBase == "TA5LVC");
        String dbgCardStyle = showDebugCards ? "" : "display:none;";
        String html = "<!DOCTYPE html><html lang='tr'><head><meta charset='UTF-8'>"
                      "<meta name='viewport' content='width=device-width,initial-scale=1'>"
                      "<title>Dashboard</title>" + commonCSS() + "</head><body>" + navBar("dash") +
                      "<div class='w'><h1>&#128268; Dashboard</h1>"
                      "<div class='g4'>"
                      "<div class='card'><div class='sv' id='srx'>" + String(rxCount) + "</div><div class='sl'>RX Paket</div><div style='font-size:11.5px;color:#059669;margin-top:4px;font-weight:600' id='srxsub'>Basari: %" + String(rxSuccessPct, 1) + "</div></div>"
                      "<div class='card'><div class='sv' id='stx'>" + String(txCount) + "</div><div class='sl'>TX Paket</div></div>"
                      "<div class='card'><div class='sv' id='sdg'>" + String(digipeatCount) + "</div><div class='sl'>Digipeated</div></div>"
                      "<div class='card'><div class='sv' id='sup' style='font-size:18px;padding-top:6px'>" + getUptimeString() + "</div><div class='sl'>Uptime</div><div style='font-size:11.5px;color:#2563eb;margin-top:4px;font-weight:600' id='supsub'>RX Orani: " + String(rxRatePerMin, 1) + " pk/dk</div></div>"
                      "</div>"
                      "<h2 style='font-size:14px;color:#64748b;margin-bottom:12px;text-transform:uppercase;letter-spacing:1px'>&#127925; Canli Sinyal Seviyesi (Telsiz Ses Ayari)</h2>"
                      "<div class='card' id='sigcard' style='margin-bottom:16px;transition:box-shadow .2s,border-color .2s'>"
                      "<div style='display:flex;justify-content:space-between;align-items:center;margin-bottom:8px'>"
                      "<div style='display:flex;align-items:center;gap:10px'>"
                      "<span style='font-size:14px;color:#64748b;font-weight:600' id='sigtext'>Bekleniyor...</span>"
                      "<div style='display:flex;align-items:center;gap:6px' title='1200 Baud Ses Yakaland&#305; (DCD)'><div id='dcdled' style='width:12px;height:12px;border-radius:50%;background:#475569;box-shadow:inset 0 2px 4px rgba(0,0,0,0.5);transition:all 0.1s'></div><span style='font-size:11.5px;font-weight:700;color:#64748b;text-transform:uppercase'>Ses Data (DCD)</span></div>"
                      "</div>"
                      "<span id='sigrxflash' style='font-size:13px;font-weight:800;color:#fff;background:#10b981;padding:4px 10px;border-radius:6px;display:none;text-transform:uppercase;letter-spacing:1px;animation:rxflash .5s ease-in-out infinite'>&#128225; PAKET &#199;&#214;Z&#220;LD&#220;!</span>"
                      "<span style='font-size:13px;color:#94a3b8' id='sigclip'>Clip: 0</span>"
                      "</div>"
                       "<div style='position:relative;height:18px;margin-bottom:2px;user-select:none'>"
                       "<div style='position:absolute;left:0%;font-size:9px;color:#94a3b8;transform:translateX(0%)'>0</div>"
                       "<div style='position:absolute;left:10%;font-size:9px;color:#94a3b8;transform:translateX(-50%)'>10</div>"
                       "<div style='position:absolute;left:20%;font-size:9px;color:#94a3b8;transform:translateX(-50%)'>20</div>"
                       "<div style='position:absolute;left:30%;font-size:9px;color:#94a3b8;transform:translateX(-50%)'>30</div>"
                       "<div style='position:absolute;left:40%;font-size:9px;color:#94a3b8;transform:translateX(-50%)'>40</div>"
                       "<div style='position:absolute;left:50%;font-size:9px;color:#94a3b8;transform:translateX(-50%)'>50</div>"
                       "<div style='position:absolute;left:60%;font-size:9px;color:#94a3b8;transform:translateX(-50%)'>60</div>"
                       "<div style='position:absolute;left:62%;font-size:9px;color:#f59e0b;font-weight:700;transform:translateX(-50%);top:0'>|</div>"
                       "<div style='position:absolute;left:70%;font-size:9px;color:#94a3b8;transform:translateX(-50%)'>70</div>"
                       "<div style='position:absolute;left:80%;font-size:9px;color:#94a3b8;transform:translateX(-50%)'>80</div>"
                       "<div style='position:absolute;left:90%;font-size:9px;color:#94a3b8;transform:translateX(-50%)'>90</div>"
                       "<div style='position:absolute;left:95%;font-size:9px;color:#dc2626;font-weight:700;transform:translateX(-50%);top:0'>|</div>"
                       "<div style='position:absolute;right:0%;font-size:9px;color:#94a3b8;transform:translateX(0%)'>100</div>"
                       "</div>"
                       "<div style='position:relative;margin-bottom:1px'>"
                       "<div style='display:flex;justify-content:space-between;padding:0'>"
                       "<div style='position:absolute;left:0%;bottom:0;width:1px;height:5px;background:#cbd5e1'></div>"
                       "<div style='position:absolute;left:10%;bottom:0;width:1px;height:5px;background:#cbd5e1'></div>"
                       "<div style='position:absolute;left:20%;bottom:0;width:1px;height:5px;background:#cbd5e1'></div>"
                       "<div style='position:absolute;left:30%;bottom:0;width:1px;height:5px;background:#cbd5e1'></div>"
                       "<div style='position:absolute;left:40%;bottom:0;width:1px;height:5px;background:#cbd5e1'></div>"
                       "<div style='position:absolute;left:50%;bottom:0;width:1px;height:5px;background:#cbd5e1'></div>"
                       "<div style='position:absolute;left:60%;bottom:0;width:1px;height:5px;background:#cbd5e1'></div>"
                       "<div style='position:absolute;left:70%;bottom:0;width:1px;height:5px;background:#cbd5e1'></div>"
                       "<div style='position:absolute;left:80%;bottom:0;width:1px;height:5px;background:#cbd5e1'></div>"
                       "<div style='position:absolute;left:90%;bottom:0;width:1px;height:5px;background:#cbd5e1'></div>"
                       "<div style='position:absolute;right:0%;bottom:0;width:1px;height:5px;background:#cbd5e1'></div>"
                       "</div>"
                       "</div>"
                      "<div style='background:#e2e8f0;border-radius:8px;overflow:hidden;height:22px;position:relative'>"
                      "<div id='sigbar' style='height:100%;width:0%;background:#10b981;transition:width .15s,background .15s'></div>"
                      "<div id='sigpeakmark' style='position:absolute;left:0%;top:0;bottom:0;width:3px;background:#1e293b;transition:left .3s'></div>"
                      "<div style='position:absolute;left:62%;top:0;bottom:0;width:2px;background:#f59e0b'></div>"
                      "<div style='position:absolute;left:95%;top:0;bottom:0;width:2px;background:#dc2626'></div>"
                      "</div>"
                      "<div style='display:flex;justify-content:space-between;align-items:center;margin-top:6px'>"
                      "<span style='font-size:12.5px;color:#334155;font-weight:600' id='sigpeaktext'>Son 10sn Tepe: -</span>"
                      "</div>"
                      "<p style='color:#64748b;font-size:12.5px;margin-top:8px'>Yesil: guvenli &middot; Turuncu cizgi: dikkat siniri &middot; Kirmizi cizgi: kirpilma (clipping) baslangici &middot; Siyah cizgi: son 10 saniyenin gercek tepe degeri. Telsiz ses seviyesini/trim potu, siyah cizgi turuncu cizgiyi asmayacak sekilde ayarlayin.</p>"
                      "<div style='margin-top:10px'>"
                      "<span style='font-size:12px;color:#64748b;font-weight:600;text-transform:uppercase;letter-spacing:.5px'>Waterfall (Son 60sn)</span>"
                      "<canvas id='sigwf' width='600' height='40' style='width:100%;height:40px;display:block;margin-top:4px;border-radius:6px;image-rendering:pixelated'></canvas>"
                      "</div>"
                      "</div>"
                      // Pusula karti: en son konum bilgisi iceren paketin bize gore yonu/mesafesi -
                      // OLED'deki loraDrawOledPageCompass() ile AYNI mantik (Haversine mesafe +
                      // ilk-yon/bearing formulu), ama RF'ten gelen HERHANGI bir istasyon icin
                      // (rx_history'deki en son hasPos=true kayit, bkz. /api/compass).
                      "<div class='card' id='compasscard' style='margin-bottom:16px;border:2px solid #0ea5e9;background:linear-gradient(135deg,#f0f9ff 0%,#e0f2fe 60%,#f8fafc 100%);overflow:hidden'>"
                      "<div style='display:flex;justify-content:space-between;align-items:center;margin-bottom:10px'>"
                      "<span style='font-size:14px;color:#0369a1;font-weight:700;text-transform:uppercase;letter-spacing:.5px'>&#129517; Son Duyulan Aprs Paketi</span>"
                      "<span id='cpsym' style='font-family:monospace;font-size:13px;font-weight:700;background:#e2e8f0;color:#334155;padding:2px 8px;border-radius:6px;display:none'>-</span>"
                      "</div>"
                      "<div id='cpempty' style='color:#94a3b8;font-size:13.5px;text-align:center;padding:14px 0'>Henuz konum iceren bir paket alinmadi (veya kendi konumumuz tanimli degil)</div>"
                      "<div id='cpbody' style='display:none'>"
                      "<div style='display:flex;align-items:center;gap:18px;flex-wrap:wrap'>"
                      "<canvas id='cpcanvas' width='160' height='160' style='flex:0 0 auto;filter:drop-shadow(0 3px 6px rgba(15,23,42,.15))'></canvas>"
                      "<div style='flex:1;min-width:150px'>"
                      "<div style='display:flex;align-items:center;gap:8px'>"
                      // Sprite sheet yontemi: tek PNG (data/icons/sprite.png, 16x6 hucre, hucre basina
                      // 32x32) - LittleFS'in 4KB blok boyutu yuzunden 96 ayri kucuk dosya 128KB'lik
                      // bolumu tasiriyordu (her dosya en az bir blok=4KB kapliyordu). Tek dosyada
                      // background-position ile ilgili hucre gosterilir, dosya/blok israfi olmaz.
                      // NOT: border-radius:50% (daire) KULLANILMAZ - ikonlar kare oldugu icin
                      // daire maskesi koseleri kirpip ikonun bir kismini gizliyordu. Hafif
                      // yuvarlatilmis kare ile ikonun TAMAMI gorunur kalir.
                      // margin-left/top:2px - cercevenin KENDISINI kaydirir (gosterilen sprite
                      // hucresi/background-position SABIT kalir, sadece kutunun ekrandaki konumu degisir).
                      // NOT: genel '*{box-sizing:border-box}' kurali (bkz. commonCSS()) width/height'i
                      // BORDER DAHIL sayar - 33px'ten 2px'lik border'i (her iki kenardan 2px=4px) dusunce
                      // gercek icerik alani 29px kaliyordu, oysa sprite hucresi 32x32 - bu da ikonun
                      // kutu icinde kayik/bosluklu gorunmesine (TAM ORTALANAMAMIS) yol aciyordu. 36px
                      // kullanilinca (36-4=32) icerik alani TAM hucre boyutuyla esitlenip kirpilma/kayma
                      // sifirlaniyor.
                      "<div id='cpicon' style='position:relative;width:36px;height:36px;margin-left:4px;margin-top:4px;display:none;image-rendering:pixelated;border-radius:6px;border:2px solid #bae6fd;background-color:#fff;background-image:url(/icons/sprite.png);background-repeat:no-repeat'>"
                      // Overlay rozeti (orn. "W#" paketindeki 'W'): ikonun TAM ORTASINDA,
                      // kucuk beyaz zeminli bir harf - gercek APRS istemcilerindeki overlay
                      // gosterimiyle AYNI yerlesim (bkz. /api/compass'taki "ovl" alani notu).
                      // Cerceve rengi #bae6fd - ikon kutusunun KENDI cercevesiyle (cpicon'daki
                      // border rengiyle) AYNI, boylece rozet ikonla bir butun gibi gorunur.
                      // Zemin rengi BEYAZ (#fff) - ikon kutusunun kendi zemin rengiyle (cpicon'daki
                      // background-color:#fff) AYNI, boylece rozetin zemini ikonun ETRAFINDAKI
                      // beyaz alanla kaynasir (mavi zemin yildiz/ikon rengiyle CARPISIYORDU).
                      // Cerceve (#bae6fd) ise ikon kutusunun KENDI border rengiyle ayni kalir.
                      "<span id='cpovl' style='position:absolute;top:50%;left:50%;transform:translate(-50%,-50%);width:14px;height:14px;background:#fff;color:#0f172a;font-size:10px;font-weight:800;line-height:1;border-radius:50%;border:1px solid #bae6fd;display:none;align-items:center;justify-content:center'></span>"
                      "</div>"
                      "<div style='font-size:18px;font-weight:800;color:#0f172a' id='cpcall'>-</div>"
                      "</div>"
                      "<div style='display:inline-flex;align-items:center;gap:6px;margin-top:6px;background:linear-gradient(90deg,#2563eb,#0ea5e9);color:#fff;font-weight:700;font-size:13px;padding:4px 12px;border-radius:20px;box-shadow:0 2px 5px rgba(37,99,235,.35)' id='cpdist'>-</div>"
                      "<div style='font-size:12.5px;color:#475569;margin-top:8px;word-break:break-word;border-left:3px solid #bae6fd;padding-left:8px;font-style:italic' id='cpcmt'></div>"
                      "<div style='font-size:11px;color:#94a3b8;margin-top:8px' id='cptime'></div>"
                      "</div>"
                      "</div>"
                      "</div>"
                      "</div>"
                      "<div class='card' id='peakadjcard' style='margin-bottom:16px;border:2px solid #0ea5e9;background:#f0f9ff;cursor:pointer;text-align:center' onclick='peakAdjust()'>"
                      "<div style='font-size:15px;font-weight:700;color:#0369a1'>&#128266; Paket Alma PEAK Ayar</div>"
                      "<div style='font-size:12.5px;color:#0c4a6e;margin-top:4px' id='peakadjsub'>Tikla: Cihazin OLED ekraninda 60sn boyunca canli sinyal cubugu gosterilir (telsiz yaninda ayar yaparken kullanisli)</div>"
                      "</div>"
                      "<div class='card' id='aicard' style='margin-bottom:16px;border:2px solid #8b5cf6;background:linear-gradient(135deg,#faf5ff,#ede9fe);transition:all .3s'>"
                      "<div style='display:flex;justify-content:space-between;align-items:center;flex-wrap:wrap;gap:8px'>"
                      "<div style='display:flex;align-items:center;gap:8px'>"
                      "<span style='font-size:16px'>&#129302;</span>"
                      "<span style='font-size:14px;font-weight:700;color:#5b21b6;text-transform:uppercase;letter-spacing:.5px'>AI Adaptif DSP</span>"
                      "<span id='aimode' style='display:inline-block;padding:3px 10px;border-radius:20px;font-size:12px;font-weight:700;color:#fff;background:#8b5cf6;letter-spacing:.5px;transition:all .3s'>Bekleniyor...</span>"
                      "</div>"
                      "<div style='display:flex;gap:16px;flex-wrap:wrap'>"
                      "<span style='font-size:12px;color:#6d28d9'><b>Gurultu Zemini:</b> <span id='ainf'>-</span></span>"
                      "<span style='font-size:12px;color:#6d28d9'><b>Sinyal Gucu:</b> <span id='aienv'>-</span></span>"
                      "<span style='font-size:12px;color:#6d28d9'><b>SNR:</b> <span id='aisnr'>-</span></span>"
                      "<span style='font-size:12px;color:#6d28d9'><b>PLL Tolerans:</b> <span id='aipll'>-</span></span>"
                      "</div>"
                      "</div>"
                      "<div id='aibar_wrap' style='margin-top:8px;background:#ddd6fe;border-radius:6px;overflow:hidden;height:6px'>"
                      "<div id='aibar' style='height:100%;width:0%;background:linear-gradient(90deg,#8b5cf6,#6d28d9);transition:width .4s;border-radius:6px'></div>"
                      "</div>"
                      "<div style='display:flex;justify-content:space-between;align-items:center;margin-top:6px'>"
                      "<p style='color:#7c3aed;font-size:11.5px;margin-bottom:0'>"
                      "<b>Kati (Strict):</b> Sinyal guclu, parazitler reddedilir &middot; "
                      "<b>Esnek (Tolerant):</b> Sinyal zayif, gurultulu paketler kurtarilmaya calisilir</p>"
                      "<span style='font-size:12px;font-weight:700;color:#059669;background:#d1fae5;padding:2px 8px;border-radius:12px'>&#10024; AI Kurtarilan: <span id='aisaved'>0</span></span>"
                      "</div>"
                      "</div>"
                      "<h2 style='font-size:14px;color:#64748b;margin-bottom:12px;text-transform:uppercase;letter-spacing:1px'>Hata Ayiklama (Debug)</h2>"
                      "<div class='g4'>"
                      "<div class='card' style='" + dbgCardStyle + "border:2px solid #ef4444;background:#fef2f2'><div class='sv' id='scrc' style='color:#b91c1c'>" + String(crcErrorCount) + "</div><div class='sl'>CRC Hatali Paket</div><div style='font-size:11.5px;color:#991b1b;margin-top:4px;font-weight:600' id='scrcsub'>Toplamin %" + String(crcOfRxPct, 1) + "'i</div></div>"
                      "<div class='card' style='" + dbgCardStyle + "border:2px solid #e11d48;background:#fff1f2'><div class='sv' id='scrcratio' style='color:#be123c'>%" + String(crcOfRxPct, 1) + "</div><div class='sl'>CRC / Toplam Orani</div><div style='font-size:11.5px;color:#9f1239;margin-top:4px' id='scrcratiosub'>" + String(crcErrorCount) + " CRC / " + String(totalRxCrc) + " Toplam</div></div>"
                      "<div class='card' style='" + dbgCardStyle + "border:2px solid #fb923c;background:#fff7ed'><div class='sv' id='ssync' style='color:#c2410c'>" + String(syncAbortCount) + "</div><div class='sl'>Senkron Kaybi</div></div>"
                      "<div class='card' style='" + dbgCardStyle + "border:2px solid #fb923c;background:#fff7ed'><div class='sv' id='sfrm' style='color:#c2410c'>" + String(frameAbortCount) + "</div><div class='sl'>Cerceve Tasmasi</div></div>"
                      "<div class='card' style='" + dbgCardStyle + "border:2px solid #fbbf24;background:#fffbeb'><div class='sv' id='sclip' style='color:#b45309'>" + String(audioClipCount) + "</div><div class='sl'>Ses Kirpilmasi (Clip)</div></div>"
                      "<div class='card' style='" + dbgCardStyle + "border:2px solid #fbbf24;background:#fffbeb'><div class='sv' id='smiss' style='color:#b45309'>" + String(missedSampleCount) + "</div><div class='sl'>Kacan Ornek (Gorev Gecikmesi)</div></div>"
                      "<div class='card' style='" + dbgCardStyle + "border:2px solid #fbbf24;background:#fffbeb'><div class='sv' id='sadcof' style='color:#b45309'>" + String(adcRingOverflowCount) + "</div><div class='sl'>ADC Halka Tasmasi (DMA)</div></div>"
                      "<div class='card' id='mbcard' style='" + dbgCardStyle + "border:2px solid #fbbf24;background:#fffbeb;cursor:pointer' onclick='resetBurst()' title='Sifirlamak icin tikla'><div class='sv' id='smaxb' style='color:#b45309'>" + String(maxMissedBurst) + "</div><div class='sl'>En Uzun Tek Donma (Ornek, Kalici Kayit)</div></div>"
                      "<div class='card' style='" + dbgCardStyle + "border:2px solid #a78bfa;background:#f5f3ff'><div class='sv' id='sbl' style='color:#6d28d9'>" + String(blacklistBlockedCount) + "</div><div class='sl'>Kara Liste Engeli</div></div>"
                      "<div class='card' id='btestcard' style='border:2px solid " + String(test_mode_en?"#34d399;background:#ecfdf5":"#94a3b8;background:#ffffff") + ";cursor:pointer' onclick='toggleTest()'><div class='sv' id='btest' style='font-size:20px;color:" + String(test_mode_en?"#059669":"#475569") + "'>" + String(test_mode_en?"Aktif":"Pasif") + "</div><div class='sl'>Test Modu (10sn RF TX)</div></div>"
                      "<div class='card' style='border:2px solid #94a3b8'><div class='sv' id='sheap' style='font-size:18px'>" + String(ESP.getFreeHeap() / 1024) + " KB</div><div class='sl'>Bos Heap (RAM)</div></div>"
                      "</div>"
                      "<div class='card'>"
                      "<div class='ir'><span class='ik'>Callsign</span><span class='iv'>" + aprs_callsign + "</span></div>"
                      "<div class='ir'><span class='ik'>Calisma Modu</span><span class='iv'>" + String(op_mode == 0 ? "Sadece i-Gate" : (op_mode == 1 ? "Sadece Digipeater" : "I-Gate + Digipeater")) + "</span></div>"
                      "<div class='ir'><span class='ik'>Baglanti Tipi</span><span class='iv'>" + String(wifi_sel == 1 ? "GSM Interneti (Mobil)" : "Ev Interneti (WiFi)") + "</span></div>"
                      "<div class='ir'><span class='ik'>WiFi</span><span id='bwifi' class='badge " + (wok?"ok":"er") + "'>" + (wok?WiFi.SSID()+" ("+String(WiFi.RSSI())+" dBm)":String("Bagli degil")) + "</span></div>"
                      "<div class='ir'><span class='ik'>APRS-IS</span><span id='baprs' class='badge " + String(op_mode == 1 ? "wn" : (!isConnectedToAPRS ? "er" : (aprsVerified ? "ok" : "wn"))) + "'>" + String(op_mode == 1 ? "Pasif (Mod)" : (!isConnectedToAPRS ? "Bagli degil" : (aprsVerified ? "Bagli" : "Bagli (Dogrulanmadi!)"))) + "</span></div>"
                      "<div class='ir'><span class='ik'>Digipeater</span><span class='badge " + String(op_mode == 0 ? "wn" : (digipeat_en?"ok":"wn")) + "'>" + String(op_mode == 0 ? "Pasif (Mod)" : (digipeat_en?"Aktif":"Pasif")) + "</span></div>"
                      "<div class='ir'><span class='ik'>GPS</span><span class='badge " + String(gps_valid?"ok":"wn") + "'>" + String(gps_valid?(getBeaconLat()+" "+getBeaconLon()):"Fix Yok (Sabit Konum)") + "</span></div>"
                      "<div class='ir'><span class='ik'>Sunucu</span><span class='iv'>" + aprs_server + ":" + String(aprs_port) + "</span></div>"
                      "<div class='ir'><span class='ik'>Ekran</span><span class='iv'>" + String(display_type == 1 ? "OLED 1.3\"" : (display_type == 3 ? "OLED 0.96\"" : (display_type == 2 ? "Nextion" : "Ekransiz"))) + " <a href='/config/display' style='font-size:12px;color:#2563eb'>(degistir)</a></span></div>"
                      "<div class='ir'><span class='ik'>Firmware</span><span class='iv'>v" FIRMWARE_VERSION "</span></div>"
                      "</div></div>"
                      "<div style='display:flex;justify-content:space-between;align-items:center;flex-wrap:wrap;gap:8px;margin:20px 0 12px'>"
                      "<h2 style='font-size:14px;color:#64748b;text-transform:uppercase;letter-spacing:1px;margin:0'>&#128225; Gate/Digipeat Ettigim Paketler <span id='pkttotal' style='color:#2563eb'></span></h2>"
                      "<label style='display:flex;align-items:center;gap:6px;color:#334155;font-size:13px;font-weight:500;cursor:pointer'>"
                      "<input type='checkbox' id='showcrc' onchange='p()' style='width:auto;margin:0'> CRC hatali paketleri de goster</label>"
                      "</div>"
                      "<div class='card' style='padding:0;overflow:hidden'>"
                      "<div style='max-height:400px;overflow-y:auto'>"
                      "<table class='ptable'><thead><tr><th style='width:40px'>#</th><th style='width:150px'>Zaman</th><th style='width:60px'>Durum</th><th>Paket Icerigi</th></tr></thead>"
                      "<tbody id='pktbox'>"
                      "<tr><td colspan='4' style='text-align:center;padding:20px;color:#64748b'>Henuz paket alinmadi</td></tr>"
                      "</tbody></table>"
                      "</div></div></div>"
                      "<style>.ptable{width:100%;border-collapse:collapse;font-size:13.5px;font-family:'Courier New',monospace;text-align:left}"
                      ".ptable th{background:#f8fafc;color:#64748b;padding:10px 14px;font-weight:600;border-bottom:1px solid #e2e8f0;font-family:inherit}"
                      ".ptable td{padding:10px 14px;border-bottom:1px solid #e2e8f0;color:#334155;word-break:break-all}"
                      ".ptable tr:hover td{background:#f1f5f9}"
                      ".pg{font-size:11.5px;padding:3px 8px;border-radius:10px;white-space:nowrap;font-weight:600}"
                      ".pg.y{background:#d1fae5;color:#065f46}"
                      ".pg.n{background:#fee2e2;color:#991b1b}"
                      ".pg.e{background:#fecaca;color:#7f1d1d}"
                      ".pg.x{background:#e2e8f0;color:#475569}"
                      ".pg.q{background:#f1f5f9;color:#94a3b8}"
                      ".pg.d{background:#dbeafe;color:#1d4ed8}"
                      ".myrow td{background:rgba(245,158,11,0.05)!important;border-left:3px solid #f59e0b;font-weight:700}"
                      ".myrow:hover td{background:rgba(245,158,11,0.1)!important}"
                      ".pg.m{background:#fef3c7;color:#d97706;font-size:12.5px}"
                      ".gaterow td{background:rgba(16,185,129,0.06)!important;border-left:3px solid #10b981}"
                      ".gaterow:hover td{background:rgba(16,185,129,0.12)!important}"
                      ".digirow td{background:rgba(59,130,246,0.06)!important;border-left:3px solid #3b82f6}"
                      ".digirow:hover td{background:rgba(59,130,246,0.12)!important}"
                      ".pg.eq{background:#dc2626;color:#fff;animation:eqblink 1s infinite}"
                      ".eqrow td{background:rgba(220,38,38,0.1)!important;border-left:3px solid #dc2626;font-weight:700}"
                      ".eqrow:hover td{background:rgba(220,38,38,0.18)!important}"
                      "@keyframes eqblink{0%,100%{opacity:1}50%{opacity:.5}}"
                      "@keyframes sigflash{0%{box-shadow:0 0 0 0 rgba(16,185,129,0.5)}100%{box-shadow:0 0 0 10px rgba(16,185,129,0)}}"
                      "@keyframes rxflash{0%,100%{transform:scale(1);box-shadow:0 0 12px rgba(16,185,129,0.8)}50%{transform:scale(1.05);box-shadow:0 0 20px rgba(16,185,129,1)}}"
                      "@keyframes aipulse{0%,100%{opacity:1;box-shadow:0 0 8px rgba(220,38,38,0.6)}50%{opacity:.7;box-shadow:0 0 16px rgba(220,38,38,0.9)}}"
                      ".sigflash{border-color:#10b981!important;animation:sigflash .6s ease-out}"
                      ".clickable{cursor:pointer}"
                      ".clickable:hover td{background:rgba(16,185,129,0.18)!important}</style>"
                      "<script>function u(){fetch('/api/stats').then(r=>r.json()).then(d=>{"
                      "var rx=d.rx||0,crc=d.crc||0,tot=rx+crc;"
                      "var crcOfRxPct=tot>0?((crc/tot)*100).toFixed(1):'0.0';"
                      "var rxPct=tot>0?((rx/tot)*100).toFixed(1):'100.0';"
                      "document.getElementById('srx').textContent=rx;"
                      "document.getElementById('srxsub').textContent='Basari: %'+rxPct;"
                      "document.getElementById('scrc').textContent=crc;"
                      "document.getElementById('scrcsub').textContent='Toplamin %'+crcOfRxPct+'\\'i';"
                      "document.getElementById('scrcratio').textContent='%'+crcOfRxPct;"
                      "document.getElementById('scrcratiosub').textContent=crc+' CRC / '+tot+' Toplam';"
                      "document.getElementById('stx').textContent=d.tx;"
                      "document.getElementById('sdg').textContent=d.dg;"
                      "document.getElementById('sup').textContent=d.up;"
                      "document.getElementById('supsub').textContent='RX Orani: '+(d.rxrate!=null?d.rxrate:0)+' pk/dk';"
                      "document.getElementById('ssync').textContent=d.sync;"
                      "document.getElementById('sfrm').textContent=d.frm;"
                      "document.getElementById('sclip').textContent=d.clip;"
                      "document.getElementById('smiss').textContent=d.miss;"
                      "document.getElementById('sadcof').textContent=d.adcof;"
                      "document.getElementById('smaxb').textContent=d.maxb;"
                      "document.getElementById('sbl').textContent=d.bl;"
                      "document.getElementById('sheap').textContent=Math.round(d.heap/1024)+' KB';"
                      "var b=document.getElementById('bwifi');"
                      "b.textContent=d.wok?d.ssid+' ('+d.rssi+' dBm)':'Bagli degil';"
                      "b.className='badge '+(d.wok?'ok':'er');"
                      "var a=document.getElementById('baprs');"
                      "a.textContent=!d.aprs?'Bagli degil':(d.aprsver?'Bagli':'Bagli (Dogrulanmadi!)');"
                      "a.className='badge '+(!d.aprs?'er':(d.aprsver?'ok':'wn'));"
                      "setTestUI(d.test);"
                      "}).catch(()=>{})}"
                      "function setTestUI(on){"
                      "var t=document.getElementById('btest');"
                      "var c=document.getElementById('btestcard');"
                      "t.textContent=on?'Aktif':'Pasif';"
                      "t.style.color=on?'#059669':'#475569';"
                      "c.style.borderColor=on?'#34d399':'#94a3b8';"
                      "c.style.background=on?'#ecfdf5':'#ffffff';"
                      "}"
                      "function toggleTest(){"
                      "var t=document.getElementById('btest');"
                      "var turnOn=(t.textContent!=='Aktif');"
                      "fetch('/api/testmode?state='+(turnOn?1:0)).then(r=>r.json()).then(d=>{setTestUI(d.test);});"
                      "}"
                      "function resetBurst(event){"
                      "if(event)event.stopPropagation();"
                      "if(!confirm('Kalici \"En Uzun Tek Donma\" kaydi sifirlansin mi?'))return;"
                      "fetch('/api/resetburst').then(r=>r.json()).then(d=>{document.getElementById('smaxb').textContent=d.maxb;});"
                      "}"
                      "function peakAdjust(){"
                      "var sub=document.getElementById('peakadjsub');"
                      "fetch('/api/peakadjust').then(r=>r.json()).then(d=>{"
                      "sub.textContent='OLED ekraninda gosteriliyor... (60sn)';"
                      "setTimeout(function(){sub.textContent='Tikla: Cihazin OLED ekraninda 60sn boyunca canli sinyal cubugu gosterilir (telsiz yaninda ayar yaparken kullanisli)';},60000);"
                      "}).catch(()=>{sub.textContent='Istek basarisiz, tekrar deneyin.';});"
                      "}"
                      "var mc='" + aprs_callsign + "'.toUpperCase();"
                      // SSID'siz temel cagri isareti: TA5LVC-12 ile TA5LVC-7 gibi ayni operatorun
                      // farkli SSID varyantlarini da "benim istasyonum" sayabilmek icin (kara
                      // listedeki SSID'siz-kayit mantigiyla tutarli).
                      "var mcBase=mc.indexOf('-')>0?mc.substring(0,mc.indexOf('-')):mc;"
                      "document.getElementById('pktbox').addEventListener('click',function(e){"
                      "var tr=e.target.closest('tr.clickable');"
                      "if(tr){"
                      "console.log('Tiklanan paket listede '+tr.dataset.idx+'. sirada');"
                      "window.open('https://aprs.fi/#!call=a%2F'+encodeURIComponent(tr.dataset.call),'_blank');"
                      "}"
                      "});"
                      "function p(){fetch('/api/packets').then(r=>r.json()).then(d0=>{"
                      // Varsayilan: sadece BU cihazin kendi eylemi olan paketler (gate ettigi
                      // s==2 VEYA digipeat ettigi g==true). "CRC hatali paketleri de goster"
                      // kutusu isaretliyse CRC hatali (s==0) VE CRC dogrulanamayip yine de
                      // yapisi gecerli oldugu icin islenen (s==5, "kurtarilan") paketler de
                      // listeye eklenir - Lokal (s==1), gurultu ve yanki her zaman gizli kalir
                      // (bunlar zaten hicbir islem gerektirmeyen/gecersiz kayitlardir).
                      "var showCrc=document.getElementById('showcrc').checked;"
                      "var d=d0.filter(function(x){return x.s==2||x.g||(showCrc&&(x.s==0||x.s==5));});"
                      "var box=document.getElementById('pktbox');"
                      "document.getElementById('pkttotal').textContent='('+d.length+' paket)';"
                      "if(d.length==0){box.innerHTML=\"<tr><td colspan='4' style='text-align:center;padding:20px;color:#64748b'>Henuz gate/digipeat edilen paket yok</td></tr>\";return;}"
                      "var h='';"
                      "var rn=0;"
                      "for(var i=d.length-1;i>=0;i--){"
                      "rn++;"
                      "var src=d[i].d.split('>')[0].toUpperCase();"
                      "var srcBase=src.indexOf('-')>0?src.substring(0,src.indexOf('-')):src;"
                      "var ismine=(srcBase===mcBase);"
                      // Deprem kontrolu: payload'da DEPREM, AFAD, KANDILLI, YUDUM veya EARTHQUAKE geciyorsa
                      "var du=d[i].d.toUpperCase();"
                      "var isEQ=(du.indexOf('DEPREM')>=0||du.indexOf('AFAD')>=0||du.indexOf('KANDILLI')>=0||du.indexOf('YUDUM')>=0||du.indexOf('EARTHQUAKE')>=0);"
                      // s==2: bu iGate uzerinden APRS-IS'e gate edilmis HERHANGI bir istasyonun
                      // paketi. g==true: bu cihaz tarafindan RF'den digipeat edilmis. Bir paket
                      // AYNI ANDA hem gate hem digipeat edilmis olabilir (op_mode=iGate+Digi) -
                      // bu yuzden iki rozet ayri ayri, birlikte gosterilebilir.
                      "var gated=(d[i].s==2);"
                      "var dg=!!d[i].g;"
                      "var myGated=(ismine && gated);"
                      "var badges='';"
                      "if(isEQ) badges='<span class=\"pg eq\">\\uD83D\\uDEA8 DEPREM</span>';"
                      "else{"
                      "if(myGated) badges+='<span class=\"pg m\">&#9733; APRS-IS\\'e Aktarildi</span>';"
                      "else if(gated) badges+='<span class=\"pg y\">APRS-IS\\'e Gate Edildi</span>';"
                      "if(dg) badges+=(badges?' ':'')+'<span class=\"pg d\">Digipeat Edildi</span>';"
                      // Digipeat edildi ama gate edilmedi (ng alani bos degil) - sebebi fareyle
                      // uzerine gelince (title tooltip) gorunen kucuk bir "?" rozetiyle gosterilir,
                      // boylece Serial log'a bakmadan "neden gate edilmedi" sorusu aninda cevaplanir.
                      "if(!gated && dg && d[i].ng) badges+=' <span class=\"pg\" style=\"background:#f1f5f9;color:#64748b;cursor:help\" title=\"Gate edilmedi: '+d[i].ng+'\">&#9432; Gate Yok: '+d[i].ng+'</span>';"
                      "if(d[i].ai) badges+=(badges?' ':'')+'<span class=\"pg\" style=\"background:#d1fae5;color:#059669\">&#10024; AI Kurtarilan</span>';"
                      "if(d[i].bf) badges+=(badges?' ':'')+'<span class=\"pg\" style=\"background:#cffafe;color:#0e7490\">&#128295; Bit Onarildi (CRC Dogrulandi)</span>';"
                      "if(!badges && d[i].s==0) badges='<span class=\"pg e\">Bozuk Paket (CRC)</span>';"
                      "if(!badges && d[i].s==5) badges='<span class=\"pg\" style=\"background:#fef3c7;color:#b45309\">&#9888; Kurtarildi (CRC Dogrulanamadi)</span>';"
                      "}"
                      "var cls=isEQ?'eqrow':(myGated?'myrow clickable':(gated?'gaterow clickable':(dg?'digirow':'')));"
                      "var rowcls=cls?(' class=\"'+cls+'\"'):'';"
                      "var rowattr=gated?(' data-call=\"'+src+'\" data-idx=\"'+rn+'\"'):'';"
                      "h+='<tr'+rowcls+rowattr+'>'"
                      "+'<td style=\"color:#94a3b8\">'+rn+'</td>'"
                      "+'<td style=\"color:#64748b;white-space:nowrap\">'+d[i].t+'</td>';"
                      "h+='<td>'+badges+'</td>';"
                      "h+='<td>'+d[i].d+'</td></tr>';}"
                      "box.innerHTML=h;"
                      "}).catch(()=>{})}"
                      "var lastSigRx=-1;"
                      "function sig(){fetch('/api/siglevel').then(r=>r.json()).then(d=>{"
                      "var bar=document.getElementById('sigbar');"
                      "var col=d.pct>=95?'#dc2626':(d.pct>=62?'#f59e0b':'#10b981');"
                      "bar.style.width=d.pct+'%';bar.style.background=col;"
                      "document.getElementById('sigtext').textContent='Sinyal: %'+d.pct;"
                      "var led=document.getElementById('dcdled');"
                      "if(d.dcd){led.style.background='#10b981';led.style.boxShadow='0 0 8px 2px rgba(16,185,129,0.7), inset 0 -2px 4px rgba(0,0,0,0.2)';}else{led.style.background='#475569';led.style.boxShadow='inset 0 2px 4px rgba(0,0,0,0.5)';}"
                      "document.getElementById('sigclip').textContent='Clip: '+d.clip;"
                      // Gecerli bir paket cozuldugunde (rxCount arttiginda) VU metre kartinda
                      // belirgin bir yesil "yanip sonme" (flash) efekti + "PAKET COZULDU" rozeti
                      // gosterilir - boylece kullanici sadece bar oynamasini degil, GERCEK bir
                      // paketin cozuldugunu de anlik olarak fark eder.
                      "if(lastSigRx>=0 && d.rx>lastSigRx){"
                      "var card=document.getElementById('sigcard');"
                      "card.classList.remove('sigflash');void card.offsetWidth;card.classList.add('sigflash');"
                      "var fl=document.getElementById('sigrxflash');"
                      "fl.style.display='inline-block';"
                      "clearTimeout(window._sigFlashT);"
                      "window._sigFlashT=setTimeout(function(){fl.style.display='none';},1200);"
                      // Paket listesi normalde 5sn'de bir (setInterval(p,5000)) yenilenir - bu
                      // "PAKET COZULDU" flasi ANINDA (400ms'de bir pollanir) gorunurken, ayni
                      // paketin listedeki "Digipeat Edildi"/"Gate Edildi" rozeti 5sn'ye kadar
                      // GECIKMIS gorunup "digipeat flastan SONRA oluyor" yanilgisina yol aciyordu
                      // - oysa digipeat backend'de ZATEN decode anında senkron yapiliyor (bkz.
                      // process_ax25_frame/tryDigipeat). Flas tetiklendigi anda listeyi de
                      // zorla hemen yeniliyoruz, 5sn'lik normal donguyu beklemesin.
                      "p();"
                      "}"
                      "lastSigRx=d.rx;"
                      "var pl=d.pctLong||0;"
                      "document.getElementById('sigpeakmark').style.left=pl+'%';"
                      "var pt=document.getElementById('sigpeaktext');"
                      "pt.textContent='Son 10sn Tepe: %'+pl;"
                      "pt.style.color=pl>=95?'#dc2626':(pl>=62?'#c2410c':'#334155');"
                      // --- AI DSP gostergesi guncelleme ---
                      "var nf=d.nf||0,env=d.env||0,ase=d.ase||0,mse=d.mse||3,ais=d.ais||0;"
                      "var snr=nf>0?Math.round(env/nf*10)/10:0;"
                      "var strict=env>(nf*4);"
                      "var mb=document.getElementById('aimode');"
                      "if(strict){mb.textContent='\u26a0 KATI (STRICT)';mb.style.background='#dc2626';mb.style.animation='aipulse 1.5s ease-in-out infinite';}"
                      "else{mb.textContent='\u2705 ESNEK (TOLERANT)';mb.style.background='#059669';mb.style.animation='none';}"
                      "document.getElementById('ainf').textContent=nf;"
                      "document.getElementById('aienv').textContent=env;"
                      "document.getElementById('aisnr').textContent=snr+'x';"
                      "document.getElementById('aipll').textContent=ase+' (varsayilan: '+mse+')';"
                      "document.getElementById('aisaved').textContent=ais;"
                      "var ac=document.getElementById('aicard');"
                      "if(strict){ac.style.borderColor='#dc2626';ac.style.background='linear-gradient(135deg,#fef2f2,#fee2e2)';}"
                      "else{ac.style.borderColor='#8b5cf6';ac.style.background='linear-gradient(135deg,#faf5ff,#ede9fe)';}"
                      "var abw=nf>0?Math.min(Math.round(snr/8*100),100):0;"
                      "document.getElementById('aibar').style.width=abw+'%';"
                      "document.getElementById('aibar').style.background=strict?'linear-gradient(90deg,#ef4444,#dc2626)':'linear-gradient(90deg,#8b5cf6,#6d28d9)';"
                      "}).catch(()=>{})}"
                      "function wfColor(v){"
                      "if(v>=95)return'#dc2626';"
                      "if(v>=62){var t=(v-62)/33;return'rgb('+Math.round(245+(220-245)*t)+','+Math.round(158+(38-158)*t)+','+Math.round(11+(38-11)*t)+')';}"
                      "var t=v/62;return'rgb('+Math.round(16+(245-16)*t)+','+Math.round(185+(158-185)*t)+','+Math.round(129+(11-129)*t)+')';"
                      "}"
                      "function waterfall(){fetch('/api/sigwaterfall').then(r=>r.json()).then(d=>{"
                      "var cv=document.getElementById('sigwf');"
                      "var ctx=cv.getContext('2d');"
                      "var n=d.length;if(n==0)return;"
                      "var cw=cv.width/n;"
                      "for(var i=0;i<n;i++){"
                      "ctx.fillStyle=wfColor(d[i]);"
                      "ctx.fillRect(i*cw,0,cw+1,cv.height);"
                      "}"
                      "}).catch(()=>{})}"
                      // Pusula: OLED'deki daire+ok cizimiyle ayni gorsel mantik (bkz. Lora_display_ui.cpp
                      // loraDrawOledPageCompass) - 0 derece (Kuzey) yukari, saat yonunde aciliyor.
                      "function compassDirTxt(b){"
                      "var dirs=['K','KD','D','GD','G','GB','B','KB'];"
                      "return dirs[Math.round(b/45)%8];"
                      "}"
                      "function compass(){fetch('/api/compass').then(r=>r.json()).then(d=>{"
                      "var empty=document.getElementById('cpempty'),body=document.getElementById('cpbody'),sym=document.getElementById('cpsym'),icon=document.getElementById('cpicon'),ovl=document.getElementById('cpovl');"
                      "if(!d.found){empty.style.display='block';body.style.display='none';sym.style.display='none';icon.style.display='none';ovl.style.display='none';return;}"
                      "empty.style.display='none';body.style.display='block';"
                      // Ikon gorseli: primer tablo ('/') icin sprite.png, alternatif tablo ('\')
                      // icin sprite_alt.png kullanilir (d.icon_alt ile secilir) - ikisi de AYNI
                      // 16x6 hucre/32x32 duzeninde. sprite_alt.png henuz yuklenmemisse ilk pollda
                      // async Image().onerror ile dataset.failed='1' isaretlenir VE her sonraki
                      // pollda (3sn'de bir) bu bayrak tekrar kontrol edilip metin rozetine
                      // (sym_t/sym_c) geri dusulur - ONEMLI: icon.style.display'i KOSULSUZ
                      // 'inline-block' yapan eski kod, onerror'un bir onceki pollda ayarladigi
                      // fallback'i her yeni pollda GERI ALIYORDU (bozuk/bos bir kutu kaliyordu),
                      // bu yuzden fallback artik dataset.failed uzerinden HER pollda yeniden uygulanir.
                      "if(d.icon_r>=0&&d.icon_c>=0){"
                      "var spriteUrl=d.icon_alt?'/icons/sprite_alt.png':'/icons/sprite.png';"
                      "if(icon.dataset.src!==spriteUrl){"
                      "icon.dataset.src=spriteUrl;icon.dataset.failed='';"
                      "icon.style.backgroundImage=\"url('\"+spriteUrl+\"')\";"
                      "var probe=new Image();probe.onerror=function(){if(icon.dataset.src===spriteUrl){icon.dataset.failed='1';}};probe.src=spriteUrl;"
                      "}"
                      "if(icon.dataset.failed==='1'){"
                      "icon.style.display='none';ovl.style.display='none';if(d.sym_t&&d.sym_c){sym.style.display='inline-block';sym.textContent=d.sym_t+d.sym_c;}else{sym.style.display='none';}"
                      "}else{"
                      "icon.style.backgroundPosition=(-d.icon_c*32)+'px '+(-d.icon_r*32)+'px';icon.style.display='inline-block';sym.style.display='none';"
                      "if(d.ovl){ovl.textContent=d.ovl;ovl.style.display='flex';}else{ovl.style.display='none';}"
                      "}"
                      "}"
                      "else{icon.style.display='none';ovl.style.display='none';if(d.sym_t&&d.sym_c){sym.style.display='inline-block';sym.textContent=d.sym_t+d.sym_c;}else{sym.style.display='none';}}"
                      "document.getElementById('cpcall').textContent=d.call;"
                      "document.getElementById('cpdist').textContent=(d.dist<10?d.dist.toFixed(1):Math.round(d.dist))+' km - '+compassDirTxt(d.brng)+' ('+Math.round(d.brng)+'\\u00b0)';"
                      "document.getElementById('cpcmt').textContent=d.cmt||'';"
                      "document.getElementById('cptime').textContent='Paket zamani: '+d.t;"
                      "var cv=document.getElementById('cpcanvas'),ctx=cv.getContext('2d');"
                      "var cx=80,cy=78,r=60;"
                      "ctx.clearRect(0,0,cv.width,cv.height);"
                      // Dial arka plani: merkezden kenara acik mavi gradyan + disk cercevesi
                      "var bgGrad=ctx.createRadialGradient(cx,cy,4,cx,cy,r);"
                      "bgGrad.addColorStop(0,'#ffffff');bgGrad.addColorStop(1,'#dbeafe');"
                      "ctx.fillStyle=bgGrad;ctx.beginPath();ctx.arc(cx,cy,r,0,2*Math.PI);ctx.fill();"
                      "ctx.lineWidth=3;ctx.strokeStyle='#0ea5e9';ctx.stroke();"
                      "ctx.lineWidth=1;ctx.strokeStyle='#bae6fd';"
                      "ctx.beginPath();ctx.arc(cx,cy,r-9,0,2*Math.PI);ctx.stroke();"
                      // Derece cizgileri: 10 derecede bir ince, 30 derecede bir kalin, ana yonler (K/D/G/B) renkli
                      "for(var a=0;a<360;a+=10){"
                      "var major=(a%30===0),cardinal=(a%90===0);"
                      "var len=major?11:5,wid=major?2:1;"
                      "ctx.strokeStyle=cardinal?(a===0?'#dc2626':'#0f172a'):(major?'#64748b':'#93c5fd');"
                      "ctx.lineWidth=wid;"
                      "var t=a*Math.PI/180,sx=Math.sin(t),sy=-Math.cos(t);"
                      "ctx.beginPath();ctx.moveTo(cx+r*sx,cy+r*sy);ctx.lineTo(cx+(r-len)*sx,cy+(r-len)*sy);ctx.stroke();"
                      "}"
                      // Ana/ara yon etiketleri
                      "ctx.textAlign='center';ctx.textBaseline='middle';"
                      "var lbl=[[0,'K','#dc2626',13],[45,'KD','#64748b',10],[90,'D','#0f172a',13],[135,'GD','#64748b',10],[180,'G','#0f172a',13],[225,'GB','#64748b',10],[270,'B','#0f172a',13],[315,'KB','#64748b',10]];"
                      "for(var li=0;li<lbl.length;li++){"
                      "var a2=lbl[li][0],t2=a2*Math.PI/180,sx2=Math.sin(t2),sy2=-Math.cos(t2);"
                      "var lr=r-22;"
                      "ctx.fillStyle=lbl[li][2];ctx.font='bold '+lbl[li][3]+'px Inter,sans-serif';"
                      "ctx.fillText(lbl[li][1],cx+lr*sx2,cy+lr*sy2);"
                      "}"
                      // Yon oku: on taraf (hedefe) kirmizi-turuncu gradyan, arka kuyruk gri - golgeli
                      "var rad=d.brng*Math.PI/180;"
                      "var tipR=r-16,tailR=16;"
                      "var ex=cx+tipR*Math.sin(rad),ey=cy-tipR*Math.cos(rad);"
                      "var txr=cx-tailR*Math.sin(rad),tyr=cy+tailR*Math.cos(rad);"
                      "var perpX=Math.cos(rad)*6,perpY=Math.sin(rad)*6;"
                      "ctx.save();"
                      "ctx.shadowColor='rgba(15,23,42,.35)';ctx.shadowBlur=5;ctx.shadowOffsetY=1;"
                      "var needleGrad=ctx.createLinearGradient(cx,cy,ex,ey);"
                      "needleGrad.addColorStop(0,'#f97316');needleGrad.addColorStop(1,'#dc2626');"
                      "ctx.fillStyle=needleGrad;"
                      "ctx.beginPath();ctx.moveTo(ex,ey);ctx.lineTo(cx+perpX,cy+perpY);ctx.lineTo(cx-perpX,cy-perpY);ctx.closePath();ctx.fill();"
                      "ctx.fillStyle='#94a3b8';"
                      "ctx.beginPath();ctx.moveTo(txr,tyr);ctx.lineTo(cx+perpX*0.6,cy+perpY*0.6);ctx.lineTo(cx-perpX*0.6,cy-perpY*0.6);ctx.closePath();ctx.fill();"
                      "ctx.restore();"
                      // Merkez gobek: beyaz vurgulu metalik gradyan
                      "var hubGrad=ctx.createRadialGradient(cx-2,cy-2,1,cx,cy,7);"
                      "hubGrad.addColorStop(0,'#ffffff');hubGrad.addColorStop(1,'#1e293b');"
                      "ctx.fillStyle=hubGrad;ctx.beginPath();ctx.arc(cx,cy,6,0,2*Math.PI);ctx.fill();"
                      "ctx.lineWidth=1.5;ctx.strokeStyle='#0f172a';ctx.stroke();"
                      "}).catch(()=>{})}"
                      "u();p();sig();waterfall();compass();setInterval(u,5000);setInterval(p,5000);setInterval(sig,400);setInterval(waterfall,1000);setInterval(compass,5000);</script>"
                      "</body></html>";
        server.send(200, "text/html", html);
    });

    // ---- BULTEN SAYFASI ----
    server.on("/bulletin", HTTP_GET, []() {
        if (!checkWebAuth()) return;
        // Hizli-secim acilir listesi (JS): kayitli 5 bulten on-ayarini secince slot+metin alanlarini otomatik doldurur
        String presetsJs = "[";
        for (uint8_t i = 0; i < BLN_PRESET_COUNT; i++) {
            if (i > 0) presetsJs += ",";
            presetsJs += "{s:'" + jsStrEscape(bulletin_slot[i]) + "',t:'" + jsStrEscape(bulletin_text[i]) + "'}";
        }
        presetsJs += "]";

        String html = "<!DOCTYPE html><html lang='tr'><head><meta charset='UTF-8'>"
                      "<meta name='viewport' content='width=device-width,initial-scale=1'>"
                      "<title>Bulten</title>" + commonCSS() + "</head><body>" + navBar("bln") +
                      "<div class='w'><h1>&#128227; Bulten Mesaji Gonder</h1>"
                      "<div class='card' style='margin-bottom:16px'>"
                      "<label>Kayitli Bultenden Sec (istege bagli)</label>"
                      "<select id='presetSel' onchange='fillPreset(this.value)'>"
                      "<option value=''>-- Manuel yaz --</option>"
                      "<option value='0'>BLN" + htmlAttrEscape(bulletin_slot[0]) + ": " + htmlAttrEscape(bulletin_text[0].substring(0, 40)) + "</option>"
                      "<option value='1'>BLN" + htmlAttrEscape(bulletin_slot[1]) + ": " + htmlAttrEscape(bulletin_text[1].substring(0, 40)) + "</option>"
                      "<option value='2'>BLN" + htmlAttrEscape(bulletin_slot[2]) + ": " + htmlAttrEscape(bulletin_text[2].substring(0, 40)) + "</option>"
                      "<option value='3'>BLN" + htmlAttrEscape(bulletin_slot[3]) + ": " + htmlAttrEscape(bulletin_text[3].substring(0, 40)) + "</option>"
                      "<option value='4'>BLN" + htmlAttrEscape(bulletin_slot[4]) + ": " + htmlAttrEscape(bulletin_text[4].substring(0, 40)) + "</option>"
                      "</select>"
                      "<form action='/send_bulletin' method='POST' onsubmit='return confirm(\"Bulten gonderilsin mi?\")'>"
                      "<label>Bulten Slotu</label>"
                      "<select name='blnslot' id='blnslot'>"
                      "<option value='1'>BLN1</option><option value='2'>BLN2</option><option value='3'>BLN3</option>"
                      "<option value='4'>BLN4</option><option value='5'>BLN5</option><option value='6'>BLN6</option>"
                      "<option value='7'>BLN7</option><option value='8'>BLN8</option><option value='9'>BLN9</option>"
                      "</select>"
                      "<label>Mesaj (en fazla 67 karakter)</label>"
                      "<input type='text' name='blntext' id='blntext' maxlength='90' placeholder='Bulten metni...'>"
                      "<label style='display:flex;align-items:center;gap:8px;color:#334155;font-size:14px;font-weight:400;margin-bottom:12px'>"
                      "<input type='checkbox' name='blnrf' value='1'" + String(op_mode == 1 ? " disabled" : "") + "> Telsizden (RF) de gonder</label>"
                      "<button type='submit' class='btn blue'>&#128228; Bulten Gonder</button>"
                      "</form></div>"
                      "<h2 style='font-size:14px;color:#64748b;margin-bottom:12px;text-transform:uppercase;letter-spacing:1px'>&#128190; Kayitli Bultenler ve Otomatik Gonderim</h2>"
                      "<div class='card' style='margin-bottom:16px'>"
                      "<form action='/save_bulletin_presets' method='POST'>"
                      "<fieldset><legend>5 Bulten Slotu</legend>";
        html.reserve(html.length() + 3072); // asagidaki dongu tekrar tekrar += ile buyutecek, tek seferde yer ayirip realloc'lari onle
        for (uint8_t i = 0; i < BLN_PRESET_COUNT; i++) {
            html += "<label>Slot " + String(i + 1) + " - BLN Numarasi</label>"
                    "<select name='pslot" + String(i) + "'>";
            for (uint8_t n = 1; n <= 9; n++) {
                html += "<option value='" + String(n) + "'" + String(bulletin_slot[i] == String(n) ? " selected" : "") + ">BLN" + String(n) + "</option>";
            }
            html += "</select>"
                    "<label>Slot " + String(i + 1) + " - Metin (bos birakilirsa kullanilmaz)</label>"
                    "<input type='text' name='ptext" + String(i) + "' maxlength='90' value='" + htmlAttrEscape(bulletin_text[i]) + "'>";
        }
        html += "</fieldset>"
                "<fieldset><legend>Otomatik RF Gonderimi</legend>"
                "<label style='display:flex;align-items:center;gap:8px;color:#334155;font-size:14px;font-weight:400;margin-bottom:12px'>"
                "<input type='checkbox' name='autoen' value='1'" + String(bulletin_auto_en ? " checked" : "") + "> Kayitli bultenleri periyodik olarak RF'den otomatik gonder</label>"
                "<label>Gonderim Araligi (dakika, sirayla dolu slotlar arasinda doner)</label>"
                "<input type='number' name='autoint' min='0' value='" + String(bulletin_auto_interval) + "'>"
                "<p style='color:#64748b;font-size:13px;margin-top:-8px;margin-bottom:12px'>Her periyotta sirali olarak bir sonraki dolu slot RF'den (ve baglantiliysa APRS-IS'e) gonderilir. 0 = otomatik gonderim kapali.</p>"
                "</fieldset>"
                "<button type='submit' class='btn blue'>&#128190; Bultenleri Kaydet</button>"
                "</form></div>"
                      "<h2 style='font-size:14px;color:#64748b;margin-bottom:12px;text-transform:uppercase;letter-spacing:1px'>&#128233; Gelen Mesajlar (Otomatik ACK)</h2>"
                      "<div class='card' style='padding:0;overflow:hidden'>"
                      "<div style='max-height:400px;overflow-y:auto'>"
                      "<table class='ptable'><thead><tr><th style='width:150px'>Zaman</th><th style='width:110px'>Kimden</th><th>Mesaj</th><th style='width:70px'>ACK</th></tr></thead>"
                      "<tbody id='msgbox'>"
                      "<tr><td colspan='4' style='text-align:center;padding:20px;color:#64748b'>Henuz mesaj alinmadi</td></tr>"
                      "</tbody></table>"
                      "</div></div>"
                      "<style>.ptable{width:100%;border-collapse:collapse;font-size:13.5px;font-family:'Courier New',monospace;text-align:left}"
                      ".ptable th{background:#f8fafc;color:#64748b;padding:10px 14px;font-weight:600;border-bottom:1px solid #e2e8f0;font-family:inherit}"
                      ".ptable td{padding:10px 14px;border-bottom:1px solid #e2e8f0;color:#334155;word-break:break-all}"
                      ".ptable tr:hover td{background:#f1f5f9}</style>"
                      "<script>var presets=" + presetsJs + ";"
                      "function fillPreset(v){"
                      "if(v===''){return;}"
                      "var p=presets[parseInt(v)];"
                      "if(!p)return;"
                      "document.getElementById('blnslot').value=p.s;"
                      "document.getElementById('blntext').value=p.t;"
                      "}"
                      "function m(){fetch('/api/messages').then(r=>r.json()).then(d=>{"
                      "var box=document.getElementById('msgbox');"
                      "if(d.length==0){box.innerHTML=\"<tr><td colspan='4' style='text-align:center;padding:20px;color:#64748b'>Henuz mesaj alinmadi</td></tr>\";return;}"
                      "var h='';"
                      "for(var i=d.length-1;i>=0;i--){"
                      "h+='<tr><td style=\"color:#64748b;white-space:nowrap\">'+d[i].t+'</td>'"
                      "+'<td style=\"font-weight:600\">'+d[i].f+'</td>'"
                      "+'<td>'+d[i].m+'</td>'"
                      "+'<td><span class=\"badge '+(d[i].a?'ok':'wn')+'\">'+(d[i].a?'Gonderildi':'Yok')+'</span></td></tr>';}"
                      "box.innerHTML=h;"
                      "}).catch(()=>{})}"
                      "m();setInterval(m,5000);</script>"
                      "</div></body></html>";
        server.send(200, "text/html", html);
    });

    // ---- JSON STATS API ----
    server.on("/api/stats", HTTP_GET, []() {
        if (!checkWebAuth()) return;
        bool wok = (WiFi.status() == WL_CONNECTED);
        uint32_t upMinutes = millis() / 60000;
        if (upMinutes < 1) upMinutes = 1;
        float rxRatePerMin = (float)rxCount / (float)upMinutes;
        String j = "{\"rx\":" + String(rxCount) +
                   ",\"tx\":" + String(txCount) +
                   ",\"dg\":" + String(digipeatCount) +
                   ",\"up\":\"" + getUptimeString() + "\"" +
                   ",\"rxrate\":" + String(rxRatePerMin, 2) +
                   ",\"wok\":" + (wok?"true":"false") +
                   ",\"rssi\":" + String(wok?WiFi.RSSI():0) +
                   ",\"ssid\":\"" + (wok?WiFi.SSID():String("")) + "\"" +
                   ",\"aprs\":" + (isConnectedToAPRS?"true":"false") +
                   ",\"aprsver\":" + (aprsVerified?"true":"false") +
                   ",\"digi\":" + (digipeat_en?"true":"false") +
                   ",\"op_mode\":" + String(op_mode) +
                   ",\"crc\":" + String(crcErrorCount) +
                   ",\"sync\":" + String(syncAbortCount) +
                   ",\"frm\":" + String(frameAbortCount) +
                   ",\"clip\":" + String(audioClipCount) +
                   ",\"miss\":" + String(missedSampleCount) +
                   ",\"adcof\":" + String(adcRingOverflowCount) +
                   ",\"maxb\":" + String(maxMissedBurst) +
                   ",\"bl\":" + String(blacklistBlockedCount) +
                   ",\"test\":" + (test_mode_en?"true":"false") +
                   ",\"heap\":" + String(ESP.getFreeHeap()) + "}";
        server.send(200, "application/json", j);
    });

    // ---- CANLI SINYAL SEVIYESI (VU metre) - telsiz ses ayari icin sik pollanir ----
    server.on("/api/siglevel", HTTP_GET, []() {
        if (!checkWebAuth()) return;
        // signalPeakLevel: 0-128 arasi, 128'e (ADC tam skala sinirina) ne kadar yakinsa
        // o kadar kirpilmaya yakin demektir. Yuzdeye cevirip gonderiyoruz.
        uint8_t lvl = signalPeakLevel;
        int pct = (int)((lvl * 100L) / 128);
        if (pct > 100) pct = 100;
        // Uzun pencere (10sn) tepe degeri: kisa/nadir guclu darbeleri de yakalar,
        // trim pot ayari yaparken daha guvenilir bir referans saglar.
        uint8_t lvlLong = signalPeakLevelLong;
        int pctLong = (int)((lvlLong * 100L) / 128);
        if (pctLong > 100) pctLong = 100;
        // En son cozulen paketin ham (alindigi haliyle) TNC2 metni - "PAKET COZULDU!"
        // flasinin hemen altinda gosterilmek icin (bkz. sigrxflash JS'i asagida).
        String lastPkt;
        if (rx_history_count > 0) {
            uint8_t lastIdx = (rx_history_index + HISTORY_SIZE - 1) % HISTORY_SIZE;
            lastPkt = String(rx_history[lastIdx].data);
            lastPkt.replace("\\", "\\\\");
            lastPkt.replace("\"", "\\\"");
            // Kontrol karakterlerini (0x00-0x1F) temizle - aksi halde JSON.parse tarayicida
            // sessizce patlar ve TUM /api/siglevel alanlari (sinyal barindan flasa kadar)
            // guncellenmeyi birakir (bkz. /api/packets'teki ayni temizlik, orada da ayni sebep).
            for (uint16_t ci = 0; ci < lastPkt.length(); ci++) {
                uint8_t cch = (uint8_t)lastPkt[ci];
                if (cch < 0x20 && cch != 0) lastPkt.setCharAt(ci, '.');
            }
        }
        String j = "{\"lvl\":" + String(lvl) + ",\"pct\":" + String(pct) +
                   ",\"lp\":\"" + lastPkt + "\"" +
                   ",\"pctLong\":" + String(pctLong) +
                   ",\"clip\":" + String(audioClipCount) +
                   ",\"rx\":" + String(rxCount) + 
                   ",\"dcd\":" + String(inaframe) +
                   ",\"nf\":" + String(ai_noise_floor) +
                   ",\"env\":" + String(signal_envelope) +
                   ",\"ase\":" + String(ai_adaptive_sync_errs) +
                   ",\"ais\":" + String(ai_saved_count) +
                   ",\"mse\":" + String(max_sync_errs) + "}"; // AI DSP verileri
        server.send(200, "application/json", j);
    });

    // ---- PUSULA: en son konum iceren paketin bize gore mesafe/yonu -----
    // OLED'deki loraDrawOledPageCompass() ile AYNI hesap (Haversine + ilk-yon
    // bearing formulu, bkz. gps_aprs_math.cpp aprsDistanceKm()/aprsBearingDeg()),
    // ama kaynak olarak rx_history'deki (hasPos=true) alanlar dogrudan kullaniliyor -
    // LoRa tarafindaki gibi ham paketi yeniden parse etmeye gerek yok.
    server.on("/api/compass", HTTP_GET, []() {
        if (!checkWebAuth()) return;
        float ownLat = 0, ownLon = 0;
        bool haveOwn = getOwnPositionDeg(ownLat, ownLon);

        int foundIdx = -1;
        if (haveOwn) {
            for (uint8_t i = 0; i < rx_history_count; i++) {
                uint8_t idx = (rx_history_index + HISTORY_SIZE - 1 - i) % HISTORY_SIZE;
                if (rx_history[idx].hasPos) { foundIdx = idx; break; }
            }
        }

        String j;
        if (foundIdx < 0) {
            j = "{\"found\":false}";
        } else {
            HistoryPacket &p = rx_history[foundIdx];
            float dist = aprsDistanceKm(ownLat, ownLon, p.lat, p.lon);
            float brng = aprsBearingDeg(ownLat, ownLon, p.lat, p.lon);

            String call = String(p.callsign);
            String cmt = String(p.comment);
            auto jsonEscape = [](String &s) {
                s.replace("\\", "\\\\");
                s.replace("\"", "\\\"");
                for (uint16_t ci = 0; ci < s.length(); ci++) {
                    uint8_t cch = (uint8_t)s[ci];
                    if (cch < 0x20 && cch != 0) s.setCharAt(ci, '.');
                }
            };
            jsonEscape(call);
            jsonEscape(cmt);
            String symT = String(p.symTable);
            String symC = String(p.symCode);
            jsonEscape(symT);
            jsonEscape(symC);

            // Ikon gorseli: HEM primer ('/', data/icons/sprite.png) HEM alternatif ('\',
            // data/icons/sprite_alt.png) tablo icin AYNI 16x6 hucreli (hucre basina 32x32)
            // yerlesim/formul kullanilir - idx = kod_karakteri - '!' (0x21), satir = idx/16,
            // sutun = idx%16. Istemci tarafi icon_tbl'e gore hangi sprite dosyasini
            // kullanacagina karar verir; sprite_alt.png henuz yuklenmemisse tarayici 404 alir
            // ve onerror ile otomatik olarak sym_t/sym_c metin rozetine geri duser.
            // APRS overlay kurali: symTable '/' = birincil, '\' = ikincil (alternate) tablo.
            // BASKA herhangi bir yazdirilabilir karakterse (orn. "W#" paketindeki 'W') bu bir
            // OVERLAY karakteridir - ikon HER ZAMAN ikincil tablodan (sprite_alt.png) gosterilir,
            // overlay karakteri de "ovl" alaniyla istemciye iletilip ikonun uzerine kucuk bir
            // rozet olarak cizdirilir (bkz. asagidaki JS: compass() - Lora_display_ui.cpp'deki
            // loraDrawAprsSymbolIcon() overlay mantigiyla AYNI, sadece OLED yerine web/canvas).
            bool validCode = ((uint8_t)p.symCode >= 0x21 && (uint8_t)p.symCode <= 0x7E);
            bool isOverlay = (p.symTable >= 0x21 && p.symTable <= 0x7E && p.symTable != '/' && p.symTable != '\\');
            int iconRow = -1, iconCol = -1;
            if (validCode) {
                uint8_t idx = (uint8_t)p.symCode - 0x21;
                iconRow = idx / 16;
                iconCol = idx % 16;
            }
            String ovl = (isOverlay && validCode) ? String(p.symTable) : String("");
            jsonEscape(ovl);

            j = "{\"found\":true,\"call\":\"" + call + "\"" +
                ",\"cmt\":\"" + cmt + "\"" +
                ",\"sym_t\":\"" + symT + "\"" +
                ",\"sym_c\":\"" + symC + "\"" +
                ",\"ovl\":\"" + ovl + "\"" +
                ",\"icon_r\":" + String(iconRow) +
                ",\"icon_c\":" + String(iconCol) +
                ",\"icon_alt\":" + String((p.symTable == '\\' || isOverlay) ? "true" : "false") +
                ",\"dist\":" + String(dist, 1) +
                ",\"brng\":" + String(brng, 0) +
                ",\"t\":\"" + String(p.timeStr) + "\"}";
        }
        server.send(200, "application/json", j);
    });

    // ---- WATERFALL: son 60 saniyenin sinyal tepe yuzdeleri (eskiden yeniye) ----
    server.on("/api/sigwaterfall", HTTP_GET, []() {
        if (!checkWebAuth()) return;
        String j;
        j.reserve(SIG_HISTORY_SIZE * 4 + 2); // her deger en fazla "255," (4 byte) + parantezler
        j = "[";
        for (uint8_t i = 0; i < SIG_HISTORY_SIZE; i++) {
            uint8_t idx = (sigHistoryIdx + i) % SIG_HISTORY_SIZE; // en eskiden en yeniye
            if (i > 0) j += ",";
            j += String(sigHistory[idx]);
        }
        j += "]";
        server.send(200, "application/json", j);
    });

    // ---- TEST MODU AC/KAPA (10sn'de bir RF'den test paketi TX eder) ----
    server.on("/api/testmode", HTTP_GET, []() {
        if (!checkWebAuth()) return;
        if (server.hasArg("state")) {
            test_mode_en = (server.arg("state").toInt() == 1);
            lastTestTxTime = 0; // hemen ilk paketi gondersin
            Serial.println(String("[TEST MODE] ") + (test_mode_en ? "AKTIF edildi." : "PASIF edildi."));
        }
        String j = "{\"test\":" + String(test_mode_en?"true":"false") + "}";
        server.send(200, "application/json", j);
    });

    // ---- PAKET ALMA PEAK AYAR: paylasilan OLED'de 60sn boyunca canli sinyal cubugunu
    // zorla goster (bkz. globals.cpp afskPeakAdjustRequested / Lora_main.cpp loraLoop /
    // Lora_display_ui.cpp triggerPeakAdjustOverlay - cekirdekler arasi I2C erisimi SADECE
    // loraTask icinde yapilabildigi icin burada sadece bayrak set edilir, cizim orada olur) ----
    server.on("/api/peakadjust", HTTP_GET, []() {
        if (!checkWebAuth()) return;
        afskPeakAdjustRequested.store(true, std::memory_order_release);
        server.send(200, "application/json", "{\"ok\":true}");
    });

    // ---- EN UZUN TEK DONMA KAYDINI SIFIRLA (kalici EEPROM rekoru) ----
    server.on("/api/resetburst", HTTP_GET, []() {
        if (!checkWebAuth()) return;
        maxMissedBurst = 0;
        saveMaxBurstIfNeeded();
        String j = "{\"maxb\":" + String(maxMissedBurst) + "}";
        server.send(200, "application/json", j);
    });

    // ---- JSON MESAJLAR API (Bize gelen APRS mesajlari + ACK durumu) ----
    server.on("/api/messages", HTTP_GET, []() {
        if (!checkWebAuth()) return;
        String j;
        j.reserve(MSG_HISTORY_SIZE * 150 + 2); // tekrar tekrar realloc'u onlemek icin ust sinira gore ayrilir
        j = "[";
        for (uint8_t i = 0; i < msg_history_count; i++) {
            uint8_t idx;
            if (msg_history_count < MSG_HISTORY_SIZE) idx = i;
            else idx = (msg_history_index + i) % MSG_HISTORY_SIZE;
            if (i > 0) j += ",";
            j += "{\"t\":\"" + String(msg_history[idx].timeStr) + "\"";
            j += ",\"f\":\"" + String(msg_history[idx].from) + "\"";
            String safeText = String(msg_history[idx].text);
            safeText.replace("\\", "\\\\");
            safeText.replace("\"", "\\\"");
            for (uint16_t ci = 0; ci < safeText.length(); ci++) {
                uint8_t cch = (uint8_t)safeText[ci];
                if (cch < 0x20 && cch != 0) safeText.setCharAt(ci, '.');
            }
            j += ",\"m\":\"" + safeText + "\"";
            j += ",\"a\":" + String(msg_history[idx].acked ? "true" : "false");
            j += "}";
        }
        j += "]";
        server.send(200, "application/json", j);
    });

    // ---- BULTEN MESAJI GONDER ----
    server.on("/send_bulletin", HTTP_POST, []() {
        if (!checkWebAuth()) return;
        String slot = server.hasArg("blnslot") ? server.arg("blnslot") : "1";
        String text = server.hasArg("blntext") ? server.arg("blntext") : "";
        bool viaRF = server.hasArg("blnrf") && op_mode != 1;
        bool ok = (text.length() > 0) && (isConnectedToAPRS || viaRF);
        if (text.length() > 0) sendAprsBulletin(slot, text, viaRF);
        String safeText = text;
        safeText.replace("&", "&amp;");
        safeText.replace("<", "&lt;");
        safeText.replace(">", "&gt;");
        String msg = ok
            ? "<div class='card msg'><div class='ic'>&#10003;</div><h2 style='color:#059669'>Bulten Gonderildi!</h2><p>BLN" + slot + " - " + safeText + "</p></div>"
            : "<div class='card msg'><div class='ic' style='color:#dc2626'>&#10007;</div><h2 style='color:#dc2626'>Gonderilemedi!</h2><p>Mesaj bos veya APRS-IS baglantisi yok.</p></div>";
        server.send(200, "text/html",
            "<!DOCTYPE html><html><head>" + commonCSS() +
            "<meta http-equiv='refresh' content='3;url=/bulletin'></head><body>" + navBar("bln") +
            "<div class='w'>" + msg + "</div></body></html>");
    });

    // ---- KAYITLI BULTEN ON-AYARLARINI KAYDET (5 slot + otomatik gonderim) ----
    server.on("/save_bulletin_presets", HTTP_POST, []() {
        if (!checkWebAuth()) return;
        for (uint8_t i = 0; i < BLN_PRESET_COUNT; i++) {
            String slotArg = "pslot" + String(i);
            String textArg = "ptext" + String(i);
            if (server.hasArg(slotArg)) bulletin_slot[i] = server.arg(slotArg);
            if (server.hasArg(textArg)) {
                String t = server.arg(textArg);
                if (t.length() > EEPROM_LEN_BLN_TEXT - 1) t = t.substring(0, EEPROM_LEN_BLN_TEXT - 1);
                bulletin_text[i] = t;
            }
        }
        bulletin_auto_en = server.hasArg("autoen");
        if (server.hasArg("autoint")) bulletin_auto_interval = server.arg("autoint").toInt();
        if (bulletin_auto_interval < 0) bulletin_auto_interval = 0;
        lastBulletinAutoTime = millis(); // ayar degisince sayaci su andan itibaren baslat (periyot dolunca siradaki bulten gidecek)

        eepromLock(); // tum slotlar + commit TEK atomik islem (bkz. eeprom_mutex.h)
        for (uint8_t i = 0; i < BLN_PRESET_COUNT; i++) {
            uint16_t slotAddr = EEPROM_ADDR_BLN_BASE + i * EEPROM_BLN_SLOT_SIZE;
            eepromWriteStringSafe(slotAddr, bulletin_slot[i].c_str(), EEPROM_LEN_BLN_NUM);
            eepromWriteStringSafe(slotAddr + EEPROM_LEN_BLN_NUM, bulletin_text[i].c_str(), EEPROM_LEN_BLN_TEXT);
        }
        char buf[16];
        snprintf(buf, sizeof(buf), "%d", bulletin_auto_en ? 1 : 0);
        eepromWriteStringSafe(EEPROM_ADDR_BLN_AUTO_EN, buf, EEPROM_LEN_BLN_AUTO_EN);
        snprintf(buf, sizeof(buf), "%d", bulletin_auto_interval);
        eepromWriteStringSafe(EEPROM_ADDR_BLN_AUTO_INT, buf, EEPROM_LEN_BLN_AUTO_INT);
        eepromCommitSafe();
        eepromUnlock();
        Serial.println("[WEB] Bulten on-ayarlari EEPROM'a kaydedildi.");

        server.send(200, "text/html",
            "<!DOCTYPE html><html><head>" + commonCSS() +
            "<meta http-equiv='refresh' content='2;url=/bulletin'></head><body>" + navBar("bln") +
            "<div class='w'><div class='card msg'><div class='ic'>&#10003;</div>"
            "<h2 style='color:#059669'>Bultenler Kaydedildi!</h2></div></div></body></html>");
    });

    // ---- JSON PACKETS API (Son alinan RF paketleri) ----
    server.on("/api/packets", HTTP_GET, []() {
        if (!checkWebAuth()) return;
        String j;
        j.reserve(HISTORY_SIZE * 250 + 2); // tekrar tekrar realloc'u onlemek icin ust sinira gore ayrilir
        j = "[";
        for (uint8_t i = 0; i < rx_history_count; i++) {
            // En eskiden en yeniye sirala
            uint8_t idx;
            if (rx_history_count < HISTORY_SIZE) {
                idx = i;
            } else {
                idx = (rx_history_index + i) % HISTORY_SIZE;
            }
            if (i > 0) j += ",";
            j += "{\"t\":\"";
            j += rx_history[idx].timeStr;
            j += "\",\"d\":\"";
            // JSON escape: " ve \ karakterlerini temizle, ayrica kontrol karakterlerini
            // (0x00-0x1F) '.' ile degistir - aksi halde JSON.parse tarayicida sessizce
            // patlar ve tum paket listesi bos gorunur (RX sayaci ise ayri endpoint
            // uzerinden calismaya devam ettigi icin sorun fark edilmez).
            String safeData = rx_history[idx].data;
            safeData.replace("\\", "\\\\");
            safeData.replace("\"", "\\\"");
            for (uint16_t ci = 0; ci < safeData.length(); ci++) {
                uint8_t cch = (uint8_t)safeData[ci];
                if (cch < 0x20 && cch != 0) safeData.setCharAt(ci, '.');
            }
            j += safeData;
            j += "\",\"s\":";
            j += String(rx_history[idx].status);
            j += ",\"g\":";
            j += (rx_history[idx].digipeated ? "true" : "false");
            j += ",\"ai\":";
            j += (rx_history[idx].ai_saved ? "true" : "false");
            j += ",\"bf\":";
            j += (rx_history[idx].bit_fixed ? "true" : "false");
            // "ng": gate edilmediyse KISA teshis nedeni (orn. "IS Kuyrugu Doluydu") - sabit,
            // kendi kodumuzun yazdigi literal metinler oldugu icin JSON-escape gerekmiyor.
            j += ",\"ng\":\"";
            j += rx_history[idx].noGateReason;
            j += "\"}";
        }
        j += "]";
        server.send(200, "application/json", j);
    });

    // ---- CONFIG PAGE ----
    // Eski /config linki, varsayilan olarak Ag sekmesine yonlendirilir
    server.on("/config", HTTP_GET, []() {
        if (!checkWebAuth()) return;
        server.sendHeader("Location", "/config/network");
        server.send(302, "text/plain", "");
    });

    // ---- AYARLAR: AG ----
    server.on("/config/network", HTTP_GET, []() {
        if (!checkWebAuth()) return;
        String html = "<!DOCTYPE html><html lang='tr'><head><meta charset='UTF-8'>"
                      "<meta name='viewport' content='width=device-width,initial-scale=1'>"
                      "<title>Ayarlar - Ag</title>" + commonCSS() + "</head><body>" + navBar("cfg") +
                      "<div class='w'><h1>&#9881; Ayarlar</h1>" + configSubNav("network") +
                      "<form action='/save' method='POST'>"
                      "<input type='hidden' name='rt' value='network'>"
                      "<fieldset><legend>&#128225; AP (Erisim Noktasi)</legend>"
                      "<p style='color:#64748b;font-size:13px;margin-bottom:12px'>Cihazin kendi olusturdugu WiFi agi. Web arayuzune erisim icin her zaman aktiftir (192.168.4.1). AP adi (SSID) her zaman asagida 'Cagri Isareti' alaninda kayitli degerdir, ayri olarak degistirilemez.</p>"
                      "<div class='frow'><label>AP WiFi Adi (SSID)</label><input type='text' value='" + htmlAttrEscape(aprs_callsign) + "' disabled></div>"
                      "<div class='frow'><label>AP WiFi Sifresi (en az 8 karakter)</label><input type='password' id='wpa' name='ap_pass' value='" + htmlAttrEscape(ap_pass) + "'></div>"
                      "<label style='display:flex;align-items:center;gap:8px;color:#334155;font-size:14px;font-weight:400;margin-bottom:12px'>"
                      "<input type='checkbox' onclick='document.getElementById(\"wpa\").type=this.checked?\"text\":\"password\"'> Sifre goster</label>"
                      "</fieldset>"
                      "<fieldset><legend>&#127760; Ag</legend>"
                      "<div class='frow'><label>Aktif Baglanti Tipi</label>"
                      "<select name='wifi_sel'>"
                      "<option value='0'" + String(wifi_sel == 0 ? " selected" : "") + ">Ev Interneti (WiFi)</option>"
                      "<option value='1'" + String(wifi_sel == 1 ? " selected" : "") + ">GSM Interneti (Mobil Hotspot)</option>"
                      "</select></div>"
                      "<div class='frow'><label>Ev WiFi SSID</label><input type='text' name='ssid' value='" + htmlAttrEscape(wifi_ssid) + "'></div>"
                      "<div class='frow'><label>Ev WiFi Sifre</label><input type='password' id='wp' name='pass' value='" + htmlAttrEscape(wifi_pass) + "'></div>"
                      "<label style='display:flex;align-items:center;gap:8px;color:#334155;font-size:14px;font-weight:400;margin-bottom:12px'>"
                      "<input type='checkbox' onclick='document.getElementById(\"wp\").type=this.checked?\"text\":\"password\"'> Sifre goster</label>"
                      "<div class='frow'><label>Ev WiFi Statik IP (bos=DHCP)</label><input type='text' name='sip' placeholder='192.168.1.100' value='" + htmlAttrEscape(static_ip) + "'></div>"
                      "<div class='frow'><label>Ag Gecidi (Gateway)</label><input type='text' name='sgw' placeholder='192.168.1.1' value='" + htmlAttrEscape(static_gw) + "'></div>"
                      "<div class='frow'><label>Alt Ag Maskesi (Subnet)</label><input type='text' name='ssn' placeholder='255.255.255.0' value='" + htmlAttrEscape(static_sn) + "'></div>"
                      "<div class='frow'><label>DNS Sunucusu</label><input type='text' name='sdns' placeholder='8.8.8.8' value='" + htmlAttrEscape(static_dns) + "'></div>"
                      "<div class='frow'><label>GSM WiFi SSID</label><input type='text' name='gsm_ssid' value='" + htmlAttrEscape(wifi_gsm_ssid) + "'></div>"
                      "<div class='frow'><label>GSM WiFi Sifre</label><input type='password' id='wpg' name='gsm_pass' value='" + htmlAttrEscape(wifi_gsm_pass) + "'></div>"
                      "<label style='display:flex;align-items:center;gap:8px;color:#334155;font-size:14px;font-weight:400;margin-bottom:12px'>"
                      "<input type='checkbox' onclick='document.getElementById(\"wpg\").type=this.checked?\"text\":\"password\"'> Sifre goster</label>"
                      "</fieldset>"
                      "<button type='submit' class='btn blue'>&#128190; Kaydet &amp; Yeniden Basla</button>"
                      "</form></div></body></html>";
        server.send(200, "text/html", html);
    });

    // ---- AYARLAR: ISTASYON ----
    server.on("/config/station", HTTP_GET, []() {
        if (!checkWebAuth()) return;
        String html = "<!DOCTYPE html><html lang='tr'><head><meta charset='UTF-8'>"
                      "<meta name='viewport' content='width=device-width,initial-scale=1'>"
                      "<title>Ayarlar - Istasyon</title>" + commonCSS() + "</head><body>" + navBar("cfg") +
                      "<div class='w'><h1>&#9881; Ayarlar</h1>" + configSubNav("station") +
                      "<form action='/save' method='POST'>"
                      "<input type='hidden' name='rt' value='station'>"
                      "<fieldset><legend>Istasyon</legend>"
                      "<div class='frow'><label>Cagri Isareti</label><input type='text' name='call' value='" + aprs_callsign + "'></div>"
                      "<p style='color:#64748b;font-size:13px;margin-top:-8px;margin-bottom:12px'>APRS-IS sunucu/port/passcode ayarlari artik ayri bir sekmede: <a href='/config/aprsis' style='color:#2563eb'>APRS-IS sekmesi</a>.</p>"
                      "<div class='frow'><label>Enlem (3955.30N)</label><input type='text' name='lat' value='" + aprs_lat + "'></div>"
                      "<div class='frow'><label>Boylam (03251.30E)</label><input type='text' name='lon' value='" + aprs_lon + "'></div>"
                      "<p style='color:#64748b;font-size:13px;margin-top:-8px;margin-bottom:12px'>"
                      "&#128506; Enlem/Boylam degerlerini bulmak icin "
                      "<a href='https://aprs.fi/#!lat=39.925533&lng=32.866287' target='_blank' rel='noopener' style='color:#2563eb'>aprs.fi haritasini</a> "
                      "acip istasyonunuzun konumuna gelin; adres cubugundaki '#!lat=...&lng=...' degerlerini alip "
                      "yukaridaki APRS formatina (dd mm.mm harf) cevirin.</p>"
                      "<div class='frow'><label>Sembol Tablo</label><input type='text' name='table' value='" + aprs_table + "' maxlength='1'></div>"
                      "<div class='frow'><label>Sembol Ikonu</label><input type='text' name='symbol' value='" + aprs_symbol + "' maxlength='1'></div>"
                      "<div class='frow'><label>Yorum</label><input type='text' name='comment' value='" + aprs_comment + "'></div>"
                      "<div class='frow'><label>Durum Metni</label><input type='text' name='status' value='" + aprs_status + "'></div>"
                      "<div class='frow'><label>Digi Path</label><input type='text' name='path' value='" + aprs_path + "'></div>"
                      "<div class='frow'><label>Beacon Aralik (dk, 0=kapali)</label><input type='number' name='beacon' value='" + String(beacon_interval) + "'></div>"
                      "<div class='frow'><label>Calisma Modu</label>"
                      "<select name='op_mode'>"
                      "<option value='0'" + String(op_mode == 0 ? " selected" : "") + ">Sadece i-Gate</option>"
                      "<option value='1'" + String(op_mode == 1 ? " selected" : "") + ">Sadece Digipeater</option>"
                      "<option value='2'" + String(op_mode == 2 ? " selected" : "") + ">I-Gate + Digipeater</option>"
                      "</select></div>"
                      "<div class='frow'><label>Calisma Suresi (saat)</label><input type='number' name='runtime' min='1' max='720' placeholder='1' value='" + String(run_duration_hour) + "'></div>"
                      "</fieldset>"
                      "<button type='submit' class='btn blue'>&#128190; Kaydet &amp; Yeniden Basla</button>"
                      "</form></div></body></html>";
        server.send(200, "text/html", html);
    });

    // ---- AYARLAR: APRS-IS ----
    // Sunucu/port/passcode ve canli baglanti/dogrulama durumu tek sekmede toplandi -
    // eskiden sunucu/port "Ag", passcode "Istasyon" sekmesindeydi, sorun teshisini zorlastiriyordu.
    server.on("/config/aprsis", HTTP_GET, []() {
        if (!checkWebAuth()) return;
        String html = "<!DOCTYPE html><html lang='tr'><head><meta charset='UTF-8'>"
                      "<meta name='viewport' content='width=device-width,initial-scale=1'>"
                      "<title>Ayarlar - APRS-IS</title>" + commonCSS() + "</head><body>" + navBar("cfg") +
                      "<div class='w'><h1>&#9881; Ayarlar</h1>" + configSubNav("aprsis") +
                      "<div class='card' style='margin-bottom:16px'>"
                      "<div class='ir'><span class='ik'>WiFi</span><span id='iswifi' class='badge wn'>...</span></div>"
                      "<div class='ir'><span class='ik'>APRS-IS Baglantisi</span><span id='isaprs' class='badge wn'>...</span></div>"
                      "</div>"
                      "<form action='/save' method='POST'>"
                      "<input type='hidden' name='rt' value='aprsis'>"
                      "<fieldset><legend>&#128246; APRS-IS Sunucu</legend>"
                      "<div class='frow'><label>Cagri Isareti</label><input type='text' value='" + htmlAttrEscape(aprs_callsign) + "' disabled></div>"
                      "<p style='color:#64748b;font-size:13px;margin-top:-8px;margin-bottom:12px'>Cagri isaretini degistirmek icin <a href='/config/station' style='color:#2563eb'>Istasyon sekmesini</a> kullanin.</p>"
                      "<div class='frow'><label>APRS Sunucu</label><input type='text' name='srv' value='" + htmlAttrEscape(aprs_server) + "'></div>"
                      "<div class='frow'><label>APRS Port</label><input type='number' name='port' value='" + String(aprs_port) + "'></div>"
                      "<div class='frow'><label>APRS Passcode</label><input type='text' name='code' value='" + htmlAttrEscape(aprs_pass) + "'></div>"
                      "<p style='color:#64748b;font-size:13px;margin-top:-8px;margin-bottom:12px'>"
                      "&#128273; Cagri isaretinize ait APRS-IS passcode'u bulmak icin "
                      "<a href='https://www.iz3mez.it/aprs-passcode/' target='_blank' rel='noopener' style='color:#2563eb'>iz3mez.it/aprs-passcode</a> "
                      "sayfasini kullanabilirsiniz. Callsign degistiyse passcode'u da guncellemeyi unutmayin - "
                      "aksi halde sunucu baglantiyi 'dogrulanmamis' (unverified) sayar ve paketleriniz gate edilmez.</p>"
                      "</fieldset>"
                      "<button type='submit' class='btn blue'>&#128190; Kaydet &amp; Yeniden Basla</button>"
                      "</form></div>"
                      "<script>function isu(){fetch('/api/stats').then(r=>r.json()).then(d=>{"
                      "var w=document.getElementById('iswifi');"
                      "w.textContent=d.wok?d.ssid+' ('+d.rssi+' dBm)':'Bagli degil';"
                      "w.className='badge '+(d.wok?'ok':'er');"
                      "var a=document.getElementById('isaprs');"
                      "if(d.op_mode==1){a.textContent='Pasif (Sadece Digipeater Modu)';a.className='badge wn';}"
                      "else if(!d.aprs){a.textContent='Bagli degil';a.className='badge er';}"
                      "else if(!d.aprsver){a.textContent='Bagli (DOGRULANMADI! Passcode kontrol edin)';a.className='badge wn';}"
                      "else{a.textContent='Bagli ve Dogrulandi';a.className='badge ok';}"
                      "}).catch(()=>{})}"
                      "isu();setInterval(isu,3000);</script>"
                      "</body></html>";
        server.send(200, "text/html", html);
    });

    // ---- AYARLAR: EKRAN ----
    server.on("/config/display", HTTP_GET, []() {
        if (!checkWebAuth()) return;
        String html = "<!DOCTYPE html><html lang='tr'><head><meta charset='UTF-8'>"
                      "<meta name='viewport' content='width=device-width,initial-scale=1'>"
                      "<title>Ayarlar - Ekran</title>" + commonCSS() + "</head><body>" + navBar("cfg") +
                      "<div class='w'><h1>&#9881; Ayarlar</h1>" + configSubNav("display") +
                      "<form action='/save' method='POST'>"
                      "<input type='hidden' name='rt' value='display'>"
                      "<fieldset><legend>Ekran</legend>"
                      "<div class='frow'><label>Ekran Tipi</label>"
                      "<select name='disptype'>"
                      "<option value='0'" + String(display_type == 0 ? " selected" : "") + ">Ekransiz</option>"
                      "<option value='1'" + String(display_type == 1 ? " selected" : "") + ">OLED 1.3\" (I2C)</option>"
                      "<option value='3'" + String(display_type == 3 ? " selected" : "") + ">OLED 0.96\" (I2C)</option>"
                      "<option value='2'" + String(display_type == 2 ? " selected" : "") + ">Nextion (UART)</option>"
                      "</select></div>"
                      "</fieldset>"
                      "<button type='submit' class='btn blue'>&#128190; Kaydet &amp; Yeniden Basla</button>"
                      "</form></div></body></html>";
        server.send(200, "text/html", html);
    });

    // ---- AYARLAR: RF/AGC ----
    server.on("/config/rf", HTTP_GET, []() {
        if (!checkWebAuth()) return;
        String html = "<!DOCTYPE html><html lang='tr'><head><meta charset='UTF-8'>"
                      "<meta name='viewport' content='width=device-width,initial-scale=1'>"
                      "<title>Ayarlar - RF/AGC</title>" + commonCSS() + "</head><body>" + navBar("cfg") +
                      "<div class='w'><h1>&#9881; Ayarlar</h1>" + configSubNav("rf") +
                      "<form action='/save' method='POST'>"
                      "<input type='hidden' name='rt' value='rf'>"
                      "<fieldset><legend>RX Hassasiyeti ve AGC</legend>"
                      "<div class='frow'><label>RX Hassasiyeti - Taban Esik (1-100, varsayilan 20)</label>"
                      "<input type='number' name='rxthresh' min='1' max='100' value='" + String(rx_threshold) + "'></div>"
                      "<p style='color:#64748b;font-size:13px;margin-top:-8px;margin-bottom:12px'>AGC'nin inemeyecegi taban deger. Dusuk = daha hassas ama gurultuye acik; yuksek = daha az hassas ama daha temiz.</p>"
                      "<div class='frow'><label>AGC Orani - Yuzde (1-90, varsayilan 35)</label>"
                      "<input type='number' name='agcratio' min='1' max='90' value='" + String(agc_ratio) + "'></div>"
                      "<p style='color:#64748b;font-size:13px;margin-top:-8px;margin-bottom:12px'>Karar esiginin sinyal zarfinin yuzde kaci olacagi. Ses seviyesi degisken (zayif/guclu istasyonlar karisik) ise dusurun; sabit ve guclu sinyalde yukseltip gurultuyu daha iyi eleyebilirsiniz.</p>"
                      "</fieldset>"
                      "<fieldset><legend>Bit-Zamanlama ve Tasiyici Kaybi</legend>"
                      "<div class='frow'><label>Senkron Toleransi - MAX_SYNC_ERRS (5-50, varsayilan 20)</label>"
                      "<input type='number' name='maxsyncerrs' min='5' max='50' value='" + String(max_sync_errs) + "'></div>"
                      "<p style='color:#64748b;font-size:13px;margin-top:-8px;margin-bottom:12px'>Bit zamanlamasindaki kaymaya ne kadar tolerans gosterilecegi. FT2D gibi baud kaymasi olan telsizlerde yuksek tutun; yuksek deger gurultude sahte/hayalet paket riskini artirir.</p>"
                      "<div class='frow'><label>Tasiyici Kaybi Esigi - Ornek (50-250, varsayilan 200)</label>"
                      "<input type='number' name='carrierloss' min='50' max='250' value='" + String(carrier_loss_samples) + "'></div>"
                      "<p style='color:#64748b;font-size:13px;margin-top:-8px;margin-bottom:12px'>Kanal bu kadar ornek boyunca sessiz kalirsa dinleme durumuna donulur (RF beacon/digipeat gonderiminin kilitlenmesini onler). Genelde varsayilan deger yeterlidir.</p>"
                      "</fieldset>"
                      "<button type='submit' class='btn blue'>&#128190; Kaydet &amp; Yeniden Basla</button>"
                      "</form></div></body></html>";
        server.send(200, "text/html", html);
    });

    // ---- AYARLAR: KARA LISTE ----
    server.on("/config/blacklist", HTTP_GET, []() {
        if (!checkWebAuth()) return;
        String html = "<!DOCTYPE html><html lang='tr'><head><meta charset='UTF-8'>"
                      "<meta name='viewport' content='width=device-width,initial-scale=1'>"
                      "<title>Ayarlar - Kara Liste</title>" + commonCSS() + "</head><body>" + navBar("cfg") +
                      "<div class='w'><h1>&#9881; Ayarlar</h1>" + configSubNav("blacklist") +
                      "<div class='card' style='border:2px solid #a78bfa;background:#f5f3ff;margin-bottom:14px'>"
                      "<div class='sv' style='color:#6d28d9'>" + String(blacklistBlockedCount) + "</div>"
                      "<div class='sl'>Bu Cihaz Acildigindan Beri Engellenen Paket</div></div>"
                      "<form action='/save' method='POST'>"
                      "<input type='hidden' name='rt' value='blacklist'>"
                      "<fieldset><legend>Kara Liste</legend>"
                      "<div class='frow'><label>Yasakli Cagri Isaretleri (virgulle ayirin, orn: TA1ABC,TA2XYZ-9)</label>"
                      "<input type='text' name='blacklist' placeholder='TA1ABC,TA2XYZ-9' value='" + blacklist_calls + "'></div>"
                      "<p style='color:#64748b;font-size:13px;margin-top:-8px;margin-bottom:12px'>Buraya yazilan cagri isaretlerinden gelen paketler APRS-IS'e gate edilmez ve digipeat edilmez. SSID'siz girilen bir kayit (orn 'TA1ABC') o cagrinin tum SSID varyantlarini kapsar.</p>"
                      "</fieldset>"
                      "<button type='submit' class='btn blue'>&#128190; Kaydet &amp; Yeniden Basla</button>"
                      "</form></div></body></html>";
        server.send(200, "text/html", html);
    });

    // ---- AYARLAR: SISTEM ----
    server.on("/config/system", HTTP_GET, []() {
        if (!checkWebAuth()) return;
        String html = "<!DOCTYPE html><html lang='tr'><head><meta charset='UTF-8'>"
                      "<meta name='viewport' content='width=device-width,initial-scale=1'>"
                      "<title>Ayarlar - Sistem</title>" + commonCSS() + "</head><body>" + navBar("cfg") +
                      "<div class='w'><h1>&#9881; Ayarlar</h1>" + configSubNav("system") +
                      "<form action='/save' method='POST'>"
                      "<input type='hidden' name='rt' value='system'>"
                      "<fieldset><legend>&#128268; Alt Sistemler</legend>"
                      "<p style='color:#64748b;font-size:13px;margin-bottom:12px'>AFSK (1200 Baud ses modemi) ve LoRa alt sistemlerini birbirinden bagimsiz olarak acip kapatabilirsiniz. Degisiklik, kaydettikten sonra cihaz yeniden baslayinca etkili olur.</p>"
                      "<label style='display:flex;align-items:center;gap:8px;color:#334155;font-size:15px;font-weight:500;margin-bottom:12px'>"
                      "<input type='checkbox' name='afsk_en' value='1'" + String(afsk_enabled ? " checked" : "") + " style='width:auto;margin:0'> AFSK i-Gate/Digipeater Aktif</label>"
                      "<label style='display:flex;align-items:center;gap:8px;color:#334155;font-size:15px;font-weight:500;margin-bottom:12px'>"
                      "<input type='checkbox' name='lora_en' value='1'" + String(EEPROM.read(EEPROM_ADDR_LORA_ENABLED) != 0 ? " checked" : "") + " style='width:auto;margin:0'> LoRa i-Gate/Digipeater Aktif</label>"
                      "<label style='display:flex;align-items:center;gap:8px;color:#334155;font-size:15px;font-weight:500;margin-bottom:12px'>"
                      "<input type='checkbox' name='weather_en' value='1'" + String(weather_cmd_enabled ? " checked" : "") + " style='width:auto;margin:0'> APRS Mesaji ile Hava Durumu Komutu Aktif</label>"
                      "<p style='color:#64748b;font-size:13px;margin-top:-8px;margin-bottom:12px'>Acikken, telsizden (RF) size adresli bir APRS mesaji \"IL ILCE HAVA\" (orn. \"ANKARA CANKAYA HAVA\") formatinda gelirse, cihaz internetten hava durumunu cekip gonderen cagri isaretine APRS mesaji ile otomatik cevap verir.</p>"
                      "<label style='display:flex;align-items:center;gap:8px;color:#334155;font-size:15px;font-weight:500;margin-bottom:12px'>"
                      "<input type='checkbox' name='oled_en' value='1'" + String(oled_power_en ? " checked" : "") + " style='width:auto;margin:0'> OLED Ekran Gucu Acik (GPIO15/SI2302)</label>"
                      "<p style='color:#64748b;font-size:13px;margin-top:-8px;margin-bottom:12px'>Kapatilirsa OLED'in gucu SI2302 MOSFET uzerinden tamamen kesilir (pil tasarrufu). Sistem her acildiginda bu kayitli tercihe gore baslar.</p>"
                      "<label style='display:flex;align-items:center;gap:8px;color:#334155;font-size:15px;font-weight:500;margin-bottom:12px'>"
                      "<input type='checkbox' name='nextion_en' value='1'" + String(nextion_power_en ? " checked" : "") + " style='width:auto;margin:0'> Nextion Ekran Gucu Acik (GPIO17/SI2302)</label>"
                      "<p style='color:#64748b;font-size:13px;margin-top:-8px;margin-bottom:12px'>Kapatilirsa Nextion'un gucu SI2302 MOSFET uzerinden tamamen kesilir. Kullanilan ekran tipinden (Ayarlar->Ekran) BAGIMSIZ bir guc anahtaridir - OLED secili iken Nextion'u da kapatip pil tasarrufu saglayabilirsiniz.</p>"
                      "<button type='submit' class='btn blue'>&#128190; Kaydet &amp; Yeniden Basla</button>"
                      "</fieldset></form>"
                      "<fieldset><legend>&#128230; Ayar Yedekleme</legend>"
                      "<p style='color:#64748b;font-size:13px;margin-bottom:12px'>Tum cihaz ayarlarini JSON dosyasi olarak yedekleyin veya daha once alinmis bir yedekten geri yukleyin.</p>"
                      "<a href='/api/backup'><button type='button' class='btn blue'>&#128190; Ayarlari Yedekle (JSON Indir)</button></a>"
                      "<div style='margin-top:14px'>"
                      "<label style='font-size:14px;font-weight:600;color:#334155;margin-bottom:8px;display:block'>&#128229; Yedekten Geri Yukle</label>"
                      "<div class='uz' id='rz' onclick='document.getElementById(\"rfi\").click()'>"
                      "<svg width='40' height='40' fill='none' stroke='#64748b' stroke-width='2' viewBox='0 0 24 24'>"
                      "<path d='M21 15v4a2 2 0 01-2 2H5a2 2 0 01-2-2v-4'/>"
                      "<polyline points='7 10 12 15 17 10'/><line x1='12' y1='15' x2='12' y2='3'/></svg>"
                      "<p>.json yedek dosyasini secin veya surukleyin</p>"
                      "<div class='fn' id='rfn'>Dosya secilmedi</div></div>"
                      "<input type='file' id='rfi' accept='.json' style='display:none'>"
                      "<div class='pw' id='rpw'><div id='rpb'></div></div>"
                      "<button class='btn blue' id='rb' onclick='doRestore()' disabled>&#9658; Geri Yukle</button>"
                      "<div id='rres'></div>"
                      "</div>"
                      "</fieldset>"
                      // Pusula kartindaki APRS sembol ikonlari icin tek sprite dosyasi (LittleFS,
                      // bkz. /api/compass) - ikon testi yaparken her seferinde USB ile yeniden
                      // yukleme yapmak yerine web'den direkt degistirilebilsin diye eklendi.
                      "<fieldset style='margin-top:14px'><legend>&#128444; Pusula Ikon Sprite'i</legend>"
                      "<p style='color:#64748b;font-size:13px;margin-bottom:12px'>Pusula kartindaki APRS sembol ikonlarinin kaynagi (16x6 hucreli tek PNG, hucre basina 32x32). Yeni bir sprite.png yukleyip cihazi USB'ye baglamadan guncelleyebilirsiniz - cihaz yeniden baslatmaya gerek yoktur.</p>"
                      "<div class='uz' id='spz' onclick='document.getElementById(\"spfi\").click()'>"
                      "<svg width='40' height='40' fill='none' stroke='#64748b' stroke-width='2' viewBox='0 0 24 24'>"
                      "<path d='M21 15v4a2 2 0 01-2 2H5a2 2 0 01-2-2v-4'/>"
                      "<polyline points='17 8 12 3 7 8'/><line x1='12' y1='3' x2='12' y2='15'/></svg>"
                      "<p>sprite.png dosyasini secin veya surukleyin</p>"
                      "<div class='fn' id='spfn'>Dosya secilmedi</div></div>"
                      "<input type='file' id='spfi' accept='.png' style='display:none'>"
                      "<div class='pw' id='sppw'><div id='sppb'></div></div>"
                      "<button class='btn blue' id='spb' onclick='doSpriteUpload()' disabled>&#9658; Sprite'i Yukle</button>"
                      "<div id='spres'></div>"
                      "</fieldset>"
                      // Alternatif tablo ('\') icin AYRI sprite - birincil tabloyla (yukarida)
                      // AYNI 16x6/32x32 duzeninde ama farkli ikon setini tasir (bkz. /api/compass
                      // icon_alt alani, Afsk_web_dashboard.cpp handleApiCompass notu).
                      "<fieldset style='margin-top:14px'><legend>&#128444; Pusula Ikon Sprite'i (Alternatif Tablo \\)</legend>"
                      "<p style='color:#64748b;font-size:13px;margin-bottom:12px'>APRS sembol tablosu '\\' (alternatif tablo) icin ikon kaynagi - yukaridakiyle AYNI 16x6 hucreli/32x32 duzen, sadece farkli semboller. Yuklenmezse alternatif tablo sembolleri otomatik olarak metin rozetine (orn. '\\P') geri duser.</p>"
                      "<div class='uz' id='saz' onclick='document.getElementById(\"safi\").click()'>"
                      "<svg width='40' height='40' fill='none' stroke='#64748b' stroke-width='2' viewBox='0 0 24 24'>"
                      "<path d='M21 15v4a2 2 0 01-2 2H5a2 2 0 01-2-2v-4'/>"
                      "<polyline points='17 8 12 3 7 8'/><line x1='12' y1='3' x2='12' y2='15'/></svg>"
                      "<p>sprite_alt.png dosyasini secin veya surukleyin</p>"
                      "<div class='fn' id='safn'>Dosya secilmedi</div></div>"
                      "<input type='file' id='safi' accept='.png' style='display:none'>"
                      "<div class='pw' id='sapw'><div id='sapb'></div></div>"
                      "<button class='btn blue' id='sab' onclick='doSpriteAltUpload()' disabled>&#9658; Sprite'i Yukle</button>"
                      "<div id='sares'></div>"
                      "</fieldset>"
                      "<fieldset style='margin-top:14px'><legend>Tehlikeli Islemler</legend>"
                      "<a href='/reset_eeprom' onclick='return confirm(\"EEPROM bilgileri silinsin mi? Bu islem geri alinamaz, tum ayarlar fabrika durumuna donecek!\")'>"
                      "<button type='button' class='btn red2'>&#128465; EEPROM Bilgilerini Temizle</button></a>"
                      "</fieldset>"
                      "</div>"
                      "<script>"
                      "var rfi=document.getElementById('rfi');"
                      "rfi.onchange=function(){"
                      "document.getElementById('rfn').textContent=this.files[0]?this.files[0].name:'Dosya secilmedi';"
                      "document.getElementById('rb').disabled=!this.files[0];"
                      "document.getElementById('rz').style.borderColor=this.files[0]?'#2563eb':'#94a3b8';"
                      "};"
                      "function doRestore(){"
                      "var f=rfi.files[0];if(!f)return;"
                      "if(!confirm('Mevcut tum ayarlar yedek dosyasindaki degerlerle degistirilecek ve cihaz yeniden baslatilacak. Devam edilsin mi?'))return;"
                      "var reader=new FileReader();"
                      "reader.onload=function(e){"
                      "try{var j=JSON.parse(e.target.result);}catch(ex){document.getElementById('rres').innerHTML=\"<div class='card msg'><div class='ic' style='color:#dc2626'>&#10007;</div><h2 style='color:#dc2626'>Hatali Dosya</h2><p>JSON formati gecersiz.</p></div>\";return;}"
                      "if(!j.settings){document.getElementById('rres').innerHTML=\"<div class='card msg'><div class='ic' style='color:#dc2626'>&#10007;</div><h2 style='color:#dc2626'>Hatali Dosya</h2><p>Gecerli bir yedek dosyasi degil.</p></div>\";return;}"
                      "document.getElementById('rb').disabled=true;"
                      "document.getElementById('rpw').style.display='block';"
                      "document.getElementById('rpb').style.width='50%';"
                      "var xhr=new XMLHttpRequest();"
                      "xhr.open('POST','/api/restore');"
                      "xhr.setRequestHeader('Content-Type','application/json');"
                      "xhr.onload=function(){"
                      "document.getElementById('rpb').style.width='100%';"
                      "document.getElementById('rres').innerHTML=xhr.responseText;"
                      "if(xhr.responseText.indexOf('Basarili')!==-1){"
                      "setTimeout(function(){var tries=0;var iv=setInterval(function(){tries++;fetch('/',{cache:'no-store'}).then(function(r){if(r.ok){clearInterval(iv);window.location='/config/system';}}).catch(function(){});if(tries>60){clearInterval(iv);window.location='/config/system';}},2000);},3000);"
                      "}};"
                      "xhr.send(e.target.result);"
                      "};"
                      "reader.readAsText(f);"
                      "}"
                      "var spfi=document.getElementById('spfi');"
                      "spfi.onchange=function(){"
                      "document.getElementById('spfn').textContent=this.files[0]?this.files[0].name:'Dosya secilmedi';"
                      "document.getElementById('spb').disabled=!this.files[0];"
                      "document.getElementById('spz').style.borderColor=this.files[0]?'#2563eb':'#94a3b8';"
                      "};"
                      "function doSpriteUpload(){"
                      "var f=spfi.files[0];if(!f)return;"
                      "var fd=new FormData();fd.append('sprite',f);"
                      "document.getElementById('spb').disabled=true;"
                      "document.getElementById('sppw').style.display='block';"
                      "document.getElementById('sppb').style.width='0%';"
                      "var xhr=new XMLHttpRequest();"
                      "xhr.open('POST','/api/icon_upload');"
                      "xhr.upload.onprogress=function(e){if(e.lengthComputable){var p=Math.round(e.loaded/e.total*100);document.getElementById('sppb').style.width=p+'%';}};"
                      "xhr.onload=function(){"
                      "document.getElementById('spb').disabled=false;"
                      "document.getElementById('spres').innerHTML=xhr.responseText;"
                      "};"
                      "xhr.onerror=function(){document.getElementById('spb').disabled=false;document.getElementById('spres').innerHTML=\"<p style='color:#dc2626'>Baglanti hatasi.</p>\";};"
                      "xhr.send(fd);"
                      "}"
                      "var safi=document.getElementById('safi');"
                      "safi.onchange=function(){"
                      "document.getElementById('safn').textContent=this.files[0]?this.files[0].name:'Dosya secilmedi';"
                      "document.getElementById('sab').disabled=!this.files[0];"
                      "document.getElementById('saz').style.borderColor=this.files[0]?'#2563eb':'#94a3b8';"
                      "};"
                      "function doSpriteAltUpload(){"
                      "var f=safi.files[0];if(!f)return;"
                      "var fd=new FormData();fd.append('sprite',f);"
                      "document.getElementById('sab').disabled=true;"
                      "document.getElementById('sapw').style.display='block';"
                      "document.getElementById('sapb').style.width='0%';"
                      "var xhr=new XMLHttpRequest();"
                      "xhr.open('POST','/api/icon_alt_upload');"
                      "xhr.upload.onprogress=function(e){if(e.lengthComputable){var p=Math.round(e.loaded/e.total*100);document.getElementById('sapb').style.width=p+'%';}};"
                      "xhr.onload=function(){"
                      "document.getElementById('sab').disabled=false;"
                      "document.getElementById('sares').innerHTML=xhr.responseText;"
                      "};"
                      "xhr.onerror=function(){document.getElementById('sab').disabled=false;document.getElementById('sares').innerHTML=\"<p style='color:#dc2626'>Baglanti hatasi.</p>\";};"
                      "xhr.send(fd);"
                      "}"
                      "</script>"
                      "</body></html>";
        server.send(200, "text/html", html);
    });

    // ---- IKON SPRITE YUKLEME (LittleFS /icons/sprite.png - USB'ye gerek kalmadan guncelleme) ----
    server.on("/api/icon_upload", HTTP_POST, []() {
        bool ok = !iconUploadError;
        server.send(200, "text/html", ok
            ? "<p style='color:#059669;font-weight:600'>&#10003; Sprite guncellendi! Pusula karti bir sonraki yenilemede yeni ikonlari kullanacak.</p>"
            : "<p style='color:#dc2626;font-weight:600'>&#10007; Yukleme basarisiz - dosya yazilamadi.</p>");
    }, []() {
        HTTPUpload& upload = server.upload();
        static File iconUploadFile;
        if (upload.status == UPLOAD_FILE_START) {
            if (!checkWebAuthSilent()) { iconUploadError = true; return; }
            iconUploadError = false;
            LittleFS.mkdir("/icons");
            // Dogrudan hedef dosyaya yazilir - LittleFS'in tek dosyalik butce (128KB bolum,
            // sprite ~28KB) sayesinde gecici dosya + rename adimina gerek yok, eski dosyanin
            // uzerine yazilir (aciksa once kapatilip yeniden acilir).
            iconUploadFile = LittleFS.open("/icons/sprite.png", "w");
            if (!iconUploadFile) {
                Serial.println("[IconUpload] /icons/sprite.png acilamadi.");
                iconUploadError = true;
            }
        } else if (upload.status == UPLOAD_FILE_WRITE) {
            if (iconUploadFile) {
                if (iconUploadFile.write(upload.buf, upload.currentSize) != upload.currentSize) {
                    iconUploadError = true;
                }
            }
        } else if (upload.status == UPLOAD_FILE_END) {
            if (iconUploadFile) {
                iconUploadFile.close();
                Serial.printf("[IconUpload] Tamamlandi: %u bayt\n", upload.totalSize);
            }
        }
    });

    // ---- ALTERNATIF TABLO ('\') IKON SPRITE YUKLEME (LittleFS /icons/sprite_alt.png) ----
    // Birincil tablo sprite'iyla (yukarida) AYNI format/boyut (16x6 hucre, hucre basina 32x32,
    // idx = sembol_kodu - '!' = satir*16+sutun) - SADECE farkli bir APRS sembol tablosunun
    // (aprs_table karakteri '\' oldugunda) gorsellerini icerir. /api/compass bu dosyanin
    // var olup olmadigina gore degil, SADECE p.symTable degerine gore hangi sprite'in
    // kullanilacagini (icon_tbl alani) bildirir - dosya yoksa tarayici 404 alir ve
    // istemci tarafi zaten metin rozetine (sym_t/sym_c) geri duser (ayni eski davranis).
    server.on("/api/icon_alt_upload", HTTP_POST, []() {
        bool ok = !iconAltUploadError;
        server.send(200, "text/html", ok
            ? "<p style='color:#059669;font-weight:600'>&#10003; Alternatif tablo sprite'i guncellendi! Pusula karti bir sonraki yenilemede yeni ikonlari kullanacak.</p>"
            : "<p style='color:#dc2626;font-weight:600'>&#10007; Yukleme basarisiz - dosya yazilamadi.</p>");
    }, []() {
        HTTPUpload& upload = server.upload();
        static File iconAltUploadFile;
        if (upload.status == UPLOAD_FILE_START) {
            if (!checkWebAuthSilent()) { iconAltUploadError = true; return; }
            iconAltUploadError = false;
            LittleFS.mkdir("/icons");
            iconAltUploadFile = LittleFS.open("/icons/sprite_alt.png", "w");
            if (!iconAltUploadFile) {
                Serial.println("[IconAltUpload] /icons/sprite_alt.png acilamadi.");
                iconAltUploadError = true;
            }
        } else if (upload.status == UPLOAD_FILE_WRITE) {
            if (iconAltUploadFile) {
                if (iconAltUploadFile.write(upload.buf, upload.currentSize) != upload.currentSize) {
                    iconAltUploadError = true;
                }
            }
        } else if (upload.status == UPLOAD_FILE_END) {
            if (iconAltUploadFile) {
                iconAltUploadFile.close();
                Serial.printf("[IconAltUpload] Tamamlandi: %u bayt\n", upload.totalSize);
            }
        }
    });

    // ---- SAVE HANDLER ----
    server.on("/save", HTTP_POST, []() {
        if (!checkWebAuth()) return;
        if (server.hasArg("ssid"))     wifi_ssid       = server.arg("ssid");
        if (server.hasArg("pass"))     wifi_pass       = server.arg("pass");
        if (server.hasArg("gsm_ssid")) wifi_gsm_ssid   = server.arg("gsm_ssid");
        if (server.hasArg("gsm_pass")) wifi_gsm_pass   = server.arg("gsm_pass");
        if (server.hasArg("wifi_sel")) wifi_sel        = server.arg("wifi_sel").toInt();
        if (server.hasArg("ap_pass")) {
            String tmp = server.arg("ap_pass");
            if (tmp.length() >= 8) ap_pass = tmp; // ESP32 AP sifre minimum 8 karakter
        }
        if (server.hasArg("call"))     aprs_callsign   = server.arg("call");
        if (server.hasArg("code"))     aprs_pass       = server.arg("code");
        if (server.hasArg("srv"))      aprs_server     = server.arg("srv");
        if (server.hasArg("port"))     aprs_port       = server.arg("port").toInt();
        if (server.hasArg("lat"))      aprs_lat        = server.arg("lat");
        if (server.hasArg("lon"))      aprs_lon        = server.arg("lon");
        if (server.hasArg("table"))    aprs_table      = server.arg("table");
        if (server.hasArg("symbol"))   aprs_symbol     = server.arg("symbol");
        if (server.hasArg("comment"))  aprs_comment    = server.arg("comment");
        if (server.hasArg("status"))   aprs_status     = server.arg("status");
        if (server.hasArg("path"))     aprs_path       = server.arg("path");
        if (server.hasArg("beacon"))   beacon_interval = server.arg("beacon").toInt();
        if (server.hasArg("op_mode"))  op_mode         = server.arg("op_mode").toInt();
        if (server.hasArg("sip"))      static_ip       = server.arg("sip");
        if (server.hasArg("sgw"))      static_gw       = server.arg("sgw");
        if (server.hasArg("ssn"))      static_sn       = server.arg("ssn");
        if (server.hasArg("sdns"))     static_dns      = server.arg("sdns");
        if (server.hasArg("runtime"))  run_duration_hour = server.arg("runtime").toInt();
        if (run_duration_hour < 1 || run_duration_hour > 720) run_duration_hour = 1;
        if (server.hasArg("disptype")) display_type = server.arg("disptype").toInt();
        if (display_type < 0 || display_type > 3) display_type = DISPLAY_NONE;
        if (server.hasArg("rxthresh"))  rx_threshold = server.arg("rxthresh").toInt();
        if (rx_threshold < 1 || rx_threshold > 100) rx_threshold = 20;
        if (server.hasArg("agcratio"))  agc_ratio = server.arg("agcratio").toInt();
        if (agc_ratio < 1 || agc_ratio > 90) agc_ratio = 35;
        if (server.hasArg("maxsyncerrs")) max_sync_errs = server.arg("maxsyncerrs").toInt();
        if (max_sync_errs < 5 || max_sync_errs > 50) max_sync_errs = 20;
        if (server.hasArg("carrierloss")) carrier_loss_samples = server.arg("carrierloss").toInt();
        if (carrier_loss_samples < 50 || carrier_loss_samples > 250) carrier_loss_samples = 200;
        if (server.hasArg("blacklist")) {
            blacklist_calls = server.arg("blacklist");
            blacklist_calls.toUpperCase();
            if (blacklist_calls.length() > EEPROM_LEN_BLACKLIST - 1) blacklist_calls = blacklist_calls.substring(0, EEPROM_LEN_BLACKLIST - 1);
        }
        digipeat_en = (op_mode == 1 || op_mode == 2);
        eepromLock(); // bu buyuk ayar bloğu + commit TEK atomik islem (bkz. eeprom_mutex.h)
        eepromWriteStringSafe(EEPROM_ADDR_WIFI1,    wifi_ssid.c_str(),     EEPROM_LEN_WIFI1);
        eepromWriteStringSafe(EEPROM_ADDR_PASS1,    wifi_pass.c_str(),     EEPROM_LEN_PASS1);
        eepromWriteStringSafe(EEPROM_ADDR_WIFI_GSM, wifi_gsm_ssid.c_str(), EEPROM_LEN_WIFI_GSM);
        eepromWriteStringSafe(EEPROM_ADDR_PASS_GSM, wifi_gsm_pass.c_str(), EEPROM_LEN_PASS_GSM);
        char buf[16];
        snprintf(buf, sizeof(buf), "%d", wifi_sel);
        eepromWriteStringSafe(EEPROM_ADDR_WIFI_SEL, buf,                  EEPROM_LEN_WIFI_SEL);
        snprintf(buf, sizeof(buf), "%d", op_mode);
        eepromWriteStringSafe(EEPROM_ADDR_OP_MODE, buf,                   EEPROM_LEN_OP_MODE);
        eepromWriteStringSafe(EEPROM_ADDR_CALLSIGN, aprs_callsign.c_str(), EEPROM_LEN_CALLSIGN);
        eepromWriteStringSafe(EEPROM_ADDR_PASS,     aprs_pass.c_str(),     EEPROM_LEN_PASS);
        eepromWriteStringSafe(EEPROM_ADDR_SERVER,   aprs_server.c_str(),   EEPROM_LEN_SERVER);
        snprintf(buf, sizeof(buf), "%d", aprs_port);
        eepromWriteStringSafe(EEPROM_ADDR_PORT,    buf,                   EEPROM_LEN_PORT);
        eepromWriteStringSafe(EEPROM_ADDR_LATI,    aprs_lat.c_str(),      EEPROM_LEN_LATI);
        eepromWriteStringSafe(EEPROM_ADDR_LONG,    aprs_lon.c_str(),      EEPROM_LEN_LONG);
        eepromWriteStringSafe(EEPROM_ADDR_TABLO,   aprs_table.c_str(),    EEPROM_LEN_TABLO);
        eepromWriteStringSafe(EEPROM_ADDR_ICON,    aprs_symbol.c_str(),   EEPROM_LEN_ICON);
        eepromWriteStringSafe(EEPROM_ADDR_COMMENT, aprs_comment.c_str(),  EEPROM_LEN_COMMENT);
        eepromWriteStringSafe(EEPROM_ADDR_STATUS,  aprs_status.c_str(),   EEPROM_LEN_STATUS);
        eepromWriteStringSafe(EEPROM_ADDR_PATH,    aprs_path.c_str(),     EEPROM_LEN_PATH);
        snprintf(buf, sizeof(buf), "%d", beacon_interval);
        eepromWriteStringSafe(EEPROM_ADDR_TIME, buf, EEPROM_LEN_TIME);
        snprintf(buf, sizeof(buf), "%d", digipeat_en ? 1 : 0);
        eepromWriteStringSafe(EEPROM_ADDR_DIGI, buf, EEPROM_LEN_DIGI);
        eepromWriteStringSafe(EEPROM_ADDR_STATIC_IP,  static_ip.c_str(),  EEPROM_LEN_STATIC_IP);
        eepromWriteStringSafe(EEPROM_ADDR_STATIC_GW,  static_gw.c_str(),  EEPROM_LEN_STATIC_IP);
        eepromWriteStringSafe(EEPROM_ADDR_STATIC_SN,  static_sn.c_str(),  EEPROM_LEN_STATIC_IP);
        eepromWriteStringSafe(EEPROM_ADDR_STATIC_DNS, static_dns.c_str(), EEPROM_LEN_STATIC_IP);
        snprintf(buf, sizeof(buf), "%d", run_duration_hour);
        eepromWriteStringSafe(EEPROM_ADDR_RUNTIME, buf, EEPROM_LEN_RUNTIME);
        snprintf(buf, sizeof(buf), "%d", display_type);
        eepromWriteStringSafe(EEPROM_ADDR_DISPLAY_TYPE, buf, EEPROM_LEN_DISPLAY_TYPE);
        snprintf(buf, sizeof(buf), "%d", rx_threshold);
        eepromWriteStringSafe(EEPROM_ADDR_RX_THRESH, buf, EEPROM_LEN_RX_THRESH);
        snprintf(buf, sizeof(buf), "%d", agc_ratio);
        eepromWriteStringSafe(EEPROM_ADDR_AGC_RATIO, buf, EEPROM_LEN_AGC_RATIO);
        snprintf(buf, sizeof(buf), "%d", max_sync_errs);
        eepromWriteStringSafe(EEPROM_ADDR_MAX_SYNC_ERRS, buf, EEPROM_LEN_MAX_SYNC_ERRS);
        snprintf(buf, sizeof(buf), "%d", carrier_loss_samples);
        eepromWriteStringSafe(EEPROM_ADDR_CARRIER_LOSS, buf, EEPROM_LEN_CARRIER_LOSS);
        eepromWriteStringSafe(EEPROM_ADDR_BLACKLIST, blacklist_calls.c_str(), EEPROM_LEN_BLACKLIST);
        // ap_ssid degiskeni sadece setup()'ta (boot aninda) aprs_callsign'dan hesaplanir; bu
        // istekte kullanici cagri isaretini degistirmis olabilir ama ap_ssid henuz guncellenmedi
        // (zaten birazdan ESP.restart() ile setup() tekrar calisip dogru degeri hesaplayacak).
        // EEPROM'a bayat ap_ssid yerine dogrudan guncel aprs_callsign yazilir, boylece "AP SSID
        // EEPROM'da kayitli" alani her zaman gercek kaynakla (aprs_callsign) tutarli kalir.
        eepromWriteStringSafe(EEPROM_ADDR_AP_SSID, aprs_callsign.c_str(), EEPROM_LEN_AP_SSID);
        eepromWriteStringSafe(EEPROM_ADDR_AP_PASS, ap_pass.c_str(), EEPROM_LEN_AP_PASS);
        // ONEMLI: afsk_en/lora_en checkbox'lari SADECE Sistem sayfasindaki formda var.
        // Bu /save rotasi TUM ayar sayfalari (Network/Istasyon/APRS-IS/...) tarafindan
        // ORTAK kullanildigindan, rt=='system' kontrolu OLMADAN "server.hasArg(afsk_en)"
        // her zaman false donup, kullanici baska bir sekmeyi kaydettiginde bu iki alt
        // sistemi FARKINDA OLMADAN kapatirdi (checkbox isaretsizmis gibi yorumlanir).
        if (server.hasArg("rt") && server.arg("rt") == "system") {
            afsk_enabled = server.hasArg("afsk_en");
            bool loraEn  = server.hasArg("lora_en");
            weather_cmd_enabled = server.hasArg("weather_en");
            setOledPower(server.hasArg("oled_en")); // pinMode/digitalWrite'i hemen uygular (restart beklemeden)
            setNextionPower(server.hasArg("nextion_en"));
            EEPROM.write(EEPROM_ADDR_AFSK_ENABLED, afsk_enabled ? 1 : 0);
            EEPROM.write(EEPROM_ADDR_LORA_ENABLED, loraEn ? 1 : 0);
            EEPROM.write(EEPROM_ADDR_WEATHER_CMD_EN, weather_cmd_enabled ? 1 : 0);
            EEPROM.write(EEPROM_ADDR_OLED_POWER_EN, oled_power_en ? 1 : 0);
            EEPROM.write(EEPROM_ADDR_NEXTION_POWER_EN, nextion_power_en ? 1 : 0);
            Serial.print("[WEB] Alt sistemler: AFSK=");
            Serial.print(afsk_enabled ? "Aktif" : "Pasif");
            Serial.print(", LoRa=");
            Serial.print(loraEn ? "Aktif" : "Pasif");
            Serial.print(", HavaKomutu=");
            Serial.print(weather_cmd_enabled ? "Aktif" : "Pasif");
            Serial.print(", OLED=");
            Serial.print(oled_power_en ? "Acik" : "Kapali");
            Serial.print(", Nextion=");
            Serial.println(nextion_power_en ? "Acik" : "Kapali");
        }
        eepromCommitSafe();
        eepromUnlock();
        Serial.println("[WEB] Settings saved to EEPROM.");
        String returnTab = server.hasArg("rt") ? server.arg("rt") : "network";
        server.send(200, "text/html",
            "<!DOCTYPE html><html><head>" + commonCSS() + "</head><body>" + navBar("cfg") +
            "<div class='w'><div class='card msg'><div class='ic'>&#10003;</div>"
            "<h2>Kaydedildi!</h2><p>ESP32 yeniden baslatiliyor...</p></div></div>"
            "<script>setTimeout(()=>window.location='/config/" + returnTab + "',8000);</script></body></html>");
        rebootDisplayRequested.store(true, std::memory_order_release);
        delay(1000);
        ESP.restart();
    });

    // ---- REBOOT ----
    server.on("/reboot", HTTP_GET, []() {
        if (!checkWebAuth()) return;
        server.send(200, "text/html",
            "<!DOCTYPE html><html><head>" + commonCSS() +
            "<meta http-equiv='refresh' content='8;url=/'></head><body>" + navBar("") +
            "<div class='w'><div class='card msg'><div class='ic'>&#128260;</div>"
            "<h2>Yeniden Baslatiliyor...</h2>"
            "<p>8 saniye sonra otomatik yonlendirileceksiniz.</p>"
            "</div></div></body></html>");
        rebootDisplayRequested.store(true, std::memory_order_release);
        delay(500);
        ESP.restart();
    });

    // ---- EEPROM RESET ----
    server.on("/reset_eeprom", HTTP_GET, []() {
        if (!checkWebAuth()) return;
        server.send(200, "text/html",
            "<!DOCTYPE html><html><head>" + commonCSS() +
            "<meta http-equiv='refresh' content='8;url=/config'></head><body>" + navBar("") +
            "<div class='w'><div class='card msg'><div class='ic'>&#128465;</div>"
            "<h2>EEPROM Temizlendi!</h2>"
            "<p>Tum ayarlar silindi. ESP32 yeniden baslatiliyor...</p>"
            "</div></div></body></html>");
        eepromLock();
        // COMBINED_EEPROM_SIZE (2048) kullanilir, SADECE AFSK'nin kendi bolgesi olan
        // EEPROM_SIZE (1200) degil - aksi halde LoRa'nin ayarlari (callsign/WiFi/radio
        // parametreleri, LORA_EEPROM_BASE'den itibaren) "Tum ayarlar silindi" mesajina
        // ragmen sessizce korunurdu (bkz. config.h COMBINED_EEPROM_SIZE notu).
        for (uint16_t i = 0; i < COMBINED_EEPROM_SIZE; i++) EEPROM.write(i, 0xFF);
        eepromCommitSafe();
        eepromUnlock();
        Serial.println("[WEB] EEPROM temizlendi, yeniden baslatiliyor.");
        rebootDisplayRequested.store(true, std::memory_order_release);
        delay(500);
        ESP.restart();
    });

    // ---- BACKUP (JSON EXPORT) ----
    server.on("/api/backup", HTTP_GET, []() {
        if (!checkWebAuth()) return;
        String json = "{\n";
        json += "  \"firmware\": \"" + String(FIRMWARE_VERSION) + "\",\n";
        json += "  \"callsign\": \"" + jsStrEscape(aprs_callsign) + "\",\n";
        // Basit tarih/saat: uptime kullanilir (NTP her zaman mevcut olmayabilir)
        json += "  \"uptime\": \"" + getUptimeString() + "\",\n";
        json += "  \"settings\": {\n";
        // Ag
        json += "    \"wifi_ssid\": \"" + jsStrEscape(wifi_ssid) + "\",\n";
        json += "    \"wifi_pass\": \"" + jsStrEscape(wifi_pass) + "\",\n";
        json += "    \"wifi_gsm_ssid\": \"" + jsStrEscape(wifi_gsm_ssid) + "\",\n";
        json += "    \"wifi_gsm_pass\": \"" + jsStrEscape(wifi_gsm_pass) + "\",\n";
        json += "    \"wifi_sel\": " + String(wifi_sel) + ",\n";
        json += "    \"static_ip\": \"" + jsStrEscape(static_ip) + "\",\n";
        json += "    \"static_gw\": \"" + jsStrEscape(static_gw) + "\",\n";
        json += "    \"static_sn\": \"" + jsStrEscape(static_sn) + "\",\n";
        json += "    \"static_dns\": \"" + jsStrEscape(static_dns) + "\",\n";
        // Istasyon
        json += "    \"aprs_callsign\": \"" + jsStrEscape(aprs_callsign) + "\",\n";
        json += "    \"aprs_lat\": \"" + jsStrEscape(aprs_lat) + "\",\n";
        json += "    \"aprs_lon\": \"" + jsStrEscape(aprs_lon) + "\",\n";
        json += "    \"aprs_table\": \"" + jsStrEscape(aprs_table) + "\",\n";
        json += "    \"aprs_symbol\": \"" + jsStrEscape(aprs_symbol) + "\",\n";
        json += "    \"aprs_comment\": \"" + jsStrEscape(aprs_comment) + "\",\n";
        json += "    \"aprs_status\": \"" + jsStrEscape(aprs_status) + "\",\n";
        json += "    \"aprs_path\": \"" + jsStrEscape(aprs_path) + "\",\n";
        json += "    \"beacon_interval\": " + String(beacon_interval) + ",\n";
        json += "    \"op_mode\": " + String(op_mode) + ",\n";
        json += "    \"run_duration_hour\": " + String(run_duration_hour) + ",\n";
        // APRS-IS
        json += "    \"aprs_pass\": \"" + jsStrEscape(aprs_pass) + "\",\n";
        json += "    \"aprs_server\": \"" + jsStrEscape(aprs_server) + "\",\n";
        json += "    \"aprs_port\": " + String(aprs_port) + ",\n";
        // RF/AGC
        json += "    \"rx_threshold\": " + String(rx_threshold) + ",\n";
        json += "    \"agc_ratio\": " + String(agc_ratio) + ",\n";
        json += "    \"max_sync_errs\": " + String(max_sync_errs) + ",\n";
        json += "    \"carrier_loss_samples\": " + String(carrier_loss_samples) + ",\n";
        // Ekran
        json += "    \"display_type\": " + String(display_type) + ",\n";
        // Kara Liste
        json += "    \"blacklist\": \"" + jsStrEscape(blacklist_calls) + "\",\n";
        // AP
        json += "    \"ap_ssid\": \"" + jsStrEscape(ap_ssid) + "\",\n";
        json += "    \"ap_pass\": \"" + jsStrEscape(ap_pass) + "\",\n";
        // Bulten on-ayarlari
        json += "    \"bulletin_slots\": [\n";
        for (uint8_t i = 0; i < BLN_PRESET_COUNT; i++) {
            json += "      {\"num\": \"" + jsStrEscape(bulletin_slot[i]) + "\", \"text\": \"" + jsStrEscape(bulletin_text[i]) + "\"}";
            if (i < BLN_PRESET_COUNT - 1) json += ",";
            json += "\n";
        }
        json += "    ],\n";
        json += "    \"bulletin_auto_en\": " + String(bulletin_auto_en ? "true" : "false") + ",\n";
        json += "    \"bulletin_auto_interval\": " + String(bulletin_auto_interval) + "\n";
        json += "  }\n";
        json += "}";
        // Dosya adi: aprs_backup_CALLSIGN.json
        String filename = "aprs_backup_" + aprs_callsign + ".json";
        server.sendHeader("Content-Disposition", "attachment; filename=\"" + filename + "\"");
        server.send(200, "application/json", json);
        Serial.println("[WEB] Ayar yedegi indirildi.");
    });

    // ---- RESTORE (JSON IMPORT) ----
    server.on("/api/restore", HTTP_POST, []() {
        if (!checkWebAuth()) return;
        String body = server.arg("plain");
        if (body.length() < 10 || body.indexOf("\"settings\"") < 0) {
            server.send(400, "text/html",
                "<div class='card msg'><div class='ic' style='color:#dc2626'>&#10007;</div>"
                "<h2 style='color:#dc2626'>Hata</h2><p>Gecerli bir yedek dosyasi degil.</p></div>");
            return;
        }
        // Manuel JSON parse: her alan icin "key": "value" veya "key": number kalibini arar.
        // jsStrEscape ile encode edilen tek-tirnakli escape'ler burada sorun olmaz cunku
        // JSON cift-tirnak kullanir ve jsStrEscape sadece tek tirnaklari escape eder.
        auto jsonStr = [&](const char* key) -> String {
            String search = String("\"" ) + key + "\": \"";
            int start = body.indexOf(search);
            if (start < 0) return "";
            start += search.length();
            int end = body.indexOf('"', start);
            // Escaped quote'lari atla (\")
            while (end > 0 && body.charAt(end - 1) == '\\') {
                end = body.indexOf('"', end + 1);
            }
            if (end < 0) return "";
            String val = body.substring(start, end);
            val.replace("\\'", "'");
            val.replace("\\\\", "\\");
            return val;
        };
        auto jsonInt = [&](const char* key, int def) -> int {
            String search = String("\"" ) + key + "\": ";
            int start = body.indexOf(search);
            if (start < 0) return def;
            start += search.length();
            // Sayi bitisini bul (virgul, bosluk, satir sonu veya })
            int end = start;
            while (end < (int)body.length() && body.charAt(end) != ',' && body.charAt(end) != '\n' && body.charAt(end) != '}' && body.charAt(end) != ' ') end++;
            return body.substring(start, end).toInt();
        };
        auto jsonBool = [&](const char* key, bool def) -> bool {
            String search = String("\"" ) + key + "\": ";
            int start = body.indexOf(search);
            if (start < 0) return def;
            start += search.length();
            return body.substring(start, start + 4) == "true";
        };

        // Ayarlari global degiskenlere yaz
        wifi_ssid       = jsonStr("wifi_ssid");
        wifi_pass       = jsonStr("wifi_pass");
        wifi_gsm_ssid   = jsonStr("wifi_gsm_ssid");
        wifi_gsm_pass   = jsonStr("wifi_gsm_pass");
        wifi_sel        = jsonInt("wifi_sel", 0);
        static_ip       = jsonStr("static_ip");
        static_gw       = jsonStr("static_gw");
        static_sn       = jsonStr("static_sn");
        if (static_sn.length() == 0) static_sn = "255.255.255.0";
        static_dns      = jsonStr("static_dns");
        if (static_dns.length() == 0) static_dns = "8.8.8.8";

        aprs_callsign   = jsonStr("aprs_callsign");
        if (aprs_callsign.length() == 0) aprs_callsign = "NOCALL-10";
        aprs_pass       = jsonStr("aprs_pass");
        aprs_server     = jsonStr("aprs_server");
        aprs_port       = jsonInt("aprs_port", 14580);
        if (aprs_port == 0) aprs_port = 14580;
        aprs_lat        = jsonStr("aprs_lat");
        aprs_lon        = jsonStr("aprs_lon");
        aprs_table      = jsonStr("aprs_table");
        aprs_symbol     = jsonStr("aprs_symbol");
        aprs_comment    = jsonStr("aprs_comment");
        aprs_status     = jsonStr("aprs_status");
        aprs_path       = jsonStr("aprs_path");
        beacon_interval = jsonInt("beacon_interval", 10);
        if (beacon_interval == 0) beacon_interval = 10;
        op_mode         = jsonInt("op_mode", 2);
        run_duration_hour = jsonInt("run_duration_hour", 1);
        if (run_duration_hour < 1 || run_duration_hour > 720) run_duration_hour = 1;
        digipeat_en     = (op_mode == 1 || op_mode == 2);

        rx_threshold    = jsonInt("rx_threshold", 20);
        if (rx_threshold < 1 || rx_threshold > 100) rx_threshold = 20;
        agc_ratio       = jsonInt("agc_ratio", 35);
        if (agc_ratio < 1 || agc_ratio > 90) agc_ratio = 35;
        max_sync_errs   = jsonInt("max_sync_errs", 20);
        if (max_sync_errs < 5 || max_sync_errs > 50) max_sync_errs = 20;
        carrier_loss_samples = jsonInt("carrier_loss_samples", 200);
        if (carrier_loss_samples < 50 || carrier_loss_samples > 250) carrier_loss_samples = 200;

        display_type    = jsonInt("display_type", DISPLAY_NONE);
        if (display_type < 0 || display_type > 3) display_type = DISPLAY_NONE;

        blacklist_calls = jsonStr("blacklist");
        blacklist_calls.toUpperCase();
        if (blacklist_calls.length() > EEPROM_LEN_BLACKLIST - 1) blacklist_calls = blacklist_calls.substring(0, EEPROM_LEN_BLACKLIST - 1);

        String tmpApPass = jsonStr("ap_pass");
        if (tmpApPass.length() >= 8) ap_pass = tmpApPass;
        // ap_ssid EEPROM'a callsign olarak yazilir (setup'ta callsign'dan olusturulur)

        // Bulten on-ayarlarini parse et
        // "bulletin_slots" dizisindeki her elemani sirayla bul
        int blnStart = body.indexOf("\"bulletin_slots\"");
        if (blnStart >= 0) {
            int arrStart = body.indexOf('[', blnStart);
            if (arrStart >= 0) {
                int searchFrom = arrStart;
                for (uint8_t i = 0; i < BLN_PRESET_COUNT; i++) {
                    int objStart = body.indexOf('{', searchFrom);
                    if (objStart < 0) break;
                    int objEnd = body.indexOf('}', objStart);
                    if (objEnd < 0) break;
                    String obj = body.substring(objStart, objEnd + 1);
                    // "num": "X" ve "text": "Y" cikart
                    int nk = obj.indexOf("\"num\": \"");
                    if (nk >= 0) {
                        nk += 7;
                        int ne = obj.indexOf('"', nk);
                        if (ne >= 0) bulletin_slot[i] = obj.substring(nk, ne);
                    }
                    int tk = obj.indexOf("\"text\": \"");
                    if (tk >= 0) {
                        tk += 8;
                        int te = obj.indexOf('"', tk);
                        while (te > 0 && obj.charAt(te - 1) == '\\') te = obj.indexOf('"', te + 1);
                        if (te >= 0) {
                            bulletin_text[i] = obj.substring(tk, te);
                            bulletin_text[i].replace("\\'", "'");
                            bulletin_text[i].replace("\\\\", "\\");
                        }
                    }
                    searchFrom = objEnd + 1;
                }
            }
        }
        bulletin_auto_en = jsonBool("bulletin_auto_en", false);
        bulletin_auto_interval = jsonInt("bulletin_auto_interval", 0);
        if (bulletin_auto_interval < 0) bulletin_auto_interval = 0;

        // Tum ayarlari EEPROM'a yaz (save handler ile ayni sira)
        eepromLock(); // tum ayarlar + commit TEK atomik islem (bkz. eeprom_mutex.h)
        eepromWriteStringSafe(EEPROM_ADDR_WIFI1,    wifi_ssid.c_str(),     EEPROM_LEN_WIFI1);
        eepromWriteStringSafe(EEPROM_ADDR_PASS1,    wifi_pass.c_str(),     EEPROM_LEN_PASS1);
        eepromWriteStringSafe(EEPROM_ADDR_WIFI_GSM, wifi_gsm_ssid.c_str(), EEPROM_LEN_WIFI_GSM);
        eepromWriteStringSafe(EEPROM_ADDR_PASS_GSM, wifi_gsm_pass.c_str(), EEPROM_LEN_PASS_GSM);
        char buf[16];
        snprintf(buf, sizeof(buf), "%d", wifi_sel);
        eepromWriteStringSafe(EEPROM_ADDR_WIFI_SEL, buf, EEPROM_LEN_WIFI_SEL);
        snprintf(buf, sizeof(buf), "%d", op_mode);
        eepromWriteStringSafe(EEPROM_ADDR_OP_MODE, buf, EEPROM_LEN_OP_MODE);
        eepromWriteStringSafe(EEPROM_ADDR_CALLSIGN, aprs_callsign.c_str(), EEPROM_LEN_CALLSIGN);
        eepromWriteStringSafe(EEPROM_ADDR_PASS,     aprs_pass.c_str(),     EEPROM_LEN_PASS);
        eepromWriteStringSafe(EEPROM_ADDR_SERVER,   aprs_server.c_str(),   EEPROM_LEN_SERVER);
        snprintf(buf, sizeof(buf), "%d", aprs_port);
        eepromWriteStringSafe(EEPROM_ADDR_PORT,    buf,                   EEPROM_LEN_PORT);
        eepromWriteStringSafe(EEPROM_ADDR_LATI,    aprs_lat.c_str(),      EEPROM_LEN_LATI);
        eepromWriteStringSafe(EEPROM_ADDR_LONG,    aprs_lon.c_str(),      EEPROM_LEN_LONG);
        eepromWriteStringSafe(EEPROM_ADDR_TABLO,   aprs_table.c_str(),    EEPROM_LEN_TABLO);
        eepromWriteStringSafe(EEPROM_ADDR_ICON,    aprs_symbol.c_str(),   EEPROM_LEN_ICON);
        eepromWriteStringSafe(EEPROM_ADDR_COMMENT, aprs_comment.c_str(),  EEPROM_LEN_COMMENT);
        eepromWriteStringSafe(EEPROM_ADDR_STATUS,  aprs_status.c_str(),   EEPROM_LEN_STATUS);
        eepromWriteStringSafe(EEPROM_ADDR_PATH,    aprs_path.c_str(),     EEPROM_LEN_PATH);
        snprintf(buf, sizeof(buf), "%d", beacon_interval);
        eepromWriteStringSafe(EEPROM_ADDR_TIME, buf, EEPROM_LEN_TIME);
        snprintf(buf, sizeof(buf), "%d", digipeat_en ? 1 : 0);
        eepromWriteStringSafe(EEPROM_ADDR_DIGI, buf, EEPROM_LEN_DIGI);
        eepromWriteStringSafe(EEPROM_ADDR_STATIC_IP,  static_ip.c_str(),  EEPROM_LEN_STATIC_IP);
        eepromWriteStringSafe(EEPROM_ADDR_STATIC_GW,  static_gw.c_str(),  EEPROM_LEN_STATIC_IP);
        eepromWriteStringSafe(EEPROM_ADDR_STATIC_SN,  static_sn.c_str(),  EEPROM_LEN_STATIC_IP);
        eepromWriteStringSafe(EEPROM_ADDR_STATIC_DNS, static_dns.c_str(), EEPROM_LEN_STATIC_IP);
        snprintf(buf, sizeof(buf), "%d", run_duration_hour);
        eepromWriteStringSafe(EEPROM_ADDR_RUNTIME, buf, EEPROM_LEN_RUNTIME);
        snprintf(buf, sizeof(buf), "%d", display_type);
        eepromWriteStringSafe(EEPROM_ADDR_DISPLAY_TYPE, buf, EEPROM_LEN_DISPLAY_TYPE);
        snprintf(buf, sizeof(buf), "%d", rx_threshold);
        eepromWriteStringSafe(EEPROM_ADDR_RX_THRESH, buf, EEPROM_LEN_RX_THRESH);
        snprintf(buf, sizeof(buf), "%d", agc_ratio);
        eepromWriteStringSafe(EEPROM_ADDR_AGC_RATIO, buf, EEPROM_LEN_AGC_RATIO);
        snprintf(buf, sizeof(buf), "%d", max_sync_errs);
        eepromWriteStringSafe(EEPROM_ADDR_MAX_SYNC_ERRS, buf, EEPROM_LEN_MAX_SYNC_ERRS);
        snprintf(buf, sizeof(buf), "%d", carrier_loss_samples);
        eepromWriteStringSafe(EEPROM_ADDR_CARRIER_LOSS, buf, EEPROM_LEN_CARRIER_LOSS);
        eepromWriteStringSafe(EEPROM_ADDR_BLACKLIST, blacklist_calls.c_str(), EEPROM_LEN_BLACKLIST);
        eepromWriteStringSafe(EEPROM_ADDR_AP_SSID, aprs_callsign.c_str(), EEPROM_LEN_AP_SSID);
        eepromWriteStringSafe(EEPROM_ADDR_AP_PASS, ap_pass.c_str(), EEPROM_LEN_AP_PASS);
        // Bulten on-ayarlari EEPROM'a
        for (uint8_t i = 0; i < BLN_PRESET_COUNT; i++) {
            uint16_t slotAddr = EEPROM_ADDR_BLN_BASE + i * EEPROM_BLN_SLOT_SIZE;
            eepromWriteStringSafe(slotAddr, bulletin_slot[i].c_str(), EEPROM_LEN_BLN_NUM);
            eepromWriteStringSafe(slotAddr + EEPROM_LEN_BLN_NUM, bulletin_text[i].c_str(), EEPROM_LEN_BLN_TEXT);
        }
        snprintf(buf, sizeof(buf), "%d", bulletin_auto_en ? 1 : 0);
        eepromWriteStringSafe(EEPROM_ADDR_BLN_AUTO_EN, buf, EEPROM_LEN_BLN_AUTO_EN);
        snprintf(buf, sizeof(buf), "%d", bulletin_auto_interval);
        eepromWriteStringSafe(EEPROM_ADDR_BLN_AUTO_INT, buf, EEPROM_LEN_BLN_AUTO_INT);

        eepromCommitSafe();
        eepromUnlock();
        Serial.println("[WEB] Ayarlar yedekten geri yuklendi, yeniden baslatiliyor.");
        server.send(200, "text/html",
            "<div class='card msg'><div class='ic'>&#10003;</div>"
            "<h2 style='color:#059669'>Geri Yukleme Basarili!</h2>"
            "<p>Ayarlar yuklendi, ESP32 yeniden baslatiliyor...</p></div>");
        rebootDisplayRequested.store(true, std::memory_order_release);
        delay(1000);
        ESP.restart();
    });

    server.begin();
}
