# IoT-Based Livestock Tracking and Health Monitoring System

An ESP32 + LoRa system that tracks an animal's location and body temperature and
presents them on a live web dashboard served by the base station itself. No
Internet connection, SIM card or cloud account is required anywhere in the system.

```
   COW COLLAR                                    BASE STATION
   ESP32 + SX1278                                ESP32 + SX1278
   NEO-6M GPS          ---- LoRa 433 MHz ---->
   DS18B20 temp        <---- ACK -----------
                                                       |
                                                  Wi-Fi AP "CowTracker"
                                                       |
                                            Phone / laptop -> 192.168.4.1
```

---

## 1. Repository contents

| File | Purpose |
|------|---------|
| `Cow_Collar/Cow_Collar.ino` | Transmitter sketch: GPS, temperature, LoRa TX, ACK handling |
| `Base_Station/Base_Station.ino` | Receiver sketch: LoRa RX, ACK, statistics, Wi-Fi AP, web server |
| `Base_Station/webpage.h` | The dashboard (HTML + CSS + JavaScript) stored in `PROGMEM` |
| `docs/project-report.docx` | Project report (LoRa-based livestock tracking system) |
| `docs/chapter-1-introduction.docx` | Report chapter 1 (introduction) |
| `README.md` | This document |

`webpage.h` lives **inside the `Base_Station` folder** because the Arduino IDE
only compiles files that sit next to the `.ino` they belong to. Keep it there.

---

## 2. Hardware

### 2.1 Cow collar (transmitter)

| Component | Notes |
|-----------|-------|
| ESP32 DevKit V1 (ESP-WROOM-32) | 3.3 V logic |
| SX1278 LoRa module | 433 MHz, antenna **must** be fitted |
| NEO-6M GPS module | 9600 baud |
| DS18B20 temperature sensor | Waterproof probe recommended |
| 4.7 kΩ resistor | Pull-up for the DS18B20 data line |
| Battery pack | 3.7 V Li-ion or 4×AA via a regulator |

### 2.2 Base station (receiver)

| Component | Notes |
|-----------|-------|
| ESP32 DevKit V1 (ESP-WROOM-32) | |
| SX1278 LoRa module | 433 MHz, antenna **must** be fitted |
| USB power supply | Mains adaptor or power bank |

No Arduino UNO is used. The ESP32 was chosen precisely because its 3.3 V logic
matches the SX1278 directly, so **no level shifters are needed anywhere**.

---

## 3. Wiring

### 3.1 SX1278 LoRa — identical on both the collar and the base station

| SX1278 pin | ESP32 pin |
|------------|-----------|
| VCC | 3.3V |
| GND | GND |
| SCK | GPIO18 |
| MISO | GPIO19 |
| MOSI | GPIO23 |
| NSS | GPIO5 |
| RST | GPIO14 |
| DIO0 | GPIO26 |

> **Never power the SX1278 from 5 V.** It is a 3.3 V part and 5 V will destroy it.
>
> **Never transmit without an antenna fitted.** Doing so can damage the PA stage.

### 3.2 NEO-6M GPS — collar only

| GPS pin | ESP32 pin | Note |
|---------|-----------|------|
| TX | GPIO16 | GPS transmits, ESP32 receives |
| RX | GPIO17 | GPS receives, ESP32 transmits |
| VCC | 5V (VIN) | The NEO-6M draws current spikes; 5 V is more stable |
| GND | GND | |

The GPS module's own regulator drops 5 V to 3.3 V, and its TX line idles at
3.3 V, so it is safe to connect directly to GPIO16.

### 3.3 DS18B20 — collar only

| DS18B20 pin | ESP32 pin |
|-------------|-----------|
| DATA (yellow) | GPIO4 |
| VCC (red) | 3.3V |
| GND (black) | GND |

Fit a **4.7 kΩ resistor between DATA and 3.3 V**. Without this pull-up the bus
floats and every reading returns `-127 °C`.

---

## 4. Software installation

### 4.1 Arduino IDE and the ESP32 core

1. Install the Arduino IDE (2.x recommended).
2. **File → Preferences → Additional Boards Manager URLs**, add:
   ```
   https://espressif.github.io/arduino-esp32/package_esp32_index.json
   ```
3. **Tools → Board → Boards Manager**, search `esp32`, install
   **esp32 by Espressif Systems**.
4. **Tools → Board → ESP32 Arduino → ESP32 Dev Module**.

### 4.2 Libraries

**Sketch → Include Library → Manage Libraries**, then install:

| Library | Author | Used by |
|---------|--------|---------|
| **LoRa** | Sandeep Mistry | both |
| **TinyGPSPlus** | Mikal Hart | collar |
| **OneWire** | Paul Stoffregen | collar |
| **DallasTemperature** | Miles Burton | collar |
| **ArduinoJson** | Benoit Blanchon | both |

`SPI`, `WiFi` and `WebServer` ship with the ESP32 core — nothing to install.

`ESPAsyncWebServer` is **not** used and must not be installed for this project.

> The sketches compile against **both ArduinoJson 6 and 7**. A small
> compatibility macro at the top of each file selects the right document type,
> so you do not need to pin a particular version.

### 4.3 Board settings

| Setting | Value |
|---------|-------|
| Board | ESP32 Dev Module |
| Upload Speed | 921600 (drop to 115200 if uploads fail) |
| CPU Frequency | 240 MHz |
| Flash Frequency | 80 MHz |
| Flash Size | 4MB (32Mb) |
| Partition Scheme | Default 4MB with spiffs |
| Port | your COM port |

---

## 5. Configuration before uploading

### 5.1 Collar — `Cow_Collar.ino`

```cpp
static const char *ANIMAL_ID = "COW001";   // unique per animal
```

To enable real battery monitoring, fit a resistor divider (for example
100 kΩ / 100 kΩ) between the pack and GPIO35, then set:

```cpp
#define ENABLE_BATTERY_MONITOR 1
```

Until then the packet carries a fixed placeholder voltage so the JSON schema and
the dashboard field stay consistent.

### 5.2 Base station — `Base_Station.ino`

Set the receiver's real position — the distance readout is measured from here:

```cpp
static const double BASE_LATITUDE  = -17.824521;
static const double BASE_LONGITUDE =  31.053211;
```

The easiest way to get these is to power up the collar next to the base station
and copy the first valid fix it reports.

Alert thresholds can be tuned in the same block:

```cpp
static const float    TEMP_ALERT_HIGH_C  = 39.5f;
static const float    TEMP_ALERT_LOW_C   = 35.0f;
static const uint32_t OFFLINE_TIMEOUT_MS = 30000;
static const int      RSSI_WEAK_DBM      = -100;
```

### 5.3 Radio settings must match

Frequency, spreading factor, bandwidth, coding rate and sync word are declared
identically in both sketches. **If you change one, change the other**, or the two
radios will never hear each other.

---

## 6. Compiling and uploading

Upload the two sketches to two different boards:

1. Open `Cow_Collar/Cow_Collar.ino`, select the collar's COM port, click **Upload**.
2. Open `Base_Station/Base_Station.ino`, select the base station's COM port,
   click **Upload**.

If the upload stalls at `Connecting........___`, hold the **BOOT** button while it
connects and release once "Writing" appears.

Expected compile footprint (ESP32 Dev Module, esp32 core 3.x):

| Sketch | Flash | RAM |
|--------|-------|-----|
| Cow_Collar | ~315 KB (24%) | ~22.6 KB (6%) |
| Base_Station | ~994 KB (75%) | ~51.8 KB (15%) |

Both sketches compile with **zero warnings** at `--warnings all`.

---

## 7. Connecting to the dashboard

1. Power the base station.
2. On a phone, tablet or laptop, open the Wi-Fi list and join:

   | | |
   |---|---|
   | **SSID** | `CowTracker` |
   | **Password** | `12345678` |

3. Open a browser and go to:

   ```
   http://192.168.4.1
   ```

Your device will warn that the network has no Internet access — that is expected
and correct. Choose "stay connected" if prompted. Android sometimes silently
switches back to mobile data; disable mobile data if the page will not load.

Any URL on that address redirects to the dashboard, so `192.168.4.1/anything`
also works.

### Dashboard contents

- Live status pill: **ONLINE** (green, pulsing) or **OFFLINE** (red)
- Body temperature, colour coded against the healthy range
- Distance from the base station, in metres (switches to km past 1000 m)
- RSSI with a five-segment signal meter, and SNR
- Battery voltage, GPS fix state and satellite count
- Packets received, packets lost and loss percentage
- Packet counter and last-update time
- Latitude / longitude plus an **Open in Google Maps** button
- Red alert banners for every active fault condition
- A rolling table of the last 15 packets

The page refreshes once per second using the Fetch API and patches the DOM in
place — it never reloads, so scroll position and open menus are preserved.

---

## 8. Testing

### 8.1 Bench test (both boards on one desk)

1. Open two Serial Monitors at **115200 baud**, one per board.
2. Confirm the collar prints `[LORA] Initialising radio ... OK`.
3. Confirm the base prints the same, plus the AP details.
4. Within five seconds the collar should transmit and the base should reply.
   The collar prints `[ACK ] Received for packet #n` — that round trip is proof
   the whole link works.

### 8.2 Sensor tests

| Test | Action | Expected |
|------|--------|----------|
| Temperature | Hold the DS18B20 probe in your hand | Reading climbs toward 30–35 °C |
| Sensor fault | Unplug the DS18B20 DATA wire | Dashboard shows **FAULT**, red alert appears — never `-127` |
| High-temp alert | Temporarily set `TEMP_ALERT_HIGH_C` to 30.0 | Temperature turns red, alert banner appears |
| GPS | Place the module outdoors with a clear sky view | `NO FIX` becomes `FIX ACQUIRED` after 30 s – 2 min |
| GPS fault | Test indoors | Dashboard shows `NO FIX`, no false coordinates are ever sent |
| Distance | Walk 100 m away | Distance card tracks your movement |
| Offline | Power the collar off | After 30 s the pill flips to **OFFLINE** and an alert appears |
| Packet loss | Power the collar off and on again briefly | Statistics reset cleanly on the counter restart |
| Retries | Shield the base station with foil, or power it off | Collar prints `Retry 1 of 3`, then `DELIVERY FAILED` |

A first GPS fix ("cold start") can take up to two minutes and **will not work
indoors**. This is normal NEO-6M behaviour, not a fault in the sketch.

### 8.3 Range test

Walk the collar away from the base station and watch the RSSI card. At 433 MHz
with SF9 expect roughly 500 m – 2 km in open farmland, considerably less through
buildings or dense bush. The signal meter drops to one or two bars and the
"Weak radio signal" alert appears before the link is actually lost.

---

## 9. Expected Serial Monitor output

### 9.1 Collar

```
============================================================
   LIVESTOCK MONITORING SYSTEM - COW COLLAR (TRANSMITTER)
============================================================
Animal ID        : COW001
LoRa frequency   : 433.00 MHz
Spreading factor : SF9
Packet interval  : 5000 ms
ACK timeout      : 1500 ms
Max retries      : 3
------------------------------------------------------------
[GPS ] UART2 @ 9600 baud, RX=GPIO16 TX=GPIO17
[TEMP] DS18B20 on GPIO4 - devices found: 1
[LORA] Initialising radio ... OK
[BOOT] Collar ready. Streaming telemetry.

------------------------------------------------------------
[PKT ] Building packet #1
[TX  ] Sent 118 bytes: {"id":"COW001","lat":-17.824521,"lon":31.053211,
       "temp":38.6,"battery":4.08,"counter":1,"time":5021,"gps":1,
       "sats":7,"tok":1}
[ACK ] Received for packet #1  (base RSSI -42 dBm, SNR 9.75 dB)

---------------- COLLAR STATUS -----------------
Animal ID     : COW001
GPS           : -17.824521, 31.053211  sats=7
Temperature   : 38.60 C
Battery       : 4.08 V (placeholder)
Packets built : 1
Acknowledged  : 1
Failed        : 0
Retries used  : 0
Uptime        : 5 s
------------------------------------------------
```

When the base station cannot be reached:

```
[TX  ] Sent 118 bytes: {"id":"COW001",...}
[ACK ] Timeout after 1500 ms - no acknowledgement.
[TX  ] Retry 1 of 3 for packet #7
[ACK ] Timeout after 1500 ms - no acknowledgement.
[TX  ] Retry 2 of 3 for packet #7
[ACK ] Timeout after 1500 ms - no acknowledgement.
[TX  ] Retry 3 of 3 for packet #7
[PKT ] DELIVERY FAILED for packet #7 after all retries.
       Base station may be out of range.
```

### 9.2 Base station

```
============================================================
  LIVESTOCK MONITORING SYSTEM - BASE STATION (RECEIVER)
============================================================
LoRa frequency   : 433.00 MHz
Spreading factor : SF9
Base position    : -17.824521, 31.053211
Offline timeout  : 30 s
------------------------------------------------------------
[LORA] Initialising radio ... OK
[WIFI] Starting Access Point ... OK
[WIFI] SSID      : CowTracker
[WIFI] Password  : 12345678
[WIFI] Dashboard : http://192.168.4.1
[HTTP] Web server listening on port 80
[BOOT] Base station ready. Waiting for collar packets.

========================================
      LIVESTOCK MONITORING SYSTEM
========================================
Animal ID   : COW001
Packet No   : 1
Temperature : 38.60 C
Latitude    : -17.824521
Longitude   : 31.053211
Satellites  : 7
Distance    : 0.0 m
Battery     : 4.08 V
RSSI        : -42 dBm
SNR         : 9.75
Quality     : Excellent
Status      : HEALTHY
Received    : 1   Lost: 0
========================================
[ACK ] Sent for packet #1
[LINK] Collar is ONLINE.

---------------- BASE STATUS -------------------
Link state    : ONLINE
Packets recv  : 2
Packets lost  : 0 (0.0%)
Malformed     : 0
ACKs sent     : 2
Wi-Fi clients : 1
Dashboard     : http://192.168.4.1
Free heap     : 248392 bytes
Uptime        : 10 s
------------------------------------------------
```

---

## 10. Packet format

Telemetry is JSON, so fields can be added later without breaking the receiver.

```json
{
  "id": "COW001",
  "lat": -17.824521,
  "lon": 31.053211,
  "temp": 38.6,
  "battery": 4.08,
  "counter": 152,
  "time": 845632,
  "gps": 1,
  "sats": 7,
  "tok": 1
}
```

| Key | Meaning |
|-----|---------|
| `id` | Animal identifier |
| `lat` / `lon` | Position in decimal degrees |
| `temp` | Body temperature in °C |
| `battery` | Collar pack voltage |
| `counter` | Packet sequence number, used to detect loss |
| `time` | Collar uptime in ms (`millis()`) |
| `gps` | `1` when the fix is valid, `0` otherwise |
| `sats` | Satellites used in the fix |
| `tok` | `1` when the temperature reading is trustworthy |

The acknowledgement sent back by the base station is deliberately tiny:

```json
{"id":"COW001","ack":152}
```

The collar only accepts an ACK when **both** the id and the counter match, so a
stale acknowledgement can never be mistaken for a fresh one.

---

## 11. How the software works

### Collar

- GPS and temperature are sampled once per second; a packet is built every five.
- The DS18B20 is driven as a two-state machine (`request` → wait 800 ms →
  `read`), so the 750 ms conversion never blocks the loop. There is no `delay()`
  in the main loop at all.
- A GPS fix is only accepted when it is flagged valid, less than 5 seconds old,
  backed by at least 3 satellites and not the exact `0,0` some modules emit
  before lock. Invalid fixes set `gps:0` rather than transmitting junk.
- A reading of `-127 °C` (`DEVICE_DISCONNECTED_C`), or anything outside
  −40…80 °C, is reported as a sensor fault via `tok:0`. It is never shown as a
  temperature.
- After transmitting, the collar listens for up to 1.5 s for an ACK and retries
  up to three times. NMEA characters keep being consumed during that window so
  the GPS fix does not go stale while waiting.

### Base station

- `LoRa.parsePacket()` is polled every loop iteration; it also re-arms the
  receiver, which is what returns the radio to listening after each ACK.
- Malformed frames and the station's own ACKs are rejected before they can
  corrupt the live record.
- Packet loss is inferred from gaps in the counter. A counter that moves
  backwards means the collar rebooted, so the statistics restart cleanly instead
  of reporting a nonsensical loss figure.
- Distance uses the **Haversine formula** against the configured base position.
  RSSI is deliberately *not* used to estimate distance — it is far too
  inaccurate for that.
- The dashboard and its `/data` endpoint are served by the synchronous
  `WebServer`; both the radio and HTTP are polled every iteration, so the page
  stays responsive between packets.

---

## 12. Alerts

Shown as red banners on the dashboard:

| Condition | Trigger |
|-----------|---------|
| High temperature | above 39.5 °C |
| Low temperature | below 35.0 °C |
| Communication lost | no packet for more than 30 s |
| Temperature sensor fault | DS18B20 disconnected or out of range |
| GPS invalid | no usable fix |
| Weak radio signal | RSSI below −100 dBm |
| Battery low | below 3.4 V (once real monitoring is enabled) |
| No telemetry yet | nothing received since the base station booted |

---

## 13. Troubleshooting

| Symptom | Cause and fix |
|---------|---------------|
| `[LORA] Initialising radio ... FAILED` | Check SPI wiring, especially NSS (GPIO5), RST (GPIO14) and DIO0 (GPIO26). Confirm the module is on **3.3 V**, not 5 V. |
| Both boards initialise but nothing is received | Frequency, spreading factor, bandwidth, coding rate and sync word must match. Confirm both antennas are fitted. |
| Temperature always `-127` / shows FAULT | The 4.7 kΩ pull-up between DATA and 3.3 V is missing. Also verify DATA is on GPIO4. |
| `devices found: 0` at boot | Same pull-up problem, or the probe's data and ground wires are swapped. |
| GPS never gets a fix | Test outdoors with a clear sky view. A cold start can take two minutes. Confirm GPS TX → GPIO16 (not GPIO17) and that the module's LED blinks once locked. |
| GPS module resets or behaves erratically | Power it from **5 V (VIN)**, not 3.3 V — its current spikes brown out the 3.3 V rail. |
| `CowTracker` network does not appear | The AP password must be at least 8 characters. Check the serial log for `[WIFI] Starting Access Point ... OK`. |
| Joined the Wi-Fi but the page will not load | Turn mobile data off — phones silently prefer a network that has Internet. Type the full `http://192.168.4.1` (not `https`). |
| Dashboard shows "NO CONNECTION" | The browser cannot reach the ESP32. Rejoin the Wi-Fi network; confirm the base station still has power. |
| Dashboard stuck on OFFLINE | Packets are not arriving. Check the base station's serial output — if ACKs are being sent, the problem is on the browser side, not the radio. |
| Packets received but loss percentage is high | Weak link. Lower the distance, improve antenna placement, or raise `LORA_SPREADING` to 10–12 **on both boards** (slower, but longer range). |
| Distance reads a huge value | `BASE_LATITUDE` / `BASE_LONGITUDE` are still at their defaults. Set them to the real receiver position. |
| Upload fails: `Failed to connect to ESP32` | Hold **BOOT** while the IDE connects; release once "Writing" appears. Lower upload speed to 115200. Some USB cables are charge-only. |
| `ArduinoJson.h: No such file or directory` | Install **ArduinoJson** by Benoit Blanchon from the Library Manager. |
| `webpage.h: No such file or directory` | `webpage.h` must sit in the same folder as `Base_Station.ino`. |
| Collar keeps printing retries | The base station is off, out of range, or its radio settings differ. This is the retry logic working correctly, not a bug. |

---

## 14. Extending the system

The JSON packet format was chosen so that new fields can be added without
breaking anything — the parser ignores keys it does not recognise, and older
receivers keep working against newer collars.

Natural next steps:

- **Multiple animals** — give each collar a unique `ANIMAL_ID` and key the base
  station's record off `id` instead of storing a single record.
- **Real battery monitoring** — fit the divider and set `ENABLE_BATTERY_MONITOR`.
- **Activity detection** — add an MPU6050 and report a movement/rest state.
- **Data logging** — write each packet to a microSD card or SPIFFS for history
  beyond the 15 rows held in RAM.
- **Geofencing** — the base station already computes distance; alert when it
  exceeds a configured radius.
- **Power saving** — deep-sleep the collar between transmissions to extend
  battery life dramatically.
