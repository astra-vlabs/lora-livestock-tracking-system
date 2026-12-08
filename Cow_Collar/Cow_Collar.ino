/*
 * ============================================================================
 *  IoT-BASED LIVESTOCK TRACKING AND HEALTH MONITORING SYSTEM
 *  Node: COW COLLAR (TRANSMITTER)
 * ============================================================================
 *
 *  Hardware : ESP32 DevKit V1 (ESP-WROOM-32)
 *             SX1278 LoRa module (433 MHz)
 *             NEO-6M GPS module
 *             DS18B20 temperature sensor (4.7k pull-up on DATA)
 *
 *  Function : Samples GPS and body temperature once per second, builds a JSON
 *             telemetry packet every five seconds, transmits it over LoRa and
 *             waits for an acknowledgement from the base station. Unacknowledged
 *             packets are retried up to MAX_TX_RETRIES times.
 *
 *  Libraries: SPI (core), LoRa by Sandeep Mistry, TinyGPSPlus,
 *             OneWire, DallasTemperature, ArduinoJson
 *
 *  Notes    : The main loop is fully non-blocking (millis() timers). The only
 *             bounded wait is the ACK window, and NMEA characters continue to be
 *             consumed during it so no GPS data is lost.
 * ============================================================================
 */

#include <SPI.h>
#include <LoRa.h>
#include <TinyGPSPlus.h>
#include <OneWire.h>
#include <DallasTemperature.h>
#include <ArduinoJson.h>

/* ----------------------------------------------------------------------------
 * ArduinoJson 6 / 7 compatibility
 * ArduinoJson 7 replaced the sized document classes with a single JsonDocument.
 * This macro lets the sketch compile unmodified against either major version.
 * -------------------------------------------------------------------------- */
#if ARDUINOJSON_VERSION_MAJOR >= 7
  #define JSON_DOC(name, capacity) JsonDocument name
#else
  #define JSON_DOC(name, capacity) StaticJsonDocument<capacity> name
#endif

/* ============================================================================
 * CONFIGURATION
 * ========================================================================== */

/* Identity of this collar. Give every animal a unique string. */
static const char *ANIMAL_ID = "COW001";

/* ---- SX1278 LoRa wiring (VSPI) ---- */
static const int LORA_SCK_PIN  = 18;
static const int LORA_MISO_PIN = 19;
static const int LORA_MOSI_PIN = 23;
static const int LORA_NSS_PIN  = 5;
static const int LORA_RST_PIN  = 14;
static const int LORA_DIO0_PIN = 26;

/* ---- LoRa radio parameters (must match the base station exactly) ---- */
static const long  LORA_FREQUENCY     = 433E6;
static const int   LORA_TX_POWER      = 20;    /* dBm, PA_BOOST pin           */
static const int   LORA_SPREADING     = 9;     /* SF7..SF12, higher = longer  */
static const long  LORA_BANDWIDTH     = 125E3;
static const int   LORA_CODING_RATE   = 5;     /* 4/5                         */
static const int   LORA_SYNC_WORD     = 0x34;  /* private network             */
static const int   LORA_PREAMBLE_LEN  = 8;

/* ---- NEO-6M GPS wiring (UART2) ---- */
static const int  GPS_RX_PIN   = 16;   /* ESP32 input  <- GPS TX */
static const int  GPS_TX_PIN   = 17;   /* ESP32 output -> GPS RX */
static const long GPS_BAUD     = 9600;

/* ---- DS18B20 wiring ---- */
static const int DS18B20_PIN   = 4;

/* ---- Timing (milliseconds) ---- */
static const uint32_t GPS_SAMPLE_INTERVAL   = 1000;  /* latch a GPS snapshot */
static const uint32_t TEMP_SAMPLE_INTERVAL  = 1000;  /* start a conversion   */
static const uint32_t PACKET_INTERVAL       = 5000;  /* build + send packet  */
static const uint32_t STATUS_PRINT_INTERVAL = 5000;  /* serial health dump   */
static const uint32_t DS18B20_CONVERSION_MS = 800;   /* 12-bit needs ~750 ms */
static const uint32_t ACK_TIMEOUT_MS        = 1500;  /* per transmission     */
static const uint8_t  MAX_TX_RETRIES        = 3;     /* retries after first  */

/* ---- Sensor validity limits ---- */
static const uint32_t GPS_FIX_MAX_AGE_MS    = 5000;  /* stale fix cut-off    */
static const uint8_t  GPS_MIN_SATELLITES    = 3;
static const float    TEMP_MIN_PLAUSIBLE    = -40.0f;
static const float    TEMP_MAX_PLAUSIBLE    = 80.0f;

/* ---- Battery measurement ----
 * Set ENABLE_BATTERY_MONITOR to 1 once a resistor divider is fitted between the
 * pack and BATTERY_ADC_PIN. Until then a fixed placeholder value is reported so
 * the packet schema stays constant. With a 100k/100k divider the ratio is 2.0.
 */
#define ENABLE_BATTERY_MONITOR 0
static const int   BATTERY_ADC_PIN     = 35;
static const float BATTERY_DIVIDER     = 2.0f;
static const float BATTERY_ADC_REF_V   = 3.3f;
static const int   BATTERY_ADC_MAX     = 4095;
static const float BATTERY_PLACEHOLDER = 4.08f;

/* Serial console speed. */
static const long SERIAL_BAUD = 115200;

/* ============================================================================
 * DATA TYPES
 * ========================================================================== */

/* Latest sampled values from every sensor on the collar. */
struct SensorSnapshot {
  double  latitude;
  double  longitude;
  bool    gpsValid;
  uint8_t satellites;
  float   temperatureC;
  bool    tempValid;
  float   batteryVolts;
};

/* Non-blocking DS18B20 conversion states. */
enum TemperatureState {
  TEMP_STATE_IDLE,        /* waiting for the next sample interval */
  TEMP_STATE_CONVERTING   /* conversion in progress               */
};

/* Running transmission statistics, reported over serial. */
struct LinkStatistics {
  uint32_t packetsBuilt;
  uint32_t packetsAcknowledged;
  uint32_t packetsFailed;
  uint32_t retriesUsed;
};

/* ============================================================================
 * GLOBALS
 * ========================================================================== */

TinyGPSPlus       gps;
OneWire           oneWire(DS18B20_PIN);
DallasTemperature dallas(&oneWire);

SensorSnapshot   sensors;
LinkStatistics   stats;
TemperatureState tempState = TEMP_STATE_IDLE;

uint32_t packetCounter        = 0;   /* increments once per built packet */
uint32_t lastGpsSampleMs      = 0;
uint32_t lastTempSampleMs     = 0;
uint32_t lastPacketMs         = 0;
uint32_t lastStatusPrintMs    = 0;
uint32_t tempConversionStart  = 0;
bool     dallasSensorPresent  = false;

/* ============================================================================
 * FORWARD DECLARATIONS
 * ========================================================================== */
void  initSerialConsole();
void  initLoRaRadio();
void  initGpsReceiver();
void  initTemperatureSensor();
void  serviceGpsStream();
void  serviceGpsSnapshot();
void  serviceTemperature();
float readBatteryVoltage();
void  buildTelemetryPacket(char *buffer, size_t bufferSize);
bool  transmitWithAcknowledgement(const char *payload, uint32_t expectedCounter);
bool  awaitAcknowledgement(uint32_t expectedCounter);
void  handleTelemetryCycle();
void  printPeriodicStatus();
void  printBanner();

/* ============================================================================
 * SETUP
 * ========================================================================== */
void setup() {
  initSerialConsole();
  printBanner();

  initGpsReceiver();
  initTemperatureSensor();
  initLoRaRadio();

  /* Start with a defined, clearly-invalid sensor state. */
  sensors.latitude     = 0.0;
  sensors.longitude    = 0.0;
  sensors.gpsValid     = false;
  sensors.satellites   = 0;
  sensors.temperatureC = 0.0f;
  sensors.tempValid    = false;
  sensors.batteryVolts = readBatteryVoltage();

  stats.packetsBuilt        = 0;
  stats.packetsAcknowledged = 0;
  stats.packetsFailed       = 0;
  stats.retriesUsed         = 0;

  Serial.println(F("[BOOT] Collar ready. Streaming telemetry."));
  Serial.println();
}

/* ============================================================================
 * MAIN LOOP
 * All scheduling is millis() based; nothing here blocks except the bounded
 * ACK window inside handleTelemetryCycle().
 * ========================================================================== */
void loop() {
  serviceGpsStream();      /* continuously drain the NMEA UART */
  serviceGpsSnapshot();    /* latch position once per second   */
  serviceTemperature();    /* non-blocking DS18B20 conversion  */
  handleTelemetryCycle();  /* build + transmit every 5 seconds */
  printPeriodicStatus();   /* serial health summary            */
}

/* ============================================================================
 * INITIALISATION
 * ========================================================================== */

/* Bring up the USB serial console used for debugging. */
void initSerialConsole() {
  Serial.begin(SERIAL_BAUD);
  uint32_t start = millis();
  while (!Serial && (millis() - start) < 2000) {
    ;  /* wait briefly for the port on native-USB boards */
  }
}

/* Print an identification banner with the compiled configuration. */
void printBanner() {
  Serial.println();
  Serial.println(F("============================================================"));
  Serial.println(F("   LIVESTOCK MONITORING SYSTEM - COW COLLAR (TRANSMITTER)"));
  Serial.println(F("============================================================"));
  Serial.print(F("Animal ID        : ")); Serial.println(ANIMAL_ID);
  Serial.print(F("LoRa frequency   : ")); Serial.print(LORA_FREQUENCY / 1E6); Serial.println(F(" MHz"));
  Serial.print(F("Spreading factor : SF")); Serial.println(LORA_SPREADING);
  Serial.print(F("Packet interval  : ")); Serial.print(PACKET_INTERVAL); Serial.println(F(" ms"));
  Serial.print(F("ACK timeout      : ")); Serial.print(ACK_TIMEOUT_MS); Serial.println(F(" ms"));
  Serial.print(F("Max retries      : ")); Serial.println(MAX_TX_RETRIES);
  Serial.println(F("------------------------------------------------------------"));
}

/* Configure UART2 for the NEO-6M GPS receiver. */
void initGpsReceiver() {
  Serial2.begin(GPS_BAUD, SERIAL_8N1, GPS_RX_PIN, GPS_TX_PIN);
  Serial.print(F("[GPS ] UART2 @ "));
  Serial.print(GPS_BAUD);
  Serial.print(F(" baud, RX=GPIO"));
  Serial.print(GPS_RX_PIN);
  Serial.print(F(" TX=GPIO"));
  Serial.println(GPS_TX_PIN);
}

/* Start the DS18B20 bus and detect whether a probe is attached. */
void initTemperatureSensor() {
  dallas.begin();
  dallas.setResolution(12);
  /* Asynchronous conversions: requestTemperatures() returns immediately. */
  dallas.setWaitForConversion(false);

  uint8_t deviceCount = dallas.getDeviceCount();
  dallasSensorPresent = (deviceCount > 0);

  Serial.print(F("[TEMP] DS18B20 on GPIO"));
  Serial.print(DS18B20_PIN);
  Serial.print(F(" - devices found: "));
  Serial.println(deviceCount);

  if (!dallasSensorPresent) {
    Serial.println(F("[TEMP] WARNING: no probe detected. Check the 4.7k pull-up."));
  }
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
      delay(1000);  /* fatal: a collar without a radio has nothing to do */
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

/* ============================================================================
 * SENSOR SERVICING
 * ========================================================================== */

/* Feed every available NMEA character into the parser. Must run often. */
void serviceGpsStream() {
  while (Serial2.available() > 0) {
    gps.encode(Serial2.read());
  }
}

/*
 * Once per second, copy the parser state into the snapshot. A fix is only
 * accepted when it is flagged valid, recent, backed by enough satellites and
 * not sitting at the null island (0,0) that some modules emit before lock.
 */
void serviceGpsSnapshot() {
  if (millis() - lastGpsSampleMs < GPS_SAMPLE_INTERVAL) {
    return;
  }
  lastGpsSampleMs = millis();

  bool valid = gps.location.isValid() &&
               gps.location.age() < GPS_FIX_MAX_AGE_MS &&
               gps.satellites.isValid() &&
               gps.satellites.value() >= GPS_MIN_SATELLITES;

  if (valid) {
    double lat = gps.location.lat();
    double lon = gps.location.lng();

    /* Reject the exact-zero coordinate reported before a real fix. */
    if (lat == 0.0 && lon == 0.0) {
      valid = false;
    } else {
      sensors.latitude  = lat;
      sensors.longitude = lon;
    }
  }

  sensors.gpsValid   = valid;
  sensors.satellites = gps.satellites.isValid() ? (uint8_t)gps.satellites.value() : 0;
}

/*
 * Drive the DS18B20 as a two-state machine so the 750 ms conversion never
 * blocks the loop: request a conversion, come back once it has had time to
 * finish, then read the result and validate it.
 */
void serviceTemperature() {
  uint32_t now = millis();

  if (tempState == TEMP_STATE_IDLE) {
    if (now - lastTempSampleMs < TEMP_SAMPLE_INTERVAL) {
      return;
    }
    lastTempSampleMs    = now;
    tempConversionStart = now;
    dallas.requestTemperatures();
    tempState = TEMP_STATE_CONVERTING;
    return;
  }

  /* TEMP_STATE_CONVERTING: wait out the conversion time, then read. */
  if (now - tempConversionStart < DS18B20_CONVERSION_MS) {
    return;
  }

  float celsius = dallas.getTempCByIndex(0);
  tempState = TEMP_STATE_IDLE;

  /*
   * A disconnected probe returns DEVICE_DISCONNECTED_C (-127). The power-on
   * scratchpad value is +85. Both are reported as a sensor fault rather than
   * being passed off as a body temperature.
   */
  if (celsius == DEVICE_DISCONNECTED_C ||
      celsius < TEMP_MIN_PLAUSIBLE ||
      celsius > TEMP_MAX_PLAUSIBLE) {
    if (sensors.tempValid) {
      Serial.print(F("[TEMP] FAULT: implausible reading "));
      Serial.print(celsius, 2);
      Serial.println(F(" C - probe disconnected or wiring fault."));
    }
    sensors.tempValid = false;
    return;
  }

  sensors.temperatureC = celsius;
  sensors.tempValid    = true;
}

/*
 * Return the pack voltage. Without a divider fitted this reports a fixed
 * placeholder so downstream JSON parsing and the dashboard field stay stable.
 */
float readBatteryVoltage() {
#if ENABLE_BATTERY_MONITOR
  /* Average a few conversions to suppress ADC noise. */
  const int samples = 8;
  uint32_t accumulator = 0;
  for (int i = 0; i < samples; i++) {
    accumulator += analogRead(BATTERY_ADC_PIN);
  }
  float counts = (float)accumulator / (float)samples;
  return (counts / (float)BATTERY_ADC_MAX) * BATTERY_ADC_REF_V * BATTERY_DIVIDER;
#else
  return BATTERY_PLACEHOLDER;
#endif
}

/* ============================================================================
 * TELEMETRY
 * ========================================================================== */

/*
 * Serialise the current snapshot into the JSON payload sent over the air.
 * Field names are kept short because the LoRa payload budget is 255 bytes.
 */
void buildTelemetryPacket(char *buffer, size_t bufferSize) {
  JSON_DOC(doc, 256);

  doc["id"]      = ANIMAL_ID;
  doc["lat"]     = sensors.latitude;
  doc["lon"]     = sensors.longitude;
  doc["temp"]    = sensors.temperatureC;
  doc["battery"] = sensors.batteryVolts;
  doc["counter"] = packetCounter;
  doc["time"]    = millis();
  doc["gps"]     = sensors.gpsValid ? 1 : 0;
  doc["sats"]    = sensors.satellites;
  doc["tok"]     = sensors.tempValid ? 1 : 0;

  serializeJson(doc, buffer, bufferSize);
}

/*
 * Transmit one payload and wait for its acknowledgement, retrying on silence.
 * Returns true as soon as a matching ACK arrives.
 */
bool transmitWithAcknowledgement(const char *payload, uint32_t expectedCounter) {
  for (uint8_t attempt = 0; attempt <= MAX_TX_RETRIES; attempt++) {

    if (attempt > 0) {
      stats.retriesUsed++;
      Serial.print(F("[TX  ] Retry "));
      Serial.print(attempt);
      Serial.print(F(" of "));
      Serial.print(MAX_TX_RETRIES);
      Serial.print(F(" for packet #"));
      Serial.println(expectedCounter);
    }

    LoRa.beginPacket();
    LoRa.print(payload);
    int sent = LoRa.endPacket();   /* blocks only for the airtime itself */

    if (sent != 1) {
      Serial.println(F("[TX  ] ERROR: endPacket() reported a failure."));
      continue;
    }

    Serial.print(F("[TX  ] Sent "));
    Serial.print(strlen(payload));
    Serial.print(F(" bytes: "));
    Serial.println(payload);

    if (awaitAcknowledgement(expectedCounter)) {
      return true;
    }

    Serial.print(F("[ACK ] Timeout after "));
    Serial.print(ACK_TIMEOUT_MS);
    Serial.println(F(" ms - no acknowledgement."));
  }

  return false;
}

/*
 * Listen for an ACK matching this animal and packet counter until the window
 * expires. GPS characters keep being consumed so the fix does not go stale.
 */
bool awaitAcknowledgement(uint32_t expectedCounter) {
  uint32_t windowStart = millis();
  char     rxBuffer[128];

  while (millis() - windowStart < ACK_TIMEOUT_MS) {
    serviceGpsStream();   /* never drop NMEA while waiting */

    int packetSize = LoRa.parsePacket();
    if (packetSize <= 0) {
      continue;
    }

    size_t index = 0;
    while (LoRa.available() && index < sizeof(rxBuffer) - 1) {
      rxBuffer[index++] = (char)LoRa.read();
    }
    rxBuffer[index] = '\0';

    JSON_DOC(doc, 192);
    DeserializationError error = deserializeJson(doc, rxBuffer);
    if (error) {
      Serial.print(F("[ACK ] Ignored unparseable frame: "));
      Serial.println(rxBuffer);
      continue;
    }

    const char *ackId  = doc["id"] | "";
    uint32_t    ackNum = doc["ack"] | 0xFFFFFFFFUL;

    if (strcmp(ackId, ANIMAL_ID) != 0) {
      continue;  /* acknowledgement for a different collar */
    }
    if (ackNum != expectedCounter) {
      continue;  /* stale acknowledgement from an earlier packet */
    }

    Serial.print(F("[ACK ] Received for packet #"));
    Serial.print(expectedCounter);
    Serial.print(F("  (base RSSI "));
    Serial.print(LoRa.packetRssi());
    Serial.print(F(" dBm, SNR "));
    Serial.print(LoRa.packetSnr(), 2);
    Serial.println(F(" dB)"));
    return true;
  }

  return false;
}

/* Build and send a packet every PACKET_INTERVAL milliseconds. */
void handleTelemetryCycle() {
  if (millis() - lastPacketMs < PACKET_INTERVAL) {
    return;
  }
  lastPacketMs = millis();

  /* Refresh the battery reading immediately before transmitting. */
  sensors.batteryVolts = readBatteryVoltage();

  packetCounter++;
  stats.packetsBuilt++;

  char payload[256];
  buildTelemetryPacket(payload, sizeof(payload));

  Serial.println(F("------------------------------------------------------------"));
  Serial.print(F("[PKT ] Building packet #"));
  Serial.println(packetCounter);

  if (!sensors.gpsValid) {
    Serial.println(F("[PKT ] NOTE: GPS fix invalid - last known position sent."));
  }
  if (!sensors.tempValid) {
    Serial.println(F("[PKT ] NOTE: temperature invalid - flagged as a fault."));
  }

  if (transmitWithAcknowledgement(payload, packetCounter)) {
    stats.packetsAcknowledged++;
  } else {
    stats.packetsFailed++;
    Serial.print(F("[PKT ] DELIVERY FAILED for packet #"));
    Serial.print(packetCounter);
    Serial.println(F(" after all retries. Base station may be out of range."));
  }
}

/* Periodically dump collar health to the serial console. */
void printPeriodicStatus() {
  if (millis() - lastStatusPrintMs < STATUS_PRINT_INTERVAL) {
    return;
  }
  lastStatusPrintMs = millis();

  Serial.println(F("---------------- COLLAR STATUS -----------------"));
  Serial.print(F("Animal ID     : ")); Serial.println(ANIMAL_ID);

  Serial.print(F("GPS           : "));
  if (sensors.gpsValid) {
    Serial.print(sensors.latitude, 6);
    Serial.print(F(", "));
    Serial.print(sensors.longitude, 6);
    Serial.print(F("  sats="));
    Serial.println(sensors.satellites);
  } else {
    Serial.print(F("NO FIX  (satellites in view: "));
    Serial.print(sensors.satellites);
    Serial.println(F(")"));
  }

  Serial.print(F("Temperature   : "));
  if (sensors.tempValid) {
    Serial.print(sensors.temperatureC, 2);
    Serial.println(F(" C"));
  } else {
    Serial.println(F("SENSOR FAULT"));
  }

  Serial.print(F("Battery       : "));
  Serial.print(sensors.batteryVolts, 2);
#if ENABLE_BATTERY_MONITOR
  Serial.println(F(" V"));
#else
  Serial.println(F(" V (placeholder)"));
#endif

  Serial.print(F("Packets built : ")); Serial.println(stats.packetsBuilt);
  Serial.print(F("Acknowledged  : ")); Serial.println(stats.packetsAcknowledged);
  Serial.print(F("Failed        : ")); Serial.println(stats.packetsFailed);
  Serial.print(F("Retries used  : ")); Serial.println(stats.retriesUsed);
  Serial.print(F("Uptime        : ")); Serial.print(millis() / 1000); Serial.println(F(" s"));
  Serial.println(F("------------------------------------------------"));
  Serial.println();
}
