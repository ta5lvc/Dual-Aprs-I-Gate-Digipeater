#include "Lora_globals.h"
#include <Update.h>

// NOT (birlesik sketch): Bu fonksiyon ULASILAMIYOR - hicbir yerden cagrilmiyor (orijinal
// bagimsiz LoRa projesindeki BLE tetiklemeli kurtarma modundan kalma; BLE tetikleme kodu bu
// birlesik sketch'te yok). server.stop() ile PAYLASILAN "server" nesnesini durdurup sadece
// kendi OTA rotalarini ("/", "/update") yeniden kaydediyor - eger bir gun tekrar cagrilirsa,
// AFSK dashboard'unun rotalarini da silip cihaz yeniden baslatilana kadar AFSK arayuzunu
// kirar. Su an cagrilmadigi icin zararsiz; sadece derlensin diye eski "loraServer" adi
// burada da paylasilan "server" olarak guncellendi.
void startOTAMode() {
  otaModeActive = true;
  otaLastActivityMillis = millis();

  Lora_Module.sleep();

  // Normal calisma sirasinda kayitli durum paneli rotalarini temizle - OTA kendi
  // rotalarini (/ ve /update) cakismadan tekrar kaydedebilsin.
  server.stop();

  Serial.println("WiFi baglantisi kesiliyor ve resetleniyor...");
  WiFi.disconnect(true);
  WiFi.mode(WIFI_OFF);
  delay(300);

  WiFi.mode(WIFI_AP);
  WiFi.setSleep(false);
  WiFi.softAP(ota_ssid, ota_password);
  IPAddress IP = WiFi.softAPIP();

  Serial.print("OTA AP IP adresi: ");
  Serial.println(IP);

  setupOTAServer();
}

void setupOTAServer() {
  // Root page – simple HTML form for OTA upload
  server.on("/", HTTP_GET, []() {
    server.send(200, "text/html",
                "<h2>ESP32 OTA Update</h2>"
                "<p>Upload a new firmware binary (.bin) using the form below.</p>"
                "<form method='POST' action='/update' enctype='multipart/form-data'>"
                "<input type='file' name='update'><br><br>"
                "<input type='submit' value='Upload'></form>");
  });

  // OTA update endpoint
  server.on("/update", HTTP_POST, []() {
    // Send response after upload
    server.sendHeader("Connection", "close");
    server.sendHeader("Access-Control-Allow-Origin", "*");
    server.send(200, "text/plain", (Update.hasError()) ? "FAIL" : "OK");
    ESP.restart(); // restart after successful update
  }, []() {
    // Handle file upload data
    HTTPUpload& upload = server.upload();
    otaLastActivityMillis = millis(); // her upload olayinda "hala calisiyor" zaman damgasi

    if (upload.status == UPLOAD_FILE_START) {
      Serial.printf("[OTA] Start upload: %s\n", upload.filename.c_str());
      if (!Update.begin(UPDATE_SIZE_UNKNOWN)) {
        Update.printError(Serial);
      }
    } else if (upload.status == UPLOAD_FILE_WRITE) {
      if (Update.write(upload.buf, upload.currentSize) != upload.currentSize) {
        Update.printError(Serial);
      }
    } else if (upload.status == UPLOAD_FILE_END) {
      if (Update.end(true)) {
        Serial.printf("[OTA] Success: %u bytes\n", upload.totalSize);
      } else {
        Update.printError(Serial);
      }
    }
  });

  server.onNotFound([]() {
    server.send(404, "text/plain", "Not found");
  });

  server.begin();
  Serial.println("[OTA] HTTP server started on port 80");
}
