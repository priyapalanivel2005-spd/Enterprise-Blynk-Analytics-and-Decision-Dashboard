#include <Arduino.h>
#include <Wire.h>
#include <LiquidCrystal_I2C.h>
#include <ArduinoJson.h>
#include <WiFi.h>
#include <PubSubClient.h>

// ==========================================
// WIFI & MQTT CONFIGURATION (WOKWI SIMULATION)
// ==========================================

const char* WIFI_SSID = "Wokwi-GUEST";
const char* WIFI_PASSWORD = "";
const int WIFI_CHANNEL = 6;

// Primary and secondary brokers support BOTH TCP (1883) for Wokwi/local server
// and Secure WebSockets (WSS) for GitHub Pages HTTPS dashboards.
const char* MQTT_BROKERS[] = {
  "broker.emqx.io",
  "broker.hivemq.com",
  "test.mosquitto.org"
};
const int MQTT_BROKER_COUNT = sizeof(MQTT_BROKERS) / sizeof(MQTT_BROKERS[0]);
const int MQTT_PORT = 1883;
const char* MQTT_TOPIC = "priya-enterprise-bms/esp32-wokwi-01/telemetry";

WiFiClient espClient;
PubSubClient mqttClient(espClient);

int currentBrokerIndex = 0;
bool firstMqttAttemptDone = false;
unsigned long lastWifiAttempt = 0;
unsigned long lastMqttAttempt = 0;
unsigned long lastLcdUpdate = 0;
unsigned long packetSequence = 0;
const unsigned long WIFI_RETRY_INTERVAL = 10000;
const unsigned long MQTT_RETRY_INTERVAL = 3000;
const unsigned long LCD_UPDATE_INTERVAL = 250;

// ==========================================
// LCD CONFIGURATION
// ==========================================

LiquidCrystal_I2C lcd(0x27, 20, 4);

// ==========================================
// ESP32 PIN CONFIGURATION
// ==========================================

#define CELL1 32
#define CELL2 33
#define CELL3 34
#define CELL4 35

#define RED_LED 25
#define GREEN_LED 26

// ==========================================
// BATTERY CONFIGURATION
// ==========================================

const float MIN_VOLTAGE = 2.50;
const float MAX_VOLTAGE = 4.30;

const float LOW_VOLTAGE = 3.00;
const float WARNING_IMBALANCE = 0.20;
const float CRITICAL_IMBALANCE = 0.50;

// ==========================================
// GLOBAL VARIABLES
// ==========================================

float cells[4];

float soc = 0;
float imbalance = 0;

String currentState = "NORMAL";
String previousState = "";

unsigned long lastSend = 0;

const unsigned long SEND_INTERVAL = 1000;

// ==========================================
// READ BATTERY CELL
// ==========================================

float readCell(int pin) {

  int raw = analogRead(pin);

  float voltage = MIN_VOLTAGE +
    ((float)raw / 4095.0) *
    (MAX_VOLTAGE - MIN_VOLTAGE);

  return voltage;
}

// ==========================================
// BATTERY CALCULATIONS
// ==========================================

void calculateBattery() {

  float highest = cells[0];
  float lowest = cells[0];

  float total = 0;

  for (int i = 0; i < 4; i++) {

    total += cells[i];

    if (cells[i] > highest) {
      highest = cells[i];
    }

    if (cells[i] < lowest) {
      lowest = cells[i];
    }
  }

  imbalance = highest - lowest;

  float average = total / 4.0;

  soc = ((average - MIN_VOLTAGE) /
         (MAX_VOLTAGE - MIN_VOLTAGE)) * 100.0;

  soc = constrain(soc, 0, 100);

}

// ==========================================
// STATE MACHINE
// ==========================================

void updateBatteryState() {

  bool lowVoltage = false;

  for (int i = 0; i < 4; i++) {

    if (cells[i] < LOW_VOLTAGE) {
      lowVoltage = true;
    }
  }

  if (lowVoltage ||
      imbalance >= CRITICAL_IMBALANCE) {

    currentState = "CRITICAL";

  }

  else if (imbalance >= WARNING_IMBALANCE ||
           soc < 25) {

    currentState = "WARNING";

  }

  else {

    currentState = "NORMAL";

  }

}

// ==========================================
// LED CONTROL
// ==========================================

void updateLEDs() {

  if (currentState == "NORMAL") {

    digitalWrite(GREEN_LED, HIGH);
    digitalWrite(RED_LED, LOW);

  }

  else {

    digitalWrite(GREEN_LED, LOW);
    digitalWrite(RED_LED, HIGH);

  }

}

// ==========================================
// LCD DISPLAY
// ==========================================

void printLcdRow(uint8_t rowIndex, const char* text) {

  char padded[21];
  int i = 0;

  while (i < 20 && text[i] != '\0') {
    padded[i] = text[i];
    i++;
  }

  while (i < 20) {
    padded[i] = ' ';
    i++;
  }

  padded[20] = '\0';

  lcd.setCursor(0, rowIndex);
  lcd.print(padded);
}

void updateLCD() {

  char line[21];

  snprintf(line, sizeof(line), "C1:%.2f C2:%.2f", cells[0], cells[1]);
  printLcdRow(0, line);

  snprintf(line, sizeof(line), "C3:%.2f C4:%.2f", cells[2], cells[3]);
  printLcdRow(1, line);

  snprintf(line, sizeof(line), "SOC:%5.1f%% IM:%.2f", soc, imbalance);
  printLcdRow(2, line);

  snprintf(line, sizeof(line), "STATE: %s", currentState.c_str());
  printLcdRow(3, line);

}

// ==========================================
// NON-BLOCKING WIFI & MQTT MAINTENANCE
// ==========================================

void maintainConnectivity() {

  unsigned long now = millis();

  if (WiFi.status() != WL_CONNECTED) {
    if (now - lastWifiAttempt >= WIFI_RETRY_INTERVAL) {
      lastWifiAttempt = now;
      WiFi.disconnect(false);
      WiFi.begin(WIFI_SSID, WIFI_PASSWORD, WIFI_CHANNEL);
    }
    return;
  }

  if (!mqttClient.connected()) {
    if (!firstMqttAttemptDone || (now - lastMqttAttempt >= MQTT_RETRY_INTERVAL)) {
      firstMqttAttemptDone = true;
      lastMqttAttempt = now;
      const char* broker = MQTT_BROKERS[currentBrokerIndex];
      mqttClient.setServer(broker, MQTT_PORT);

      String clientId = "esp32-bms-" +
                        String((uint32_t)ESP.getEfuseMac(), HEX) + "-" +
                        String((uint32_t)esp_random(), HEX);

      if (!mqttClient.connect(clientId.c_str())) {
        // Rotate across public MQTT brokers on failure
        currentBrokerIndex = (currentBrokerIndex + 1) % MQTT_BROKER_COUNT;
      }
    }
  } else {
    mqttClient.loop();
  }
}

// ==========================================
// JSON TELEMETRY
// ==========================================

void sendTelemetry() {

#if ARDUINOJSON_VERSION_MAJOR >= 7
  JsonDocument doc;
  JsonArray cellArray = doc["cells"].to<JsonArray>();
#else
  StaticJsonDocument<512> doc;
  JsonArray cellArray = doc.createNestedArray("cells");
#endif

  int weakestCell = 0;

  for (int i = 0; i < 4; i++) {

    cellArray.add(cells[i]);

    if (cells[i] < cells[weakestCell]) {
      weakestCell = i;
    }

  }

  doc["soc"] = soc;
  doc["imbalance"] = imbalance;

  doc["state"] = currentState;

  doc["weakestCell"] = weakestCell + 1;

  doc["fault"] =
    currentState == "CRITICAL" ?
    "CRITICAL_BATTERY_CONDITION" :

    currentState == "WARNING" ?
    "BATTERY_WARNING" :

    "NONE";

  doc["transition"] = (currentState != previousState);

  packetSequence++;
  doc["seq"] = packetSequence;
  doc["timestamp"] = millis();
  doc["wifi"] = (WiFi.status() == WL_CONNECTED);
  doc["mqtt"] = mqttClient.connected();
  doc["broker"] = MQTT_BROKERS[currentBrokerIndex];
  doc["mqttState"] = mqttClient.state();

  char jsonBuffer[512];
  size_t len = serializeJson(doc, jsonBuffer, sizeof(jsonBuffer));

  // Preserve exact Serial JSON output for Python/Serial listeners
  Serial.write((const uint8_t*)jsonBuffer, len);
  Serial.println();

  // Publish live telemetry over MQTT when connected (retain=true so GitHub Pages gets latest value immediately)
  if (mqttClient.connected()) {
    mqttClient.publish(MQTT_TOPIC, (const uint8_t*)jsonBuffer, len, true);
    mqttClient.loop();
  }

  previousState = currentState;

}

// ==========================================
// SETUP
// ==========================================

void setup() {

  Serial.begin(115200);
  randomSeed(esp_random());

  // ADC CONFIGURATION

  analogReadResolution(12);

  // LED CONFIGURATION

  pinMode(RED_LED, OUTPUT);
  pinMode(GREEN_LED, OUTPUT);

  // LCD CONFIGURATION

  Wire.begin(21, 22);

  lcd.init();
  lcd.backlight();

  lcd.clear();

  lcd.setCursor(0, 0);
  lcd.print("ENTERPRISE BMS");

  lcd.setCursor(0, 1);
  lcd.print("Connecting WiFi...");

  // START NON-BLOCKING WIFI + MQTT

  WiFi.mode(WIFI_STA);
  WiFi.setAutoReconnect(true);
  WiFi.begin(WIFI_SSID, WIFI_PASSWORD, WIFI_CHANNEL);
  lastWifiAttempt = millis();

  mqttClient.setBufferSize(1024);
  mqttClient.setKeepAlive(20);
  mqttClient.setSocketTimeout(4);
  mqttClient.setServer(MQTT_BROKERS[currentBrokerIndex], MQTT_PORT);

  delay(1500);

  lcd.clear();

}

// ==========================================
// MAIN LOOP
// ==========================================

void loop() {

  // MAINTAIN WIFI & MQTT WITHOUT BLOCKING BMS LOOP

  maintainConnectivity();

  // READ FOUR BATTERY CELLS

  cells[0] = readCell(CELL1);
  cells[1] = readCell(CELL2);
  cells[2] = readCell(CELL3);
  cells[3] = readCell(CELL4);

  // CALCULATE BATTERY VALUES

  calculateBattery();

  // UPDATE BATTERY STATE

  updateBatteryState();

  // UPDATE LEDs

  updateLEDs();

  // UPDATE LCD (throttled so I2C doesn't starve WiFi/MQTT in Wokwi)

  unsigned long now = millis();
  if (now - lastLcdUpdate >= LCD_UPDATE_INTERVAL || currentState != previousState) {
    lastLcdUpdate = now;
    updateLCD();
  }

  // SEND TELEMETRY EVERY SECOND

  if (now - lastSend >= SEND_INTERVAL) {

    lastSend = now;

    sendTelemetry();

  }

  delay(20);

}
