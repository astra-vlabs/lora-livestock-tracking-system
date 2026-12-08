/*
 * ============================================================================
 *  IoT-BASED LIVESTOCK TRACKING AND HEALTH MONITORING SYSTEM
 *  Node: BASE STATION (RECEIVER + Wi-Fi DASHBOARD)
 * ============================================================================
 *
 *  Hardware : ESP32 DevKit V1 (ESP-WROOM-32)
 *             SX1278 LoRa module (433 MHz)
 *
 *  Function : Receives JSON telemetry from the cow collar over LoRa, replies
 *             with an acknowledgement, tracks link quality and packet loss,
 *             and serves a live dark-theme dashboard from its own Wi-Fi Access
 *             Point. No Internet connection is required anywhere in the system.
 *
 *  Access   : SSID "CowTracker" / password "12345678" -> http://192.168.4.1
 *
 *  Libraries: SPI (core), LoRa by Sandeep Mistry, ArduinoJson,
 *             WiFi (core), WebServer (core)
 *
 *  Notes    : WebServer is used deliberately - ESPAsyncWebServer is not
 *             required and is not included. The loop is non-blocking: LoRa
 *             polling and HTTP servicing both run every iteration.
 * ============================================================================
 */

#include <SPI.h>
#include <LoRa.h>
#include <ArduinoJson.h>
#include <WiFi.h>
#include <WebServer.h>
#include <math.h>
#include "webpage.h"

/* ----------------------------------------------------------------------------
 * ArduinoJson 6 / 7 compatibility
 * Version 7 removed the sized document classes and the createNested* helpers.
 * These macros keep the sketch compiling unmodified against either version.
 * -------------------------------------------------------------------------- */
#if ARDUINOJSON_VERSION_MAJOR >= 7
  #define JSON_DOC(name, capacity)  JsonDocument name
  #define JSON_ADD_OBJECT(array)    array.add<JsonObject>()
#else
  #define JSON_DOC(name, capacity)  DynamicJsonDocument name(capacity)
  #define JSON_ADD_OBJECT(array)    array.createNestedObject()
#endif

/* ============================================================================
 * CONFIGURATION
 * ========================================================================== */

/* ---- SX1278 LoRa wiring (identical to the collar) ---- */
static const int LORA_SCK_PIN  = 18;
static const int LORA_MISO_PIN = 19;
static const int LORA_MOSI_PIN = 23;
static const int LORA_NSS_PIN  = 5;
static const int LORA_RST_PIN  = 14;
static const int LORA_DIO0_PIN = 26;

/* ---- LoRa radio parameters (must match the collar exactly) ---- */
static const long LORA_FREQUENCY    = 433E6;
static const int  LORA_TX_POWER     = 20;
static const int  LORA_SPREADING    = 9;
static const long LORA_BANDWIDTH    = 125E3;
static const int  LORA_CODING_RATE  = 5;
static const int  LORA_SYNC_WORD    = 0x34;
static const int  LORA_PREAMBLE_LEN = 8;

/* ---- Wi-Fi Access Point ---- */
static const char *AP_SSID     = "CowTracker";
static const char *AP_PASSWORD = "12345678";
static const int   AP_CHANNEL  = 1;
static const int   AP_MAX_CLIENTS = 4;
static const int   HTTP_PORT   = 80;

/* Static AP addressing -> the dashboard always lives at http://192.168.4.1 */
static IPAddress AP_LOCAL_IP(192, 168, 4, 1);
static IPAddress AP_GATEWAY (192, 168, 4, 1);
static IPAddress AP_SUBNET  (255, 255, 255, 0);

/* ---- Base station position, used for the distance calculation ----
 * Replace these with the real coordinates of the receiver mast. They can be
 * read straight off the collar's first valid fix while it sits at the base.
 */
static const double BASE_LATITUDE  = -17.824521;
static const double BASE_LONGITUDE =  31.053211;

/* ---- Alert thresholds ---- */
static const float    TEMP_ALERT_HIGH_C  = 39.5f;
static const float    TEMP_ALERT_LOW_C   = 35.0f;
static const uint32_t OFFLINE_TIMEOUT_MS = 30000;   /* no packet -> OFFLINE  */
static const int      RSSI_WEAK_DBM      = -100;    /* weak-signal warning   */
static const float    BATTERY_LOW_V      = 3.40f;

/* ---- Link quality bands (RSSI in dBm) ---- */
static const int RSSI_EXCELLENT_DBM = -70;
static const int RSSI_GOOD_DBM      = -85;
static const int RSSI_FAIR_DBM      = -100;
static const int RSSI_POOR_DBM      = -110;

/* ---- Buffers and sizes ---- */
static const size_t HISTORY_SIZE      = 15;    /* rows kept for the table    */
static const size_t LORA_RX_BUF_SIZE  = 256;
/* Serialised /data response is ~2.8 KB worst case (full history + every alert).
 * The document capacity is held separately and larger, because ArduinoJson 6
 * needs room for its object slots on top of the text it will emit. */
static const size_t JSON_DOC_CAPACITY = 8192;
static const size_t JSON_OUT_BUF_SIZE = 6144;

static const uint32_t STATUS_PRINT_INTERVAL = 10000;
static const long     SERIAL_BAUD           = 115200;

/* Earth mean radius in metres, for the Haversine formula. */
static const double EARTH_RADIUS_M = 6371000.0;

/* ============================================================================
 * DATA TYPES
 * ========================================================================== */

/* The most recent decoded telemetry, plus the radio metrics it arrived with. */
struct LivestockRecord {
  char     animalId[16];
  double   latitude;
  double   longitude;
  float    temperatureC;
  float    batteryVolts;
  uint32_t counter;
  uint32_t collarUptimeMs;
  uint8_t  satellites;
  bool     gpsValid;
  bool     tempValid;
  int      rssi;
  float    snr;
  uint32_t receivedAtMs;
  bool     everReceived;
};

/* One row of the dashboard's packet history table. */
struct HistoryEntry {
  uint32_t counter;
  uint32_t receivedAtMs;
  float    temperatureC;
  bool     tempValid;
  int      rssi;
  float    snr;
  bool     healthy;
};

/* Cumulative link statistics since boot (or since the last collar reset). */
struct ReceiverStatistics {
  uint32_t packetsReceived;
  uint32_t packetsLost;
  uint32_t malformedFrames;
  uint32_t acksSent;
  uint32_t lastCounter;
  bool     haveLastCounter;
};

/* ============================================================================
 * GLOBALS
 * ========================================================================== */

WebServer server(HTTP_PORT);

LivestockRecord    livestock;
ReceiverStatistics stats;

HistoryEntry history[HISTORY_SIZE];
size_t       historyCount = 0;   /* entries currently stored (<= HISTORY_SIZE) */
size_t       historyHead  = 0;   /* index where the next entry will be written */

uint32_t lastStatusPrintMs = 0;
bool     wasOnline         = false;

/* Reused so the 4 KB response buffer never sits on the loop task stack. */
static char jsonOutBuffer[JSON_OUT_BUF_SIZE];

/* ============================================================================
 * FORWARD DECLARATIONS
 * ========================================================================== */
void   initSerialConsole();
void   initLoRaRadio();
void   initAccessPoint();
void   initWebServer();
void   resetStatistics();

void   serviceLoRa();
bool   decodeTelemetry(const char *payload, int rssi, float snr);
void   sendAcknowledgement(const char *animalId, uint32_t counter);
void   updateLossStatistics(uint32_t counter);
void   pushHistoryEntry();

double haversineDistanceMeters(double lat1, double lon1, double lat2, double lon2);
int    signalBarsFromRssi(int rssi);
const char *qualityFromRssi(int rssi);
bool   isOnline();
bool   isTemperatureAlarming();

void   handleRoot();
void   handleData();
void   handleNotFound();
void   buildDataJson(char *buffer, size_t bufferSize);

void   printPacketReport();
void   printPeriodicStatus();
void   printBanner();

/* ============================================================================
 * SETUP
 * ========================================================================== */
void setup() {
  initSerialConsole();
  printBanner();

  /* Start from a clean, explicitly-invalid record. */
  memset(&livestock, 0, sizeof(livestock));
  strncpy(livestock.animalId, "", sizeof(livestock.animalId) - 1);
  livestock.everReceived = false;
  resetStatistics();

  initLoRaRadio();
  initAccessPoint();
  initWebServer();

  Serial.println(F("[BOOT] Base station ready. Waiting for collar packets."));
  Serial.println();
}

/* ============================================================================
 * MAIN LOOP
 * Both the radio and the HTTP server are polled every iteration; neither call
 * blocks, so the dashboard stays responsive between packets.
 * ========================================================================== */
void loop() {
  serviceLoRa();
  server.handleClient();
  printPeriodicStatus();
}

/* ============================================================================
 * INITIALISATION
 * ========================================================================== */

/* Bring up the USB serial console used for debugging. */
void initSerialConsole() {
  Serial.begin(SERIAL_BAUD);
  uint32_t start = millis();
  while (!Serial && (millis() - start) < 2000) {
    ;
  }
}

/* Print an identification banner with the compiled configuration. */
void printBanner() {
  Serial.println();
  Serial.println(F("============================================================"));
  Serial.println(F("  LIVESTOCK MONITORING SYSTEM - BASE STATION (RECEIVER)"));
  Serial.println(F("============================================================"));
  Serial.print(F("LoRa frequency   : ")); Serial.print(LORA_FREQUENCY / 1E6); Serial.println(F(" MHz"));
  Serial.print(F("Spreading factor : SF")); Serial.println(LORA_SPREADING);
  Serial.print(F("Base position    : "));
  Serial.print(BASE_LATITUDE, 6); Serial.print(F(", ")); Serial.println(BASE_LONGITUDE, 6);
  Serial.print(F("Offline timeout  : ")); Serial.print(OFFLINE_TIMEOUT_MS / 1000); Serial.println(F(" s"));
  Serial.println(F("------------------------------------------------------------"));
}

/* Zero every cumulative counter. Also called when the collar reboots. */
void resetStatistics() {
  stats.packetsReceived  = 0;
  stats.packetsLost      = 0;
  stats.malformedFrames  = 0;
  stats.acksSent         = 0;
  stats.lastCounter      = 0;
  stats.haveLastCounter  = false;
  historyCount           = 0;
  historyHead            = 0;
}

/* Configure the SPI bus and bring up the SX1278. Halts on failure. */
void initLoRaRadio() {
  SPI.begin(LORA_SCK_PIN, LORA_MISO_PIN, LORA_MOSI_PIN, LORA_NSS_PIN);
  LoRa.setPins(LORA_NSS_PIN, LORA_RST_PIN, LORA_DIO0_PIN);

  Serial.print(F("[LORA] Initialising radio ... "));
  if (!LoRa.begin(LORA_FREQUENCY)) {
    Serial.println(F("FAILED"));
    Serial.println(F("[LORA] Check SPI wiring, 3.3 V supply and antenna."));
    while (true) {
      delay(1000);  /* fatal: without a radio there is nothing to receive */
    }
  }

  LoRa.setTxPower(LORA_TX_POWER, PA_OUTPUT_PA_BOOST_PIN);
  LoRa.setSpreadingFactor(LORA_SPREADING);
  LoRa.setSignalBandwidth(LORA_BANDWIDTH);
  LoRa.setCodingRate4(LORA_CODING_RATE);
  LoRa.setPreambleLength(LORA_PREAMBLE_LEN);
  LoRa.setSyncWord(LORA_SYNC_WORD);
  LoRa.enableCrc();

  Serial.println(F("OK"));
}

/* Start the standalone Access Point on a fixed address. */
void initAccessPoint() {
  Serial.print(F("[WIFI] Starting Access Point ... "));

  WiFi.mode(WIFI_AP);
  WiFi.softAPConfig(AP_LOCAL_IP, AP_GATEWAY, AP_SUBNET);
  bool started = WiFi.softAP(AP_SSID, AP_PASSWORD, AP_CHANNEL, false, AP_MAX_CLIENTS);

  if (!started) {
    Serial.println(F("FAILED"));
    Serial.println(F("[WIFI] Could not start the AP. Check the password is >= 8 characters."));
    return;
  }

  Serial.println(F("OK"));
  Serial.print(F("[WIFI] SSID      : ")); Serial.println(AP_SSID);
  Serial.print(F("[WIFI] Password  : ")); Serial.println(AP_PASSWORD);
  Serial.print(F("[WIFI] Dashboard : http://"));
  Serial.println(WiFi.softAPIP());
}

/* Register the HTTP routes and start the server. */
void initWebServer() {
  server.on("/", HTTP_GET, handleRoot);
  server.on("/data", HTTP_GET, handleData);
  server.onNotFound(handleNotFound);
  server.begin();
  Serial.print(F("[HTTP] Web server listening on port "));
  Serial.println(HTTP_PORT);
}

/* ============================================================================
 * LoRa RECEPTION
 * ========================================================================== */

/*
 * Poll the radio for a complete frame. parsePacket() also returns the SX1278 to
 * continuous receive mode, which is what re-arms the receiver after an ACK.
 */
void serviceLoRa() {
  int packetSize = LoRa.parsePacket();
  if (packetSize <= 0) {
    return;
  }

  char   payload[LORA_RX_BUF_SIZE];
  size_t index = 0;
  while (LoRa.available() && index < sizeof(payload) - 1) {
    payload[index++] = (char)LoRa.read();
  }
  payload[index] = '\0';

  int   rssi = LoRa.packetRssi();
  float snr  = LoRa.packetSnr();

  if (!decodeTelemetry(payload, rssi, snr)) {
    stats.malformedFrames++;
    Serial.print(F("[RX  ] Discarded malformed frame ("));
    Serial.print(index);
    Serial.print(F(" bytes): "));
    Serial.println(payload);
    return;
  }

  /*
   * Acknowledge immediately. The collar switches to receive as soon as its
   * transmission ends, so it is already listening by the time we reply.
   */
  sendAcknowledgement(livestock.animalId, livestock.counter);

  printPacketReport();
}

/*
 * Parse one JSON telemetry frame into the live record. Returns false if the
 * payload is not valid JSON or is missing the mandatory identity fields.
 */
bool decodeTelemetry(const char *payload, int rssi, float snr) {
  JSON_DOC(doc, 512);

  DeserializationError error = deserializeJson(doc, payload);
  if (error) {
    Serial.print(F("[JSON] Parse error: "));
    Serial.println(error.c_str());
    return false;
  }

  /* An ACK we transmitted ourselves must never be treated as telemetry. */
  if (doc["ack"].is<uint32_t>() && !doc["counter"].is<uint32_t>()) {
    return false;
  }

  const char *id = doc["id"] | "";
  if (strlen(id) == 0) {
    Serial.println(F("[JSON] Frame rejected: missing animal id."));
    return false;
  }

  uint32_t counter = doc["counter"] | 0UL;
  if (counter == 0) {
    Serial.println(F("[JSON] Frame rejected: missing packet counter."));
    return false;
  }

  updateLossStatistics(counter);

  strncpy(livestock.animalId, id, sizeof(livestock.animalId) - 1);
  livestock.animalId[sizeof(livestock.animalId) - 1] = '\0';

  livestock.latitude       = doc["lat"]     | 0.0;
  livestock.longitude      = doc["lon"]     | 0.0;
  livestock.temperatureC   = doc["temp"]    | 0.0f;
  livestock.batteryVolts   = doc["battery"] | 0.0f;
  livestock.counter        = counter;
  livestock.collarUptimeMs = doc["time"]    | 0UL;
  livestock.satellites     = doc["sats"]    | 0;
  livestock.gpsValid       = (doc["gps"]    | 0) == 1;
  livestock.tempValid      = (doc["tok"]    | 0) == 1;
  livestock.rssi           = rssi;
  livestock.snr            = snr;
  livestock.receivedAtMs   = millis();
  livestock.everReceived   = true;

  stats.packetsReceived++;
  pushHistoryEntry();
  return true;
}

/*
 * Reply to the collar so it can stop retrying. The frame is deliberately tiny
 * to keep the turnaround inside the collar's ACK window.
 */
void sendAcknowledgement(const char *animalId, uint32_t counter) {
  JSON_DOC(doc, 128);
  doc["id"]  = animalId;
  doc["ack"] = counter;

  char ackPayload[96];
  serializeJson(doc, ackPayload, sizeof(ackPayload));

  LoRa.beginPacket();
  LoRa.print(ackPayload);
  int sent = LoRa.endPacket();

  if (sent == 1) {
    stats.acksSent++;
    Serial.print(F("[ACK ] Sent for packet #"));
    Serial.println(counter);
  } else {
    Serial.println(F("[ACK ] ERROR: transmission failed."));
  }
}

/*
 * Infer packet loss from gaps in the collar's counter. A counter that moves
 * backwards means the collar restarted, so the statistics are restarted too.
 */
void updateLossStatistics(uint32_t counter) {
  if (!stats.haveLastCounter) {
    stats.lastCounter     = counter;
    stats.haveLastCounter = true;
    return;
  }

  if (counter <= stats.lastCounter) {
    Serial.println(F("[STAT] Counter went backwards - collar restarted, resetting statistics."));
    resetStatistics();
    stats.lastCounter     = counter;
    stats.haveLastCounter = true;
    return;
  }

  uint32_t gap = counter - stats.lastCounter - 1;
  if (gap > 0) {
    stats.packetsLost += gap;
    Serial.print(F("[STAT] Missed "));
    Serial.print(gap);
    Serial.println(F(" packet(s) - counter gap detected."));
  }
  stats.lastCounter = counter;
}

/* Append the current record to the circular history buffer. */
void pushHistoryEntry() {
  HistoryEntry entry;
  entry.counter      = livestock.counter;
  entry.receivedAtMs = livestock.receivedAtMs;
  entry.temperatureC = livestock.temperatureC;
  entry.tempValid    = livestock.tempValid;
  entry.rssi         = livestock.rssi;
  entry.snr          = livestock.snr;
  /* A row counts as healthy only if both sensors are good and the temperature
   * sits inside the normal range. */
  entry.healthy      = livestock.tempValid &&
                       livestock.gpsValid &&
                       !isTemperatureAlarming();

  history[historyHead] = entry;
  historyHead = (historyHead + 1) % HISTORY_SIZE;
  if (historyCount < HISTORY_SIZE) {
    historyCount++;
  }
}

/* ============================================================================
 * DERIVED VALUES
 * ========================================================================== */

/*
 * Great-circle distance between two coordinates, in metres (Haversine).
 * Accurate to well within a metre at the ranges LoRa covers.
 */
double haversineDistanceMeters(double lat1, double lon1, double lat2, double lon2) {
  double phi1 = radians(lat1);
  double phi2 = radians(lat2);
  double deltaPhi    = radians(lat2 - lat1);
  double deltaLambda = radians(lon2 - lon1);

  double a = sin(deltaPhi / 2.0) * sin(deltaPhi / 2.0) +
             cos(phi1) * cos(phi2) *
             sin(deltaLambda / 2.0) * sin(deltaLambda / 2.0);
  double c = 2.0 * atan2(sqrt(a), sqrt(1.0 - a));

  return EARTH_RADIUS_M * c;
}

/* Map RSSI onto a 0..5 segment count for the dashboard signal meter. */
int signalBarsFromRssi(int rssi) {
  if (rssi >= RSSI_EXCELLENT_DBM) return 5;
  if (rssi >= RSSI_GOOD_DBM)      return 4;
  if (rssi >= RSSI_FAIR_DBM)      return 3;
  if (rssi >= RSSI_POOR_DBM)      return 2;
  return 1;
}

/* Human-readable link quality band for the same RSSI value. */
const char *qualityFromRssi(int rssi) {
  if (rssi >= RSSI_EXCELLENT_DBM) return "Excellent";
  if (rssi >= RSSI_GOOD_DBM)      return "Good";
  if (rssi >= RSSI_FAIR_DBM)      return "Fair";
  if (rssi >= RSSI_POOR_DBM)      return "Weak";
  return "Very weak";
}

/* True while a packet has arrived within the offline timeout window. */
bool isOnline() {
  if (!livestock.everReceived) {
    return false;
  }
  return (millis() - livestock.receivedAtMs) < OFFLINE_TIMEOUT_MS;
}

/* True when the latest valid temperature sits outside the healthy range. */
bool isTemperatureAlarming() {
  if (!livestock.tempValid) {
    return false;   /* a fault is reported separately from a fever */
  }
  return livestock.temperatureC > TEMP_ALERT_HIGH_C ||
         livestock.temperatureC < TEMP_ALERT_LOW_C;
}

/* ============================================================================
 * HTTP HANDLERS
 * ========================================================================== */

/* Serve the dashboard straight from flash. */
void handleRoot() {
  server.sendHeader("Cache-Control", "no-store");
  server.send_P(200, "text/html", INDEX_HTML);
}

/* Serve the live telemetry snapshot consumed by the page's Fetch loop. */
void handleData() {
  buildDataJson(jsonOutBuffer, sizeof(jsonOutBuffer));
  server.sendHeader("Cache-Control", "no-store");
  server.send(200, "application/json", jsonOutBuffer);
}

/* Anything else redirects to the dashboard so any URL reaches the UI. */
void handleNotFound() {
  server.sendHeader("Location", "/", true);
  server.send(302, "text/plain", "");
}

/*
 * Assemble the complete dashboard state: live values, derived metrics, the
 * active alert list and the packet history table.
 */
void buildDataJson(char *buffer, size_t bufferSize) {
  JSON_DOC(doc, JSON_DOC_CAPACITY);

  bool online   = isOnline();
  bool hasData  = livestock.everReceived;
  uint32_t now  = millis();
  uint32_t age  = hasData ? (now - livestock.receivedAtMs) : 0;

  doc["id"]      = livestock.animalId;
  doc["hasData"] = hasData;
  doc["online"]  = online;
  doc["age"]     = age;
  doc["uptime"]  = now;

  doc["lat"]     = livestock.latitude;
  doc["lon"]     = livestock.longitude;
  doc["gpsOk"]   = livestock.gpsValid;
  doc["sats"]    = livestock.satellites;
  doc["baseLat"] = BASE_LATITUDE;
  doc["baseLon"] = BASE_LONGITUDE;

  doc["temp"]     = livestock.temperatureC;
  doc["tempOk"]   = livestock.tempValid;
  doc["tempHigh"] = TEMP_ALERT_HIGH_C;
  doc["tempLow"]  = TEMP_ALERT_LOW_C;
  doc["battery"]  = livestock.batteryVolts;

  doc["rssi"]    = livestock.rssi;
  doc["snr"]     = livestock.snr;
  doc["bars"]    = hasData ? signalBarsFromRssi(livestock.rssi) : 0;
  doc["quality"] = hasData ? qualityFromRssi(livestock.rssi) : "No link";

  doc["counter"]  = livestock.counter;
  doc["received"] = stats.packetsReceived;
  doc["lost"]     = stats.packetsLost;

  uint32_t attempted = stats.packetsReceived + stats.packetsLost;
  doc["lossPercent"] = attempted > 0
      ? (100.0 * (double)stats.packetsLost / (double)attempted)
      : 0.0;

  /* Distance is only meaningful with a valid fix. */
  doc["distance"] = (hasData && livestock.gpsValid)
      ? haversineDistanceMeters(BASE_LATITUDE, BASE_LONGITUDE,
                                livestock.latitude, livestock.longitude)
      : 0.0;

  /* ---- active alerts, rendered in red by the dashboard ---- */
  JsonArray alerts = doc["alerts"].to<JsonArray>();

  if (!hasData) {
    alerts.add("No telemetry received yet. Power on the collar and check the antennas.");
  } else {
    if (!online) {
      alerts.add("Communication lost: no packet received for more than 30 seconds.");
    }
    if (livestock.tempValid && livestock.temperatureC > TEMP_ALERT_HIGH_C) {
      alerts.add("High temperature: possible fever or heat stress.");
    }
    if (livestock.tempValid && livestock.temperatureC < TEMP_ALERT_LOW_C) {
      alerts.add("Low temperature: possible hypothermia or a detached collar.");
    }
    if (!livestock.tempValid) {
      alerts.add("Temperature sensor fault: the DS18B20 is not returning a valid reading.");
    }
    if (!livestock.gpsValid) {
      alerts.add("GPS fix invalid: the animal position cannot be confirmed.");
    }
    if (online && livestock.rssi < RSSI_WEAK_DBM) {
      alerts.add("Weak radio signal: the animal may be moving out of range.");
    }
    if (livestock.batteryVolts > 0.0f && livestock.batteryVolts < BATTERY_LOW_V) {
      alerts.add("Collar battery low: recharge or replace the pack.");
    }
  }

  /* ---- packet history, newest first ---- */
  JsonArray rows = doc["history"].to<JsonArray>();
  for (size_t i = 0; i < historyCount; i++) {
    /* Walk backwards from the most recently written slot. */
    size_t index = (historyHead + HISTORY_SIZE - 1 - i) % HISTORY_SIZE;
    const HistoryEntry &entry = history[index];

    JsonObject row = JSON_ADD_OBJECT(rows);
    row["counter"] = entry.counter;
    row["age"]     = now - entry.receivedAtMs;
    row["temp"]    = entry.temperatureC;
    row["tempOk"]  = entry.tempValid;
    row["rssi"]    = entry.rssi;
    row["snr"]     = entry.snr;
    row["ok"]      = entry.healthy;
  }

  /*
   * Guard against a silently truncated response. serializeJson() stops at the
   * buffer end, which would emit invalid JSON and make the dashboard look
   * disconnected - a confusing symptom for a pure sizing problem.
   */
  size_t needed = measureJson(doc);
  if (needed >= bufferSize) {
    Serial.print(F("[HTTP] ERROR: /data needs "));
    Serial.print(needed);
    Serial.print(F(" bytes but the buffer is "));
    Serial.print(bufferSize);
    Serial.println(F(". Increase JSON_OUT_BUF_SIZE or reduce HISTORY_SIZE."));
  }

  serializeJson(doc, buffer, bufferSize);
}

/* ============================================================================
 * SERIAL REPORTING
 * ========================================================================== */

/* Print the formatted packet report required by the project specification. */
void printPacketReport() {
  Serial.println();
  Serial.println(F("========================================"));
  Serial.println(F("      LIVESTOCK MONITORING SYSTEM"));
  Serial.println(F("========================================"));

  Serial.print(F("Animal ID   : ")); Serial.println(livestock.animalId);
  Serial.print(F("Packet No   : ")); Serial.println(livestock.counter);

  Serial.print(F("Temperature : "));
  if (livestock.tempValid) {
    Serial.print(livestock.temperatureC, 2);
    Serial.println(F(" C"));
  } else {
    Serial.println(F("SENSOR FAULT"));
  }

  if (livestock.gpsValid) {
    Serial.print(F("Latitude    : ")); Serial.println(livestock.latitude, 6);
    Serial.print(F("Longitude   : ")); Serial.println(livestock.longitude, 6);
    Serial.print(F("Satellites  : ")); Serial.println(livestock.satellites);
    Serial.print(F("Distance    : "));
    Serial.print(haversineDistanceMeters(BASE_LATITUDE, BASE_LONGITUDE,
                                         livestock.latitude, livestock.longitude), 1);
    Serial.println(F(" m"));
  } else {
    Serial.println(F("Latitude    : NO FIX"));
    Serial.println(F("Longitude   : NO FIX"));
  }

  Serial.print(F("Battery     : ")); Serial.print(livestock.batteryVolts, 2); Serial.println(F(" V"));
  Serial.print(F("RSSI        : ")); Serial.print(livestock.rssi); Serial.println(F(" dBm"));
  Serial.print(F("SNR         : ")); Serial.println(livestock.snr, 2);
  Serial.print(F("Quality     : ")); Serial.println(qualityFromRssi(livestock.rssi));

  Serial.print(F("Status      : "));
  if (!livestock.tempValid) {
    Serial.println(F("SENSOR FAULT"));
  } else if (isTemperatureAlarming()) {
    Serial.println(F("ALERT - TEMPERATURE OUT OF RANGE"));
  } else {
    Serial.println(F("HEALTHY"));
  }

  Serial.print(F("Received    : ")); Serial.print(stats.packetsReceived);
  Serial.print(F("   Lost: "));      Serial.println(stats.packetsLost);
  Serial.println(F("========================================"));
}

/* Periodic summary, and an explicit notice when the link changes state. */
void printPeriodicStatus() {
  bool online = isOnline();

  /* Report link transitions the moment they happen. */
  if (online != wasOnline) {
    wasOnline = online;
    Serial.println(online
        ? F("[LINK] Collar is ONLINE.")
        : F("[LINK] Collar is OFFLINE - no packet for over 30 seconds."));
  }

  if (millis() - lastStatusPrintMs < STATUS_PRINT_INTERVAL) {
    return;
  }
  lastStatusPrintMs = millis();

  uint32_t attempted = stats.packetsReceived + stats.packetsLost;
  double lossPercent = attempted > 0
      ? (100.0 * (double)stats.packetsLost / (double)attempted)
      : 0.0;

  Serial.println(F("---------------- BASE STATUS -------------------"));
  Serial.print(F("Link state    : ")); Serial.println(online ? F("ONLINE") : F("OFFLINE"));
  Serial.print(F("Packets recv  : ")); Serial.println(stats.packetsReceived);
  Serial.print(F("Packets lost  : ")); Serial.print(stats.packetsLost);
  Serial.print(F(" (")); Serial.print(lossPercent, 1); Serial.println(F("%)"));
  Serial.print(F("Malformed     : ")); Serial.println(stats.malformedFrames);
  Serial.print(F("ACKs sent     : ")); Serial.println(stats.acksSent);
  Serial.print(F("Wi-Fi clients : ")); Serial.println(WiFi.softAPgetStationNum());
  Serial.print(F("Dashboard     : http://")); Serial.println(WiFi.softAPIP());
  Serial.print(F("Free heap     : ")); Serial.print(ESP.getFreeHeap()); Serial.println(F(" bytes"));
  Serial.print(F("Uptime        : ")); Serial.print(millis() / 1000); Serial.println(F(" s"));
  Serial.println(F("------------------------------------------------"));
  Serial.println();
}
