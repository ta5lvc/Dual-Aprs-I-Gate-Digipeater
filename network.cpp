#include "Lora_globals.h"
#include <lwip/sockets.h>  // TCP keepalive icin

/* WiFi / APRS-IS baglanti zaman damgalari - sadece bu dosya icinde kullaniliyor */
static unsigned long lastWiFiCheck    = 0;
static unsigned long lastAprsCheck    = 0;
// WIFI_CHECK_INTERVAL 15sn -> 30sn: ESP32 WiFi.begin() asenkron.
// Onceki girisim tamamlanmadan disconnect() cagirmak WiFi stack'i yoruyor.
// Referans projede (richonguzman) de 30 sn kullaniliyor.
static const unsigned long WIFI_CHECK_INTERVAL  = 30000;  // 30 sn
static const unsigned long APRS_CHECK_INTERVAL  = 30000;  // 30 sn

// FIX: 10 dak -> 4 dak. Half-open baglantilari daha hizli tespit et.
static const unsigned long APRS_SILENT_TIMEOUT = 900000; // 15 dakika sessizlik (OS TCP Keepalive zaten 2 dk icinde kopuklugu anlar)

/* Reconnect backoff - art arda hizli reconnect dongusunu onler */
static unsigned long lastReconnectAttempt = 0;
static const unsigned long RECONNECT_BACKOFF_MS = 60000; // Basarisiz denemeler arasi min 60 sn

// ONEMLI (birlesik sketch - saha testinde tespit edilen IP/brownout duzeltmesi):
// Bu fonksiyon ESKIDEN kendi WiFi.begin()/WiFi.config() cagrisini yapiyordu - tek
// WiFi radyosu uzerinde AFSK'nin ana .ino'su ZATEN bir STA baglantisi (statik IP
// ile) kurmusken, LoRa'nin loraSetup()'i bu fonksiyonu cagirinca STA arayuzu
// WiFi.begin() ile YENIDEN baslatiliyor, AFSK'nin statik IP ayari kayboluyor ve
// DHCP'den TAMAMEN FARKLI bir IP alinip AFSK'nin dashboard'u da erisilmez hale
// geliyordu (orn. AFSK 192.168.1.99 statik IP ile ayaktayken, LoRa'nin kendi
// baglantisi 192.168.1.113 DHCP IP alip radyoyu "coplemis"ti). Ayrica bu surekli
// disconnect/reconnect dongusu ekstra akim cekip brownout reset'lerine de katkida
// bulunuyordu. Duzeltme: iki alt sistem de AYNI WiFi'ye baglanacak, ama baglanti
// kurma/surdurme SADECE AFSK'nin ana .ino'sunun (setup()+handleNetwork()) sorumlulugunda -
// LoRa tarafi (bu fonksiyon ve checkWiFiReconnect()) artik kendi WiFi.begin()/
// WiFi.disconnect() cagrisi yapmiyor, sadece MEVCUT baglanti durumunu okuyup AFSK
// baglaninca APRS-IS baglantisini ve kalan LoRa prosedurunu (beacon/status/telemetri)
// yurutuyor.
bool connectWiFi() {
  return (WiFi.status() == WL_CONNECTED);
}


bool connectAprsIs() {
  // Yeni baglanti denemesi basladi - onceki (varsa) dogrulama durumu artik gecersiz.
  // Boylece asagidaki tum erken-cikis (return false) yollarindan HERHANGI birinde
  // loraAprsVerified zaten false kalir, tek tek her hata dalinda ayrica sifirlamaya
  // gerek kalmaz.
  loraAprsVerified = false;

  char server[EEPROM_LEN_SERVER + 1] = {0};
  char portStr[EEPROM_LEN_PORT + 1]  = {0};
  char passStr[EEPROM_LEN_PASS + 1]  = {0};
  char call[EEPROM_LEN_CALLSIGN + 1] = {0};

  loraEepromReadStringSafe(EEPROM_ADDR_SERVER,   server,  EEPROM_LEN_SERVER);
  loraEepromReadStringSafe(EEPROM_ADDR_PORT,     portStr, EEPROM_LEN_PORT);
  loraEepromReadStringSafe(EEPROM_ADDR_PASS,     passStr, EEPROM_LEN_PASS);
  loraEepromReadStringSafe(EEPROM_ADDR_CALLSIGN, call,    EEPROM_LEN_CALLSIGN);

  int port = atoi(portStr);
  if (strlen(server) == 0 || port <= 0) {
    Serial.println(F("[APRS-IS] Server/Port bos, baglanti yapilmiyor."));
    return false;
  }

  // Onceki baglanti varsa temizle
  if (aprsClient.connected()) {
    aprsClient.stop();
  }

  Serial.print(F("[APRS-IS] Baglaniliyor: "));
  Serial.print(server); Serial.print(":"); Serial.println(port);

  aprsClient.setTimeout(8000); // 8 sn timeout (5 sn bazen yetmiyordu)
  yield();
  bool ok = aprsClient.connect(server, port);
  yield();

  if (!ok) {
    Serial.println(F("[APRS-IS] Baglanti BASARISIZ!"));
    lastReconnectAttempt = millis(); // backoff zamanlayicisini guncelle
    return false;
  }

  // Login paketi gonder (filter olmadan - I-Gate sadece gonderiyor)
  char loginBuf[128];
  snprintf(loginBuf, sizeof(loginBuf),
           "user %s pass %s vers ESP32-IGATE 1.0\r\n",
           call, passStr);
  aprsClient.print(loginBuf);
  // NOT: connCount sadece basarili login sonrasi artirilacak

  // Sunucu once banner (#aprsc...) sonra login yaniti (#logresp...) gonderiyor
  // "logresp" satirini bulana kadar en fazla 4 satir oku (maks 1.5 sn/satir).
  // ONEMLI: Bu fonksiyon loraTask (Core0) icinde CAGRIYI YAPAN kodla (loraLoop())
  // AYNI gorevde, SENKRON calisiyor - bu bekleme boyunca processLoRaPacket() hic
  // cagrilmaz. RadioLib'in SX1268 alici tamponu tek paketliktir: bu pencerede
  // (eskiden en kotu ihtimalle 6*3sn=18sn olabiliyordu) YENI bir LoRa paketi
  // gelirse kaybolabilir/uzerine yazilabilir. Once toplam bekleme suresini
  // (18sn -> en fazla 6sn) kisalttik; ayrica ISR zaten paketi aldiysa (receivedFlag)
  // burada hemen isleyip RadioLib'in FIFO'sunu bosaltiyoruz ki arka arkaya gelen
  // ikinci bir paket icin yer acilsin.
  bool loginVerified = false;
  bool loginChecked  = false;
  for (int attempt = 0; attempt < 4; attempt++) {
    // Bu satir icin veri bekle
    unsigned long lineWait = millis();
    while (!aprsClient.available() && (millis() - lineWait) < 1500) {
      if (receivedFlag) processLoRaPacket(); // login beklerken gelen LoRa paketini kaybetme
      delay(20);
      feedWatchdog();
      yield();
    }
    if (!aprsClient.available()) break; // timeout

    char loginResp[128] = {0};
    int n = aprsClient.readBytesUntil('\n', loginResp, sizeof(loginResp) - 1);
    loginResp[n] = '\0';
    Serial.print(F("[APRS-IS] Sunucu: "));
    Serial.println(loginResp);

    // "logresp" satiri mi? Iste asil login yaniti bu
    if (strstr(loginResp, "logresp") != NULL) {
      loginChecked = true;
      if (strstr(loginResp, "unverified") != NULL) {
        // FIX: Referans projede (richonguzman) unverified → aprsIsClient.stop() çağrılıyor.
        // Yanlış passcode ile açık kalan bağlantı sunucu tarafından kickleniyor;
        // hemen kapatmak daha temiz ve reconnect backoff'u doğru tetikliyor.
        Serial.println(F("[APRS-IS] HATA: Login DOGRULANAMADI! (Passcode yanlis - baglanti kapatiliyor)"));
        aprsClient.stop();
        lastReconnectAttempt = millis();
        return false;
      } else if (strstr(loginResp, "verified") != NULL) {
        Serial.println(F("[APRS-IS] Login DOGRULANDI!"));
        loginVerified = true;
      }
      break; // logresp bulundu, daha fazla okumaya gerek yok
    }
    // Baska satirsa (banner vs.) devam et
  }
  if (!loginChecked) {
    Serial.println(F("[APRS-IS] Login yaniti alinamadi (timeout)."));
    // Login yanitı gelmedi - baglantıyı kapat ve basarisiz say
    aprsClient.stop();
    lastReconnectAttempt = millis();
    return false;
  }

  // FIX: loginVerified == false ise (logresp alındı ama "verified" satırı yoktu)
  // bağlantıyı kapat. Passcode sunucuya ulaştı ama onaylanmadı.
  if (!loginVerified) {
    Serial.println(F("[APRS-IS] HATA: logresp alindi ama 'verified' bulunamadi. Baglanti kapatiliyor."));
    aprsClient.stop();
    lastReconnectAttempt = millis();
    return false;
  }

  // Baglanti ve login basarili - artik aprsClient.connected()==true GERCEKTEN
  // dogrulanmis bir oturumu temsil ediyor (AFSK'nin aprsVerified'iyle AYNI anlam).
  loraAprsVerified = true;
  connCount++;                       // Sadece dogrulanan basarili loginlerde artir
  lastAprsDataMs = millis();         // zaman damgasini sifirla
  lastAprsKeepalive = millis();      // keepalive zamanlayicisini sifirla

  // FIX (Ana duzeltme): Basarili login sonrasi lastReconnectAttempt SIFIRLA.
  // Onceden millis() set ediliyordu: baglanti 30 sn sonra kopsa
  // (now - lastReconnectAttempt) = 30s < 60s → 60 sn boyunca reconnect YAPMIYOR!
  // Sifirlamak: kopma aninda (now - 0) >> 60s → hemen reconnect yapilir.
  // Backoff SADECE basarisiz denemelerde (asagida) millis() olarak set edilir.
  lastReconnectAttempt = 0;

  // --- TCP socket seviyesinde keepalive etkinlestir ---
  // Bu, NAT router'in TCP oturumunu sessizce dusurmesini engeller
  int sockFd = aprsClient.fd();
  if (sockFd >= 0) {
    int optVal = 1;
    setsockopt(sockFd, SOL_SOCKET,  SO_KEEPALIVE,  &optVal, sizeof(optVal));
    int idleSec     = 60;  // 60 sn sessizlikten sonra ilk probe
    int intervalSec = 10;  // Problar arasi 10 sn
    int probeCnt    = 5;   // 5 probe basarisiz olursa baglantiyi kes
    setsockopt(sockFd, IPPROTO_TCP, TCP_KEEPIDLE,  &idleSec,     sizeof(idleSec));
    setsockopt(sockFd, IPPROTO_TCP, TCP_KEEPINTVL, &intervalSec, sizeof(intervalSec));
    setsockopt(sockFd, IPPROTO_TCP, TCP_KEEPCNT,   &probeCnt,    sizeof(probeCnt));
    Serial.println(F("[APRS-IS] TCP socket keepalive AKTIF (60s/10s/5p)."));
  } else {
    Serial.println(F("[APRS-IS] UYARI: TCP socket fd alinamadi, keepalive ayarlanamadi."));
  }

  // Login tamamlandi. Normal okuma operasyonlari icin timeout'u kisalt.
  // 8 sn (baglanti icin) → 1 sn (normal okuma icin)
  aprsClient.setTimeout(1000);

  Serial.println(F("[APRS-IS] Baglanti BASARILI."));
  return true;
}

void checkWiFiReconnect() {
  if (WiFi.getMode() == WIFI_AP) return;

  unsigned long now = millis();
  if ((now - lastWiFiCheck) < WIFI_CHECK_INTERVAL) return;
  lastWiFiCheck = now;

  wl_status_t wifiStatus = WiFi.status();

  if (wifiStatus == WL_CONNECTED) {
    // Baglanti saglam, bir sey yapma
    return;
  }

  // WL_IDLE_STATUS: WiFi.begin() cagirildi ama henuz baglanilamadi.
  // Bu durumda tekrar disconnect/begin yapmak baglantıyı daha da uzatiyor.
  // Sadece gercekten kopuk (WL_DISCONNECTED, WL_CONNECT_FAILED, WL_NO_SSID_AVAIL) ise yeniden dene.
  if (wifiStatus == WL_IDLE_STATUS) {
    Serial.println(F("[WiFi] Baglanti deneniyor, bekleniyor... (WL_IDLE)"));
    return;
  }

  // NOT (birlesik sketch): Burada ESKIDEN "WiFi.disconnect(false); connectWiFi();"
  // cagrilarak LoRa kendi WiFi reconnect'ini yapiyordu - AFSK'nin ana .ino'sundaki
  // handleNetwork() ZATEN ayni STA arayuzunu (statik IP dahil) izleyip yeniden
  // baglaniyor; iki bagimsiz reconnect mekanizmasinin AYNI radyoyu ayni anda
  // yonetmeye calismasi saha testinde IP kaybina (DHCP'den farkli IP) ve
  // brownout reset'lerine yol acmisti (bkz. connectWiFi() basindaki detayli not).
  // Bu yuzden burada artik sadece durum loglanip AFSK'nin reconnect'i beklenir.
  Serial.print(F("[WiFi] Baglanti kopuk (status="));
  Serial.print(wifiStatus);
  Serial.println(F(") - AFSK'nin ana reconnect mekanizmasi bekleniyor."));

  // APRS-IS baglantisinı da kapat (WiFi gelene kadar bosuna acik tutulmasin)
  if (aprsClient.connected()) {
    aprsClient.stop();
    loraAprsVerified = false;
    Serial.println(F("[WiFi] WiFi koptu, APRS-IS baglantisi kapatildi."));
  }
}

void checkWiFiAndInternetAndAPRS() {
  if (WiFi.status() != WL_CONNECTED) return;

  unsigned long now = millis();

  // FIX (Kritik): Referans proje her loop iterasyonunda TCP bağlantısını kontrol eder;
  // TCP kopuksa hemen reconnect başlatır. Bizde de periyot beklemeden kontrol ediyoruz.
  // Backoff mekanizması hızlı döngüleri zaten önlüyor.
  if (!aprsClient.connected()) {
    if (lastReconnectAttempt != 0 && (now - lastReconnectAttempt) < RECONNECT_BACKOFF_MS) {
      // Backoff süresi dolmadı, bekle (spam yapmamak icin sessizce)
      return;
    }
    Serial.println(F("[APRS-IS] Baglanti koptu, yeniden baglaniliyor..."));
    aprsClient.stop();
    loraAprsVerified = false;
    connectAprsIs();
    return; // Reconnect denendi, bu iterasyon için yeter
  }

  // TCP bağlı → Half-open tespiti: her 30 sn'de bir kontrol et
  if ((now - lastAprsCheck) < APRS_CHECK_INTERVAL) return;
  lastAprsCheck = now;

  if ((now - lastAprsDataMs) > APRS_SILENT_TIMEOUT) {
    // Bağlı görünüyor ama çok uzun süredir veri gelmiyor → half-open TCP şüphesi
    Serial.printf("[APRS-IS] %lu sn sessizlik - half-open TCP suplesi, yeniden baglaniliyor.\n",
                  (now - lastAprsDataMs) / 1000);
    aprsClient.stop();
    loraAprsVerified = false;
    connectAprsIs();
  }
}

void networkSupervisor() {
  checkWiFiReconnect();
  checkWiFiAndInternetAndAPRS(); // APRS-IS baglantisini da kontrol et
}
