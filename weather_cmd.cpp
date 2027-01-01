// ============================================================
// APRS MESAJI ILE HAVA DURUMU KOMUTU
// ============================================================
// RF'ten (AFSK) gelen ve istasyona adresli bir APRS mesaji "IL ILCE HAVA" (veya
// "HAVA IL ILCE" gibi HAVA kelimesinin herhangi bir sirada gectigi) formatindaysa,
// Open-Meteo'nun ucretsiz/API-key gerektirmeyen geocoding + forecast servislerinden
// hava durumunu cekip gonderen cagri isaretine APRS mesaji ile cevap verir.
//
// Ayristirma (tryQueueWeatherCommand) Core1'de (process_ax25_frame/modemTask, gercek-
// zamanli ses decode) calisir ve HICBIR AG/HTTP CAGRISI YAPMAZ - sadece pendingWeatherReq
// struct'ini doldurup bayragi kaldirir. Gercek HTTP cagrilari (bloke olabilir, toplamda
// birkac saniye surebilir) SADECE Core0/networkTask'ta (handleWeatherQueue) yapilir -
// afskRxDisplayPending ile ayni tek-uretici/tek-tuketici cekirdekler-arasi deseni.
#include "Afsk_globals.h"
#include <WiFi.h>
#include <HTTPClient.h>
#include <WiFiClientSecure.h>
#include <ArduinoJson.h>

// AFSK (networkTask) VE LoRa (loraTask) TARAFINDAN da cagrilir - her ikisi de bu
// isteklerin calistigi gorevi TWDT'ye kendi govdelerinde kaydeder/besler (bkz. globals.cpp).
// Burada SADECE HTTP cagrilari arasinda ek besleme yapmak icin kullanilir (asagidaki not).
extern void feedWatchdog();

static String weatherCodeToTr(int code) {
    switch (code) {
        case 0: return "Acik";
        case 1: return "Az Bulutlu";
        case 2: return "Parcali Bulutlu";
        case 3: return "Cok Bulutlu";
        case 45: case 48: return "Sisli";
        case 51: case 53: case 55: return "Ciseleme";
        case 56: case 57: return "Donan Ciseleme";
        case 61: case 63: case 65: return "Yagmurlu";
        case 66: case 67: return "Donan Yagmur";
        case 71: case 73: case 75: return "Karli";
        case 77: return "Kar Tanesi";
        case 80: case 81: case 82: return "Saganak";
        case 85: case 86: return "Kar Saganagi";
        case 95: return "Firtinali";
        case 96: case 99: return "Dolu/Firtina";
        default: return "Bilinmeyen";
    }
}

// Open-Meteo Geocoding API: verilen yer adini (il/ilce) Turkiye ile sinirlayip
// enlem/boylam + goruntulenecek isim (sehir/il) dondurur. Sertifika dogrulamasi
// setInsecure() ile atlanir - genel/hassas olmayan bir hava durumu sorgusu icin
// ESP32'de kok sertifika deposu yonetiminin getirecegi ekstra karmasikliga degmez.
static bool geocodeTurkishPlace(const String& name, float& lat, float& lon, String& displayName) {
    if (name.length() == 0 || WiFi.status() != WL_CONNECTED) return false;

    WiFiClientSecure client;
    client.setInsecure();
    HTTPClient http;
    http.setConnectTimeout(3000);
    http.setTimeout(3000);

    String encoded = name;
    encoded.replace(" ", "%20");
    String url = "https://geocoding-api.open-meteo.com/v1/search?count=1&language=tr&format=json&country_code=TR&name=" + encoded;

    if (!http.begin(client, url)) return false;
    // lookupWeatherReply() bu fonksiyonu arka arkaya 2 kez + fetchCurrentWeather()'i bir kez
    // cagirabilir (toplam en kotu durumda ~9sn) - TWDT (15sn) tek bir dongu turunde HICBIR
    // ara besleme olmadan asilabilirdi. Her bloke-olabilecek HTTP cagrisindan hemen once
    // besleyerek (esp_task_wdt_reset) bu riski ortadan kaldiriyoruz.
    feedWatchdog();
    int code = http.GET();
    bool ok = false;
    if (code == 200) {
        String body = http.getString();
        StaticJsonDocument<1024> doc;
        if (!deserializeJson(doc, body) && doc["results"].size() > 0) {
            JsonObject r = doc["results"][0];
            lat = r["latitude"].as<float>();
            lon = r["longitude"].as<float>();
            String cityName = r["name"].as<String>();
            String admin1 = r["admin1"] | "";
            displayName = (admin1.length() > 0 && admin1 != cityName) ? (cityName + "/" + admin1) : cityName;
            ok = true;
        }
    }
    http.end();
    return ok;
}

// Open-Meteo Forecast API: verilen koordinat icin ANLIK sicaklik/hava kodu/ruzgar hizi.
static bool fetchCurrentWeather(float lat, float lon, float& tempC, int& weatherCode, float& windKmh) {
    if (WiFi.status() != WL_CONNECTED) return false;

    WiFiClientSecure client;
    client.setInsecure();
    HTTPClient http;
    http.setConnectTimeout(3000);
    http.setTimeout(3000);

    char url[160];
    snprintf(url, sizeof(url),
             "https://api.open-meteo.com/v1/forecast?latitude=%.4f&longitude=%.4f&current=temperature_2m,weather_code,wind_speed_10m&timezone=auto",
             lat, lon);

    if (!http.begin(client, url)) return false;
    feedWatchdog(); // bkz. geocodeTurkishPlace() basindaki not
    int code = http.GET();
    bool ok = false;
    if (code == 200) {
        String body = http.getString();
        StaticJsonDocument<512> doc;
        if (!deserializeJson(doc, body) && !doc["current"].isNull()) {
            tempC = doc["current"]["temperature_2m"].as<float>();
            weatherCode = doc["current"]["weather_code"].as<int>();
            windKmh = doc["current"]["wind_speed_10m"].as<float>();
            ok = true;
        }
    }
    http.end();
    return ok;
}

// Metin icinde "HAVA" anahtar kelimesini ve yanindaki en fazla 2 yer adi (il/ilce)
// tokenini bulur. rawText'in {msgno}/ack son eki ZATEN AYIKLANMIS olmasi beklenir
// (AFSK tarafinda tryQueueWeatherCommand, LoRa tarafinda AprsParser'in parseMessage()
// fonksiyonu bunu zaten yapiyor - bkz. AprsParser.h: Message.text). Bulunursa
// outQuery'yi "il|ilce" formatinda doldurup true doner (ilce varsa 2. sirada, daha
// spesifik oldugu icin cagiran taraf ONCE onu dener).
//
// AFSK (tryQueueWeatherCommand/handleWeatherQueue, RF-gerceklestirilen komutlar icin
// cross-core kuyruk) VE LoRa (processLoRaPacket, dogrudan senkron cagri) TARAFINDAN
// PAYLASILAN ortak yardimci - iki radyo da AYNI komut sozdizimini/hava sorgusu
// mantigini kullansin diye kod tekrarindan kacinilir.
bool extractWeatherQuery(const String& rawText, String& outQuery) {
    String text = rawText;
    text.trim();
    text.toUpperCase();

    // Basit tokenizasyon: bosluk veya '-' ile ayir (orn. "ANKARA-CANKAYA-HAVA" veya
    // "ankara cankaya hava" ikisi de calisir).
    String tokens[4];
    uint8_t tokenCount = 0;
    int start = 0;
    while (start < (int)text.length() && tokenCount < 4) {
        int sp = start;
        while (sp < (int)text.length() && text.charAt(sp) != ' ' && text.charAt(sp) != '-') sp++;
        if (sp > start) tokens[tokenCount++] = text.substring(start, sp);
        start = sp + 1;
    }

    // "HAVA" anahtar kelimesi herhangi bir sirada gecebilir; onun disindaki en fazla
    // 2 token yer adi (il/ilce) sayilir.
    bool hasHava = false;
    String places[2];
    uint8_t placeCount = 0;
    for (uint8_t i = 0; i < tokenCount; i++) {
        if (tokens[i] == "HAVA") { hasHava = true; continue; }
        if (placeCount < 2) places[placeCount++] = tokens[i];
    }
    if (!hasHava || placeCount == 0) return false; // Hava durumu komutu degil, normal bir mesaj - yoksay

    outQuery = places[0];
    if (placeCount > 1) outQuery += "|" + places[1];
    return true;
}

// "il|ilce" (veya sadece "il") formatindaki bir sorguyu Open-Meteo'dan cozup hazir,
// APRS mesaj limitine (<=67 karakter) kirpilmis cevap metnini doldurur. Bulunamazsa/
// veri alinamazsa da anlamli bir hata metniyle DOLDURUR ve false doner (cagiran taraf
// yine de bu metni gonderen istasyona cevap olarak yollayabilir - "Bulunamadi" da
// kullaniciya faydali bir bilgidir).
//
// AFSK (handleWeatherQueue, Core0/networkTask - bloke olabilir) VE LoRa
// (processLoRaPacket, Core0/loraTask - orada da bloke olabilir, bkz. o dosyadaki not)
// TARAFINDAN PAYLASILAN ortak yardimci.
bool lookupWeatherReply(const String& query, String& outReply) {
    String primary = query, fallback = "";
    int pipe = query.indexOf('|');
    if (pipe >= 0) {
        primary = query.substring(pipe + 1);   // ilce (daha spesifik) ONCE denenir
        fallback = query.substring(0, pipe);   // il, ilce bulunamazsa yedek
    }

    Serial.println("[HAVA] Sorgulaniyor: " + primary + (fallback.length() ? (" (yedek: " + fallback + ")") : String("")));

    float lat = 0, lon = 0;
    String place;
    bool found = geocodeTurkishPlace(primary, lat, lon, place);
    if (!found && fallback.length() > 0) {
        found = geocodeTurkishPlace(fallback, lat, lon, place);
    }

    if (!found) {
        outReply = "Bulunamadi: " + primary;
        return false;
    }

    float tempC = 0, windKmh = 0;
    int wcode = 0;
    if (fetchCurrentWeather(lat, lon, tempC, wcode, windKmh)) {
        char buf[68];
        snprintf(buf, sizeof(buf), "%s: %.0fC %s Ruzgar %.0fkm/h",
                 place.c_str(), tempC, weatherCodeToTr(wcode).c_str(), windKmh);
        outReply = String(buf);
    } else {
        outReply = "Hava verisi alinamadi: " + place;
    }
    if (outReply.length() > 67) outReply = outReply.substring(0, 67);
    return true;
}

bool tryQueueWeatherCommand(const String& fromCall, const String& msgBody) {
    String body = msgBody;
    // ack/rej mesajlarina yanit uretilmez (sonsuz dongu onlemi, bkz. checkIncomingAprsMessage)
    if (body.startsWith("ack") || body.startsWith("rej")) return false;

    String msgno = "";
    String text = body;
    int brace = body.indexOf('{');
    if (brace >= 0) {
        text = body.substring(0, brace);
        msgno = body.substring(brace + 1);
    }

    String query;
    if (!extractWeatherQuery(text, query)) return false;

    if (weatherReqPending.load(std::memory_order_acquire)) {
        Serial.println("[HAVA] Onceki istek henuz islenmedi, yeni komut atlandi: " + fromCall);
        return false;
    }

    if (query.length() > (int)sizeof(pendingWeatherReq.query) - 1) query = query.substring(0, sizeof(pendingWeatherReq.query) - 1);

    strncpy(pendingWeatherReq.fromCall, fromCall.c_str(), sizeof(pendingWeatherReq.fromCall) - 1);
    pendingWeatherReq.fromCall[sizeof(pendingWeatherReq.fromCall) - 1] = '\0';
    strncpy(pendingWeatherReq.query, query.c_str(), sizeof(pendingWeatherReq.query) - 1);
    pendingWeatherReq.query[sizeof(pendingWeatherReq.query) - 1] = '\0';
    strncpy(pendingWeatherReq.msgno, msgno.c_str(), sizeof(pendingWeatherReq.msgno) - 1);
    pendingWeatherReq.msgno[sizeof(pendingWeatherReq.msgno) - 1] = '\0';

    weatherReqPending.store(true, std::memory_order_release);
    Serial.println("[HAVA] Komut kuyruga alindi: " + fromCall + " -> " + query);
    return true;
}

void handleWeatherQueue() {
    if (!weatherReqPending.load(std::memory_order_acquire)) return;

    char fromCall[10]; strncpy(fromCall, pendingWeatherReq.fromCall, sizeof(fromCall));
    char queryBuf[40]; strncpy(queryBuf, pendingWeatherReq.query, sizeof(queryBuf));
    char msgnoBuf[8];  strncpy(msgnoBuf, pendingWeatherReq.msgno, sizeof(msgnoBuf));
    // Yerel kopyalar alinir alinmaz bayragi indir - HTTP cagrilari surerken yeni bir
    // komut kuyruga girebilsin (bir sonraki handleWeatherQueue turunda islenir).
    weatherReqPending.store(false, std::memory_order_release);

    String replyText;
    lookupWeatherReply(String(queryBuf), replyText);

    String call9 = String(fromCall);
    while (call9.length() < 9) call9 += " ";

    // Mesaj numarasi varsa ONCE ack gonderilir - gonderen istasyonun ayni komutu
    // tekrar tekrar retry etmesini onler (standart APRS mesajlasma kurali).
    if (strlen(msgnoBuf) > 0) {
        send_rf_beacon(":" + call9 + ":ack" + String(msgnoBuf));
        txCount++;
    }

    send_rf_beacon(":" + call9 + ":" + replyText);
    txCount++;

    Serial.println("[HAVA] Cevap gonderildi -> " + String(fromCall) + ": " + replyText);
}
