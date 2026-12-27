/*
  Heath Wildlife Node - Arduino Uno R3 (Elegoo Super Starter Kit)

  Reads the sensors and sends one JSON line per message to the
  ESP32-S2 WiFi dev board, which forwards it to the server.
  Everything is also printed to the USB Serial Monitor (115200 baud).

  Sensors
    - HC-SR04 ultrasonic  : "tripwire" - learns the normal distance and logs
                            an event when something crosses the beam
    - 2 x photoresistor   : shadow direction - which one darkens first
    - DHT11               : temperature + humidity (0-50 C only)
    - Tilt ball switch    : tamper / knock detector
    - IR receiver         : commands from the kit remote or the Flipper Zero
  Outputs
    - SG90 servo          : radar sweep of the ultrasonic after an event
    - LCD1602             : status
    - Active buzzer       : optional chirp

  Libraries (Library Manager): "DHT sensor library" (Adafruit, + Adafruit
  Unified Sensor), "IRremote" (v4.x). Servo, LiquidCrystal and SoftwareSerial
  come with the IDE.

  IR remote buttons (Elegoo kit remote, codes print to the Serial Monitor):
    1 = arm   2 = disarm   3 = sweep now   4 = auto-radar on/off
    5 = chirp on/off   0 = re-calibrate   POWER = send status
  Teach the Flipper these with Infrared > Learn New Remote.
*/

#include <DHT.h>
#include <IRremote.hpp>
#include <Servo.h>
#include <LiquidCrystal.h>
#include <SoftwareSerial.h>

// ---------------- Pins ----------------
const uint8_t PIN_DHT    = 2;
const uint8_t PIN_TILT   = 3;   // other leg to GND (uses internal pull-up)
const uint8_t PIN_TRIG   = 4;
const uint8_t PIN_ECHO   = 5;
const uint8_t PIN_IR     = 6;
const uint8_t PIN_ESP_RX = 7;   // from ESP32-S2 TX (direct wire is fine)
const uint8_t PIN_ESP_TX = 8;   // to ESP32-S2 RX - THROUGH THE 1k/2k DIVIDER
const uint8_t PIN_SERVO  = 9;
const uint8_t PIN_LDR_L  = A0;
const uint8_t PIN_LDR_R  = A1;
const uint8_t PIN_BUZZ   = A4;  // active buzzer, optional

// LCD1602 in 4-bit mode: RS, E, D4, D5, D6, D7
LiquidCrystal lcd(A2, A3, 10, 11, 12, 13);

// ---------------- Tuning ----------------
const int  MAX_CM                    = 400;    // no echo = "open space"
const unsigned long PING_MS          = 60;     // HC-SR04 needs ~60 ms between pings
const unsigned long ENV_MS           = 60000;  // environment reading every minute
const unsigned long EVENT_GAP_MS     = 400;    // beam clear this long = event over
const unsigned long EVENT_MAX_MS     = 30000;  // longer = something parked there
const unsigned long SHADOW_WINDOW_MS = 1500;   // shadow can start this long before the beam trips
const unsigned long SWEEP_COOLDOWN_MS= 20000;  // min gap between automatic sweeps
const uint8_t TRIP_PERCENT           = 80;     // closer than 80% of baseline = trip
const uint8_t SHADOW_PERCENT         = 80;     // darker than 80% of normal = shadow
const int MIN_LIGHT                  = 60;     // too dark below this for shadow direction

// Elegoo kit remote (NEC) command codes for IRremote v4
const uint8_t IR_POWER = 0x45;
const uint8_t IR_0 = 0x16, IR_1 = 0x40, IR_2 = 0x18, IR_3 = 0x5E, IR_4 = 0x08, IR_5 = 0x1C;

// ---------------- Objects + state ----------------
DHT dht(PIN_DHT, DHT11);
Servo radar;
SoftwareSerial esp(PIN_ESP_RX, PIN_ESP_TX);

int   baselineCm = MAX_CM;
float ldrBase[2] = {0, 0};
unsigned long shadeAt[2] = {0, 0};
bool  shaded[2] = {false, false};

bool armed = true, autoRadar = true, chirp = false;

bool inEvent = false;
uint8_t tripStreak = 0;
unsigned long evStart = 0, evLastTrip = 0, lastSweep = 0;
int  evMin = MAX_CM, evN = 0;
long evSum = 0;
unsigned int eventCount = 0;
int  lastMin = 0;
char lastDir[5] = "-";

int  t10 = 0, hum = 0;
bool envOk = false;
unsigned long lastPing = 0, lastEnv = 0;

int  tiltState = HIGH;
bool tiltPending = false;
unsigned long tiltChangedAt = 0, lastTamperSent = 0;

char buf[200];

// ---------------- Helpers ----------------
void send(const char* json) {
  Serial.println(json);
  esp.println(json);
}

void beep(unsigned int ms) {
  digitalWrite(PIN_BUZZ, HIGH);
  delay(ms);
  digitalWrite(PIN_BUZZ, LOW);
}

void lcdMsg(const char* a, const char* b) {
  lcd.clear();
  lcd.setCursor(0, 0); lcd.print(a);
  lcd.setCursor(0, 1); lcd.print(b);
}

void sortInts(int* v, uint8_t n) {
  for (uint8_t i = 1; i < n; i++) {
    int k = v[i]; int j = i - 1;
    while (j >= 0 && v[j] > k) { v[j + 1] = v[j]; j--; }
    v[j + 1] = k;
  }
}

int readCm() {
  digitalWrite(PIN_TRIG, LOW);  delayMicroseconds(2);
  digitalWrite(PIN_TRIG, HIGH); delayMicroseconds(10);
  digitalWrite(PIN_TRIG, LOW);
  unsigned long us = pulseIn(PIN_ECHO, HIGH, 25000UL);  // ~4 m timeout
  if (us == 0) return MAX_CM;
  int cm = us / 58;
  return cm > MAX_CM ? MAX_CM : cm;
}

int medianCm() {
  int v[5];
  for (uint8_t i = 0; i < 5; i++) { v[i] = readCm(); delay(30); }
  sortInts(v, 5);
  return v[2];
}

int lightLevel() {
  return (analogRead(PIN_LDR_L) + analogRead(PIN_LDR_R)) / 2;
}

void updateLcd() {
  char l0[17], l1[17];
  if (envOk) snprintf(l0, sizeof(l0), "%d.%dC %d%% %s", t10 / 10, abs(t10 % 10), hum, armed ? "ARM" : "OFF");
  else       snprintf(l0, sizeof(l0), "--.-C --%% %s", armed ? "ARM" : "OFF");
  if (eventCount) snprintf(l1, sizeof(l1), "#%u %dcm %s", eventCount, lastMin, lastDir);
  else            snprintf(l1, sizeof(l1), "No events yet");
  lcdMsg(l0, l1);
}

// ---------------- Calibration ----------------
void calibrate() {
  lcdMsg("Calibrating...", "keep beam clear");
  radar.attach(PIN_SERVO); radar.write(90); delay(600); radar.detach();

  int v[7];
  for (uint8_t i = 0; i < 7; i++) v[i] = medianCm();
  sortInts(v, 7);
  baselineCm = v[3];

  const uint8_t pins[2] = {PIN_LDR_L, PIN_LDR_R};
  for (uint8_t k = 0; k < 2; k++) {
    long s = 0;
    for (uint8_t i = 0; i < 20; i++) { s += analogRead(pins[k]); delay(5); }
    ldrBase[k] = s / 20.0;
  }
  inEvent = false; tripStreak = 0;

  snprintf(buf, sizeof(buf), "{\"type\":\"calib\",\"base\":%d,\"lL\":%d,\"lR\":%d}",
           baselineCm, (int)ldrBase[0], (int)ldrBase[1]);
  send(buf);
  updateLcd();
}

// ---------------- Radar sweep ----------------
void sweep() {
  radar.attach(PIN_SERVO);
  int len = snprintf(buf, sizeof(buf), "{\"type\":\"sweep\",\"step\":6,\"base\":%d,\"pts\":[", baselineCm);
  for (int a = 0; a <= 180; a += 6) {
    radar.write(a);
    delay(a == 0 ? 400 : 90);
    int d = readCm();
    if (len < (int)sizeof(buf) - 8) len += snprintf(buf + len, sizeof(buf) - len, a == 0 ? "%d" : ",%d", d);
  }
  snprintf(buf + len, sizeof(buf) - len, "]}");
  radar.write(90); delay(400); radar.detach();
  lastSweep = millis();
  send(buf);
}

// ---------------- Shadows (direction) ----------------
void updateShadows(unsigned long now) {
  const uint8_t pins[2] = {PIN_LDR_L, PIN_LDR_R};
  for (uint8_t k = 0; k < 2; k++) {
    int r = analogRead(pins[k]);
    bool tooDark = ldrBase[k] < MIN_LIGHT;
    bool s = !tooDark && r < ldrBase[k] * SHADOW_PERCENT / 100.0;
    if (s && !shaded[k]) shadeAt[k] = now;
    shaded[k] = s;
    if (!s) ldrBase[k] = ldrBase[k] * 0.98 + r * 0.02;  // follow slow daylight changes
  }
}

const char* shadowDirection() {
  unsigned long from = evStart > SHADOW_WINDOW_MS ? evStart - SHADOW_WINDOW_MS : 0;
  bool l = shadeAt[0] != 0 && shadeAt[0] >= from;
  bool r = shadeAt[1] != 0 && shadeAt[1] >= from;
  if (l && r) return shadeAt[0] <= shadeAt[1] ? "L2R" : "R2L";
  if (l) return "L";
  if (r) return "R";
  return "none";
}

// ---------------- Tripwire events ----------------
void startEvent(unsigned long now, int d) {
  inEvent = true; tripStreak = 0;
  evStart = now - PING_MS; evLastTrip = now;
  evMin = d; evSum = d; evN = 1;
}

void endEvent(bool tooLong) {
  inEvent = false;
  unsigned long dur = evLastTrip - evStart;
  int mean = evN ? evSum / evN : 0;
  const char* dir = shadowDirection();

  eventCount++;
  lastMin = evMin;
  strncpy(lastDir, dir, sizeof(lastDir) - 1);
  lastDir[sizeof(lastDir) - 1] = '\0';

  snprintf(buf, sizeof(buf),
           "{\"type\":\"event\",\"dur\":%lu,\"min\":%d,\"mean\":%d,\"n\":%d,\"dir\":\"%s\",\"light\":%d,\"base\":%d,\"long\":%d}",
           dur, evMin, mean, evN, dir, lightLevel(), baselineCm, tooLong ? 1 : 0);
  send(buf);
  if (chirp) beep(500);
  updateLcd();

  if (tooLong) calibrate();  // something parked in the beam: re-learn the scene
  else if (autoRadar && millis() - lastSweep > SWEEP_COOLDOWN_MS) sweep();
}

void checkBeam(unsigned long now) {
  int d = readCm();
  bool tripped = d >= 3 && (long)d * 100 < (long)baselineCm * TRIP_PERCENT;

  if (!inEvent) {
    if (tripped) { if (++tripStreak >= 2) startEvent(now, d); }  // 2 in a row = real
    else tripStreak = 0;
    return;
  }
  if (tripped) {
    evLastTrip = now;
    if (d < evMin) evMin = d;
    evSum += d; evN++;
  }
  if (now - evLastTrip > EVENT_GAP_MS) endEvent(false);
  else if (now - evStart > EVENT_MAX_MS) endEvent(true);
}

// ---------------- Environment ----------------
void sendEnv() {
  float t = dht.readTemperature();
  float h = dht.readHumidity();
  envOk = !(isnan(t) || isnan(h));
  if (envOk) { t10 = (int)(t * 10); hum = (int)h; }
  snprintf(buf, sizeof(buf),
           "{\"type\":\"env\",\"ok\":%d,\"t10\":%d,\"h\":%d,\"lL\":%d,\"lR\":%d,\"base\":%d,\"armed\":%d,\"events\":%u}",
           envOk ? 1 : 0, t10, hum, analogRead(PIN_LDR_L), analogRead(PIN_LDR_R), baselineCm, armed ? 1 : 0, eventCount);
  send(buf);
  updateLcd();
}

// ---------------- Tilt / tamper ----------------
void checkTilt(unsigned long now) {
  int s = digitalRead(PIN_TILT);
  if (s != tiltState) { tiltState = s; tiltChangedAt = now; tiltPending = true; }
  if (tiltPending && now - tiltChangedAt > 50) {
    tiltPending = false;
    if (now - lastTamperSent > 5000) {
      lastTamperSent = now;
      send("{\"type\":\"tamper\"}");
      if (chirp) beep(200);
    }
  }
}

// ---------------- IR commands (kit remote / Flipper) ----------------
void checkIr() {
  if (!IrReceiver.decode()) return;
  uint8_t cmd = IrReceiver.decodedIRData.command;
  bool repeat = IrReceiver.decodedIRData.flags & IRDATA_FLAGS_IS_REPEAT;
  IrReceiver.resume();
  if (repeat) return;

  Serial.print(F("IR command 0x")); Serial.println(cmd, HEX);

  const char* name;
  switch (cmd) {
    case IR_1: armed = true; name = "arm"; break;
    case IR_2: armed = false; inEvent = false; name = "disarm"; break;
    case IR_3: name = "sweep"; break;
    case IR_4: autoRadar = !autoRadar; name = autoRadar ? "radar_on" : "radar_off"; break;
    case IR_5: chirp = !chirp; name = chirp ? "chirp_on" : "chirp_off"; break;
    case IR_0: name = "calibrate"; break;
    case IR_POWER: name = "status"; break;
    default: return;
  }
  snprintf(buf, sizeof(buf), "{\"type\":\"cmd\",\"c\":\"%s\"}", name);
  send(buf);
  if (chirp) beep(30);

  if (cmd == IR_3) sweep();
  else if (cmd == IR_0) calibrate();
  else if (cmd == IR_POWER) sendEnv();
  updateLcd();
}

// ---------------- Setup + loop ----------------
void setup() {
  Serial.begin(115200);
  esp.begin(9600);

  pinMode(PIN_TRIG, OUTPUT);
  pinMode(PIN_ECHO, INPUT);
  pinMode(PIN_TILT, INPUT_PULLUP);
  pinMode(PIN_BUZZ, OUTPUT);
  tiltState = digitalRead(PIN_TILT);

  lcd.begin(16, 2);
  lcdMsg("Heath Wildlife", "Node starting");
  dht.begin();
  IrReceiver.begin(PIN_IR, DISABLE_LED_FEEDBACK);

  delay(1500);
  send("{\"type\":\"boot\"}");
  calibrate();
  lastEnv = millis() - ENV_MS + 3000;  // first env reading 3 s after boot
}

void loop() {
  unsigned long now = millis();
  checkIr();
  checkTilt(now);
  if (now - lastPing >= PING_MS) {
    lastPing = now;
    updateShadows(now);
    if (armed) checkBeam(now);
  }
  if (now - lastEnv >= ENV_MS) {
    lastEnv = now;
    sendEnv();
  }
}
