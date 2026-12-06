/*
 * File Summary: Stage 4 resilient ESP32-S3 OTA firmware for Field Firmware
 * Update Mechanism (Powered by General Computer Systems). Combines ECDSA P-256
 * signed OTA verification with deferred post-boot health validation, automatic
 * rollback via esp_ota_mark_app_invalid_rollback_and_reboot(), live partition
 * & rollback state reporting in the web UI, and clean abort recovery on failed
 * uploads.
 */

#include <WiFi.h>
#include <WebServer.h>
#include <Update.h>
#include <esp_ota_ops.h>
#include <Adafruit_NeoPixel.h>
#include <mbedtls/sha256.h>
#include <mbedtls/ecdsa.h>
#include <mbedtls/ecp.h>
#include <string.h>
#include "../config/secrets.h"

constexpr uint8_t LED_PIN = 48;
constexpr uint16_t LED_COUNT = 1;
constexpr unsigned long BLINK_INTERVAL_MS = 500;
constexpr unsigned long VALIDATION_GRACE_MS = 8000;
constexpr size_t FOOTER_LEN = 80;
constexpr size_t MAGIC_LEN = 8;
constexpr size_t SIG_LEN = 64;
constexpr char SIG_MAGIC[MAGIC_LEN + 1] = "GCSSIG01";

constexpr const char* FW_STAGE_ID = "stage_04_rollback_resilience";
constexpr const char* FW_NAME = "Resilient Signed OTA";
constexpr const char* FW_VERSION = "v4.0.0";
constexpr const char* FW_LAST_UPDATED = "2026-12-06 12:04 +0530";

// Replace with your 65-byte uncompressed P-256 public key (0x04 || X[32] || Y[32]).
static constexpr uint8_t SIGNING_PUBKEY_RAW[65] = {
  0x04,
  0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
  0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
  0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
  0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
  0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
  0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
  0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
  0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00
};

Adafruit_NeoPixel statusLed(LED_COUNT, LED_PIN, NEO_GRB + NEO_KHZ800);
WebServer server(80);

unsigned long lastToggleMs = 0;
unsigned long bootReadyMs = 0;
bool ledActive = false;
bool otaStateConfirmed = false;
bool rollbackFaultTriggered = false;
char activePartLabel[24] = "unknown";
char otaImgStateText[40] = "initializing";

struct SignedUploadState {
  bool active = false;
  bool writeError = false;
  bool signatureValid = false;
  size_t totalReceived = 0;
  size_t payloadBytesWritten = 0;
  size_t tailLen = 0;
  uint8_t tailBuf[FOOTER_LEN];
  mbedtls_sha256_context shaCtx;
};

SignedUploadState uploadState;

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
    --warn: #d29922;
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
    max-width: 470px;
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
  .btn-warn {
    margin-top: 10px;
    background: transparent;
    border: 1px solid var(--border);
    color: var(--muted);
    font-size: 0.8rem;
    padding: 8px 12px;
  }
  .btn-warn:hover:not(:disabled) {
    border-color: var(--warn);
    color: var(--warn);
    background: rgba(210, 153, 34, 0.08);
  }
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
  <p class="sub">Signed OTA with deferred health verification and automatic rollback protection.</p>
  <div class="meta-box">
    <div class="meta-row"><span class="meta-label">Active Firmware</span><span class="meta-val">)HTML";

static const char HTML_MID_VER[] PROGMEM = R"HTML(</span></div>
    <div class="meta-row"><span class="meta-label">Version</span><span class="meta-val">)HTML";

static const char HTML_MID_UPD[] PROGMEM = R"HTML(</span></div>
    <div class="meta-row"><span class="meta-label">Last Updated</span><span class="meta-val">)HTML";

static const char HTML_MID_PART[] PROGMEM = R"HTML(</span></div>
    <div class="meta-row"><span class="meta-label">Boot Slot</span><span class="meta-val">)HTML";

static const char HTML_MID_STATE[] PROGMEM = R"HTML(</span></div>
    <div class="meta-row"><span class="meta-label">OTA Health</span><span class="meta-val">)HTML";

static const char HTML_TAIL[] PROGMEM = R"HTML(</span></div>
  </div>
  <form id="otaForm">
    <label class="file-box" for="fwInput" id="fileLabel">Choose signed firmware (.bin)...</label>
    <input id="fwInput" type="file" accept=".bin" required>
    <button class="btn" id="uploadBtn" type="submit" disabled>Upload &amp; Verify</button>
  </form>
  <button class="btn btn-warn" id="rollbackBtn" type="button">Simulate Fault &amp; Rollback</button>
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
const rollbackBtn = document.getElementById('rollbackBtn');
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
      statusText.textContent = xhr.responseText || 'Signature verified. Rebooting...';
    } else {
      statusText.className = 'status err';
      statusText.textContent = xhr.responseText || ('Rejected (HTTP ' + xhr.status + ').');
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

rollbackBtn.addEventListener('click', () => {
  rollbackBtn.disabled = true;
  statusText.className = 'status err';
  statusText.textContent = 'Triggering fault & rollback check...';
  fetch('/test-rollback', { method: 'POST' })
    .then((r) => r.text())
    .then((txt) => {
      statusText.textContent = txt || 'Rollback triggered. Rebooting...';
    })
    .catch(() => {
      statusText.textContent = 'Rollback request sent (board may be rebooting).';
    });
});
</script>
</body>
</html>
)HTML";

uint64_t readLe64(const uint8_t* p) {
  uint64_t val = 0;
  for (int i = 7; i >= 0; --i) {
    val = (val << 8) | p[i];
  }
  return val;
}

bool consumePayloadChunk(const uint8_t* data, size_t len) {
  if (len == 0) return true;
  if (Update.write(const_cast<uint8_t*>(data), len) != len) {
    Update.printError(Serial);
    return false;
  }
  if (mbedtls_sha256_update(&uploadState.shaCtx, data, len) != 0) {
    return false;
  }
  uploadState.payloadBytesWritten += len;
  return true;
}

bool feedUploadBytes(const uint8_t* chunk, size_t len) {
  uploadState.totalReceived += len;

  size_t offset = 0;
  while (offset < len) {
    if (uploadState.tailLen < FOOTER_LEN) {
      size_t take = FOOTER_LEN - uploadState.tailLen;
      if (take > len - offset) {
        take = len - offset;
      }
      memcpy(uploadState.tailBuf + uploadState.tailLen, chunk + offset, take);
      uploadState.tailLen += take;
      offset += take;
    } else {
      uint8_t oldest = uploadState.tailBuf[0];
      memmove(uploadState.tailBuf, uploadState.tailBuf + 1, FOOTER_LEN - 1);
      uploadState.tailBuf[FOOTER_LEN - 1] = chunk[offset++];
      if (!consumePayloadChunk(&oldest, 1)) {
        return false;
      }
    }
  }
  return true;
}

bool verifyFooterSignature(const uint8_t digest[32]) {
  if (uploadState.tailLen != FOOTER_LEN) {
    Serial.printf("[%s] Reject: upload smaller than %u-byte signature footer.\n",
                  FW_STAGE_ID, static_cast<unsigned>(FOOTER_LEN));
    return false;
  }

  if (memcmp(uploadState.tailBuf, SIG_MAGIC, MAGIC_LEN) != 0) {
    Serial.printf("[%s] Reject: invalid or missing signature magic.\n", FW_STAGE_ID);
    return false;
  }

  const uint8_t* rawSig = uploadState.tailBuf + MAGIC_LEN;
  uint64_t claimedPayloadLen = readLe64(uploadState.tailBuf + MAGIC_LEN + SIG_LEN);
  if (claimedPayloadLen != static_cast<uint64_t>(uploadState.payloadBytesWritten)) {
    Serial.printf("[%s] Reject: payload length mismatch (claimed %llu, actual %u).\n",
                  FW_STAGE_ID, static_cast<unsigned long long>(claimedPayloadLen),
                  static_cast<unsigned>(uploadState.payloadBytesWritten));
    return false;
  }

  mbedtls_ecp_group grp;
  mbedtls_ecp_point q;
  mbedtls_mpi r, s;
  mbedtls_ecp_group_init(&grp);
  mbedtls_ecp_point_init(&q);
  mbedtls_mpi_init(&r);
  mbedtls_mpi_init(&s);

  int ret = mbedtls_ecp_group_load(&grp, MBEDTLS_ECP_DP_SECP256R1);
  if (ret == 0) {
    ret = mbedtls_ecp_point_read_binary(&grp, &q, SIGNING_PUBKEY_RAW, sizeof(SIGNING_PUBKEY_RAW));
    if (ret != 0) {
      Serial.printf("[%s] Reject: public key parse error (%d).\n", FW_STAGE_ID, ret);
    }
  }
  if (ret == 0) {
    ret = mbedtls_mpi_read_binary(&r, rawSig, 32);
  }
  if (ret == 0) {
    ret = mbedtls_mpi_read_binary(&s, rawSig + 32, 32);
  }
  if (ret == 0) {
    ret = mbedtls_ecdsa_verify(&grp, digest, 32, &q, &r, &s);
  }

  mbedtls_mpi_free(&r);
  mbedtls_mpi_free(&s);
  mbedtls_ecp_point_free(&q);
  mbedtls_ecp_group_free(&grp);

  if (ret != 0) {
    Serial.printf("[%s] Reject: ECDSA P-256 signature verification failed (%d).\n",
                  FW_STAGE_ID, ret);
    return false;
  }

  Serial.printf("[%s] ECDSA P-256 signature verified (%u payload bytes).\n",
                FW_STAGE_ID, static_cast<unsigned>(uploadState.payloadBytesWritten));
  return true;
}

void cleanupUploadState() {
  if (uploadState.active) {
    mbedtls_sha256_free(&uploadState.shaCtx);
    uploadState.active = false;
  }
  uploadState.tailLen = 0;
  uploadState.totalReceived = 0;
  uploadState.payloadBytesWritten = 0;
}

void refreshPartitionState() {
  const esp_partition_t* running = esp_ota_get_running_partition();
  if (running != nullptr) {
    snprintf(activePartLabel, sizeof(activePartLabel), "%s (0x%06x)",
             running->label, static_cast<unsigned>(running->address));
    esp_ota_img_states_t imgState;
    if (esp_ota_get_state_partition(running, &imgState) == ESP_OK) {
      switch (imgState) {
        case ESP_OTA_IMG_NEW:
          snprintf(otaImgStateText, sizeof(otaImgStateText), "new (untested)");
          break;
        case ESP_OTA_IMG_PENDING_VERIFY:
          snprintf(otaImgStateText, sizeof(otaImgStateText), "pending health check");
          break;
        case ESP_OTA_IMG_VALID:
          snprintf(otaImgStateText, sizeof(otaImgStateText), "valid / locked");
          otaStateConfirmed = true;
          break;
        case ESP_OTA_IMG_INVALID:
          snprintf(otaImgStateText, sizeof(otaImgStateText), "invalid");
          break;
        case ESP_OTA_IMG_ABORTED:
          snprintf(otaImgStateText, sizeof(otaImgStateText), "aborted");
          break;
        default:
          snprintf(otaImgStateText, sizeof(otaImgStateText), "factory/undefined");
          otaStateConfirmed = true;
          break;
      }
    } else {
      snprintf(otaImgStateText, sizeof(otaImgStateText), "active");
      otaStateConfirmed = true;
    }
  }
}

void evaluatePostBootHealth() {
  if (otaStateConfirmed || rollbackFaultTriggered) {
    return;
  }
  if (millis() - bootReadyMs >= VALIDATION_GRACE_MS) {
    bool wifiHealthy = (WiFi.status() == WL_CONNECTED);
    bool heapHealthy = (ESP.getFreeHeap() > 20000);
    if (wifiHealthy && heapHealthy) {
      esp_err_t markErr = esp_ota_mark_app_valid_cancel_rollback();
      Serial.printf("[%s] Health checks passed; esp_ota_mark_app_valid_cancel_rollback: %s\n",
                    FW_STAGE_ID, esp_err_to_name(markErr));
      otaStateConfirmed = true;
      refreshPartitionState();
    } else {
      Serial.printf("[%s] Health check failed (wifi=%d, heap=%u); triggering rollback.\n",
                    FW_STAGE_ID, wifiHealthy ? 1 : 0, ESP.getFreeHeap());
      rollbackFaultTriggered = true;
      esp_ota_mark_app_invalid_rollback_and_reboot();
    }
  }
}

void sendPanelPage() {
  refreshPartitionState();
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
  server.sendContent_P(HTML_MID_PART);
  server.sendContent(activePartLabel);
  server.sendContent_P(HTML_MID_STATE);
  server.sendContent(otaImgStateText);
  server.sendContent_P(HTML_TAIL);
  server.client().stop();
}

void applyStage4Pattern(bool state) {
  if (rollbackFaultTriggered) {
    statusLed.setPixelColor(0, state ? statusLed.Color(28, 0, 0) : statusLed.Color(0, 0, 0));
  } else if (!otaStateConfirmed) {
    statusLed.setPixelColor(0, state ? statusLed.Color(24, 16, 0) : statusLed.Color(0, 0, 0));
  } else {
    statusLed.setPixelColor(0, state ? statusLed.Color(0, 20, 24) : statusLed.Color(0, 0, 0));
  }
  statusLed.show();
}

void setup() {
  Serial.begin(115200);
  statusLed.begin();
  statusLed.clear();
  statusLed.show();

  refreshPartitionState();
  Serial.printf("[%s] Booting from %s (state: %s)\n",
                FW_STAGE_ID, activePartLabel, otaImgStateText);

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
  bootReadyMs = millis();

  server.on("/", HTTP_GET, sendPanelPage);

  server.on("/test-rollback", HTTP_POST, []() {
    rollbackFaultTriggered = true;
    Serial.printf("[%s] Simulated fault triggered; marking app invalid and rolling back.\n",
                  FW_STAGE_ID);
    server.send(200, "text/plain", "Fault simulated. Marking slot invalid & rolling back...");
    delay(300);
    esp_ota_mark_app_invalid_rollback_and_reboot();
  });

  server.on(
      "/update",
      HTTP_POST,
      []() {
        bool ok = uploadState.signatureValid && !uploadState.writeError &&
                  !Update.hasError() && Update.isFinished();
        if (ok) {
          const esp_partition_t* nextPart = esp_ota_get_next_update_partition(nullptr);
          if (nextPart != nullptr) {
            esp_err_t bootErr = esp_ota_set_boot_partition(nextPart);
            Serial.printf("[%s] Next boot partition set to %s (0x%06x): %s\n",
                          FW_STAGE_ID, nextPart->label, nextPart->address,
                          esp_err_to_name(bootErr));
          }
          server.send(200, "text/plain",
                      "Signature verified. Rebooting into pending-health check...");
          delay(500);
          ESP.restart();
        } else {
          Update.abort();
          cleanupUploadState();
          server.send(401, "text/plain", "Rejected: invalid or missing firmware signature.");
        }
      },
      []() {
        HTTPUpload& upload = server.upload();
        if (upload.status == UPLOAD_FILE_START) {
          cleanupUploadState();
          memset(&uploadState, 0, sizeof(uploadState));
          mbedtls_sha256_init(&uploadState.shaCtx);
          mbedtls_sha256_starts(&uploadState.shaCtx, 0);
          uploadState.active = true;

          Serial.printf("[%s] Signed OTA upload started: %s\n",
                        FW_STAGE_ID, upload.filename.c_str());
          if (!Update.begin(UPDATE_SIZE_UNKNOWN)) {
            Update.printError(Serial);
            uploadState.writeError = true;
          }
        } else if (upload.status == UPLOAD_FILE_WRITE) {
          if (!uploadState.writeError && upload.currentSize > 0) {
            if (!feedUploadBytes(upload.buf, upload.currentSize)) {
              uploadState.writeError = true;
              Update.abort();
            }
          }
        } else if (upload.status == UPLOAD_FILE_END) {
          uint8_t digest[32];
          if (!uploadState.writeError &&
              mbedtls_sha256_finish(&uploadState.shaCtx, digest) == 0 &&
              verifyFooterSignature(digest)) {
            if (Update.end(true)) {
              uploadState.signatureValid = true;
              Serial.printf("[%s] OTA partition committed (%u payload bytes).\n",
                            FW_STAGE_ID, static_cast<unsigned>(uploadState.payloadBytesWritten));
            } else {
              Update.printError(Serial);
              uploadState.signatureValid = false;
            }
          } else {
            uploadState.signatureValid = false;
            Update.abort();
          }
          if (uploadState.active) {
            mbedtls_sha256_free(&uploadState.shaCtx);
            uploadState.active = false;
          }
        } else if (upload.status == UPLOAD_FILE_ABORTED) {
          Serial.printf("[%s] OTA upload aborted; cleaning up.\n", FW_STAGE_ID);
          Update.abort();
          cleanupUploadState();
        }
      });

  server.begin();
  Serial.println("Resilient Signed OTA HTTP server listening on port 80");
}

void loop() {
  server.handleClient();
  evaluatePostBootHealth();

  unsigned long now = millis();
  if (now - lastToggleMs >= BLINK_INTERVAL_MS) {
    lastToggleMs = now;
    ledActive = !ledActive;
    applyStage4Pattern(ledActive);
  }
}
