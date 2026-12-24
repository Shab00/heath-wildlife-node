# Heath Wildlife Node

A wildlife and weather sensor built from an Elegoo Super Starter Kit (Uno R3), a Flipper Zero WiFi Dev Board (ESP32-S2) and a Flipper Zero.

```
Sensors -> Uno R3 -> UART JSON -> ESP32-S2 -> WiFi POST -> FastAPI + SQLite -> dashboard
Flipper Zero -> IR -> Uno (arm / disarm / sweep / calibrate)
```

- **Ultrasonic tripwire.** The node learns the scene's normal distance and logs an event when something crosses the beam, recording its closest distance and how long it stayed.
- **Shadow direction.** Two photoresistors about 10 cm apart show which way the animal went, as long as there's enough light.
- **Radar.** After an event, the servo sweeps the ultrasonic sensor through 180° and the dashboard draws the result.
- **Tamper.** The tilt switch logs when the box gets knocked.
- **Environment.** The DHT11 records temperature and humidity every minute.

## Wiring

| Part | Connection |
|---|---|
| DHT11 | S → D2, + → 5V, – → GND |
| Tilt switch | one leg → D3, other → GND |
| HC-SR04 | Trig → D4, Echo → D5, VCC → 5V, GND → GND |
| IR receiver | Y/OUT → D6, R → 5V, G → GND |
| Servo SG90 | orange → D9, red → 5V, brown → GND |
| Photoresistor L | 5V → LDR → **A0** → 10k → GND |
| Photoresistor R | 5V → LDR → **A1** → 10k → GND |
| Active buzzer (optional) | + → A4, – → GND |
| LCD1602 | RS → A2, E → A3, D4–D7 → D10–D13, RW → GND, VSS → GND, VDD → 5V, V0 → pot wiper (pot ends to 5V/GND), A → 5V via 220Ω, K → GND |
| **Uno → ESP32-S2** | D8 → **1k** → ESP header pin 13 (RX); same point → **2k** → GND |
| **ESP32-S2 → Uno** | ESP header pin 14 (TX) → D7 |
| Ground | Uno GND ↔ ESP header GND (pin 8, 11 or 18) |

The divider matters because the ESP32-S2 runs at 3.3V and the Uno's 5V output could damage it. If no data arrives, swap the two data wires.

Mount the ultrasonic sensor on the servo horn, pointing straight ahead at 90°. Put the photoresistors on either side of the beam.

## Bring-up order (do it in this order)

1. **Uno alone.** Install the *DHT sensor library* (Adafruit) and *IRremote*, then upload `uno_node/uno_node.ino`. Open the Serial Monitor at 115200 baud. You should see `{"type":"boot"}`, then `calib`, then an `env` line every minute. Wave your hand through the beam to get an `event` line followed by a `sweep` line.
2. **IR.** Press buttons on the kit remote. Each press prints `IR command 0x..`. If the codes differ from the ones at the top of the sketch, edit those values.
3. **Flipper.** On the Flipper, go to Infrared → Learn New Remote and record the remote's 1, 2, 3, 4, 5, 0 and POWER buttons. Save it as "Heath Node".
4. **Server.** In `server/`, run `pip install -r requirements.txt`, then `uvicorn app:app --host 0.0.0.0 --port 8000`, and open http://localhost:8000. Find your laptop's IP with `ipconfig` on Windows or `ipconfig getifaddr en0` on a Mac, and allow the firewall prompt.
5. **ESP32-S2.** Install the "esp32" boards package and select board **ESP32S2 Dev Module** with **USB CDC On Boot: Enabled**. Put your WiFi details (2.4 GHz only) and `http://<laptop-ip>:8000/ingest` in the sketch. Hold BOOT while plugging in, upload, then replug. In its Serial Monitor you should see `POST 200`.
6. **Wire the Uno to the ESP32-S2.** Data now shows up on the dashboard.

## IR commands

| Button | Action |
|---|---|
| 1 / 2 | Arm / disarm |
| 3 | Sweep now |
| 4 | Auto-radar on/off |
| 5 | Chirp on/off |
| 0 | Re-calibrate (keep the beam clear) |
| POWER | Send status |

## Data

- Everything is stored in `server/wildlife.db`.
- `GET /api/recent?hours=24` returns the dashboard data as JSON.
- `GET /api/events.csv` returns every event with an empty `label` column, ready for labelling and training the classifier.

## Known limits

- The DHT11 only reads 0–50°C, so it shows `--` on frosty nights.
- Shadow direction only works in daylight.
- If something sits in the beam for more than 30 seconds, it's logged as `long:1` and the node re-calibrates.
- SoftwareSerial briefly blocks interrupts, so an IR press during a send can occasionally be missed. Press it again.
