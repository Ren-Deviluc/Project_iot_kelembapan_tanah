#include <WiFi.h>
#include <PubSubClient.h>
#include <ArduinoJson.h>
#include <Wire.h>
#include <LiquidCrystal_I2C.h>
#include <Preferences.h>
#include <math.h>

// ===================== KONFIGURASI WIFI & MQTT =====================
const char* WIFI_SSID = "Wokwi-GUEST";
const char* WIFI_PASS = "";
const char* MQTT_HOST = "broker.hivemq.com";
const uint16_t MQTT_PORT = 1883;

const char* TOPIC_TELEMETRY        = "projek_iot_ku/tanah/telemetry";
const char* TOPIC_STATUS           = "projek_iot_ku/tanah/status";
const char* TOPIC_LOG              = "projek_iot_ku/tanah/log";
const char* TOPIC_CMD_PUMP         = "projek_iot_ku/tanah/cmd/pump";
const char* TOPIC_CMD_AUTO         = "projek_iot_ku/tanah/cmd/auto";
const char* TOPIC_CMD_MIN_MOISTURE = "projek_iot_ku/tanah/cmd/min_moisture";
const char* TOPIC_CMD_MAX_MOISTURE = "projek_iot_ku/tanah/cmd/max_moisture";
const char* TOPIC_CMD_MAX_TEMP     = "projek_iot_ku/tanah/cmd/max_temp";

// ===================== PIN DEFINITIONS =====================
const int BTN_PUMP_PIN   = 13; // Tombol fisik toggle pompa manual
const int RELAY_PUMP_PIN = 18; // Relay pompa penyiraman (Active HIGH)
const int LED_BLUE_PIN   = 19; // Indikator pompa menyala
const int I2C_SDA_PIN    = 21;
const int I2C_SCL_PIN    = 22;
const int BUZZER_PIN     = 23;
const int LED_GREEN_PIN  = 25; // Indikator tanah optimal
const int LED_RED_PIN    = 26; // Indikator kering / suhu panas
const int SOIL_ADC_PIN   = 34; // Potentiometer simulasi kelembapan tanah (ADC1 aman WiFi)
const int NTC_ADC_PIN    = 35; // NTC sensor suhu tanah (ADC1 aman WiFi)

// ===================== CONSTANTS =====================
const float NTC_BETA             = 3950.0f;
const int BUZZER_LEDC_CHANNEL    = 4;
const unsigned long DEBOUNCE_MS  = 50;

// ===================== OBJEK PERANGKAT =====================
WiFiClient espClient;
PubSubClient mqtt(espClient);
LiquidCrystal_I2C lcd(0x27, 16, 2);
Preferences prefs;

// ===================== STATE SISTEM =====================
float soilTempC       = 26.0f;
int soilMoisturePct   = 50;
bool pumpOn           = false;
bool autoMode         = true;

int minMoistureThr    = 35;    // < 35% => KERING (pompa otomatis NYALA)
int maxMoistureThr    = 70;    // >= 70% => cukup lembap (pompa otomatis MATI, histeresis)
float maxTempThr      = 35.0f; // >= 35°C => peringatan suhu tanah panas

String soilStatus     = "OPTIMAL"; // "KERING", "OPTIMAL", "TERLALU BASAH"
String tempStatus     = "NORMAL";  // "NORMAL", "PANAS", "DINGIN"
String lastEventText  = "Sistem monitoring tanah aktif";

// Filter rata-rata bergerak non-blocking
const int SAMPLE_COUNT = 5;
int soilSamples[SAMPLE_COUNT] = {0};
int tempSamples[SAMPLE_COUNT] = {0};
int sampleIdx = 0;
bool samplesFilled = false;

// Deferred MQTT publish (hindari mqtt.publish langsung di dalam callback RX)
bool pendingPublish    = false;
String pendingEventMsg = "";

// Debounce tombol pompa fisik
bool lastBtnReading    = HIGH;
bool stableBtnState    = HIGH;
unsigned long lastBtnChange = 0;

// Timer non-blocking
unsigned long lastWifiAttempt   = 0;
unsigned long lastMqttAttempt   = 0;
unsigned long lastSensorRead    = 0;
unsigned long lastTelemetryPub  = 0;
unsigned long lastAlertToggle   = 0;
bool alertBlinkState            = false;
unsigned long beepEndAt         = 0;

// LCD non-blocking
unsigned long lcdNoticeUntil    = 0;
String lcdNoticeLine1           = "";
String lcdNoticeLine2           = "";
String lastLcdRow0              = "";
String lastLcdRow1              = "";

// ===================== HELPER BUZZER (KOMPATIBEL ESP32 CORE v2 & v3) =====================
void buzzerInit(int pin) {
#if defined(ESP_ARDUINO_VERSION_MAJOR) && ESP_ARDUINO_VERSION_MAJOR >= 3
  ledcAttachChannel(pin, 2000, 8, BUZZER_LEDC_CHANNEL);
#else
  ledcSetup(BUZZER_LEDC_CHANNEL, 2000, 8);
  ledcAttachPin(pin, BUZZER_LEDC_CHANNEL);
#endif
}

void buzzerTone(int pin, uint32_t freq) {
#if defined(ESP_ARDUINO_VERSION_MAJOR) && ESP_ARDUINO_VERSION_MAJOR >= 3
  ledcWriteTone(pin, freq);
#else
  ledcWriteTone(BUZZER_LEDC_CHANNEL, freq);
#endif
}

void triggerShortBeep(uint32_t freq, unsigned long durationMs) {
  buzzerTone(BUZZER_PIN, freq);
  beepEndAt = millis() + durationMs;
}

// ===================== SIMPAN / MUAT KONFIGURASI FLASH =====================
void saveConfigToFlash() {
  prefs.begin("tanah_cfg", false);
  prefs.putInt("minMoist", minMoistureThr);
  prefs.putInt("maxMoist", maxMoistureThr);
  prefs.putFloat("maxTemp", maxTempThr);
  prefs.putBool("autoMode", autoMode);
  prefs.end();
}

void loadConfigFromFlash() {
  prefs.begin("tanah_cfg", true);
  minMoistureThr = constrain(prefs.getInt("minMoist", 35), 10, 60);
  maxMoistureThr = constrain(prefs.getInt("maxMoist", 70), 45, 95);
  if (maxMoistureThr <= minMoistureThr + 5) {
    maxMoistureThr = min(95, minMoistureThr + 15);
  }
  maxTempThr = constrain(prefs.getFloat("maxTemp", 35.0f), 25.0f, 55.0f);
  autoMode   = prefs.getBool("autoMode", true);
  prefs.end();
}

// ===================== HELPER LCD NON-BLOCKING =====================
String pad16(const String& text) {
  if (text.length() >= 16) return text.substring(0, 16);
  String out = text;
  while (out.length() < 16) out += ' ';
  return out;
}

void showLcdNotice(const String& line1, const String& line2, unsigned long durationMs = 2200) {
  lcdNoticeLine1 = line1;
  lcdNoticeLine2 = line2;
  lcdNoticeUntil = millis() + durationMs;
}

void updateLcd() {
  String row0, row1;
  unsigned long now = millis();

  if (now < lcdNoticeUntil) {
    row0 = pad16(lcdNoticeLine1);
    row1 = pad16(lcdNoticeLine2);
  } else {
    String netStr = mqtt.connected() ? "M" : "!";
    row0 = pad16("T:" + String(soilTempC, 1) + "C H:" + String(soilMoisturePct) + "% [" + netStr + "]");

    if (tempStatus == "PANAS") {
      row1 = pad16("PANAS! PMP:" + String(pumpOn ? "ON " : "OFF"));
    } else if (soilStatus == "KERING") {
      row1 = pad16("KERING PMP:" + String(pumpOn ? "ON " : "OFF"));
    } else if (soilStatus == "TERLALU BASAH") {
      row1 = pad16("BASAH! PMP:" + String(pumpOn ? "ON " : "OFF"));
    } else {
      row1 = pad16("OPT " + String(autoMode ? "AUT" : "MAN") + " PMP:" + String(pumpOn ? "ON" : "OF"));
    }
  }

  if (row0 != lastLcdRow0) {
    lcd.setCursor(0, 0);
    lcd.print(row0);
    lastLcdRow0 = row0;
  }
  if (row1 != lastLcdRow1) {
    lcd.setCursor(0, 1);
    lcd.print(row1);
    lastLcdRow1 = row1;
  }
}

// ===================== KONTROL POMPA & PUBLISH =====================
void queuePublish(const String& eventMsg = "") {
  pendingPublish = true;
  if (eventMsg.length() > 0) {
    pendingEventMsg = eventMsg;
  }
}

void applyPumpHardware() {
  digitalWrite(RELAY_PUMP_PIN, pumpOn ? HIGH : LOW);
  digitalWrite(LED_BLUE_PIN, pumpOn ? HIGH : LOW);
}

void setPumpManual(bool turnOn, const String& source) {
  autoMode = false;
  pumpOn = turnOn;
  applyPumpHardware();
  saveConfigToFlash();
  triggerShortBeep(pumpOn ? 1900 : 1100, 120);
  showLcdNotice(pumpOn ? "POMPA NYALA" : "POMPA MATI", "Manual: " + source);
  queuePublish(source + ": Pompa " + String(pumpOn ? "DINYALAKAN" : "DIMATIKAN") + " (Mode -> MANUAL)");
}

void publishTelemetry(const String& eventMsg = "") {
  if (eventMsg.length() > 0) {
    lastEventText = eventMsg;
  }
  if (!mqtt.connected()) return;

  StaticJsonDocument<384> doc;
  doc["soilTemp"]     = roundf(soilTempC * 10.0f) / 10.0f;
  doc["soilMoisture"] = soilMoisturePct;
  doc["status"]       = soilStatus;
  doc["tempStatus"]   = tempStatus;
  doc["pump"]         = pumpOn;
  doc["autoMode"]     = autoMode;
  doc["minMoisture"]  = minMoistureThr;
  doc["maxMoisture"]  = maxMoistureThr;
  doc["maxTemp"]      = roundf(maxTempThr * 10.0f) / 10.0f;
  doc["event"]        = lastEventText;

  char payload[384];
  serializeJson(doc, payload, sizeof(payload));
  mqtt.publish(TOPIC_TELEMETRY, payload);
  mqtt.publish(TOPIC_STATUS, (tempStatus == "PANAS" ? "PANAS" : soilStatus).c_str());

  if (eventMsg.length() > 0) {
    mqtt.publish(TOPIC_LOG, eventMsg.c_str());
  }
}

// ===================== EVALUASI KONDISI TANAH & PENYIRAMAN OTOMATIS =====================
void evaluateSoilAndPump() {
  String prevSoil = soilStatus;
  String prevTemp = tempStatus;
  bool prevPump   = pumpOn;
  String eventMsg = "";

  if (soilMoisturePct < minMoistureThr) {
    soilStatus = "KERING";
  } else if (soilMoisturePct > 85) {
    soilStatus = "TERLALU BASAH";
  } else {
    soilStatus = "OPTIMAL";
  }

  if (soilTempC >= maxTempThr) {
    tempStatus = "PANAS";
  } else if (soilTempC <= 15.0f) {
    tempStatus = "DINGIN";
  } else {
    tempStatus = "NORMAL";
  }

  // Logika penyiraman otomatis dengan histeresis (nyala < minMoisture, mati >= maxMoisture)
  if (autoMode) {
    if (!pumpOn && soilMoisturePct < minMoistureThr) {
      pumpOn = true;
      applyPumpHardware();
      triggerShortBeep(2000, 160);
      eventMsg = "OTOMATIS: Tanah kering (" + String(soilMoisturePct) + "% < " + String(minMoistureThr) + "%) -> Pompa NYALA";
    } else if (pumpOn && soilMoisturePct >= maxMoistureThr) {
      pumpOn = false;
      applyPumpHardware();
      triggerShortBeep(1300, 140);
      eventMsg = "OTOMATIS: Kelembapan tercapai (" + String(soilMoisturePct) + "% >= " + String(maxMoistureThr) + "%) -> Pompa MATI";
    }
  }

  if (eventMsg.length() == 0) {
    if (tempStatus == "PANAS" && prevTemp != "PANAS") {
      eventMsg = "PERINGATAN: Suhu tanah terlalu panas (" + String(soilTempC, 1) + " C >= " + String(maxTempThr, 0) + " C)!";
    } else if (soilStatus != prevSoil) {
      eventMsg = "Status tanah berubah: " + soilStatus + " (" + String(soilMoisturePct) + "%, " + String(soilTempC, 1) + " C)";
    } else if (tempStatus != prevTemp) {
      eventMsg = "Suhu tanah kembali " + tempStatus + " (" + String(soilTempC, 1) + " C)";
    }
  }

  if (eventMsg.length() > 0 || pumpOn != prevPump) {
    Serial.println("[TANAH] " + eventMsg);
    queuePublish(eventMsg);
  }
}

// ===================== MQTT CALLBACK =====================
void onMqttMessage(char* topic, byte* payload, unsigned int length) {
  String t(topic);
  String msg;
  msg.reserve(length);
  for (unsigned int i = 0; i < length; i++) {
    msg += (char)payload[i];
  }
  msg.trim();

  Serial.print("[MQTT RX] ");
  Serial.print(t);
  Serial.print(" => ");
  Serial.println(msg);

  if (t == TOPIC_CMD_PUMP) {
    String upper = msg;
    upper.toUpperCase();
    if (upper == "ON" || upper == "1" || upper == "TRUE") {
      setPumpManual(true, "Dashboard");
    } else if (upper == "OFF" || upper == "0" || upper == "FALSE") {
      setPumpManual(false, "Dashboard");
    }
  } else if (t == TOPIC_CMD_AUTO) {
    String upper = msg;
    upper.toUpperCase();
    autoMode = (upper == "AUTO" || upper == "TRUE" || upper == "1" || upper == "ON");
    saveConfigToFlash();
    triggerShortBeep(autoMode ? 1800 : 1000, 100);
    showLcdNotice(autoMode ? "MODE: OTOMATIS" : "MODE: MANUAL", "Dari Dashboard");
    if (autoMode) {
      evaluateSoilAndPump();
    }
    queuePublish("Dashboard: Mode diubah ke " + String(autoMode ? "OTOMATIS" : "MANUAL"));
  } else if (t == TOPIC_CMD_MIN_MOISTURE) {
    int val = msg.toInt();
    if (val >= 10 && val <= 60) {
      minMoistureThr = val;
      if (maxMoistureThr <= minMoistureThr + 5) {
        maxMoistureThr = min(95, minMoistureThr + 15);
      }
      saveConfigToFlash();
      evaluateSoilAndPump();
      showLcdNotice("BATAS KERING", "Min: " + String(minMoistureThr) + "%");
      queuePublish("Dashboard: Batas kering diubah ke " + String(minMoistureThr) + "% (Stop: " + String(maxMoistureThr) + "%)");
    }
  } else if (t == TOPIC_CMD_MAX_MOISTURE) {
    int val = msg.toInt();
    if (val >= 45 && val <= 95 && val > minMoistureThr + 5) {
      maxMoistureThr = val;
      saveConfigToFlash();
      evaluateSoilAndPump();
      showLcdNotice("BATAS STOP SIRAM", "Max: " + String(maxMoistureThr) + "%");
      queuePublish("Dashboard: Batas stop siram diubah ke " + String(maxMoistureThr) + "%");
    }
  } else if (t == TOPIC_CMD_MAX_TEMP) {
    float val = msg.toFloat();
    if (val >= 25.0f && val <= 55.0f) {
      maxTempThr = val;
      saveConfigToFlash();
      evaluateSoilAndPump();
      showLcdNotice("BATAS SUHU PANAS", "Max: " + String(maxTempThr, 0) + " C");
      queuePublish("Dashboard: Batas suhu panas diubah ke " + String(maxTempThr, 0) + " C");
    }
  }
}

// ===================== KONEKSI WIFI & MQTT NON-BLOCKING =====================
void maintainConnections() {
  unsigned long now = millis();

  if (WiFi.status() != WL_CONNECTED) {
    if (now - lastWifiAttempt >= 5000) {
      lastWifiAttempt = now;
      Serial.println("[WiFi] Menghubungkan ke Wokwi-GUEST...");
      WiFi.begin(WIFI_SSID, WIFI_PASS, 6);
    }
    return;
  }

  if (!mqtt.connected()) {
    if (now - lastMqttAttempt >= 3000) {
      lastMqttAttempt = now;
      String clientId = "esp32-tanah-" + String((uint32_t)ESP.getEfuseMac(), HEX) + "-" + String(random(1000, 9999));
      Serial.print("[MQTT] Menghubungkan sebagai ");
      Serial.println(clientId);

      if (mqtt.connect(clientId.c_str())) {
        Serial.println("[MQTT] Terhubung ke HiveMQ!");
        mqtt.subscribe(TOPIC_CMD_PUMP);
        mqtt.subscribe(TOPIC_CMD_AUTO);
        mqtt.subscribe(TOPIC_CMD_MIN_MOISTURE);
        mqtt.subscribe(TOPIC_CMD_MAX_MOISTURE);
        mqtt.subscribe(TOPIC_CMD_MAX_TEMP);
        queuePublish("ESP32 Pengukur Suhu & Kelembapan Tanah terhubung ke MQTT");
      } else {
        Serial.print("[MQTT] Gagal, rc=");
        Serial.println(mqtt.state());
      }
    }
  } else {
    mqtt.loop();
  }
}

// ===================== PEMBACAAN SENSOR NON-BLOCKING =====================
void readSensors() {
  unsigned long now = millis();
  if (now - lastSensorRead < 300) return;
  lastSensorRead = now;

  int rawSoil = analogRead(SOIL_ADC_PIN);
  int rawTemp = analogRead(NTC_ADC_PIN);

  soilSamples[sampleIdx] = rawSoil;
  tempSamples[sampleIdx] = rawTemp;
  sampleIdx = (sampleIdx + 1) % SAMPLE_COUNT;
  if (sampleIdx == 0) samplesFilled = true;

  int count = samplesFilled ? SAMPLE_COUNT : sampleIdx;
  long sumSoil = 0, sumTemp = 0;
  for (int i = 0; i < count; i++) {
    sumSoil += soilSamples[i];
    sumTemp += tempSamples[i];
  }

  int avgSoil = (count > 0) ? (int)(sumSoil / count) : rawSoil;
  int avgTemp = (count > 0) ? (int)(sumTemp / count) : rawTemp;

  // Map potentiometer 0..4095 => 0..100% kelembapan tanah
  soilMoisturePct = constrain((int)lroundf((avgSoil / 4095.0f) * 100.0f), 0, 100);

  // Persamaan Beta untuk wokwi-ntc-temperature-sensor pada ADC 12-bit (0..4095)
  int safeNtc = constrain(avgTemp, 10, 4085);
  float ratio = (4095.0f / (float)safeNtc) - 1.0f;
  soilTempC = (1.0f / (logf(1.0f / ratio) / NTC_BETA + 1.0f / 298.15f)) - 273.15f;

  evaluateSoilAndPump();
}

// ===================== TOMBOL POMPA MANUAL NON-BLOCKING =====================
void handleButton() {
  unsigned long now = millis();
  bool reading = digitalRead(BTN_PUMP_PIN);
  if (reading != lastBtnReading) {
    lastBtnChange = now;
    lastBtnReading = reading;
  }
  if ((now - lastBtnChange) >= DEBOUNCE_MS && reading != stableBtnState) {
    stableBtnState = reading;
    if (stableBtnState == LOW) {
      setPumpManual(!pumpOn, "Tombol Fisik");
    }
  }
}

// ===================== UPDATE LED & BUZZER NON-BLOCKING =====================
void updateIndicators() {
  unsigned long now = millis();
  bool isHot   = (tempStatus == "PANAS");
  bool isDry   = (soilStatus == "KERING");

  if (isHot) {
    digitalWrite(LED_GREEN_PIN, LOW);
    if (now - lastAlertToggle >= 300) {
      lastAlertToggle = now;
      alertBlinkState = !alertBlinkState;
      digitalWrite(LED_RED_PIN, alertBlinkState ? HIGH : LOW);
      buzzerTone(BUZZER_PIN, alertBlinkState ? 1800 : 0);
    }
  } else if (isDry) {
    digitalWrite(LED_GREEN_PIN, LOW);
    if (now - lastAlertToggle >= 600) {
      lastAlertToggle = now;
      alertBlinkState = !alertBlinkState;
      digitalWrite(LED_RED_PIN, alertBlinkState ? HIGH : LOW);
    }
    if (beepEndAt > 0 && now >= beepEndAt) {
      buzzerTone(BUZZER_PIN, 0);
      beepEndAt = 0;
    } else if (beepEndAt == 0) {
      buzzerTone(BUZZER_PIN, 0);
    }
  } else {
    digitalWrite(LED_GREEN_PIN, HIGH);
    digitalWrite(LED_RED_PIN, LOW);
    if (beepEndAt > 0 && now >= beepEndAt) {
      buzzerTone(BUZZER_PIN, 0);
      beepEndAt = 0;
    } else if (beepEndAt == 0) {
      buzzerTone(BUZZER_PIN, 0);
    }
  }
}

// ===================== SETUP & LOOP =====================
void setup() {
  Serial.begin(115200);
  randomSeed(micros());

  loadConfigFromFlash();

  pinMode(BTN_PUMP_PIN, INPUT_PULLUP);
  pinMode(RELAY_PUMP_PIN, OUTPUT);
  pinMode(LED_BLUE_PIN, OUTPUT);
  pinMode(LED_GREEN_PIN, OUTPUT);
  pinMode(LED_RED_PIN, OUTPUT);
  applyPumpHardware();
  digitalWrite(LED_GREEN_PIN, HIGH);
  digitalWrite(LED_RED_PIN, LOW);

  analogReadResolution(12);
  analogSetPinAttenuation(SOIL_ADC_PIN, ADC_11db);
  analogSetPinAttenuation(NTC_ADC_PIN, ADC_11db);

  buzzerInit(BUZZER_PIN);

  Wire.begin(I2C_SDA_PIN, I2C_SCL_PIN);
  lcd.init();
  lcd.backlight();
  showLcdNotice("MONITOR TANAH", "Menghubungkan...", 2000);

  WiFi.mode(WIFI_STA);
  WiFi.begin(WIFI_SSID, WIFI_PASS, 6);
  lastWifiAttempt = millis();

  mqtt.setServer(MQTT_HOST, MQTT_PORT);
  mqtt.setBufferSize(512);
  mqtt.setCallback(onMqttMessage);
}

void loop() {
  maintainConnections();
  handleButton();
  readSensors();
  updateIndicators();
  updateLcd();

  unsigned long now = millis();
  if (mqtt.connected()) {
    if (pendingPublish) {
      String ev = pendingEventMsg;
      pendingPublish = false;
      pendingEventMsg = "";
      lastTelemetryPub = now;
      publishTelemetry(ev);
    } else if (now - lastTelemetryPub >= 1500) {
      lastTelemetryPub = now;
      publishTelemetry();
    }
  }
}
