/*
 * File Summary: Stage 1 baseline ESP32-S3 OTA firmware for Field Firmware
 * Update Mechanism. Connects to Wi-Fi via
 * ../config/secrets.h, logs and confirms the running OTA partition, drives the
 * initial GPIO 48 LED pattern, and serves the web UI on port 80 
 * ctive firmware metadata, and XHR upload progress bar.
 */

#include <WiFi.h>
#include <WebServer.h>
#include <Update.h>
#include <esp_ota_ops.h>
#include <Adafruit_NeoPixel.h>
#include "../config/secrets.h"

constexpr uint8_t LED_PIN = 48;
constexpr uint16_t LED_COUNT = 1;
constexpr unsigned long BLINK_INTERVAL_MS = 500;

constexpr const char* FW_STAGE_ID = "stage_01_ota_baseline";
constexpr const char* FW_NAME = "Baseline OTA Receiver";
constexpr const char* FW_VERSION = "v1.0.0";
constexpr const char* FW_LAST_UPDATED = "2026-12-03 04:33 +0530";

Adafruit_NeoPixel statusLed(LED_COUNT, LED_PIN, NEO_GRB + NEO_KHZ800);
WebServer server(80);

unsigned long lastToggleMs = 0;
bool ledActive = false;

static const char HTML_HEAD[] PROGMEM = R"HTML(
<!DOCTYPE html>
<html lang="en">
<head>
<meta charset="UTF-8">
<meta name="viewport" content="width=device-width,initial-scale=1">
<title>Field Firmware Update Mechanism</title>
<style>
  :root {
    --bg: #0d1117;
    --card: #161b22;
    --surface: #0f141c;
    --border: #30363d;
    --text: #e6edf3;
    --muted: #8b949e;
    --accent: #2f81f7;
    --accent-hover: #388bfd;
    --ok: #3fb950;
    --err: #f85149;
  }
  * { box-sizing: border-box; }
  body {
    margin: 0;
    min-height: 100vh;
    display: grid;
    place-items: center;
    padding: 20px;
    background: var(--bg);
    color: var(--text);
    font-family: system-ui, -apple-system, 'Segoe UI', Roboto, sans-serif;
  }
  .panel {
    width: 100%;
    max-width: 460px;
    background: var(--card);
    border: 1px solid var(--border);
    border-radius: 12px;
    padding: 24px;
  }
  .brand-header {
    display: flex;
    align-items: center;
    gap: 12px;
    padding: 12px 14px;
    margin-bottom: 18px;
    border-radius: 10px;
    background: linear-gradient(90deg, #12179e 0%, #1920c4 100%);
    border: 1px solid #2b34e6;
  }
  .brand-kicker {
    font-size: 0.62rem;
    font-weight: 700;
    letter-spacing: 0.08em;
    text-transform: uppercase;
    color: rgba(255, 255, 255, 0.8);
    line-height: 1.1;
  }
  .brand-title {
    font-family: Impact, Haettenschweiler, 'Arial Narrow Bold', 'Segoe UI Black', sans-serif;
    font-size: 1.25rem;
    font-weight: 900;
    letter-spacing: 0.04em;
    text-transform: uppercase;
    color: #ffffff;
    -webkit-text-stroke: 0.6px #090d4f;
    line-height: 1.05;
    margin-top: 2px;
  }
  h1 {
    margin: 0 0 6px;
    font-family: Impact, Haettenschweiler, 'Arial Narrow Bold', 'Segoe UI Black', sans-serif;
    font-size: 1.35rem;
    font-weight: 900;
    letter-spacing: 0.03em;
    text-transform: uppercase;
    line-height: 1.15;
  }
  .sub {
    margin: 0 0 16px;
    color: var(--muted);
    font-size: 0.85rem;
  }
  .meta-box {
    background: var(--surface);
    border: 1px solid var(--border);
    border-radius: 8px;
    padding: 12px 14px;
    margin-bottom: 16px;
    font-size: 0.82rem;
  }
  .meta-row {
    display: flex;
    justify-content: space-between;
    gap: 12px;
    padding: 4px 0;
  }
  .meta-label { color: var(--muted); }
  .meta-val {
    color: var(--text);
    font-weight: 600;
    text-align: right;
    word-break: break-word;
  }
  .file-box {
    display: block;
    border: 1px dashed var(--border);
    border-radius: 8px;
    padding: 14px;
    margin-bottom: 14px;
    cursor: pointer;
    font-size: 0.85rem;
    color: var(--muted);
    overflow: hidden;
    text-overflow: ellipsis;
    white-space: nowrap;
  }
  .file-box:hover { border-color: var(--accent); color: var(--text); }
  input[type="file"] { display: none; }
  .btn {
    width: 100%;
    padding: 10px 16px;
    border: 0;
    border-radius: 8px;
    background: var(--accent);
    color: #fff;
    font-size: 0.9rem;
    font-weight: 600;
    cursor: pointer;
  }
  .btn:hover:not(:disabled) { background: var(--accent-hover); }
  .btn:disabled { opacity: 0.5; cursor: not-allowed; }
  .progress-wrap {
    margin-top: 16px;
    display: none;
  }
  .progress-wrap.show { display: block; }
  .progress-track {
    width: 100%;
    height: 8px;
    background: var(--bg);
    border-radius: 999px;
    overflow: hidden;
    border: 1px solid var(--border);
  }
  .progress-fill {
    height: 100%;
    width: 0%;
    background: var(--accent);
    transition: width 0.12s linear;
  }
  .status {
    margin-top: 10px;
    font-size: 0.82rem;
    color: var(--muted);
    min-height: 1.2em;
  }
  .ok { color: var(--ok); }
  .err { color: var(--err); }
</style>
</head>
<body>
<div class="panel">
  <div class="brand-header">
    <svg width="34" height="34" viewBox="0 0 36 36" fill="none" aria-hidden="true">
      <polygon points="15,2 21,2 21,11 18,14 15,11" fill="#ffffff" stroke="#090d4f" stroke-width="1"/>
      <polygon points="15,34 21,34 21,25 18,22 15,25" fill="#ffffff" stroke="#090d4f" stroke-width="1"/>
      <polygon points="2,15 2,21 11,21 14,18 11,15" fill="#ffffff" stroke="#090d4f" stroke-width="1"/>
      <polygon points="34,15 34,21 25,21 22,18 25,15" fill="#ffffff" stroke="#090d4f" stroke-width="1"/>
      <polygon points="18,14.5 21.5,18 18,21.5 14.5,18" fill="#12179e" stroke="#ffffff" stroke-width="0.9"/>
    </svg>
    <div>
      <div class="brand-kicker">Powered by</div>
      <div class="brand-title">General Computer Systems</div>
    </div>
  </div>
  <h1>Field Firmware Update Mechanism</h1>
  <p class="sub">Select a compiled .bin image to flash the inactive OTA partition.</p>
  <div class="meta-box">
    <div class="meta-row"><span class="meta-label">Active Firmware</span><span class="meta-val">)HTML";

static const char HTML_MID_VER[] PROGMEM = R"HTML(</span></div>
    <div class="meta-row"><span class="meta-label">Version</span><span class="meta-val">)HTML";

static const char HTML_MID_UPD[] PROGMEM = R"HTML(</span></div>
    <div class="meta-row"><span class="meta-label">Last Updated</span><span class="meta-val">)HTML";

static const char HTML_TAIL[] PROGMEM = R"HTML(</span></div>
  </div>
  <form id="otaForm">
    <label class="file-box" for="fwInput" id="fileLabel">Choose firmware (.bin)...</label>
    <input id="fwInput" type="file" accept=".bin" required>
    <button class="btn" id="uploadBtn" type="submit" disabled>Upload Firmware</button>
  </form>
  <div class="progress-wrap" id="progWrap">
    <div class="progress-track">
      <div class="progress-fill" id="progFill"></div>
    </div>
  </div>
  <div class="status" id="statusText"></div>
</div>
<script>
const input = document.getElementById('fwInput');
const label = document.getElementById('fileLabel');
const btn = document.getElementById('uploadBtn');
const form = document.getElementById('otaForm');
const progWrap = document.getElementById('progWrap');
const progFill = document.getElementById('progFill');
const statusText = document.getElementById('statusText');

input.addEventListener('change', () => {
  if (input.files.length > 0) {
    label.textContent = input.files[0].name;
    btn.disabled = false;
    statusText.textContent = '';
    statusText.className = 'status';
  }
});

form.addEventListener('submit', (e) => {
  e.preventDefault();
  if (!input.files.length) return;

  const data = new FormData();
  data.append('firmware', input.files[0]);

  const xhr = new XMLHttpRequest();
  btn.disabled = true;
  progWrap.classList.add('show');
  progFill.style.width = '0%';
  statusText.className = 'status';
  statusText.textContent = 'Uploading... 0%';

  xhr.upload.addEventListener('progress', (ev) => {
    if (ev.lengthComputable) {
      const pct = Math.round((ev.loaded / ev.total) * 100);
      progFill.style.width = pct + '%';
      statusText.textContent = 'Uploading... ' + pct + '%';
    }
  });

  xhr.addEventListener('load', () => {
    if (xhr.status === 200) {
      progFill.style.width = '100%';
      statusText.className = 'status ok';
      statusText.textContent = xhr.responseText || 'Update complete. Rebooting...';
    } else {
      statusText.className = 'status err';
      statusText.textContent = 'Upload failed (HTTP ' + xhr.status + ').';
      btn.disabled = false;
    }
  });

  xhr.addEventListener('error', () => {
    statusText.className = 'status err';
    statusText.textContent = 'Network error during upload.';
    btn.disabled = false;
  });

  xhr.open('POST', '/update');
  xhr.send(data);
});
</script>
</body>
</html>
)HTML";

void sendPanelPage() {
  server.sendHeader("Cache-Control", "no-store, no-cache, must-revalidate");
  server.sendHeader("Pragma", "no-cache");
  server.sendHeader("Expires", "0");
  server.setContentLength(CONTENT_LENGTH_UNKNOWN);
  server.send(200, "text/html", "");
  server.sendContent_P(HTML_HEAD);
  server.sendContent(FW_NAME);
  server.sendContent_P(HTML_MID_VER);
  server.sendContent(FW_VERSION);
  server.sendContent_P(HTML_MID_UPD);
  server.sendContent(FW_LAST_UPDATED);
  server.sendContent_P(HTML_TAIL);
  server.client().stop();
}

void applyBaselinePattern(bool state) {
  statusLed.setPixelColor(0, state ? statusLed.Color(24, 0, 0) : statusLed.Color(0, 0, 0));
  statusLed.show();
}

void logAndConfirmPartition() {
  const esp_partition_t* running = esp_ota_get_running_partition();
  if (running != nullptr) {
    Serial.printf("[%s] Running partition: %s at 0x%06x\n",
                  FW_STAGE_ID, running->label, running->address);
  }
  esp_err_t markErr = esp_ota_mark_app_valid_cancel_rollback();
  Serial.printf("[%s] esp_ota_mark_app_valid_cancel_rollback: %s\n",
                FW_STAGE_ID, esp_err_to_name(markErr));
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

  logAndConfirmPartition();

  server.on("/", HTTP_GET, sendPanelPage);

  server.on(
      "/update",
      HTTP_POST,
      []() {
        bool success = !Update.hasError() && Update.isFinished();
        if (success) {
          const esp_partition_t* nextPart = esp_ota_get_next_update_partition(nullptr);
          if (nextPart != nullptr) {
            esp_err_t bootErr = esp_ota_set_boot_partition(nextPart);
            Serial.printf("[%s] Next boot partition set to %s (0x%06x): %s\n",
                          FW_STAGE_ID, nextPart->label, nextPart->address,
                          esp_err_to_name(bootErr));
          }
        }
        server.send(200, "text/plain",
                    success ? "Update complete. Rebooting..." : "Update failed.");
        delay(500);
        if (success) {
          ESP.restart();
        }
      },
      []() {
        HTTPUpload& upload = server.upload();
        if (upload.status == UPLOAD_FILE_START) {
          Serial.printf("[%s] OTA upload started: %s\n",
                        FW_STAGE_ID, upload.filename.c_str());
          if (!Update.begin(UPDATE_SIZE_UNKNOWN)) {
            Update.printError(Serial);
          }
        } else if (upload.status == UPLOAD_FILE_WRITE) {
          if (Update.write(upload.buf, upload.currentSize) != upload.currentSize) {
            Update.printError(Serial);
          }
        } else if (upload.status == UPLOAD_FILE_END) {
          if (Update.end(true)) {
            Serial.printf("[%s] OTA upload finished (%u bytes). Rebooting.\n",
                          FW_STAGE_ID, upload.totalSize);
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
    applyBaselinePattern(ledActive);
  }
}