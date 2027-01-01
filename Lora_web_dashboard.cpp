#include "Lora_globals.h"
#include "AprsParser.h" // handleApiCompass() icin: parseAPRS/ParsedAPRS
#include <ArduinoJson.h>
#include <Update.h>

// DAR (narrow) extern: tek fiziksel WiFi radyosu SADECE AFSK'nin EEPROM alaninda
// tuttugu bu degerlerle baglaniyor (bkz. network.cpp'deki connectWiFi() notu - LoRa
// tarafi kendi WiFi.begin() cagirmiyor). LoRa'nin "/lora/config/wifi" sayfasi da
// ARTIK kendi ayri (ve fiilen hicbir yerde okunmayan) WIFI1/WIFI2 EEPROM alanlari
// yerine dogrudan bu GERCEK degiskenleri okuyup yaziyor - Afsk_globals.h'yi
// TAMAMEN include etmiyoruz (EEPROM makro cakismasi kurali, bkz. ana .ino'daki not).
extern String wifi_ssid;
extern String wifi_pass;
extern String wifi_gsm_ssid;
extern String wifi_gsm_pass;
extern int wifi_sel; // 0=Ev, 1=GSM - LoRa'nin kendi wifi_mode'uyla AYNI anlam
extern void saveAfskWifiSettings();

// DAR (narrow) extern: /lora/update TUM cihazin (AFSK dahil) firmware'ini flaslar.
// AFSK'nin DMA tabanli surekli-ADC surucusu (adc_continuous) hala arka planda
// calisirken flash yazimi (Update.write) yapilirsa, AFSK'nin kendi OTA'sinda
// once karsilasilan DMA/flash kaynagi cakismasi (yukleme yarida tikanmasi) burada
// da olusabilir - bkz. afsk_modem.cpp pauseContinuousAdc() tanimindaki detayli not.
extern void pauseContinuousAdc();
extern void resumeContinuousAdc();

/* Ortak CSS - kart/rozet tasarim dili (referans: 1200Baud_AFSK_APRS_I_Gate_Stabil_v1.0.1
 * web_dashboard.cpp ile ayni tasarim dilinden, LoRa projesine uyarlanmis). */
String dashboardCSS() {
  return F(
    "<link href='https://fonts.googleapis.com/css2?family=Inter:wght@400;500;600;700&display=swap' rel='stylesheet'>"
    "<style>*{box-sizing:border-box;margin:0;padding:0}"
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
    ".sec{font-size:13px;color:#64748b;margin:20px 0 10px;text-transform:uppercase;letter-spacing:1px;font-weight:700}"
    "fieldset{border:2px solid #94a3b8;border-radius:10px;padding:16px;margin-bottom:14px}"
    "legend{color:#64748b;font-size:13px;font-weight:700;text-transform:uppercase;letter-spacing:.8px;padding:0 8px}"
    "label{display:block;font-size:15px;color:#64748b;margin-bottom:4px;font-weight:500}"
    "input[type=text],input[type=password],input[type=number],select{width:100%;padding:9px 12px;background:#ffffff;border:2px solid #94a3b8;border-radius:8px;color:#0f172a;font-size:16px;margin-bottom:12px;transition:all .2s}"
    ".frow{display:flex;align-items:center;gap:12px;margin-bottom:12px}"
    ".frow label{flex:0 0 190px;margin-bottom:0}"
    ".frow input[type=text],.frow input[type=password],.frow input[type=number],.frow select{flex:1;margin-bottom:0;min-width:0}"
    "@media (max-width:520px){.frow{flex-direction:column;align-items:stretch;gap:4px}.frow label{flex:none}}"
    "input:focus,select:focus{outline:none;border-color:#2563eb;box-shadow:0 0 0 3px rgba(37,99,235,0.15)}"
    ".pwrap{position:relative}"
    ".pwrap input{padding-right:44px}"
    ".pwrap .eyebtn{position:absolute;right:6px;top:6px;width:32px;height:32px;padding:0;margin:0;border:none;background:transparent;cursor:pointer;font-size:17px;color:#64748b}"
    ".btn{width:100%;padding:11px;border:none;border-radius:8px;font-size:16px;font-weight:600;cursor:pointer;margin-bottom:8px;transition:all .2s}"
    ".blue{background:#2563eb;color:#fff;box-shadow:0 2px 4px rgba(37,99,235,0.2)}"
    ".blue:hover{background:#1d4ed8;box-shadow:0 4px 6px rgba(37,99,235,0.3)}"
    ".red2{background:#dc2626;color:#fff;box-shadow:0 2px 4px rgba(220,38,38,0.2)}"
    ".red2:hover{background:#b91c1c;box-shadow:0 4px 6px rgba(220,38,38,0.3)}"
    ".row2{display:flex;gap:10px} .row2>div{flex:1}"
    ".subnav{display:flex;flex-wrap:wrap;gap:6px;margin-bottom:16px}"
    ".subnav a{padding:6px 12px;border-radius:20px;text-decoration:none;font-size:12.5px;font-weight:600;background:#fff;color:#334155;border:2px solid #cbd5e1}"
    ".subnav a.on{background:#0f172a;color:#fff;border-color:#0f172a}"
    ".banner{padding:10px 14px;border-radius:8px;margin-bottom:14px;font-size:14px;font-weight:600}"
    ".banner.ok{background:#d1fae5;color:#065f46} .banner.er{background:#fee2e2;color:#991b1b}"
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
    /* Paket tablosu */
    ".ptable{width:100%;border-collapse:collapse;font-size:13.5px;font-family:'Courier New',monospace;text-align:left}"
    ".ptable th{background:#f8fafc;color:#64748b;padding:10px 14px;font-weight:600;border-bottom:1px solid #e2e8f0;font-family:Inter,sans-serif}"
    ".ptable td{padding:10px 14px;border-bottom:1px solid #e2e8f0;color:#334155;word-break:break-all}"
    ".ptable tr:hover td{background:#f1f5f9}"
    ".pg{font-size:11.5px;padding:3px 8px;border-radius:10px;white-space:nowrap;font-weight:600}"
    ".pg.y{background:#d1fae5;color:#065f46}"
    ".pg.n{background:#fee2e2;color:#991b1b}"
    ".pg.d{background:#dbeafe;color:#1d4ed8}"
    ".pg.m{background:#fef3c7;color:#d97706;font-size:12.5px}"
    ".gaterow td{background:rgba(16,185,129,0.06)!important;border-left:3px solid #10b981}"
    ".gaterow:hover td{background:rgba(16,185,129,0.12)!important}"
    ".digirow td{background:rgba(59,130,246,0.06)!important;border-left:3px solid #3b82f6}"
    ".digirow:hover td{background:rgba(59,130,246,0.12)!important}"
    ".myrow td{background:rgba(245,158,11,0.05)!important;border-left:3px solid #f59e0b;font-weight:700}"
    ".myrow:hover td{background:rgba(245,158,11,0.1)!important}"
    ".clickable{cursor:pointer}"
    ".clickable:hover td{background:rgba(16,185,129,0.18)!important}"
    /* Paket alindi gorsel bildirimi - AFSK dashboard'undaki "PAKET COZULDU!" ile ayni mantik */
    "@keyframes rxflash{0%,100%{transform:scale(1);box-shadow:0 0 12px rgba(16,185,129,0.8)}50%{transform:scale(1.05);box-shadow:0 0 20px rgba(16,185,129,1)}}"
    "@keyframes sigflash{0%{box-shadow:0 0 0 0 rgba(16,185,129,0.5)}100%{box-shadow:0 0 0 10px rgba(16,185,129,0)}}"
    ".sigflash{border-color:#10b981!important;animation:sigflash .6s ease-out}"
    "</style>"
  );
}

String loraNavBar(const char* active) {
  String h = "<nav><a class='brand' href='/lora'>&#128225; SAYHA Dual Aprs I-Gate</a><div class='nl'>";
  h += "<a href='/lora'"; if(strcmp(active,"dash")==0) h += " class='on'"; h += ">Dashboard</a>";
  h += "<a href='/lora/config'"; if(strcmp(active,"cfg")==0) h += " class='on'"; h += ">Ayarlar</a>";
  h += "<a href='/lora/update'"; if(strcmp(active,"ota")==0) h += " class='on'"; h += ">Firmware</a>";
  h += "<a href='/lora/restart' onclick='return confirm(\"Yeniden basla?\")' style='color:#dc2626'>Reboot</a>";
  h += "<a href='/'>AFSK Dashboard</a>";
  h += "</div></nav>";
  return h;
}


/* Ayarlar sayfasi grup sekmeleri: her grup kendi rotasinda (/config/<grup>) ayri sayfa
 * olarak sunuluyor - eskiden tek uzun sayfada tum fieldset'ler alt alta duruyordu. */
String loraConfigSubNav(const char* active) {
  struct Tab { const char* slug; const char* label; };
  static const Tab tabs[] = {
    {"istasyon", "Istasyon"},
    {"lora",     "LoRa"},
    {"aprsis",   "APRS-IS"},
    {"opmode",   "Calisma Modu"},
    {"wifi",     "WiFi"},
    {"ap",       "AP Ayarları"},
    {"backup",   "Yedek & Geri Yükle"},
  };
  String h = "<div class='subnav'>";
  for (auto &t : tabs) {
    h += "<a href='/lora/config/" + String(t.slug) + "'" +
         (strcmp(active, t.slug) == 0 ? " class='on'" : "") + ">" + String(t.label) + "</a>";
  }
  h += "</div>";
  return h;
}

/* Ayarlar sayfasi ortak baslik: DOCTYPE'tan h1 + ok/err banner'a kadar. */
String configHead(const char* activeTab, const char* title) {
  String html;
  html.reserve(1200);
  html += F("<!DOCTYPE html><html lang='tr'><head><meta charset='UTF-8'>"
             "<meta name='viewport' content='width=device-width, initial-scale=1'>"
             "<title>LoRa APRS I-Gate Ayarlar</title>");
  html += dashboardCSS();
  html += F("</head><body><div class='w'>");
  html += loraNavBar("cfg");
  html += loraConfigSubNav(activeTab);
  html += "<h1>\xE2\x9A\x99\xEF\xB8\x8F " + String(title) + "</h1>";

  if (server.hasArg("ok")) {
    html += "<div class='banner ok'>\xE2\x9C\x85 Kaydedildi (" + server.arg("ok") + ")</div>";
  } else if (server.hasArg("err")) {
    html += "<div class='banner er'>\xE2\x9A\xA0\xEF\xB8\x8F Hata: degerleri kontrol edin (" + server.arg("err") + ")</div>";
  }
  return html;
}

/* Ayarlar sayfasi ortak alt kisim: yeniden baslat butonu + kapanis etiketleri. */
String configFoot() {
  String html;
  html += F("<form method='POST' action='/lora/restart' onsubmit=\"return confirm('Cihaz yeniden baslatilsin mi?')\">"
            "<button class='btn red2' type='submit'>Cihazi Yeniden Baslat</button></form>");
  html += F("<script>"
            "function togglePass(id,btn){"
            "var i=document.getElementById(id);"
            "if(i.type==='password'){i.type='text';btn.textContent='\xF0\x9F\x99\x88';}"
            "else{i.type='password';btn.textContent='\xF0\x9F\x91\x81';}"
            "}"
            "</script>");
  html += F("</div></body></html>");
  return html;
}

/* Normal calisma sirasinda (STA modunda) erisilebilen durum paneli.
 * Referans: 1200Baud_AFSK_APRS_I_Gate_Stabil_v1.0.1 Dashboard duzeni.
 * OTA modu ile ayni WebServer nesnesini paylasir ama farkli rotalar kullanir;
 * OTA moduna girildiginde server.stop() ile bu rotalar temizlenir. */
void handleDashboardRoot() {
  char cs[EEPROM_LEN_CALLSIGN + 1] = {0};
  loraEepromReadStringSafe(EEPROM_ADDR_CALLSIGN, cs, EEPROM_LEN_CALLSIGN);

  // NOT: wifi_sel (AFSK'nin gercek degiskeni) kullanilir, readWifiMode() (LoRa'nin
  // kendi ayri/artik guncellenmeyen EEPROM_ADDR_WIFI_MODE alani) degil - bkz. dosya
  // basindaki narrow extern notu.
  uint8_t mode = (uint8_t)wifi_sel;
  uint8_t opMode = readOpMode();

  char server_[EEPROM_LEN_SERVER + 1] = {0};
  char portStr[EEPROM_LEN_PORT + 1]   = {0};
  loraEepromReadStringSafe(EEPROM_ADDR_SERVER, server_, EEPROM_LEN_SERVER);
  loraEepromReadStringSafe(EEPROM_ADDR_PORT,   portStr, EEPROM_LEN_PORT);

  char digiBuf[EEPROM_LEN_DIGI + 1] = {0};
  loraEepromReadStringSafe(EEPROM_ADDR_DIGI, digiBuf, EEPROM_LEN_DIGI);
  bool digiEnabled = (atoi(digiBuf) == 1);

  bool wifiOk = (WiFi.status() == WL_CONNECTED);
  // aprsClient.connected() SADECE TCP soketinin acik oldugunu gosterir - sunucunun
  // login'i GERCEKTEN dogruladigini (loraAprsVerified) ayirt etmez. AFSK'nin kendi
  // APRS-IS durum gosterimiyle (isConnectedToAPRS/aprsVerified) AYNI uc-durumlu mantik:
  // Kopuk / Bagli (Dogrulanmadi!) / Bagli.
  bool aprsOk = aprsClient.connected() && loraAprsVerified;
  bool aprsConnectedUnverified = aprsClient.connected() && !loraAprsVerified;

  String html;
  html.reserve(6000);

  html += F("<!DOCTYPE html><html lang='tr'><head><meta charset='UTF-8'>"
             "<meta name='viewport' content='width=device-width, initial-scale=1'>"
             "<title>Dashboard</title>");
  html += dashboardCSS();
  html += F("</head><body>");
  html += loraNavBar("dash");
  html += F("<div class='w'><h1>&#128268; Dashboard</h1>"
            "<div class='g4'>"
            "<div class='card'><div class='sv' id='srx'>");
  html += String(loraRxCount);
  html += F("</div><div class='sl'>RX Paket</div>"
            "<div style='font-size:11.5px;color:#059669;margin-top:4px;font-weight:600' id='srxsub'>APRS-IS: ");
  html += String(aprsIsCount);
  html += F("</div></div>"
            "<div class='card'><div class='sv' id='stx'>");
  html += String(loraTxCount);
  html += F("</div><div class='sl'>TX Paket</div></div>"
            "<div class='card'><div class='sv' id='sdg'>");
  html += String(loraDigipeatCount);
  html += F("</div><div class='sl'>Digipeated</div></div>"
            "<div class='card'><div class='sv' id='sup' style='font-size:18px;padding-top:6px'>");
  html += loraGetUptimeString();
  html += F("</div><div class='sl'>Uptime</div></div>"
            "</div>");

  // LoRa Sinyal Gostergesi (RSSI/SNR bar)
  html += F("<h2 style='font-size:14px;color:#64748b;margin-bottom:12px;text-transform:uppercase;letter-spacing:1px'>&#128246; Son LoRa Sinyal Kalitesi</h2>"
            "<div class='card' id='sigcard' style='margin-bottom:16px;transition:box-shadow .2s,border-color .2s'>"
            "<div style='display:flex;justify-content:space-between;align-items:center;margin-bottom:8px'>"
            "<span style='font-size:14px;color:#64748b;font-weight:600' id='sigtext'>RSSI: - dBm</span>"
            "<span id='rxflash' style='font-size:12.5px;font-weight:800;color:#fff;background:#10b981;padding:4px 10px;border-radius:6px;display:none;text-transform:uppercase;letter-spacing:1px;animation:rxflash .5s ease-in-out infinite'>&#128225; PAKET ALINDI!</span>"
            "<span id='sigsnr' class='badge wn'>SNR: -</span>"
            "</div>"
            "<div style='background:#e2e8f0;border-radius:8px;overflow:hidden;height:22px;position:relative'>"
            "<div id='sigbar' style='height:100%;width:0%;background:#10b981;transition:width .3s,background .3s'></div>"
            "</div>"
            "<p style='color:#94a3b8;font-size:12px;margin-top:6px'>RSSI -120dBm (zayif) .. -30dBm (guclu) araliginda olceklenir.</p>"
            "</div>");

  // Pusula karti: en son konum iceren LoRa paketinin bize gore yonu/mesafesi -
  // AFSK dashboard'undaki pusula ile AYNI gorsel/JS mantik (bkz. Afsk_web_dashboard.cpp),
  // veri kaynagi /lora/api/compass (handleApiCompass).
  html += F("<div class='card' id='compasscard' style='margin-bottom:16px;border:2px solid #0ea5e9;background:linear-gradient(135deg,#f0f9ff 0%,#e0f2fe 60%,#f8fafc 100%);overflow:hidden'>"
            "<div style='display:flex;justify-content:space-between;align-items:center;margin-bottom:10px'>"
            "<span style='font-size:14px;color:#0369a1;font-weight:700;text-transform:uppercase;letter-spacing:.5px'>&#129517; Pusula (Son Konum Paketi)</span>"
            "<span id='cpsym' style='font-family:monospace;font-size:13px;font-weight:700;background:#e2e8f0;color:#334155;padding:2px 8px;border-radius:6px;display:none'>-</span>"
            "</div>"
            "<div id='cpempty' style='color:#94a3b8;font-size:13.5px;text-align:center;padding:14px 0'>Henuz konum iceren bir paket alinmadi (veya kendi konumumuz tanimli degil)</div>"
            "<div id='cpbody' style='display:none'>"
            "<div style='display:flex;align-items:center;gap:18px;flex-wrap:wrap'>"
            "<canvas id='cpcanvas' width='160' height='160' style='flex:0 0 auto;filter:drop-shadow(0 3px 6px rgba(15,23,42,.15))'></canvas>"
            "<div style='flex:1;min-width:150px'>"
            "<div style='display:flex;align-items:center;gap:8px'>"
            // NOT: box-sizing:border-box yuzunden 36px kullaniliyor (bkz. Afsk_web_dashboard.cpp'deki ayni not).
            "<div id='cpicon' style='position:relative;width:36px;height:36px;margin-left:4px;margin-top:4px;display:none;image-rendering:pixelated;border-radius:6px;border:2px solid #bae6fd;background-color:#fff;background-image:url(/icons/sprite.png);background-repeat:no-repeat'>"
            // Overlay rozeti (orn. "W#" paketindeki 'W'): ikonun TAM ORTASINDA - gercek
            // APRS istemcilerindeki overlay gosterimiyle AYNI (bkz. /lora/api/compass'taki
            // "ovl" alani notu).
            // Cerceve rengi #bae6fd - ikon kutusunun KENDI cercevesiyle (cpicon'daki border
            // rengiyle) AYNI, boylece rozet ikonla bir butun gibi gorunur.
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
            "</div>");

  // Baglanti bilgileri karti (referanstaki ir duzeni)
  html += F("<div class='card'>");
  html += "<div class='ir'><span class='ik'>Callsign</span><span class='iv'>" + String(cs) + "</span></div>";
  html += "<div class='ir'><span class='ik'>Calisma Modu</span><span class='iv'>" + String(opMode == 0 ? "Sadece I-Gate" : (opMode == 1 ? "Sadece Digipeater" : "I-Gate + Digipeater")) + "</span></div>";
  html += "<div class='ir'><span class='ik'>Baglanti Tipi</span><span class='iv'>" + String(mode == 1 ? "GSM Interneti (Mobil)" : "Ev Interneti (WiFi)") + "</span></div>";
  html += "<div class='ir'><span class='ik'>WiFi</span><span id='bwifi' class='badge " + String(wifiOk ? "ok" : "er") + "'>" + String(wifiOk ? WiFi.SSID() + " (" + String(WiFi.RSSI()) + " dBm)" : String("Bagli degil")) + "</span></div>";
  html += "<div class='ir'><span class='ik'>APRS-IS</span><span id='baprs' class='badge " + String(aprsOk ? "ok" : (aprsConnectedUnverified ? "wn" : "er")) + "'>" + String(aprsOk ? "Bagli" : (aprsConnectedUnverified ? "Bagli (Dogrulanmadi!)" : "Bagli degil")) + "</span></div>";
  html += "<div class='ir'><span class='ik'>Digipeater</span><span class='badge " + String(opMode == 0 ? "wn" : (digiEnabled ? "ok" : "wn")) + "'>" + String(opMode == 0 ? "Pasif (Mod)" : (digiEnabled ? "Aktif" : "Pasif")) + "</span></div>";
  html += "<div class='ir'><span class='ik'>Sunucu</span><span class='iv'>" + String(server_) + ":" + String(portStr) + "</span></div>";
  html += "<div class='ir'><span class='ik'>Batarya</span><span class='iv' id='svbat'>" + String(readBatteryVoltage(), 2) + " V</span></div>";
  html += "<div class='ir'><span class='ik'>Bos Heap</span><span class='iv' id='sheap'>" + String(ESP.getFreeHeap() / 1024) + " KB</span></div>";
  html += F("<div class='ir'><span class='ik'>Firmware</span><span class='iv'>v1.0</span></div>");
  html += F("</div></div>");

  // Paket tablosu (referanstaki ptable duzeni)
  html += F("<div style='display:flex;justify-content:space-between;align-items:center;flex-wrap:wrap;gap:8px;margin:20px 0 12px'>"
            "<h2 style='font-size:14px;color:#64748b;text-transform:uppercase;letter-spacing:1px;margin:0'>&#128225; Gate/Digipeat Edilen Paketler <span id='pkttotal' style='color:#2563eb'></span></h2>"
            "</div>"
            "<div class='card' style='padding:0;overflow:hidden'>"
            "<div style='max-height:400px;overflow-y:auto'>"
            "<table class='ptable'><thead><tr><th style='width:40px'>#</th><th style='width:110px'>Zaman</th><th style='width:80px'>Durum</th><th>Paket Icerigi</th></tr></thead>"
            "<tbody id='pktbox'>"
            "<tr><td colspan='4' style='text-align:center;padding:20px;color:#64748b'>Henuz paket alinmadi</td></tr>"
            "</tbody></table>"
            "</div></div>");

  // JavaScript: canli guncelleme (u=stats, p=paketler)
  html += "<script>var mc='" + String(cs) + "'.toUpperCase();"
          "var mcBase=mc.indexOf('-')>0?mc.substring(0,mc.indexOf('-')):mc;"
          "var lastRx=-1;"; // Onceki pollda gorulen RX sayaci - artis oldugunda "PAKET ALINDI" gosterilir
  html += F("document.getElementById('pktbox').addEventListener('click',function(e){"
            "var tr=e.target.closest('tr.clickable');"
            "if(tr){window.open('https://aprs.fi/#!call=a%2F'+encodeURIComponent(tr.dataset.call),'_blank');}});"
            "function u(){fetch('/lora/api/stats').then(r=>r.json()).then(d=>{"
            // Yeni paket geldi mi? (AFSK dashboard'undaki "PAKET COZULDU!" flash'inin ayni mantigi)
            "if(lastRx>=0 && d.rx>lastRx){"
            "var card=document.getElementById('sigcard');"
            "card.classList.remove('sigflash');void card.offsetWidth;card.classList.add('sigflash');"
            "var fl=document.getElementById('rxflash');"
            "fl.style.display='inline-block';"
            "clearTimeout(window._rxFlashT);"
            "window._rxFlashT=setTimeout(function(){fl.style.display='none';},1200);"
            "}"
            "lastRx=d.rx;"
            "document.getElementById('srx').textContent=d.rx;"
            "document.getElementById('srxsub').textContent='APRS-IS: '+d.ais;"
            "document.getElementById('stx').textContent=d.tx;"
            "document.getElementById('sdg').textContent=d.dg;"
            "document.getElementById('sup').textContent=d.up;"
            "document.getElementById('sheap').textContent=Math.round(d.heap/1024)+' KB';"
            "document.getElementById('svbat').textContent=d.vbat+' V';"
            "var b=document.getElementById('bwifi');"
            "b.textContent=d.wok?d.ssid+' ('+d.rssi+' dBm)':'Bagli degil';"
            "b.className='badge '+(d.wok?'ok':'er');"
            "var a=document.getElementById('baprs');"
            "a.textContent=d.aok?'Bagli':(d.aunv?'Bagli (Dogrulanmadi!)':'Bagli degil');"
            "a.className='badge '+(d.aok?'ok':(d.aunv?'wn':'er'));"
            "var pct=Math.max(0,Math.min(100,Math.round((d.lrssi+120)/90*100)));"
            "var bar=document.getElementById('sigbar');"
            "bar.style.width=pct+'%';"
            "bar.style.background=pct>=60?'#10b981':(pct>=30?'#f59e0b':'#dc2626');"
            "document.getElementById('sigtext').textContent='RSSI: '+d.lrssi.toFixed(1)+' dBm';"
            "var sb=document.getElementById('sigsnr');sb.textContent='SNR: '+d.lsnr.toFixed(1)+' dB';"
            "sb.className='badge '+(d.lsnr>=7?'ok':(d.lsnr>=0?'wn':'er'));"
            "}).catch(()=>{})}"
            "function p(){fetch('/lora/api/packets').then(r=>r.json()).then(d=>{"
            "var box=document.getElementById('pktbox');"
            "document.getElementById('pkttotal').textContent='('+d.length+' paket)';"
            "if(d.length==0){box.innerHTML=\"<tr><td colspan='4' style='text-align:center;padding:20px;color:#64748b'>Henuz paket yok</td></tr>\";return;}"
            "var h='';"
            "var rn=0;"
            "for(var i=d.length-1;i>=0;i--){"
            "rn++;"
            "var src=d[i].d.split('>')[0].toUpperCase();"
            "var srcBase=src.indexOf('-')>0?src.substring(0,src.indexOf('-')):src;"
            "var ismine=(srcBase===mcBase);"
            "var gated=(d[i].s==2);"
            "var dg=!!d[i].g;"
            "var myGated=(ismine && gated);"
            "var badges='';"
            "if(myGated) badges+='<span class=\"pg m\">\\u2605 APRS-IS\\'e Aktarildi</span>';"
            "else if(gated) badges+='<span class=\"pg y\">APRS-IS\\'e Gate Edildi</span>';"
            "if(dg) badges+=(badges?' ':'')+\"<span class='pg d'>Digipeat Edildi</span>\";"
            "if(!badges && d[i].s==0) badges=\"<span class='pg n'>Lokal</span>\";"
            "var cls=myGated?'myrow clickable':(gated?'gaterow clickable':(dg?'digirow':''));"
            "var rowcls=cls?(' class=\"'+cls+'\"'):'';"
            "var rowattr=gated?(' data-call=\"'+src+'\" data-idx=\"'+rn+'\"'):'';"
            "h+='<tr'+rowcls+rowattr+'>'"
            "+'<td style=\"color:#94a3b8\">'+rn+'</td>'"
            "+'<td style=\"color:#64748b;white-space:nowrap\">'+d[i].t+'</td>';"
            "h+='<td>'+badges+'</td>';"
            "h+='<td>'+d[i].d+'</td></tr>';}"
            "box.innerHTML=h;"
            "}).catch(()=>{})}"
            // Pusula: AFSK dashboard'undaki compass() ile AYNI cizim mantigi (bkz.
            // Afsk_web_dashboard.cpp), kaynagi SADECE /lora/api/compass.
            "function compassDirTxt(b){"
            "var dirs=['K','KD','D','GD','G','GB','B','KB'];"
            "return dirs[Math.round(b/45)%8];"
            "}"
            "function compass(){fetch('/lora/api/compass').then(r=>r.json()).then(d=>{"
            "var empty=document.getElementById('cpempty'),body=document.getElementById('cpbody'),sym=document.getElementById('cpsym'),icon=document.getElementById('cpicon'),ovl=document.getElementById('cpovl');"
            "if(!d.found){empty.style.display='block';body.style.display='none';sym.style.display='none';icon.style.display='none';ovl.style.display='none';return;}"
            "empty.style.display='none';body.style.display='block';"
            // AFSK dashboard'undaki AYNI mantik: primer tablo sprite.png, alternatif tablo
            // sprite_alt.png kullanir; sprite_alt.png yuklenmemisse dataset.failed bayragi
            // HER pollda kontrol edilip metin rozetine duser (bkz. Afsk_web_dashboard.cpp'deki
            // ayni duzeltme notu - eski kod bu fallback'i bir sonraki pollda geri aliyordu).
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
            "var bgGrad=ctx.createRadialGradient(cx,cy,4,cx,cy,r);"
            "bgGrad.addColorStop(0,'#ffffff');bgGrad.addColorStop(1,'#dbeafe');"
            "ctx.fillStyle=bgGrad;ctx.beginPath();ctx.arc(cx,cy,r,0,2*Math.PI);ctx.fill();"
            "ctx.lineWidth=3;ctx.strokeStyle='#0ea5e9';ctx.stroke();"
            "ctx.lineWidth=1;ctx.strokeStyle='#bae6fd';"
            "ctx.beginPath();ctx.arc(cx,cy,r-9,0,2*Math.PI);ctx.stroke();"
            "for(var a=0;a<360;a+=10){"
            "var major=(a%30===0),cardinal=(a%90===0);"
            "var len=major?11:5,wid=major?2:1;"
            "ctx.strokeStyle=cardinal?(a===0?'#dc2626':'#0f172a'):(major?'#64748b':'#93c5fd');"
            "ctx.lineWidth=wid;"
            "var t=a*Math.PI/180,sx=Math.sin(t),sy=-Math.cos(t);"
            "ctx.beginPath();ctx.moveTo(cx+r*sx,cy+r*sy);ctx.lineTo(cx+(r-len)*sx,cy+(r-len)*sy);ctx.stroke();"
            "}"
            "ctx.textAlign='center';ctx.textBaseline='middle';"
            "var lbl=[[0,'K','#dc2626',13],[45,'KD','#64748b',10],[90,'D','#0f172a',13],[135,'GD','#64748b',10],[180,'G','#0f172a',13],[225,'GB','#64748b',10],[270,'B','#0f172a',13],[315,'KB','#64748b',10]];"
            "for(var li=0;li<lbl.length;li++){"
            "var a2=lbl[li][0],t2=a2*Math.PI/180,sx2=Math.sin(t2),sy2=-Math.cos(t2);"
            "var lr=r-22;"
            "ctx.fillStyle=lbl[li][2];ctx.font='bold '+lbl[li][3]+'px Inter,sans-serif';"
            "ctx.fillText(lbl[li][1],cx+lr*sx2,cy+lr*sy2);"
            "}"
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
            "var hubGrad=ctx.createRadialGradient(cx-2,cy-2,1,cx,cy,7);"
            "hubGrad.addColorStop(0,'#ffffff');hubGrad.addColorStop(1,'#1e293b');"
            "ctx.fillStyle=hubGrad;ctx.beginPath();ctx.arc(cx,cy,6,0,2*Math.PI);ctx.fill();"
            "ctx.lineWidth=1.5;ctx.strokeStyle='#0f172a';ctx.stroke();"
            "}).catch(()=>{})}"
            "u();p();compass();setInterval(u,5000);setInterval(p,5000);setInterval(compass,5000);");
  html += F("</script></body></html>");

  server.send(200, "text/html", html);
}

/* AJAX ile canli guncelleme icin JSON durum verisi. */
void handleApiStats() {
  StaticJsonDocument<768> doc;
  doc["rx"]   = loraRxCount;
  doc["tx"]   = loraTxCount;
  doc["dg"]   = loraDigipeatCount;
  doc["ais"]  = aprsIsCount;
  doc["cn"]   = connCount;
  doc["up"]   = loraGetUptimeString();
  doc["heap"] = ESP.getFreeHeap();
  doc["vbat"] = String(readBatteryVoltage(), 2);
  doc["wok"]  = (WiFi.status() == WL_CONNECTED);
  // aok: TCP soketi acik VE login dogrulanmis (bkz. loraAprsVerified notu, network.cpp).
  doc["aok"]  = aprsClient.connected() && loraAprsVerified;
  doc["aunv"] = aprsClient.connected() && !loraAprsVerified; // Bagli ama dogrulanmamis (yanlis passcode/henuz yanit yok)
  doc["ssid"] = (WiFi.status() == WL_CONNECTED) ? WiFi.SSID() : String("");
  doc["rssi"] = (WiFi.status() == WL_CONNECTED) ? WiFi.RSSI() : 0;
  doc["lrssi"] = lastRssi;
  doc["lsnr"]  = lastSnr;

  String json;
  json.reserve(512);
  serializeJson(doc, json);
  server.send(200, "application/json", json);
}

/* ---- PUSULA (LoRa): en son konum iceren LoRa paketinin bize gore mesafe/yonu ----
 * loraDrawOledPageCompass() (Lora_display_ui.cpp) ile AYNI mantik: lora_rx_history
 * SADECE ham TNC2 metnini sakladigi icin (konum alanlari AYRISTIRILMIS olarak
 * tutulmuyor), her istekte en yeniden en eskiye dogru parseAPRS() ile ilk gecerli
 * konumu bulana kadar tarariz - AFSK tarafindaki /api/compass'in aksine (orada
 * rx_history zaten hasPos/lat/lon alanlarini hazir tutuyor). */
void handleApiCompass() {
  float ownLat = getEepromCoord(EEPROM_ADDR_LATI, EEPROM_LEN_LATI, false);
  float ownLon = getEepromCoord(EEPROM_ADDR_LONG, EEPROM_LEN_LONG, true);
  bool haveOwn = (ownLat != 0.0f || ownLon != 0.0f);

  int foundIdx = -1;
  ParsedAPRS foundP;
  if (haveOwn) {
    for (uint8_t i = 0; i < lora_rx_history_count; i++) {
      uint8_t idx = (lora_rx_history_index + LORA_HISTORY_SIZE - 1 - i) % LORA_HISTORY_SIZE;
      String rawPacket = String(lora_rx_history[idx].data);
      if (rawPacket.length() > 0) {
        ParsedAPRS p = parseAPRS(rawPacket);
        if (p.pos.valid) { foundIdx = idx; foundP = p; break; }
      }
    }
  }

  String j;
  if (foundIdx < 0) {
    j = "{\"found\":false}";
  } else {
    float dist = loraAprsDistanceKm(ownLat, ownLon, foundP.pos.lat, foundP.pos.lon);
    float brng = loraAprsBearingDeg(ownLat, ownLon, foundP.pos.lat, foundP.pos.lon);

    String call = foundP.header.from;
    String cmt = foundP.pos.comment;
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
    String symT = String(foundP.pos.symbolTable);
    String symC = String(foundP.pos.symbol);
    jsonEscape(symT);
    jsonEscape(symC);

    // Ikon konumu: AFSK tarafindaki /api/compass ile AYNI sprite sheet/hesap - HEM
    // primer ('/', data/icons/sprite.png) HEM alternatif ('\', data/icons/sprite_alt.png)
    // tablo icin AYNI 16x6 hucreli/32x32 formul. Hangi dosyanin kullanilacagina istemci
    // tarafi icon_alt alanina gore karar verir (bkz. Afsk_web_dashboard.cpp'deki ayni not).
    // APRS overlay kurali: symbolTable '/' = birincil, '\' = ikincil (alternate) tablo.
    // BASKA herhangi bir yazdirilabilir karakterse (orn. "W#" paketindeki 'W') bu bir
    // OVERLAY karakteridir - ikon HER ZAMAN ikincil tablodan (sprite_alt.png) gosterilir,
    // overlay karakteri de "ovl" alaniyla istemciye iletilip ikonun uzerine kucuk bir
    // rozet olarak cizdirilir (bkz. asagidaki JS: compass() - Afsk_web_dashboard.cpp'deki
    // ayni mantikla, ve Lora_display_ui.cpp'deki loraDrawAprsSymbolIcon() ile AYNI kural).
    bool validCode = ((uint8_t)foundP.pos.symbol >= 0x21 && (uint8_t)foundP.pos.symbol <= 0x7E);
    bool isOverlay = (foundP.pos.symbolTable >= 0x21 && foundP.pos.symbolTable <= 0x7E &&
                       foundP.pos.symbolTable != '/' && foundP.pos.symbolTable != '\\');
    int iconRow = -1, iconCol = -1;
    if (validCode) {
      uint8_t idx = (uint8_t)foundP.pos.symbol - 0x21;
      iconRow = idx / 16;
      iconCol = idx % 16;
    }
    String ovl = (isOverlay && validCode) ? String(foundP.pos.symbolTable) : String("");
    jsonEscape(ovl);

    j = "{\"found\":true,\"call\":\"" + call + "\"" +
        ",\"cmt\":\"" + cmt + "\"" +
        ",\"sym_t\":\"" + symT + "\"" +
        ",\"sym_c\":\"" + symC + "\"" +
        ",\"ovl\":\"" + ovl + "\"" +
        ",\"icon_r\":" + String(iconRow) +
        ",\"icon_c\":" + String(iconCol) +
        ",\"icon_alt\":" + String((foundP.pos.symbolTable == '\\' || isOverlay) ? "true" : "false") +
        ",\"dist\":" + String(dist, 1) +
        ",\"brng\":" + String(brng, 0) +
        ",\"t\":\"" + String(lora_rx_history[foundIdx].timeStr) + "\"}";
  }
  server.send(200, "application/json", j);
}

/* Son alinan LoRa paketlerini JSON dizisi olarak dondurur (ring buffer). */
void handleApiPackets() {
  String j;
  j.reserve(LORA_HISTORY_SIZE * 250 + 2);
  j = "[";
  for (uint8_t i = 0; i < lora_rx_history_count; i++) {
    uint8_t idx;
    if (lora_rx_history_count < LORA_HISTORY_SIZE) {
      idx = i;
    } else {
      idx = (lora_rx_history_index + i) % LORA_HISTORY_SIZE;
    }
    if (i > 0) j += ",";
    j += "{\"t\":\"";
    j += lora_rx_history[idx].timeStr;
    j += "\",\"d\":\"";
    // JSON escape: " ve \ karakterlerini temizle, kontrol karakterlerini '.' ile degistir
    String safeData = lora_rx_history[idx].data;
    safeData.replace("\\", "\\\\");
    safeData.replace("\"", "\\\"");
    for (uint16_t ci = 0; ci < safeData.length(); ci++) {
      uint8_t cch = (uint8_t)safeData[ci];
      if (cch < 0x20 && cch != 0) safeData.setCharAt(ci, '.');
    }
    j += safeData;
    j += "\",\"s\":";
    j += String(lora_rx_history[idx].status);
    j += ",\"g\":";
    j += (lora_rx_history[idx].digipeated ? "true" : "false");
    j += ",\"rssi\":";
    j += String(lora_rx_history[idx].rssi, 1);
    j += ",\"snr\":";
    j += String(lora_rx_history[idx].snr, 1);
    j += "}";
  }
  j += "]";
  server.send(200, "application/json", j);
}

/* "LoRa Test Paketi Gonder" dugmesi: sadece bir ISTEK bayragi set eder, gercek
 * sendMessage() cagrisi loraTask icinde (Lora_main.cpp loraLoop()) yapilir - bkz.
 * globals.cpp'deki loraTestTxRequested notu (bu handler networkTask baglaminda
 * calisir, SX1268/RadioLib modulune dogrudan erismek guvenli degildir). Ayni butona
 * art arda tiklanirsa (onceki istek hala islemdeyken) "busy" ile reddedilir - boylece
 * her tiklama EN FAZLA bir paket kuyruga sokar. */
void handleApiTestTx() {
  if (!lora_enabled) {
    server.send(200, "application/json", "{\"ok\":false,\"busy\":false,\"msg\":\"LoRa alt sistemi pasif (AFSK Sistem ayarlarindan kapatilmis)\"}");
    return;
  }
  if (ota_in_progress) {
    server.send(200, "application/json", "{\"ok\":false,\"busy\":false,\"msg\":\"Firmware yuklemesi surerken test paketi gonderilemez\"}");
    return;
  }

  bool expectedFalse = false;
  if (!loraTestTxBusy.compare_exchange_strong(expectedFalse, true)) {
    server.send(200, "application/json", "{\"ok\":false,\"busy\":true,\"msg\":\"Onceki test paketi hala islemde, bekleyin\"}");
    return;
  }

  loraTestTxResult.store(0, std::memory_order_relaxed);
  loraTestTxRequested.store(true, std::memory_order_release);
  server.send(200, "application/json", "{\"ok\":true,\"busy\":false,\"msg\":\"Istek alindi, gonderiliyor...\"}");
}

/* Yukaridaki istegin sonucunu yoklamak icin: busy=true iken loraTask henuz islemedi,
 * false olunca result gecerlidir (1=basarili, -1=basarisiz). */
void handleApiTestTxStatus() {
  bool busy = loraTestTxBusy.load(std::memory_order_acquire);
  int result = loraTestTxResult.load(std::memory_order_acquire);
  String j = "{\"busy\":" + String(busy ? "true" : "false") + ",\"result\":" + String(result) + "}";
  server.send(200, "application/json", j);
}

// HTML ozniteligi (attribute) icine gomulecek metinleri guvenli hale getirir
String loraHtmlAttrEscape(String s) {
  s.replace("&", "&amp;");
  s.replace("\"", "&quot;");
  s.replace("<", "&lt;");
  s.replace(">", "&gt;");
  return s;
}

String selOpt(const String& value, const String& label, const String& current) {
  return "<option value='" + value + "'" + (value == current ? " selected" : "") + ">" + label + "</option>";
}

/* Ayarlar sayfasi: tum parametreler (Istasyon/LoRa/APRS-IS/Calisma Modu/WiFi)
 * web arayuzunden okunup kaydedilebiliyor. Cihazin yayinladigi AP agina baglanip
 * 192.168.4.1 adresinden erisilebilir. /config/<grup> altinda ayri sekmelere
 * bolundu (bkz. loraConfigSubNav()). Her form kendi POST rotasina gonderiyor,
 * veriler EEPROM'a kaydediliyor. */
void handleConfigRedirect() {
  server.sendHeader("Location", "/lora/config/istasyon");
  server.send(303);
}

void handleConfigIstasyonGet() {
  char call[EEPROM_LEN_CALLSIGN + 1] = {0}, lat[EEPROM_LEN_LATI + 1] = {0}, lon[EEPROM_LEN_LONG + 1] = {0};
  char table[EEPROM_LEN_TABLO + 1] = {0}, icon[EEPROM_LEN_ICON + 1] = {0}, tur[EEPROM_LEN_TUR + 1] = {0};
  char comment[EEPROM_LEN_COMMENT + 1] = {0}, statu[EEPROM_LEN_STATUS + 1] = {0};
  char digiStr[EEPROM_LEN_DIGI + 1] = {0}, restartStr[EEPROM_LEN_RESTART + 1] = {0}, timeStr[EEPROM_LEN_TIME + 1] = {0};
  char blacklist[EEPROM_LEN_BLACKLIST + 1] = {0};
  loraEepromReadStringSafe(EEPROM_ADDR_BLACKLIST, blacklist, EEPROM_LEN_BLACKLIST);
  loraEepromReadStringSafe(EEPROM_ADDR_CALLSIGN, call, EEPROM_LEN_CALLSIGN);
  loraEepromReadStringSafe(EEPROM_ADDR_LATI, lat, EEPROM_LEN_LATI);
  loraEepromReadStringSafe(EEPROM_ADDR_LONG, lon, EEPROM_LEN_LONG);
  loraEepromReadStringSafe(EEPROM_ADDR_TABLO, table, EEPROM_LEN_TABLO);
  loraEepromReadStringSafe(EEPROM_ADDR_ICON, icon, EEPROM_LEN_ICON);
  loraEepromReadStringSafe(EEPROM_ADDR_TUR, tur, EEPROM_LEN_TUR);
  loraEepromReadStringSafe(EEPROM_ADDR_COMMENT, comment, EEPROM_LEN_COMMENT);
  loraEepromReadStringSafe(EEPROM_ADDR_STATUS, statu, EEPROM_LEN_STATUS);
  loraEepromReadStringSafe(EEPROM_ADDR_DIGI, digiStr, EEPROM_LEN_DIGI);
  loraEepromReadStringSafe(EEPROM_ADDR_RESTART, restartStr, EEPROM_LEN_RESTART);
  loraEepromReadStringSafe(EEPROM_ADDR_TIME, timeStr, EEPROM_LEN_TIME);

  String html = configHead("istasyon", "Istasyon");
  html.reserve(html.length() + 2200);

  html += F("<form method='POST' action='/lora/config/station'><fieldset><legend>Istasyon</legend>");
  html += "<div class='row2'><div><label>Cagri Isareti-SSID</label><input type='text' name='call' maxlength='9' value='" + loraHtmlAttrEscape(call) + "' required></div>";
  html += "<div><label>Enlem (Lat 3723.46N)</label><input type='text' name='lat' maxlength='8' value='" + loraHtmlAttrEscape(lat) + "' required></div>";
  html += "<div><label>Boylam (Lon 03635.82E)</label><input type='text' name='lon' maxlength='9' value='" + loraHtmlAttrEscape(lon) + "' required></div></div>";
  html += "<div class='row2'><div><label>Tablo(L)</label><input type='text' name='table' maxlength='1' value='" + loraHtmlAttrEscape(table) + "'></div>";
  html += "<div><label>Simge(a)</label><input type='text' name='symbol' maxlength='1' value='" + loraHtmlAttrEscape(icon) + "'></div>";
  html += "<div><label>Tur(!)</label><input type='text' name='st_type' maxlength='1' value='" + loraHtmlAttrEscape(tur) + "'></div></div>";
  html += "<label>Yorum (Comment)</label><input type='text' name='comment' maxlength='70' value='" + loraHtmlAttrEscape(comment) + "'>";
  html += "<label>Durum (Status)</label><input type='text' name='status' maxlength='70' value='" + loraHtmlAttrEscape(statu) + "'>";
  html += F("<div class='row2'><div><label>Beacon Periyodu (dk)</label><select name='int'>");
  {
    const char* opts[] = {"0","1","2","5","10","12","15","20","25","30","45","60"};
    for (auto o : opts) html += selOpt(o, o, String(timeStr));
  }
  html += F("</select></div><div><label>Otomatik Restart (Saat, 0=Kapalı)</label><select name='re_time'>");
  for (int i = 0; i <= 24; i++) html += selOpt(String(i), String(i), String(restartStr));
  html += F("</select></div></div>");
  html += F("<button class='btn blue' type='submit'>Istasyon Ayarlarini Kaydet</button>"
            "</fieldset></form>");

  html += F("<form method='POST' action='/lora/config/blacklist'><fieldset><legend>Kara Liste</legend>");
  html += F("<p style='color:#94a3b8;font-size:11.5px;margin:-6px 0 10px'>"
            "Buraya girilen cagri isaretinden gelen paketler sistemde hicbir sekilde islenmez "
            "(digipeat edilmez, APRS-IS'e gonderilmez - paket tamamen yok sayilir). "
            "Virgulle ayirarak birden fazla girin, orn: <code>TA1ABC,TA2XYZ-9</code>. SSID'siz "
            "girilen bir cagri isareti (orn. TA1ABC) o kok cagri isaretinin tum SSID'lerini "
            "(TA1ABC-9, TA1ABC-11 ...) da kapsar.</p>");
  html += "<label>Engellenecek Cagri Isaretleri</label><input type='text' name='blacklist' maxlength='" +
          String(EEPROM_LEN_BLACKLIST) + "' value='" + loraHtmlAttrEscape(blacklist) + "' placeholder='orn: TA1ABC,TA2XYZ-9'>";
  html += F("<button class='btn blue' type='submit'>Kara Listeyi Kaydet</button></fieldset></form>");

  html += configFoot();
  server.send(200, "text/html", html);
}

void handleConfigLoraGet() {
  char freqStr[16] = {0}, bwStr[16] = {0}, sfStr[8] = {0}, crStr[8] = {0};
  char txpStr[8] = {0}, ocpStr[8] = {0};
  loraEepromReadStringSafe(EEPROM_ADDR_LORAFREQ, freqStr, EEPROM_LEN_LORAFREQ);
  loraEepromReadStringSafe(EEPROM_ADDR_BANDWIDTH, bwStr, EEPROM_LEN_BANDWIDTH);
  loraEepromReadStringSafe(EEPROM_ADDR_SPREADING, sfStr, EEPROM_LEN_SPREADING);
  loraEepromReadStringSafe(EEPROM_ADDR_CODINGRATE, crStr, EEPROM_LEN_CODINGRATE);
  loraEepromReadStringSafe(EEPROM_ADDR_TXPOWER, txpStr, EEPROM_LEN_TXPOWER);
  loraEepromReadStringSafe(EEPROM_ADDR_OCP, ocpStr, EEPROM_LEN_OCP);
  float freqMhz = atof(freqStr) / (atof(freqStr) > 1000.0f ? 1000.0f : 1.0f);

  // strlen==0 kontrolu: 0 dBm GECERLI bir deger oldugundan, bos EEPROM (ilk acilis)
  // durumunu sadece araligin disinda olmasina bakarak ayirt edemeyiz (bkz. lora_radio.cpp
  // SX1268_LoRa_Setup()'taki ayni not).
  int txPower = (strlen(txpStr) == 0) ? 22 : atoi(txpStr);
  if (txPower < -9 || txPower > 22) txPower = 22;
  int ocp = atoi(ocpStr);
  if (ocp == 0 || ocp > 140) ocp = 140;

  String html = configHead("lora", "LoRa");
  html.reserve(html.length() + 1200);

  html += F("<form method='POST' action='/lora/config/lora'><fieldset><legend>LoRa</legend>");
  html += "<label>Frekans (MHz 433.775)</label><input type='text' name='freq' value='" + String(freqMhz, 3) + "' required>";
  html += "<div class='row2'><div><label>Bant Genisligi (kHz 125)</label><input type='number' name='bw' value='" + String(bwStr) + "' required></div>";
  html += "<div><label>Spreading Factor (12)</label><input type='number' name='sf' min='5' max='12' value='" + String(sfStr) + "' required></div></div>";
  html += "<label>Coding Rate (5)</label><input type='number' name='cr' min='5' max='8' value='" + String(crStr) + "' required>";

  html += F("<div class='row2'><div><label>TX Gucu (dBm)</label><select name='txpower'>");
  { const int8_t opts[] = {-9, -5, 0, 5, 10, 14, 17, 20, 22};
    for (size_t i = 0; i < sizeof(opts); i++)
      html += selOpt(String(opts[i]), String(opts[i]) + " dBm", String(txPower));
  }
  html += F("</select></div>");

  html += F("<div><label>Akim Siniri / OCP (mA, max 140)</label><select name='ocp'>");
  { const uint8_t opts[] = {40, 60, 80, 100, 120, 140};
    for (size_t i = 0; i < sizeof(opts); i++)
      html += selOpt(String(opts[i]), String(opts[i]) + " mA", String(ocp));
  }
  html += F("</select></div></div>");

  html += F("<button class='btn blue' type='submit'>LoRa Ayarlarini Kaydet</button></fieldset></form>");

  // Test Paketi Gonder: ayri bir form DEGIL (sayfa yenilenmesin diye) - buton fetch() ile
  // /lora/api/testtx'e POST atar, sonucu /lora/api/teststatus ile yoklar. Butonun kendisi
  // istek bitene kadar disabled kalir - her tiklama EN FAZLA bir paket gonderir, art arda
  // tiklamalar kuyruk olusturmaz (bkz. handleApiTestTx() notu).
  html += F("<fieldset><legend>Test Paketi Gonder</legend>"
            "<p style='color:#94a3b8;font-size:11.5px;margin:-6px 0 10px'>"
            "Mevcut kaydedilmis LoRa ayarlariyla (son kaydedilen frekans/guc/SF/CR - degisiklikler "
            "ancak yeniden baslatma sonrasi gecerli olur) RF'ten tek seferlik bir test paketi yollar. "
            "SADECE RF - APRS-IS'e gitmez.</p>"
            "<button type='button' class='btn blue' id='ttxbtn' onclick='sendTestTx()'>&#128225; Test Paketi Gonder</button>"
            "<div id='ttxres' style='margin-top:8px;font-size:13.5px;font-weight:600'></div>"
            "</fieldset>");
  html += F("<script>"
            "function sendTestTx(){"
            "var b=document.getElementById('ttxbtn'),r=document.getElementById('ttxres');"
            "b.disabled=true;b.textContent='Gonderiliyor...';r.style.color='#64748b';r.textContent='';"
            "fetch('/lora/api/testtx',{method:'POST'}).then(function(resp){return resp.json();}).then(function(d){"
            "if(!d.ok){b.disabled=false;b.textContent='\\uD83D\\uDCE1 Test Paketi Gonder';r.style.color='#dc2626';r.textContent=d.msg;return;}"
            "pollTestTx();"
            "}).catch(function(){b.disabled=false;b.textContent='\\uD83D\\uDCE1 Test Paketi Gonder';r.style.color='#dc2626';r.textContent='Baglanti hatasi';});"
            "}"
            "function pollTestTx(){"
            "fetch('/lora/api/teststatus').then(function(resp){return resp.json();}).then(function(d){"
            "var b=document.getElementById('ttxbtn'),r=document.getElementById('ttxres');"
            "if(d.busy){setTimeout(pollTestTx,500);return;}"
            "b.disabled=false;b.textContent='\\uD83D\\uDCE1 Test Paketi Gonder';"
            "if(d.result>0){r.style.color='#059669';r.textContent='\\u2705 Test paketi gonderildi!';}"
            "else{r.style.color='#dc2626';r.textContent='\\u26A0\\uFE0F Gonderim basarisiz (callsign/donanim kontrol edin)';}"
            "}).catch(function(){setTimeout(pollTestTx,1000);});"
            "}"
            "</script>");

  html += configFoot();
  server.send(200, "text/html", html);
}

void handleConfigAprsisGet() {
  char isServer[EEPROM_LEN_SERVER + 1] = {0}, isPort[EEPROM_LEN_PORT + 1] = {0}, isPass[EEPROM_LEN_PASS + 1] = {0};
  loraEepromReadStringSafe(EEPROM_ADDR_SERVER, isServer, EEPROM_LEN_SERVER);
  loraEepromReadStringSafe(EEPROM_ADDR_PORT, isPort, EEPROM_LEN_PORT);
  loraEepromReadStringSafe(EEPROM_ADDR_PASS, isPass, EEPROM_LEN_PASS);

  String html = configHead("aprsis", "APRS-IS");
  html.reserve(html.length() + 900);

  // AFSK'nin Ayarlar->APRS-IS sekmesindeki durum kartiyla AYNI desen: WiFi + gercek
  // login dogrulamasini (loraAprsVerified) yansitan APRS-IS Baglantisi badge'i. Sayfa
  // acilista "..." gosterir, asagidaki script /lora/api/stats'tan (wok/ssid/rssi/aok/aunv)
  // 3 saniyede bir canli guncelleme yapar.
  html += F("<div class='card' style='margin-bottom:16px'>"
            "<div class='ir'><span class='ik'>WiFi</span><span id='iswifi' class='badge wn'>...</span></div>"
            "<div class='ir'><span class='ik'>APRS-IS Baglantisi</span><span id='isaprs' class='badge wn'>...</span></div>"
            "</div>");

  html += F("<form method='POST' action='/lora/config/aprsis'><fieldset><legend>APRS-IS</legend>");
  html += "<label>Sunucu (euro.aprs2.net)</label><input type='text' name='host' maxlength='45' value='" + loraHtmlAttrEscape(isServer) + "' required>";
  html += "<div class='row2'><div><label>Port(14580)</label><input type='number' name='port' value='" + String(isPort) + "' required></div>";
  html += "<div><label>Passcode</label><input type='text' name='pass' maxlength='5' value='" + loraHtmlAttrEscape(isPass) + "' required></div></div>";
  html += F("<button class='btn blue' type='submit'>APRS-IS Ayarlarini Kaydet</button></fieldset></form>");

  html += F("<script>function isu(){fetch('/lora/api/stats').then(r=>r.json()).then(d=>{"
            "var w=document.getElementById('iswifi');"
            "w.textContent=d.wok?d.ssid+' ('+d.rssi+' dBm)':'Bagli degil';"
            "w.className='badge '+(d.wok?'ok':'er');"
            "var a=document.getElementById('isaprs');"
            "if(!d.aok&&!d.aunv){a.textContent='Bagli degil';a.className='badge er';}"
            "else if(d.aunv){a.textContent='Bagli (DOGRULANMADI! Passcode kontrol edin)';a.className='badge wn';}"
            "else{a.textContent='Bagli ve Dogrulandi';a.className='badge ok';}"
            "}).catch(()=>{})}"
            "isu();setInterval(isu,3000);</script>");

  html += configFoot();
  server.send(200, "text/html", html);
}

void handleConfigOpModeGet() {
  uint8_t opMode = readOpMode();

  String html = configHead("opmode", "Calisma Modu");
  html.reserve(html.length() + 600);

  html += F("<form method='POST' action='/lora/config/opmode'><fieldset><legend>Calisma Modu</legend>");
  html += F("<label>Mod</label><select name='mode'>");
  html += selOpt("0", "Sadece I-Gate", String(opMode));
  html += selOpt("1", "Sadece Digipeat (WiFi/APRS-IS'e baglanilmaz)", String(opMode));
  html += selOpt("2", "Ikisi de (I-Gate + Digipeat)", String(opMode));
  html += F("</select><button class='btn blue' type='submit'>Calisma Modunu Kaydet</button></fieldset></form>");

  html += configFoot();
  server.send(200, "text/html", html);
}

void handleConfigWifiGet() {
  // NOT: Artik LoRa'nin kendi ayri WIFI1/WIFI2 EEPROM alanlari yerine, tek WiFi
  // radyosunun GERCEKTEN kullandigi AFSK degiskenleri gosteriliyor/duzenleniyor
  // (bkz. dosya basindaki narrow extern notu).
  uint8_t wMode = (uint8_t)wifi_sel;
  char sIp[EEPROM_LEN_STATIC_IP + 1] = {0}, sGw[EEPROM_LEN_STATIC_GW + 1] = {0};
  char sSn[EEPROM_LEN_STATIC_SN + 1] = {0}, sDns[EEPROM_LEN_STATIC_DNS + 1] = {0};
  loraEepromReadStringSafe(EEPROM_ADDR_STATIC_IP, sIp, EEPROM_LEN_STATIC_IP);
  loraEepromReadStringSafe(EEPROM_ADDR_STATIC_GW, sGw, EEPROM_LEN_STATIC_GW);
  loraEepromReadStringSafe(EEPROM_ADDR_STATIC_SN, sSn, EEPROM_LEN_STATIC_SN);
  loraEepromReadStringSafe(EEPROM_ADDR_STATIC_DNS, sDns, EEPROM_LEN_STATIC_DNS);
  if (strlen(sSn) == 0) strncpy(sSn, "255.255.255.0", sizeof(sSn) - 1);
  if (strlen(sDns) == 0) strncpy(sDns, "8.8.8.8", sizeof(sDns) - 1);

  String html = configHead("wifi", "WiFi");
  html.reserve(html.length() + 2800);

  html += F("<form method='POST' action='/lora/config/wifimode'><fieldset><legend>Baglanti Yontemi</legend>");
  html += F("<label>Aktif Mod</label><select name='mode'>");
  html += selOpt("0", "Ev (Statik IP destekli)", String(wMode));
  html += selOpt("1", "GSM (Mobil Hat / DHCP)", String(wMode));
  html += F("</select><button class='btn blue' type='submit'>Baglanti Yontemini Kaydet</button></fieldset></form>");

  html += F("<form method='POST' action='/lora/config/wifi'><input type='hidden' name='mode' value='0'>"
            "<fieldset><legend>Ev WiFi</legend>");
  html += "<label>SSID</label><input type='text' name='ssid' maxlength='25' value='" + loraHtmlAttrEscape(wifi_ssid) + "'>";
  html += "<label>Sifre (bos birakilirsa degismez, en az 8 karakter)</label>"
          "<div class='pwrap'><input type='password' id='pass_ev' name='pass' maxlength='25' value='" + loraHtmlAttrEscape(wifi_pass) + "'>"
          "<button type='button' class='eyebtn' onclick=\"togglePass('pass_ev',this)\">\xF0\x9F\x91\x81</button></div>";
  html += F("<button class='btn blue' type='submit'>Ev WiFi Kaydet</button></fieldset></form>");

  html += F("<form method='POST' action='/lora/config/wifi'><input type='hidden' name='mode' value='1'>"
            "<fieldset><legend>GSM WiFi</legend>");
  html += "<label>SSID</label><input type='text' name='ssid' maxlength='25' value='" + loraHtmlAttrEscape(wifi_gsm_ssid) + "'>";
  html += "<label>Sifre (bos birakilirsa degismez, en az 8 karakter)</label>"
          "<div class='pwrap'><input type='password' id='pass_gsm' name='pass' maxlength='25' value='" + loraHtmlAttrEscape(wifi_gsm_pass) + "'>"
          "<button type='button' class='eyebtn' onclick=\"togglePass('pass_gsm',this)\">\xF0\x9F\x91\x81</button></div>";
  html += F("<button class='btn blue' type='submit'>GSM WiFi Kaydet</button></fieldset></form>");

  html += F("<form method='POST' action='/lora/config/staticip'><fieldset><legend>Ev Statik IP (bos = DHCP)</legend>");
  html += "<label>IP Adresi</label><input type='text' name='ip' maxlength='16' value='" + loraHtmlAttrEscape(sIp) + "' placeholder='orn. 192.168.1.80'>";
  html += "<label>Gateway</label><input type='text' name='gw' maxlength='16' value='" + loraHtmlAttrEscape(sGw) + "'>";
  html += "<div class='row2'><div><label>Subnet</label><input type='text' name='sn' maxlength='16' value='" + loraHtmlAttrEscape(sSn) + "'></div>";
  html += "<div><label>DNS</label><input type='text' name='dns' maxlength='16' value='" + loraHtmlAttrEscape(sDns) + "'></div></div>";
  html += F("<button class='btn blue' type='submit'>Statik IP Kaydet</button></fieldset></form>");

  html += configFoot();
  server.send(200, "text/html", html);
}

void handleConfigBackupGet() {
  String html = configHead("backup", "Yedek & Geri Yükle");
  html.reserve(html.length() + 1500);

  html += F("<fieldset><legend>Ayarları Yedekle</legend>"
            "<p style='color:#64748b;font-size:13px;margin-bottom:12px'>"
            "Tüm cihaz ayarlarını JSON dosyası olarak bilgisayarınıza veya telefonunuza yedekleyin.</p>"
            "<a href='/lora/api/backup'><button type='button' class='btn blue'>&#128190; Ayarları Yedekle (JSON İndir)</button></a>"
            "</fieldset>");

  html += F("<fieldset><legend>Yedekten Geri Yükle</legend>"
            "<p style='color:#64748b;font-size:13px;margin-bottom:12px'>"
            ".json uzantılı yedek dosyasını seçin. Geri yükleme sonrası cihaz yeniden başlayacaktır.</p>"
            "<form id='resForm'>"
            "<input type='file' id='fileInput' accept='.json' style='margin-bottom:12px'>"
            "<button type='button' class='btn red2' onclick='restoreSettings()'>&#10003; Geri Yükle</button>"
            "</form><div id='rres' style='margin-top:12px'></div></fieldset>");

  html += F("<script>"
            "function restoreSettings() {"
            "var fi = document.getElementById('fileInput');"
            "var rr = document.getElementById('rres');"
            "if(fi.files.length === 0) { rr.innerHTML = '<span style=\"color:#dc2626\">Lütfen bir dosya seçin.</span>'; return; }"
            "if(!confirm('Mevcut tüm ayarlar silinip dosyadan geri yüklenecek. Devam edilsin mi?')) return;"
            "var fr = new FileReader();"
            "fr.onload = function(e) {"
            "  try {"
            "    var j = JSON.parse(e.target.result);"
            "    if(!j.settings) { rr.innerHTML = '<span style=\"color:#dc2626\">Geçersiz dosya (settings bulunamadı).</span>'; return; }"
            "    rr.innerHTML = '<span style=\"color:#2563eb\">Yükleniyor...</span>';"
            "    var x = new XMLHttpRequest();"
            "    x.open('POST', '/lora/api/restore');"
            "    x.onload = function() { rr.innerHTML = x.responseText; };"
            "    x.onerror = function() { rr.innerHTML = '<span style=\"color:#dc2626\">Bağlantı hatası.</span>'; };"
            "    x.send(e.target.result);"
            "  } catch(err) {"
            "    rr.innerHTML = '<span style=\"color:#dc2626\">Hata: Geçersiz JSON dosyası.</span>';"
            "  }"
            "};"
            "fr.readAsText(fi.files[0]);"
            "}"
            "</script>");

  html += configFoot();
  server.send(200, "text/html", html);
}

void handleConfigStationPost() {
  if (!server.hasArg("call") || !server.hasArg("lat") || !server.hasArg("lon")) {
    server.sendHeader("Location", "/lora/config/istasyon?err=istasyon"); server.send(303); return;
  }
  String call = server.arg("call"); call.trim();
  String lat  = server.arg("lat");  lat.trim();
  String lon  = server.arg("lon");  lon.trim();
  String comment = server.arg("comment");
  String status_ = server.arg("status");
  String table = server.arg("table"); if (table.length() == 0) table = "L";
  String symbol = server.arg("symbol"); if (symbol.length() == 0) symbol = "a";
  String stType = server.arg("st_type"); if (stType.length() == 0) stType = "!";
  uint16_t intervalMin = (uint16_t)server.arg("int").toInt();
  uint8_t reTime = (uint8_t)server.arg("re_time").toInt();

  if (call.length() == 0) {
    server.sendHeader("Location", "/lora/config/istasyon?err=istasyon"); server.send(303); return;
  }

  bool changed = loraEepromWriteStringSafe(EEPROM_ADDR_CALLSIGN, call.c_str(), EEPROM_LEN_CALLSIGN);
  changed |= loraEepromWriteStringSafe(EEPROM_ADDR_LATI, lat.c_str(), EEPROM_LEN_LATI);
  changed |= loraEepromWriteStringSafe(EEPROM_ADDR_LONG, lon.c_str(), EEPROM_LEN_LONG);
  changed |= loraEepromWriteStringSafe(EEPROM_ADDR_COMMENT, comment.c_str(), EEPROM_LEN_COMMENT);
  changed |= loraEepromWriteStringSafe(EEPROM_ADDR_STATUS, status_.c_str(), EEPROM_LEN_STATUS);
  changed |= loraEepromWriteStringSafe(EEPROM_ADDR_TABLO, table.c_str(), EEPROM_LEN_TABLO);
  changed |= loraEepromWriteStringSafe(EEPROM_ADDR_ICON, symbol.c_str(), EEPROM_LEN_ICON);
  changed |= loraEepromWriteStringSafe(EEPROM_ADDR_TUR, stType.c_str(), EEPROM_LEN_TUR);

  char buf[8];
  snprintf(buf, sizeof(buf), "%u", intervalMin); changed |= loraEepromWriteStringSafe(EEPROM_ADDR_TIME, buf, EEPROM_LEN_TIME);
  snprintf(buf, sizeof(buf), "%u", reTime);      changed |= loraEepromWriteStringSafe(EEPROM_ADDR_RESTART, buf, EEPROM_LEN_RESTART);
  if (changed) EEPROM.commit();

  Serial.println(F("[Web] Istasyon ayarlari kaydedildi."));
  server.sendHeader("Location", "/lora/config/istasyon?ok=istasyon");
  server.send(303);
}

void handleConfigBlacklistPost() {
  String blacklist = server.arg("blacklist");
  blacklist.trim();
  if (blacklist.length() > EEPROM_LEN_BLACKLIST) {
    server.sendHeader("Location", "/lora/config/istasyon?err=blacklist"); server.send(303); return;
  }

  if (loraEepromWriteStringSafe(EEPROM_ADDR_BLACKLIST, blacklist.c_str(), EEPROM_LEN_BLACKLIST)) {
    EEPROM.commit();
  }

  Serial.println("[Web] Kara liste kaydedildi: " + blacklist);
  server.sendHeader("Location", "/lora/config/istasyon?ok=blacklist");
  server.send(303);
}

void handleConfigLoraPost() {
  if (!server.hasArg("freq") || !server.hasArg("bw") || !server.hasArg("sf") || !server.hasArg("cr")) {
    server.sendHeader("Location", "/lora/config/lora?err=lora"); server.send(303); return;
  }
  double freqF = server.arg("freq").toDouble();
  long freqKhz = (long)(freqF * 1000.0 + 0.5);
  unsigned long bw = (unsigned long)server.arg("bw").toInt();
  uint8_t sf = (uint8_t)server.arg("sf").toInt();
  uint8_t cr = (uint8_t)server.arg("cr").toInt();
  // hasArg kontrolu: 0 dBm GECERLI bir deger oldugundan, "txpower" alani hic
  // gonderilmemisse (orn. dogrudan API cagrisi) bunu deger araliginin disinda
  // olmasina bakarak ayirt edemeyiz - bkz. handleConfigLoraGet()/lora_radio.cpp'deki ayni not.
  int8_t txPower = server.hasArg("txpower") ? (int8_t)server.arg("txpower").toInt() : 22;
  uint8_t ocp = (uint8_t)server.arg("ocp").toInt();

  if (txPower < -9 || txPower > 22) txPower = 22;
  if (ocp == 0 || ocp > 140) ocp = 140;

  char buf[16];
  snprintf(buf, sizeof(buf), "%ld", freqKhz); bool changed = loraEepromWriteStringSafe(EEPROM_ADDR_LORAFREQ, buf, EEPROM_LEN_LORAFREQ);
  snprintf(buf, sizeof(buf), "%lu", bw);       changed |= loraEepromWriteStringSafe(EEPROM_ADDR_BANDWIDTH, buf, EEPROM_LEN_BANDWIDTH);
  snprintf(buf, sizeof(buf), "%u", sf);        changed |= loraEepromWriteStringSafe(EEPROM_ADDR_SPREADING, buf, EEPROM_LEN_SPREADING);
  snprintf(buf, sizeof(buf), "%u", cr);        changed |= loraEepromWriteStringSafe(EEPROM_ADDR_CODINGRATE, buf, EEPROM_LEN_CODINGRATE);
  snprintf(buf, sizeof(buf), "%d", txPower);   changed |= loraEepromWriteStringSafe(EEPROM_ADDR_TXPOWER, buf, EEPROM_LEN_TXPOWER);
  snprintf(buf, sizeof(buf), "%u", ocp);       changed |= loraEepromWriteStringSafe(EEPROM_ADDR_OCP, buf, EEPROM_LEN_OCP);
  if (changed) EEPROM.commit();

  Serial.println(F("[Web] LoRa ayarlari kaydedildi."));
  server.sendHeader("Location", "/lora/config/lora?ok=lora");
  server.send(303);
}

void handleConfigAprsisPost() {
  if (!server.hasArg("host") || !server.hasArg("port") || !server.hasArg("pass")) {
    server.sendHeader("Location", "/lora/config/aprsis?err=aprsis"); server.send(303); return;
  }
  String host = server.arg("host"); host.trim();
  int port = server.arg("port").toInt();
  String pass = server.arg("pass"); pass.trim();

  if (host.length() == 0 || host.length() > EEPROM_LEN_SERVER || port <= 0 || port > 65535 ||
      pass.length() == 0 || pass.length() > EEPROM_LEN_PASS) {
    server.sendHeader("Location", "/lora/config/aprsis?err=aprsis"); server.send(303); return;
  }

  bool changed = loraEepromWriteStringSafe(EEPROM_ADDR_SERVER, host.c_str(), EEPROM_LEN_SERVER);
  char buf[16];
  snprintf(buf, sizeof(buf), "%d", port);
  changed |= loraEepromWriteStringSafe(EEPROM_ADDR_PORT, buf, EEPROM_LEN_PORT);
  changed |= loraEepromWriteStringSafe(EEPROM_ADDR_PASS, pass.c_str(), EEPROM_LEN_PASS);
  if (changed) EEPROM.commit();

  Serial.println(F("[Web] APRS-IS ayarlari kaydedildi."));
  server.sendHeader("Location", "/lora/config/aprsis?ok=aprsis");
  server.send(303);
}

void handleConfigWifiPost() {
  // NOT: Artik LoRa'nin kendi ayri WIFI1/WIFI2 EEPROM alanlarina degil, tek WiFi
  // radyosunun GERCEKTEN kullandigi AFSK degiskenlerine (wifi_ssid/wifi_pass/
  // wifi_gsm_ssid/wifi_gsm_pass) yaziyor - bkz. dosya basindaki narrow extern notu.
  uint8_t wifiMode = (uint8_t)server.arg("mode").toInt();
  String ssid = server.arg("ssid"); ssid.trim();
  String pass = server.arg("pass");

  // Sifre alani bos birakilirsa mevcut sifre korunur - sadece SSID guncellenir.
  uint8_t lenSsid = EEPROM_LEN_WIFI1;  // AFSK tarafinda da 25 (WIFI1/WIFI_GSM ayni uzunluk)
  uint8_t lenPass = EEPROM_LEN_PASS1;  // AFSK tarafinda da 25 (PASS1/PASS_GSM ayni uzunluk)

  if (ssid.length() == 0 || ssid.length() > lenSsid ||
      (pass.length() > 0 && (pass.length() < 8 || pass.length() > lenPass))) {
    server.sendHeader("Location", String("/lora/config/wifi?err=wifi") + wifiMode);
    server.send(303);
    return;
  }

  if (wifiMode == 1) {
    wifi_gsm_ssid = ssid;
    if (pass.length() > 0) wifi_gsm_pass = pass;
  } else {
    wifi_ssid = ssid;
    if (pass.length() > 0) wifi_pass = pass;
  }
  saveAfskWifiSettings();

  Serial.print(F("[Web] WiFi bilgileri kaydedildi ("));
  Serial.print(wifiMode == 1 ? "GSM" : "Ev");
  Serial.println(F(")"));
  server.sendHeader("Location", String("/lora/config/wifi?ok=wifi") + wifiMode);
  server.send(303);
}

void handleConfigWifiModePost() {
  // NOT: Artik LoRa'nin kendi EEPROM_ADDR_WIFI_MODE (ham byte) alanina degil,
  // tek WiFi radyosunun GERCEKTEN kullandigi AFSK'nin wifi_sel degiskenine
  // yaziyor - bkz. dosya basindaki narrow extern notu.
  uint8_t wifiMode = (uint8_t)server.arg("mode").toInt();
  if (wifiMode > 1) {
    server.sendHeader("Location", "/lora/config/wifi?err=wifimode"); server.send(303); return;
  }
  wifi_sel = wifiMode;
  saveAfskWifiSettings();

  Serial.print(F("[Web] Aktif WiFi modu ayarlandi: "));
  Serial.println(wifiMode == 1 ? "GSM" : "Ev");
  server.sendHeader("Location", "/lora/config/wifi?ok=wifimode");
  server.send(303);
}

void handleConfigOpModePost() {
  uint8_t opMode = (uint8_t)server.arg("mode").toInt();
  if (opMode > 2) {
    server.sendHeader("Location", "/lora/config/opmode?err=opmode"); server.send(303); return;
  }
  if (EEPROM.read(EEPROM_ADDR_OPMODE) != opMode) {
    EEPROM.write(EEPROM_ADDR_OPMODE, opMode);
    EEPROM.commit();
  }

  Serial.print(F("[Web] Calisma modu ayarlandi: "));
  Serial.println(opMode == 0 ? "Sadece I-Gate" : (opMode == 1 ? "Sadece Digipeat" : "Ikisi de"));
  server.sendHeader("Location", "/lora/config/opmode?ok=opmode");
  server.send(303);
}

void handleConfigStaticIpPost() {
  String ip  = server.arg("ip");  ip.trim();
  String gw  = server.arg("gw");  gw.trim();
  String sn  = server.arg("sn");  sn.trim();  if (sn.length() == 0) sn = "255.255.255.0";
  String dns = server.arg("dns"); dns.trim(); if (dns.length() == 0) dns = "8.8.8.8";

  if (ip.length() > EEPROM_LEN_STATIC_IP || gw.length() > EEPROM_LEN_STATIC_GW ||
      sn.length() > EEPROM_LEN_STATIC_SN || dns.length() > EEPROM_LEN_STATIC_DNS) {
    server.sendHeader("Location", "/lora/config/wifi?err=staticip"); server.send(303); return;
  }

  if (ip.length() > 0) {
    IPAddress tmp;
    if (!tmp.fromString(ip) || !tmp.fromString(gw) || !tmp.fromString(sn) || !tmp.fromString(dns)) {
      server.sendHeader("Location", "/lora/config/wifi?err=staticip"); server.send(303); return;
    }
  }

  bool changed = loraEepromWriteStringSafe(EEPROM_ADDR_STATIC_IP, ip.c_str(), EEPROM_LEN_STATIC_IP);
  changed |= loraEepromWriteStringSafe(EEPROM_ADDR_STATIC_GW, gw.c_str(), EEPROM_LEN_STATIC_GW);
  changed |= loraEepromWriteStringSafe(EEPROM_ADDR_STATIC_SN, sn.c_str(), EEPROM_LEN_STATIC_SN);
  changed |= loraEepromWriteStringSafe(EEPROM_ADDR_STATIC_DNS, dns.c_str(), EEPROM_LEN_STATIC_DNS);
  if (changed) EEPROM.commit();

  Serial.print(F("[Web] Statik IP kaydedildi: "));
  Serial.println(ip.length() > 0 ? ip : "(DHCP)");
  server.sendHeader("Location", "/lora/config/wifi?ok=staticip");
  server.send(303);
}

/* Yeniden baslatma sonrasi da firmware guncellemesindeki gibi cihaz gercekten
 * tekrar cevap verene kadar '/' adresini yoklayip otomatik yonlendirir - sabit
 * bir bekleme suresine (meta-refresh vb.) guvenmek restart suresine gore
 * (WiFi/APRS-IS baglanma hizina bagli, degisken) yanlis zamanlanabilir. */
void handleRestartPost() {
  String html;
  html += F("<!DOCTYPE html><html lang='tr'><head><meta charset='UTF-8'>"
             "<meta name='viewport' content='width=device-width, initial-scale=1'>");
  html += dashboardCSS();
  html += F("</head><body><div class='w'>");
  html += F("<div class='card msg'><div class='ic'>\xE2\x87\xBB</div>"
             "<h2 style='color:#059669'>Cihaz Yeniden Baslatiliyor</h2>"
             "<p style='color:#64748b;font-size:14px'>Baglanti geri gelince otomatik "
             "olarak ana sayfaya yonlendirileceksiniz...</p></div>");
  html += F("<script>"
             "setTimeout(function poll(){"
             "fetch('/lora',{cache:'no-store'}).then(function(r){"
             "if(r.ok)window.location.href='/lora'; else setTimeout(poll,2000);"
             "}).catch(function(){setTimeout(poll,2000);});"
             "},4000);"
             "</script></div></body></html>");
  server.send(200, "text/html", html);
  rebootDisplayRequested.store(true, std::memory_order_release);
  delay(300);
  ESP.restart();
}

/* ---- WiFi uzerinden .bin firmware yukleme. Ayri bir OTA-only AP moduna gecmeye
 * gerek yok - dashboard normal calisirken de bu sayfa erisilebilir. Arduino IDE:
 * Sketch -> Export Compiled Binary ile uretilen ".ino.bin" dosyasi yuklenmelidir. */
void handleFirmwareUpdateGet() {
  String html;
  html.reserve(2600);
  html += F("<!DOCTYPE html><html lang='tr'><head><meta charset='UTF-8'>"
             "<meta name='viewport' content='width=device-width, initial-scale=1'>"
             "<title>Firmware Guncelle</title>");
  html += dashboardCSS();
  html += F("</head><body><div class='w'>");
  html += loraNavBar("ota");
  html += F("<h1>\xF0\x9F\x93\xA5 Firmware Guncelleme</h1><div class='card'>"
             "<p style='color:#64748b;font-size:14px;margin-bottom:14px'>"
             "Arduino IDE: <strong style='color:#2563eb'>Sketch &rarr; Export Compiled Binary</strong> ile "
             "<code style='color:#d97706'>.ino.bin</code> dosyasini olusturun, asagidan yukleyin. "
             "Yukleme sirasinda cihazi kapatmayin/enerjisini kesmeyin.</p>"
             "<div class='uz' id='dz' onclick=\"document.getElementById('fi').click()\">"
             "<svg width='36' height='36' fill='none' stroke='#64748b' stroke-width='2' viewBox='0 0 24 24'>"
             "<path d='M21 15v4a2 2 0 01-2 2H5a2 2 0 01-2-2v-4'/>"
             "<polyline points='17 8 12 3 7 8'/><line x1='12' y1='3' x2='12' y2='15'/></svg>"
             "<p>Tiklayin veya .bin dosyasini buraya surukleyin</p>"
             "<div class='fn' id='fn'>Dosya secilmedi</div></div>"
             "<input type='file' id='fi' accept='.bin' style='display:none'>"
             "<div class='pw' id='pw'><div id='pb'></div></div>"
             "<div id='pct' style='text-align:center;font-size:13px;color:#64748b;margin-bottom:8px;display:none'>0%</div>"
             "<button class='btn blue' id='ub' onclick='upload()' disabled>Firmware Yukle</button>"
             "<div id='res'></div></div></div>"
             "<script>"
             "var fi=document.getElementById('fi'),dz=document.getElementById('dz');"
             "function pick(f){"
             "document.getElementById('fn').textContent=f?f.name:'Dosya secilmedi';"
             "document.getElementById('ub').disabled=!f;"
             "dz.style.borderColor=f?'#2563eb':'#94a3b8';"
             "}"
             "fi.onchange=function(){pick(this.files[0]);};"
             "dz.ondragover=function(e){e.preventDefault();dz.style.borderColor='#2563eb';};"
             "dz.ondrop=function(e){e.preventDefault();if(e.dataTransfer.files[0]){fi.files=e.dataTransfer.files;pick(fi.files[0]);}};"
             // Sabit bir bekleme suresi (setTimeout) veya meta-refresh'e guvenmek yerine,
             // cihaz gercekten tekrar cevap verene kadar '/' adresini aktif olarak
             // yoklar (polling), sonra gercek sayfa navigasyonu yapar. Restart sirasinda
             // baglantinin ne zaman kesilip ne zaman geri gelecegi tahmin edilemedigi icin
             // bu, tek seferlik bir zamanlayicidan cok daha guvenilir.
             "function waitForDeviceThenGoHome(){"
             "document.getElementById('res').innerHTML="
             "\"<div class='card msg'><div class='ic'>&#10003;</div>"
             "<h2 style='color:#059669'>Guncelleme Basarili!</h2>"
             "<p>Cihaz yeniden baslatiliyor. Baglanti geri gelince otomatik yonlendirileceksiniz...</p></div>\";"
             "setTimeout(function poll(){"
             "fetch('/lora',{cache:'no-store'}).then(function(r){"
             "if(r.ok)window.location.href='/lora'; else setTimeout(poll,2000);"
             "}).catch(function(){setTimeout(poll,2000);});"
             "},4000);"
             "}"
             "function upload(){"
             "var f=fi.files[0];if(!f)return;"
             "var fd=new FormData();fd.append('firmware',f);"
             "var pw=document.getElementById('pw'),pb=document.getElementById('pb'),pc=document.getElementById('pct');"
             "pw.style.display='block';pc.style.display='block';"
             "document.getElementById('ub').disabled=true;"
             "var xhr=new XMLHttpRequest();"
             "xhr.open('POST','/lora/update');"
             "var lastPct=0,lastProgMs=Date.now();"
             "xhr.upload.onprogress=function(e){"
             "if(e.lengthComputable){lastPct=Math.round(e.loaded/e.total*100);pb.style.width=lastPct+'%';pc.textContent=lastPct+'%';}"
             "lastProgMs=Date.now();"
             "};"
             // ESP32'nin kendi AP'si uzerinden buyuk bir .bin dosyasi (genelde 1MB+) 15
             // saniyeden cok daha uzun surebilir - eskiden sabit xhr.timeout=15000 kullanilinca
             // yukleme %7 gibi erken bir noktada KESILIYOR ama ontimeout bunu HER ZAMAN basari
             // sayip "Guncelleme Tamamlandi" gosteriyordu (asil dosyanin cogu hic gitmemisken).
             // Simdi sabit sure limiti yok; bunun yerine asagidaki bekci (watchdog) SADECE
             // gercekten tikanma (20sn'dir hic ilerleme yok) durumunda hata gosterir.
             "var stallTimer=setInterval(function(){"
             "if(Date.now()-lastProgMs>20000){"
             "clearInterval(stallTimer);xhr.abort();"
             "document.getElementById('ub').disabled=false;"
             "document.getElementById('res').innerHTML=\"<div class='card msg'><div class='ic' style='color:#dc2626'>&#10007;</div><h2 style='color:#dc2626'>Yukleme Tikandi!</h2><p>20 saniyedir ilerleme yok (son: %\"+lastPct+\"). Baglanti zayif olabilir, tekrar deneyin.</p></div>\";"
             "}"
             "},2000);"
             "xhr.onload=function(){"
             "clearInterval(stallTimer);"
             "if(xhr.getResponseHeader('X-Update-Result')==='ok'){"
             "waitForDeviceThenGoHome();"
             "}else{"
             "document.getElementById('ub').disabled=false;"
             "document.getElementById('res').innerHTML=xhr.responseText;"
             "}"
             "};"
             // Cihaz, cevabi tam gonderemeden restart ederse XHR hata ile sonuclanabilir -
             // ama bu SADECE yukleme %100'e ulastiktan SONRA gercek bir basari isareti olur.
             // Yukleme daha tamamlanmadan (orn. baglanti koptugu icin) gelen bir hata ASLA
             // basari sayilmamali - aksi halde kullanici yarim kalmis bir firmware'in
             // basariyla yuklendigini sanip cihazi kullanmaya devam eder.
             "xhr.onerror=function(){"
             "clearInterval(stallTimer);"
             "if(lastPct>=100){waitForDeviceThenGoHome();}"
             "else{"
             "document.getElementById('ub').disabled=false;"
             "document.getElementById('res').innerHTML=\"<div class='card msg'><div class='ic' style='color:#dc2626'>&#10007;</div><h2 style='color:#dc2626'>Yukleme Basarisiz!</h2><p>Baglanti %\"+lastPct+\"'te koptu, dosyanin tamami gitmedi. Tekrar deneyin.</p></div>\";"
             "}"
             "};"
             "xhr.send(fd);"
             "}"
             "</script></body></html>");
  server.send(200, "text/html", html);
}

void handleFirmwareUpdatePost() {
  bool ok = !Update.hasError();
  String res = ok
    ? "<div class='card msg'><div class='ic'>&#10003;</div><h2 style='color:#059669'>Guncelleme Basarili!</h2>"
      "<p>Cihaz yeniden baslatiliyor (yaklasik 20-30 saniye surebilir). Lutfen bekleyin, "
      "ana sayfaya otomatik yonlendirileceksiniz...</p></div>"
    : "<div class='card msg'><div class='ic' style='color:#dc2626'>&#10007;</div>"
      "<h2 style='color:#dc2626'>Hata!</h2><p>" + String(Update.errorString()) + "</p></div>";

  // NOT: innerHTML ile eklenecek bu cevaptaki <script> etiketleri tarayicida
  // calismaz (XHR + innerHTML deseni script'leri yok sayar) - bu yuzden
  // yonlendirme karari icin istemci tarafina ozel bir header ile bilgi veriliyor
  // (bkz. handleFirmwareUpdateGet()'teki xhr.onload).
  server.sendHeader("X-Update-Result", ok ? "ok" : "fail");
  server.sendHeader("Connection", "close");
  server.send(200, "text/html",
    String("<!DOCTYPE html><html lang='tr'><head><meta charset='UTF-8'>"
           "<meta name='viewport' content='width=device-width, initial-scale=1'>") +
    dashboardCSS() + "</head><body><div class='w'>" + loraNavBar("ota") + res + "</div></body></html>");

  if (ok) {
    delay(1000);
    ESP.restart();
  }
}

/* Yukleme sirasinda parca parca (upload.status) cagrilan asil yazma islemi. */
void handleFirmwareUpload() {
  HTTPUpload& upload = server.upload();
  if (upload.status == UPLOAD_FILE_START) {
    Serial.printf("[Firmware] Yukleme basladi: %s\n", upload.filename.c_str());
    // ota_in_progress ARTIK burada set ediliyor - eskiden hicbir yerde true yapilmiyordu,
    // bu yuzden networkTask/Lora_main.cpp'deki "OTA surerken agir isleri atla" korumasi
    // (GPS/beacon/bulten/TX kuyrugu/IS-gate kuyrugu vb.) fiilen HIC calismiyordu. Bu
    // islerin yukleme sirasinda server.handleClient() ile CPU/ag icin yarismasi, ozellikle
    // ev WiFi'sinde (AP moduna gore daha fazla arka plan trafigi/gecikme oldugundan)
    // transferin ortasinda tikanmasina yol aciyordu.
    ota_in_progress = true;
    otaStartMillis = millis();
    loraShowOtaUploadingScreen(); // OLED'de "Yazilim Yukleniyor" goster - upload boyunca ana dongu bloke olacagi icin DOGRUDAN burada cagrilmali
    pauseContinuousAdc(); // AFSK'nin DMA/ADC kaynagini flash yazimi suresince serbest birak
    if (!Update.begin(UPDATE_SIZE_UNKNOWN)) {
      Update.printError(Serial);
    }
  } else if (upload.status == UPLOAD_FILE_WRITE) {
    if (Update.write(upload.buf, upload.currentSize) != upload.currentSize) {
      Update.printError(Serial);
    }
  } else if (upload.status == UPLOAD_FILE_END) {
    ota_in_progress = false;
    if (Update.end(true)) {
      Serial.printf("[Firmware] Tamamlandi: %u byte\n", upload.totalSize);
    } else {
      Update.printError(Serial);
      resumeContinuousAdc(); // Basarisiz oldu, cihaz restart ETMEYECEK - ADC'yi geri ac
    }
  }
}

void handleConfigApGet() {
  char apSsid[EEPROM_LEN_AP_SSID + 1] = {0};
  char apPass[EEPROM_LEN_AP_PASS + 1] = {0};
  loraEepromReadStringSafe(EEPROM_ADDR_AP_SSID, apSsid, EEPROM_LEN_AP_SSID);
  loraEepromReadStringSafe(EEPROM_ADDR_AP_PASS, apPass, EEPROM_LEN_AP_PASS);

  String html = configHead("ap", "Erişim Noktası (AP) Ayarları");
  html += F("<form method='POST' action='/lora/config/ap'>"
            "<fieldset><legend>AP (Erişim Noktası) Ayarları</legend>"
            "<p style='font-size:12px;color:#64748b;margin-bottom:12px'>"
            "Cihazın kendi oluşturduğu WiFi ağının adı ve şifresi. Boş bırakırsanız varsayılan değerler kullanılır.</p>"
            "<label>AP SSID (Ağ Adı)</label>"
            "<input type='text' name='ap_ssid' maxlength='24' value='");
  html += String(apSsid);
  html += F("'>"
            "<label>AP Şifresi (En az 8 karakter)</label>"
            "<div class='pwrap'>"
            "<input type='password' name='ap_pass' id='ap_pass' maxlength='24' value='");
  html += String(apPass);
  html += F("'>"
            "<button type='button' class='eyebtn' onclick=\"togglePass('ap_pass',this)\">\xF0\x9F\x91\x81</button>"
            "</div>"
            "</fieldset>"
            "<button class='btn blue' type='submit'>\xF0\x9F\x92\xBE AP Ayarlarını Kaydet</button>"
            "</form>");
  html += configFoot();
  server.send(200, "text/html", html);
}

void handleConfigApPost() {
  if (server.hasArg("ap_ssid") && server.hasArg("ap_pass")) {
    String apSsid = server.arg("ap_ssid");
    String apPass = server.arg("ap_pass");

    loraEepromWriteStringSafe(EEPROM_ADDR_AP_SSID, apSsid.c_str(), EEPROM_LEN_AP_SSID);
    loraEepromWriteStringSafe(EEPROM_ADDR_AP_PASS, apPass.c_str(), EEPROM_LEN_AP_PASS);
    EEPROM.commit();

    server.sendHeader("Location", "/lora/config/ap?ok=AP");
    server.send(303);
  } else {
    server.sendHeader("Location", "/lora/config/ap?err=Eksik");
    server.send(303);
  }
}

void handleApiBackup() {
  String json = "{\n";
  json += "  \"firmware\": \"IGATE_OTA\",\n";
  
  char call[EEPROM_LEN_CALLSIGN + 1] = {0}; loraEepromReadStringSafe(EEPROM_ADDR_CALLSIGN, call, EEPROM_LEN_CALLSIGN);
  json += "  \"callsign\": \"" + loraHtmlAttrEscape(call) + "\",\n";
  json += "  \"uptime\": \"" + loraGetUptimeString() + "\",\n";
  json += "  \"settings\": {\n";
  
  // Ag: tek WiFi radyosunun GERCEKTEN kullandigi AFSK degiskenleri yedeklenir
  // (bkz. dosya basindaki narrow extern notu), LoRa'nin kendi ayri/kullanilmayan
  // WIFI1/WIFI2 EEPROM alanlari degil.
  json += "    \"wifi_ssid\": \"" + loraHtmlAttrEscape(wifi_ssid) + "\",\n";
  json += "    \"wifi_pass\": \"" + loraHtmlAttrEscape(wifi_pass) + "\",\n";
  json += "    \"wifi_gsm_ssid\": \"" + loraHtmlAttrEscape(wifi_gsm_ssid) + "\",\n";
  json += "    \"wifi_gsm_pass\": \"" + loraHtmlAttrEscape(wifi_gsm_pass) + "\",\n";
  json += "    \"wifi_mode\": " + String(wifi_sel) + ",\n";
  
  char sip[EEPROM_LEN_STATIC_IP+1]={0}; loraEepromReadStringSafe(EEPROM_ADDR_STATIC_IP, sip, EEPROM_LEN_STATIC_IP);
  char sgw[EEPROM_LEN_STATIC_GW+1]={0}; loraEepromReadStringSafe(EEPROM_ADDR_STATIC_GW, sgw, EEPROM_LEN_STATIC_GW);
  char ssn[EEPROM_LEN_STATIC_SN+1]={0}; loraEepromReadStringSafe(EEPROM_ADDR_STATIC_SN, ssn, EEPROM_LEN_STATIC_SN);
  char sds[EEPROM_LEN_STATIC_DNS+1]={0}; loraEepromReadStringSafe(EEPROM_ADDR_STATIC_DNS, sds, EEPROM_LEN_STATIC_DNS);
  json += "    \"static_ip\": \"" + loraHtmlAttrEscape(sip) + "\",\n";
  json += "    \"static_gw\": \"" + loraHtmlAttrEscape(sgw) + "\",\n";
  json += "    \"static_sn\": \"" + loraHtmlAttrEscape(ssn) + "\",\n";
  json += "    \"static_dns\": \"" + loraHtmlAttrEscape(sds) + "\",\n";

  // Istasyon
  char lat[EEPROM_LEN_LATI+1]={0}; loraEepromReadStringSafe(EEPROM_ADDR_LATI, lat, EEPROM_LEN_LATI);
  char lon[EEPROM_LEN_LONG+1]={0}; loraEepromReadStringSafe(EEPROM_ADDR_LONG, lon, EEPROM_LEN_LONG);
  char tbl[EEPROM_LEN_TABLO+1]={0}; loraEepromReadStringSafe(EEPROM_ADDR_TABLO, tbl, EEPROM_LEN_TABLO);
  char sym[EEPROM_LEN_ICON+1]={0}; loraEepromReadStringSafe(EEPROM_ADDR_ICON, sym, EEPROM_LEN_ICON);
  char com[EEPROM_LEN_COMMENT+1]={0}; loraEepromReadStringSafe(EEPROM_ADDR_COMMENT, com, EEPROM_LEN_COMMENT);
  char sta[EEPROM_LEN_STATUS+1]={0}; loraEepromReadStringSafe(EEPROM_ADDR_STATUS, sta, EEPROM_LEN_STATUS);
  char tim[EEPROM_LEN_TIME+1]={0}; loraEepromReadStringSafe(EEPROM_ADDR_TIME, tim, EEPROM_LEN_TIME);
  json += "    \"aprs_lat\": \"" + loraHtmlAttrEscape(lat) + "\",\n";
  json += "    \"aprs_lon\": \"" + loraHtmlAttrEscape(lon) + "\",\n";
  json += "    \"aprs_table\": \"" + loraHtmlAttrEscape(tbl) + "\",\n";
  json += "    \"aprs_symbol\": \"" + loraHtmlAttrEscape(sym) + "\",\n";
  json += "    \"aprs_comment\": \"" + loraHtmlAttrEscape(com) + "\",\n";
  json += "    \"aprs_status\": \"" + loraHtmlAttrEscape(sta) + "\",\n";
  json += "    \"aprs_interval\": " + String(atoi(tim)) + ",\n";
  json += "    \"op_mode\": " + String(readOpMode()) + ",\n";

  // APRS-IS
  char aps[EEPROM_LEN_SERVER+1]={0}; loraEepromReadStringSafe(EEPROM_ADDR_SERVER, aps, EEPROM_LEN_SERVER);
  char app[EEPROM_LEN_PORT+1]={0}; loraEepromReadStringSafe(EEPROM_ADDR_PORT, app, EEPROM_LEN_PORT);
  char apw[EEPROM_LEN_PASS+1]={0}; loraEepromReadStringSafe(EEPROM_ADDR_PASS, apw, EEPROM_LEN_PASS);
  json += "    \"aprs_server\": \"" + loraHtmlAttrEscape(aps) + "\",\n";
  json += "    \"aprs_port\": " + String(atoi(app)) + ",\n";
  json += "    \"aprs_pass\": \"" + loraHtmlAttrEscape(apw) + "\",\n";

  // LoRa
  char lfq[EEPROM_LEN_LORAFREQ+1]={0}; loraEepromReadStringSafe(EEPROM_ADDR_LORAFREQ, lfq, EEPROM_LEN_LORAFREQ);
  char lbw[EEPROM_LEN_BANDWIDTH+1]={0}; loraEepromReadStringSafe(EEPROM_ADDR_BANDWIDTH, lbw, EEPROM_LEN_BANDWIDTH);
  char lsf[EEPROM_LEN_SPREADING+1]={0}; loraEepromReadStringSafe(EEPROM_ADDR_SPREADING, lsf, EEPROM_LEN_SPREADING);
  char lcr[EEPROM_LEN_CODINGRATE+1]={0}; loraEepromReadStringSafe(EEPROM_ADDR_CODINGRATE, lcr, EEPROM_LEN_CODINGRATE);
  char ltp[EEPROM_LEN_TXPOWER+1]={0}; loraEepromReadStringSafe(EEPROM_ADDR_TXPOWER, ltp, EEPROM_LEN_TXPOWER);
  char loc[EEPROM_LEN_OCP+1]={0}; loraEepromReadStringSafe(EEPROM_ADDR_OCP, loc, EEPROM_LEN_OCP);
  json += "    \"lora_freq\": \"" + loraHtmlAttrEscape(lfq) + "\",\n";
  json += "    \"lora_bw\": " + String(atoi(lbw)) + ",\n";
  json += "    \"lora_sf\": " + String(atoi(lsf)) + ",\n";
  json += "    \"lora_cr\": " + String(atoi(lcr)) + ",\n";
  json += "    \"lora_txpower\": " + String(atoi(ltp)) + ",\n";
  json += "    \"lora_ocp\": " + String(atoi(loc)) + ",\n";

  // Kara Liste
  char blk[EEPROM_LEN_BLACKLIST+1]={0}; loraEepromReadStringSafe(EEPROM_ADDR_BLACKLIST, blk, EEPROM_LEN_BLACKLIST);
  json += "    \"blacklist\": \"" + loraHtmlAttrEscape(blk) + "\",\n";

  // AP
  char apss[EEPROM_LEN_AP_SSID+1]={0}; loraEepromReadStringSafe(EEPROM_ADDR_AP_SSID, apss, EEPROM_LEN_AP_SSID);
  char appw[EEPROM_LEN_AP_PASS+1]={0}; loraEepromReadStringSafe(EEPROM_ADDR_AP_PASS, appw, EEPROM_LEN_AP_PASS);
  json += "    \"ap_ssid\": \"" + loraHtmlAttrEscape(apss) + "\",\n";
  json += "    \"ap_pass\": \"" + loraHtmlAttrEscape(appw) + "\"\n";

  json += "  }\n}";
  
  String filename = "aprs_igate_yedek_" + String(call) + ".json";
  server.sendHeader("Content-Disposition", "attachment; filename=\"" + filename + "\"");
  server.send(200, "application/json", json);
}

void handleApiRestore() {
  String body = server.arg("plain");
  if (body.length() < 10 || body.indexOf("\"settings\"") < 0) {
    server.send(400, "text/html", "<span style='color:#dc2626'>Hata: Gecerli yedek dosyasi degil.</span>");
    return;
  }

  auto jsonStr = [&](const char* key) -> String {
    String search = String("\"" ) + key + "\": \"";
    int start = body.indexOf(search);
    if (start < 0) return "";
    start += search.length();
    int end = body.indexOf('"', start);
    while (end > 0 && body.charAt(end - 1) == '\\') end = body.indexOf('"', end + 1);
    if (end < 0) return "";
    String val = body.substring(start, end);
    val.replace("\\'", "'"); val.replace("\\\\", "\\");
    return val;
  };
  auto jsonInt = [&](const char* key, int def) -> int {
    String search = String("\"" ) + key + "\": ";
    int start = body.indexOf(search);
    if (start < 0) return def;
    start += search.length();
    int end = start;
    while (end < (int)body.length() && body.charAt(end) != ',' && body.charAt(end) != '\n' && body.charAt(end) != '}' && body.charAt(end) != ' ') end++;
    return body.substring(start, end).toInt();
  };

  // WiFi/GSM bilgileri: LoRa'nin kendi ayri (artik kullanilmayan) WIFI1/WIFI2 EEPROM
  // alanlari yerine, tek WiFi radyosunun GERCEKTEN kullandigi AFSK degiskenlerine
  // yazilir (bkz. dosya basindaki narrow extern notu ve saveAfskWifiSettings()).
  String w1 = jsonStr("wifi_ssid"); if (w1.length() > 0) wifi_ssid = w1;
  String p1 = jsonStr("wifi_pass"); if (p1.length() >= 8) wifi_pass = p1;
  String w2 = jsonStr("wifi_gsm_ssid"); if (w2.length() > 0) wifi_gsm_ssid = w2;
  String p2 = jsonStr("wifi_gsm_pass"); if (p2.length() >= 8 || p2.length() == 0) wifi_gsm_pass = p2;

  String sip = jsonStr("static_ip"); loraEepromWriteStringSafe(EEPROM_ADDR_STATIC_IP, sip.c_str(), EEPROM_LEN_STATIC_IP);
  String sgw = jsonStr("static_gw"); loraEepromWriteStringSafe(EEPROM_ADDR_STATIC_GW, sgw.c_str(), EEPROM_LEN_STATIC_GW);
  String ssn = jsonStr("static_sn"); if(ssn.length()==0) ssn="255.255.255.0"; loraEepromWriteStringSafe(EEPROM_ADDR_STATIC_SN, ssn.c_str(), EEPROM_LEN_STATIC_SN);
  String sds = jsonStr("static_dns"); if(sds.length()==0) sds="8.8.8.8"; loraEepromWriteStringSafe(EEPROM_ADDR_STATIC_DNS, sds.c_str(), EEPROM_LEN_STATIC_DNS);
  
  String cal = jsonStr("callsign"); if(cal.length()==0) cal="NOCALL-10"; loraEepromWriteStringSafe(EEPROM_ADDR_CALLSIGN, cal.c_str(), EEPROM_LEN_CALLSIGN);
  String lat = jsonStr("aprs_lat"); loraEepromWriteStringSafe(EEPROM_ADDR_LATI, lat.c_str(), EEPROM_LEN_LATI);
  String lon = jsonStr("aprs_lon"); loraEepromWriteStringSafe(EEPROM_ADDR_LONG, lon.c_str(), EEPROM_LEN_LONG);
  String tbl = jsonStr("aprs_table"); loraEepromWriteStringSafe(EEPROM_ADDR_TABLO, tbl.c_str(), EEPROM_LEN_TABLO);
  String sym = jsonStr("aprs_symbol"); loraEepromWriteStringSafe(EEPROM_ADDR_ICON, sym.c_str(), EEPROM_LEN_ICON);
  String com = jsonStr("aprs_comment"); loraEepromWriteStringSafe(EEPROM_ADDR_COMMENT, com.c_str(), EEPROM_LEN_COMMENT);
  String sta = jsonStr("aprs_status"); loraEepromWriteStringSafe(EEPROM_ADDR_STATUS, sta.c_str(), EEPROM_LEN_STATUS);
  
  String aps = jsonStr("aprs_server"); loraEepromWriteStringSafe(EEPROM_ADDR_SERVER, aps.c_str(), EEPROM_LEN_SERVER);
  String apw = jsonStr("aprs_pass"); loraEepromWriteStringSafe(EEPROM_ADDR_PASS, apw.c_str(), EEPROM_LEN_PASS);
  
  String lfq = jsonStr("lora_freq"); loraEepromWriteStringSafe(EEPROM_ADDR_LORAFREQ, lfq.c_str(), EEPROM_LEN_LORAFREQ);
  String blk = jsonStr("blacklist"); blk.toUpperCase(); loraEepromWriteStringSafe(EEPROM_ADDR_BLACKLIST, blk.c_str(), EEPROM_LEN_BLACKLIST);
  
  String apss = jsonStr("ap_ssid"); loraEepromWriteStringSafe(EEPROM_ADDR_AP_SSID, apss.c_str(), EEPROM_LEN_AP_SSID);
  String appw = jsonStr("ap_pass"); if(appw.length()>=8) loraEepromWriteStringSafe(EEPROM_ADDR_AP_PASS, appw.c_str(), EEPROM_LEN_AP_PASS);

  // Integer degiskenleri cek
  // NOT: op_mode LORA_EEPROM'da ASCII string olarak degil HAM TEK BYTE olarak tutulur
  // (bkz. readOpMode() - EEPROM.read ile dogrudan okur). loraEepromWriteStringSafe ile
  // yazilirsa '0'/'1'/'2' karakterleri (0x30-0x32) yazilir, bu da okuma tarafinda
  // taninmayip sessizce varsayilana (Ikisi de) duser.
  // wifi_mode ise ARTIK LoRa'nin kendi EEPROM_ADDR_WIFI_MODE alanina degil, tek WiFi
  // radyosunun GERCEKTEN kullandigi AFSK'nin wifi_sel degiskenine yazilir.
  wifi_sel = jsonInt("wifi_mode", 0);
  saveAfskWifiSettings();
  EEPROM.write(EEPROM_ADDR_OPMODE, (uint8_t)jsonInt("op_mode", 2));
  char buf[16];
  snprintf(buf, sizeof(buf), "%d", jsonInt("aprs_interval", 10)); loraEepromWriteStringSafe(EEPROM_ADDR_TIME, buf, EEPROM_LEN_TIME);
  snprintf(buf, sizeof(buf), "%d", jsonInt("aprs_port", 14580)); loraEepromWriteStringSafe(EEPROM_ADDR_PORT, buf, EEPROM_LEN_PORT);
  snprintf(buf, sizeof(buf), "%d", jsonInt("lora_bw", 125)); loraEepromWriteStringSafe(EEPROM_ADDR_BANDWIDTH, buf, EEPROM_LEN_BANDWIDTH);
  snprintf(buf, sizeof(buf), "%d", jsonInt("lora_sf", 12)); loraEepromWriteStringSafe(EEPROM_ADDR_SPREADING, buf, EEPROM_LEN_SPREADING);
  snprintf(buf, sizeof(buf), "%d", jsonInt("lora_cr", 5)); loraEepromWriteStringSafe(EEPROM_ADDR_CODINGRATE, buf, EEPROM_LEN_CODINGRATE);
  snprintf(buf, sizeof(buf), "%d", jsonInt("lora_txpower", 22)); loraEepromWriteStringSafe(EEPROM_ADDR_TXPOWER, buf, EEPROM_LEN_TXPOWER);
  snprintf(buf, sizeof(buf), "%d", jsonInt("lora_ocp", 140)); loraEepromWriteStringSafe(EEPROM_ADDR_OCP, buf, EEPROM_LEN_OCP);

  EEPROM.commit();
  Serial.println("[WEB] Ayarlar yedekten geri yuklendi, yeniden baslatiliyor.");
  
  server.send(200, "text/html", "<span style='color:#059669'>Basarili! Cihaz yeniden basliyor...</span>");
  rebootDisplayRequested.store(true, std::memory_order_release);
  delay(1000);
  ESP.restart();
}

void setupDashboard() {
  // NOT (birlesik sketch): Butun rotalar "/lora" onekiyle kaydediliyor - bu sunucu artik
  // AFSK'nin da kullandigi PAYLASILAN "server" (port 80) nesnesi, AFSK kendi rotalarini
  // oneksiz ("/","/config","/update" vb.) kaydediyor. Oneksiz kalsaydi AFSK'nin "/update"
  // rotasiyla CAKISIRDI.
  server.on("/lora", HTTP_GET, handleDashboardRoot);
  server.on("/lora/api/stats", HTTP_GET, handleApiStats);
  server.on("/lora/api/compass", HTTP_GET, handleApiCompass);
  server.on("/lora/api/packets", HTTP_GET, handleApiPackets);
  server.on("/lora/api/testtx", HTTP_POST, handleApiTestTx);
  server.on("/lora/api/teststatus", HTTP_GET, handleApiTestTxStatus);
  server.on("/lora/config", HTTP_GET, handleConfigRedirect);
  server.on("/lora/config/istasyon", HTTP_GET, handleConfigIstasyonGet);
  server.on("/lora/config/lora", HTTP_GET, handleConfigLoraGet);
  server.on("/lora/config/aprsis", HTTP_GET, handleConfigAprsisGet);
  server.on("/lora/config/opmode", HTTP_GET, handleConfigOpModeGet);
  server.on("/lora/config/wifi", HTTP_GET, handleConfigWifiGet);
  server.on("/lora/config/ap", HTTP_GET, handleConfigApGet);
  server.on("/lora/config/backup", HTTP_GET, handleConfigBackupGet);
  server.on("/lora/api/backup", HTTP_GET, handleApiBackup);
  server.on("/lora/api/restore", HTTP_POST, handleApiRestore);
  server.on("/lora/config/station", HTTP_POST, handleConfigStationPost);
  server.on("/lora/config/blacklist", HTTP_POST, handleConfigBlacklistPost);
  server.on("/lora/config/lora", HTTP_POST, handleConfigLoraPost);
  server.on("/lora/config/aprsis", HTTP_POST, handleConfigAprsisPost);
  server.on("/lora/config/wifi", HTTP_POST, handleConfigWifiPost);
  server.on("/lora/config/ap", HTTP_POST, handleConfigApPost);
  server.on("/lora/config/wifimode", HTTP_POST, handleConfigWifiModePost);
  server.on("/lora/config/staticip", HTTP_POST, handleConfigStaticIpPost);
  server.on("/lora/config/opmode", HTTP_POST, handleConfigOpModePost);
  server.on("/lora/restart", HTTP_ANY, handleRestartPost);
  server.on("/lora/update", HTTP_GET, handleFirmwareUpdateGet);
  server.on("/lora/update", HTTP_POST, handleFirmwareUpdatePost, handleFirmwareUpload);
  // NOT: onNotFound KALDIRILMADI ama artik PAYLASILAN sunucu icin global bir "not found"
  // handler'i olarak calisiyor - AFSK'nin setupWeb()'i kendi onNotFound'unu kaydetmiyorsa
  // bu, sunucu genelinde son kaydedilen olarak gecerli olur (WebServer kutuphanesi tek bir
  // onNotFound tutar). Davranis degisikligi kapsam disi birakildi (bu gorev sadece
  // route/tek-sunucu birlestirmesini kapsiyor).
  server.onNotFound([]() {
    server.send(404, "text/plain", "Not found");
  });
  // NOT (birlesik sketch): server.begin() BURADAN KALDIRILDI - sunucu artik AFSK'nin
  // setupWeb()'i tarafindan TEK SEFER baslatiliyor (bkz. Afsk_web_dashboard.cpp). Ayni
  // WebServer nesnesinde begin()'i iki kez cagirmak gereksiz/riskliydi.
  Serial.println(F("[Dashboard] LoRa durum paneli rotalari kaydedildi (http://<cihaz-ip>/lora)"));
}
