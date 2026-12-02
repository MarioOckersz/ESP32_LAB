/*
 * File Summary: Stage 1 baseline ESP32-S3 firmware placed inside
 * stage-01-ota-baseline/. Connects to Wi-Fi using config/secrets.h, runs
 * the initial LED pattern on GPIO 48, and serves HTTP /update for OTA uploads.
 */

#include <WiFi.h>
#include <WebServer.h>
#include <Update.h>
#include <Adafruit_NeoPixel.h>
#include "../config/secrets.h"

constexpr uint8_t LED_PIN = 48;
constexpr uint16_t LED_COUNT = 1;
constexpr unsigned long BLINK_INTERVAL_MS = 500;

Adafruit_NeoPixel statusLed(LED_COUNT, LED_PIN, NEO_GRB + NEO_KHZ800);
WebServer server(80);

unsigned long lastToggleMs = 0;
bool ledActive = false;

const char* UPLOAD_HTML = R"HTML(
<!DOCTYPE html>
<html>
<head><title>ESP32_LAB OTA Update</title></head>
<body>
  <h3>Upload Firmware Binary (.bin)</h3>
  <form method="POST" action="/update" enctype="multipart/form-data">
    <input type="file" name="firmware" accept=".bin" required>
    <input type="submit" value="Upload">
  </form>
</body>
</html>
)HTML";

void applyInitialPattern(bool state) {
  statusLed.setPixelColor(0, state ? statusLed.Color(24, 0, 0) : statusLed.Color(0, 0, 0));
  statusLed.show();
}

void setup() {
  Serial.begin(115200);
  statusLed.begin();
  statusLed.clear();
  statusLed.show();

  WiFi.mode(WIFI_STA);
  WiFi.begin(WIFI_SSID, WIFI_PASS);

  Serial.print("Connecting to Wi-Fi");
  while (WiFi.status() != WL_CONNECTED) {
    delay(300);
    Serial.print(".");
  }
  Serial.println();
  Serial.print("IP address: ");
  Serial.println(WiFi.localIP());

  server.on("/", HTTP_GET, []() {
    server.send(200, "text/html", UPLOAD_HTML);
  });

  server.on(
      "/update",
      HTTP_POST,
      []() {
        bool success = !Update.hasError();
        server.send(200, "text/plain", success ? "Update complete. Rebooting." : "Update failed.");
        delay(500);
        if (success) {
          ESP.restart();
        }
      },
      []() {
        HTTPUpload& upload = server.upload();
        if (upload.status == UPLOAD_FILE_START) {
          Serial.printf("OTA upload started: %s\n", upload.filename.c_str());
          if (!Update.begin(UPDATE_SIZE_UNKNOWN)) {
            Update.printError(Serial);
          }
        } else if (upload.status == UPLOAD_FILE_WRITE) {
          if (Update.write(upload.buf, upload.currentSize) != upload.currentSize) {
            Update.printError(Serial);
          }
        } else if (upload.status == UPLOAD_FILE_END) {
          if (Update.end(true)) {
            Serial.printf("OTA upload finished (%u bytes). Rebooting.\n", upload.totalSize);
          } else {
            Update.printError(Serial);
          }
        }
      });

  server.begin();
  Serial.println("OTA HTTP server listening on port 80");
}

void loop() {
  server.handleClient();

  unsigned long now = millis();
  if (now - lastToggleMs >= BLINK_INTERVAL_MS) {
    lastToggleMs = now;
    ledActive = !ledActive;
    applyInitialPattern(ledActive);
  }
}