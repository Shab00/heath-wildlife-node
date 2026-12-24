/*
  Heath Wildlife Node - ESP32-S2 forwarder (Flipper Zero WiFi Dev Board v1)

  Reads JSON lines from the Uno over UART and POSTs each one to the server.

  Arduino IDE setup
    - Boards Manager: install "esp32" by Espressif
    - Board: "ESP32S2 Dev Module"
    - Tools > USB CDC On Boot: "Enabled"  (so Serial Monitor works over USB-C)
    - To upload: hold BOOT while plugging in USB-C, upload, then replug.
      (This replaces the Black Magic debug firmware - you can reflash it later.)

  Wiring (dev board header = the 18 pins that normally plug into the Flipper)
    - Header pin 13 (ESP RX, GPIO44) <- Uno D8 via 1k/2k divider
    - Header pin 14 (ESP TX, GPIO43) -> Uno D7
    - Header GND (pin 8, 11 or 18)   -> Uno GND
    If nothing arrives, swap the two data wires - it's the usual fix.
*/

#include <WiFi.h>
#include <HTTPClient.h>

// ---- WiFi + server settings live in secrets.h (not committed to git) ----
#include "secrets.h"
const char* WIFI_SSID  = WIFI_SSID_VAL;
const char* WIFI_PASS  = WIFI_PASS_VAL;
const char* SERVER_URL = SERVER_URL_VAL;

const int UNO_RX_PIN = 44;  // ESP receives on this
const int UNO_TX_PIN = 43;

// Small queue so readings survive a WiFi drop
const int QUEUE_LEN = 20;
String pending[QUEUE_LEN];
int qHead = 0, qCount = 0;

String line;

void connectWifi() {
  if (WiFi.status() == WL_CONNECTED) return;
  Serial.printf("Connecting to %s", WIFI_SSID);
  WiFi.begin(WIFI_SSID, WIFI_PASS);
  unsigned long start = millis();
  while (WiFi.status() != WL_CONNECTED && millis() - start < 15000) {
    delay(300);
    Serial.print(".");
  }
  if (WiFi.status() == WL_CONNECTED) Serial.printf("\nConnected, IP %s\n", WiFi.localIP().toString().c_str());
  else Serial.println("\nWiFi failed, will retry");
}

void enqueue(const String& json) {
  int idx = (qHead + qCount) % QUEUE_LEN;
  if (qCount == QUEUE_LEN) { qHead = (qHead + 1) % QUEUE_LEN; qCount--; }  // drop oldest
  pending[idx] = json;
  qCount++;
}

bool post(const String& json) {
  HTTPClient http;
  http.setTimeout(3000);
  http.begin(SERVER_URL);
  http.addHeader("Content-Type", "application/json");
  int code = http.POST(json);
  http.end();
  Serial.printf("POST %d  %s\n", code, json.c_str());
  return code >= 200 && code < 300;
}

void flushQueue() {
  if (qCount == 0) return;
  connectWifi();
  if (WiFi.status() != WL_CONNECTED) return;
  while (qCount > 0) {
    if (!post(pending[qHead])) return;  // server down - keep it for later
    pending[qHead] = "";
    qHead = (qHead + 1) % QUEUE_LEN;
    qCount--;
  }
}

void setup() {
  Serial.begin(115200);
  Serial1.setRxBufferSize(1024);
  Serial1.begin(9600, SERIAL_8N1, UNO_RX_PIN, UNO_TX_PIN);
  line.reserve(256);
  WiFi.mode(WIFI_STA);
  connectWifi();
}

unsigned long lastRetry = 0;

void loop() {
  while (Serial1.available()) {
    char c = Serial1.read();
    if (c == '\n') {
      line.trim();
      if (line.startsWith("{") && line.endsWith("}")) enqueue(line);
      line = "";
      flushQueue();
    } else if (c != '\r') {
      if (line.length() < 300) line += c;
      else line = "";  // garbage, start again
    }
  }
  if (qCount > 0 && millis() - lastRetry > 10000) {
    lastRetry = millis();
    flushQueue();
  }
}
