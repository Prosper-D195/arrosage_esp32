#include <Arduino.h>
#include <WiFi.h>
#include <WebServer.h>
#include <ArduinoJson.h>

// ==========================================
// 1. BROCHAGE, WIFI & CONSTANTES (V1)
// ==========================================
constexpr char WIFI_SSID[]     = "Wokwi-GUEST";
constexpr char WIFI_PASSWORD[] = "";
constexpr uint16_t HTTP_PORT  = 80;

constexpr uint8_t PIN_SOIL_POT = 34;
constexpr uint8_t PIN_PUMP     = 25;
constexpr uint8_t PIN_LED_WET  = 26;
constexpr uint8_t PIN_LED_DRY  = 27;

constexpr uint16_t ADC_MIN_DRY = 0;
constexpr uint16_t ADC_MAX_WET = 4095;

constexpr int CRITICAL_HUMIDITY_PERCENT     = 25;
constexpr int DEFAULT_HYSTERESIS_MARGIN     = 10;
constexpr unsigned long READ_INTERVAL_MS      = 2000;
constexpr unsigned long MAX_PUMP_DURATION_MS  = 5000;  // 5 s en simulation
constexpr unsigned long MIN_WATER_INTERVAL_MS = 10000;

// ==========================================
// 2. TYPES MÉTIER & ÉTAT SYSTÈME
// ==========================================
enum class CropType : uint8_t { LETTUCE, TOMATO, PEPPER, ORNAMENTAL };
enum class SoilType : uint8_t { SANDY, LOAMY, CLAYEY };
enum class GrowthStage : uint8_t { SEEDLING, VEGETATIVE, FLOWERING, FRUITING, MATURATION };
enum class SoilStatus : uint8_t { DRY, OK, WET, CRITICAL };

struct CropProfile {
  const char* id;
  int baseThreshold;
  int targetHumidity;
};

constexpr CropProfile CROP_PROFILES[] = {
  { "lettuce",    45, 70 },
  { "tomato",     40, 65 },
  { "pepper",     40, 65 },
  { "ornamental", 35, 60 }
};

struct SystemState {
  int rawAdc = 0;
  int humidityPercent = 0;
  int waterThreshold = 40;
  int stopThreshold = 65;
  int recommendedDurationSec = 3;
  int simulatedHour = 8;

  bool pumpActive = false;
  bool manualMode = false;
  SoilStatus soilStatus = SoilStatus::OK;

  unsigned long lastReadMs = 0;
  unsigned long pumpStartMs = 0;
  unsigned long activePumpDurationMs = 0;
  unsigned long lastWaterEndMs = 0;

  CropType crop = CropType::TOMATO;
  SoilType soil = SoilType::LOAMY;
  GrowthStage stage = GrowthStage::VEGETATIVE;
};

SystemState state;
WebServer server(HTTP_PORT);
String serialBuffer;

// ==========================================
// 3. CONVERSIONS & LOGIQUE MÉTIER (SECTIONS 10-13)
// ==========================================
const CropProfile& getCropProfile(CropType c) {
  return CROP_PROFILES[static_cast<uint8_t>(c)];
}

const char* cropToString(CropType c) {
  return getCropProfile(c).id;
}

const char* soilToString(SoilType s) {
  switch (s) {
    case SoilType::SANDY:  return "sandy";
    case SoilType::LOAMY:  return "loamy";
    case SoilType::CLAYEY: return "clayey";
    default:               return "loamy";
  }
}

const char* stageToString(GrowthStage g) {
  switch (g) {
    case GrowthStage::SEEDLING:   return "seedling";
    case GrowthStage::VEGETATIVE: return "vegetative";
    case GrowthStage::FLOWERING:  return "flowering";
    case GrowthStage::FRUITING:   return "fruiting";
    case GrowthStage::MATURATION: return "maturation";
    default:                      return "vegetative";
  }
}

const char* statusToString(SoilStatus st) {
  switch (st) {
    case SoilStatus::DRY:      return "dry";
    case SoilStatus::OK:       return "ok";
    case SoilStatus::WET:      return "wet";
    case SoilStatus::CRITICAL: return "critical";
    default:                   return "ok";
  }
}

bool parseCrop(const String& val, CropType& out) {
  if (val == "lettuce" || val == "laitue") { out = CropType::LETTUCE; return true; }
  if (val == "tomato" || val == "tomate") { out = CropType::TOMATO; return true; }
  if (val == "pepper" || val == "poivron") { out = CropType::PEPPER; return true; }
  if (val == "ornamental" || val == "plante_ornementale") { out = CropType::ORNAMENTAL; return true; }
  return false;
}

bool parseSoil(const String& val, SoilType& out) {
  if (val == "sandy" || val == "sableux") { out = SoilType::SANDY; return true; }
  if (val == "loamy" || val == "limoneux") { out = SoilType::LOAMY; return true; }
  if (val == "clayey" || val == "argileux") { out = SoilType::CLAYEY; return true; }
  return false;
}

bool parseStage(const String& val, GrowthStage& out) {
  if (val == "seedling" || val == "semis") { out = GrowthStage::SEEDLING; return true; }
  if (val == "vegetative" || val == "croissance_vegetative") { out = GrowthStage::VEGETATIVE; return true; }
  if (val == "flowering" || val == "floraison") { out = GrowthStage::FLOWERING; return true; }
  if (val == "fruiting" || val == "fructification") { out = GrowthStage::FRUITING; return true; }
  if (val == "maturation") { out = GrowthStage::MATURATION; return true; }
  return false;
}

int readHumidityPercent(int rawValue) {
  if (rawValue < static_cast<int>(ADC_MIN_DRY)) rawValue = ADC_MIN_DRY;
  if (rawValue > static_cast<int>(ADC_MAX_WET)) rawValue = ADC_MAX_WET;
  long mapped = map(rawValue, ADC_MIN_DRY, ADC_MAX_WET, 0, 100);
  if (mapped < 0) mapped = 0;
  if (mapped > 100) mapped = 100;
  return static_cast<int>(mapped);
}

int getSoilThresholdAdjust(SoilType s) {
  switch (s) {
    case SoilType::SANDY:  return 5;
    case SoilType::LOAMY:  return 0;
    case SoilType::CLAYEY: return -5;
    default:               return 0;
  }
}

int getStageThresholdAdjust(GrowthStage g) {
  switch (g) {
    case GrowthStage::SEEDLING:   return 5;
    case GrowthStage::VEGETATIVE: return 0;
    case GrowthStage::FLOWERING:  return 3;
    case GrowthStage::FRUITING:   return 5;
    case GrowthStage::MATURATION: return -3;
    default:                      return 0;
  }
}

void computeThresholdsAndDuration() {
  const CropProfile& profile = getCropProfile(state.crop);

  int threshold = profile.baseThreshold +
                  getSoilThresholdAdjust(state.soil) +
                  getStageThresholdAdjust(state.stage);
  if (threshold < 15) threshold = 15;
  if (threshold > 85) threshold = 85;

  int stopThresh = profile.targetHumidity;
  int minStop = threshold + DEFAULT_HYSTERESIS_MARGIN;
  if (stopThresh < minStop) stopThresh = minStop;
  if (stopThresh > 95) stopThresh = 95;

  int baseDurationSec = 3;
  int soilDurationAdjust = 0;
  switch (state.soil) {
    case SoilType::SANDY:  baseDurationSec = 2; soilDurationAdjust = -1; break;
    case SoilType::LOAMY:  baseDurationSec = 3; soilDurationAdjust = 0;  break;
    case SoilType::CLAYEY: baseDurationSec = 4; soilDurationAdjust = 1;  break;
  }

  int deficit = threshold - state.humidityPercent;
  int deficitBonusSec = 0;
  if (deficit >= 20) {
    deficitBonusSec = 2;
  } else if (deficit > 0) {
    deficitBonusSec = 1;
  }

  int maxSec = static_cast<int>(MAX_PUMP_DURATION_MS / 1000UL);
  int durationSec = baseDurationSec + deficitBonusSec + soilDurationAdjust;
  if (durationSec < 1) durationSec = 1;
  if (durationSec > maxSec) durationSec = maxSec;

  state.waterThreshold = threshold;
  state.stopThreshold = stopThresh;
  state.recommendedDurationSec = durationSec;
}

bool isAvoidedHour(int hour) {
  return (hour >= 11 && hour < 16);
}

void setPumpState(bool active, unsigned long durationMs, bool manual, unsigned long nowMs) {
  if (active) {
    state.pumpActive = true;
    state.manualMode = manual;
    state.pumpStartMs = nowMs;
    state.activePumpDurationMs = (durationMs > MAX_PUMP_DURATION_MS) ? MAX_PUMP_DURATION_MS : durationMs;
    digitalWrite(PIN_PUMP, HIGH);
  } else if (state.pumpActive) {
    state.pumpActive = false;
    state.manualMode = false;
    state.activePumpDurationMs = 0;
    state.lastWaterEndMs = nowMs;
    digitalWrite(PIN_PUMP, LOW);
  }
}

void updateIndicatorLeds() {
  bool isDryOrCrit = (state.soilStatus == SoilStatus::DRY || state.soilStatus == SoilStatus::CRITICAL);
  bool isWet = (state.soilStatus == SoilStatus::WET);
  digitalWrite(PIN_LED_DRY, isDryOrCrit ? HIGH : LOW);
  digitalWrite(PIN_LED_WET, isWet ? HIGH : LOW);
}

void evaluateIrrigationLogic(unsigned long nowMs) {
  computeThresholdsAndDuration();

  // Qualification de l'état du sol (Section 13)
  if (state.humidityPercent < CRITICAL_HUMIDITY_PERCENT) {
    state.soilStatus = SoilStatus::CRITICAL;
  } else if (state.humidityPercent >= state.stopThreshold) {
    state.soilStatus = SoilStatus::WET;
  } else if (state.humidityPercent < state.waterThreshold) {
    state.soilStatus = SoilStatus::DRY;
  } else {
    // Entre waterThreshold et stopThreshold : zone correcte / hystérésis
    state.soilStatus = SoilStatus::OK;
  }

  updateIndicatorLeds();

  // Si la pompe est active, vérifier fin de cycle ou seuil d'arrêt (hors arrosage manuel fixe)
  if (state.pumpActive) {
    unsigned long elapsed = nowMs - state.pumpStartMs;
    if (elapsed >= state.activePumpDurationMs || elapsed >= MAX_PUMP_DURATION_MS) {
      setPumpState(false, 0, false, nowMs);
      return;
    }
    if (!state.manualMode && state.humidityPercent >= state.stopThreshold) {
      setPumpState(false, 0, false, nowMs);
      return;
    }
    return;
  }

  // Hystérésis : si sol humide ou dans la plage intermédiaire, conserver l'état précédent (éteint)
  if (state.soilStatus == SoilStatus::WET || state.soilStatus == SoilStatus::OK) {
    return;
  }

  bool minIntervalElapsed = (state.lastWaterEndMs == 0) ||
                            ((nowMs - state.lastWaterEndMs) >= MIN_WATER_INTERVAL_MS);
  if (!minIntervalElapsed) {
    return;
  }

  unsigned long autoDurationMs = static_cast<unsigned long>(state.recommendedDurationSec) * 1000UL;

  // Sol critique (< 25 %) : arrosage immédiat même entre 11 h et 16 h
  if (state.soilStatus == SoilStatus::CRITICAL) {
    setPumpState(true, autoDurationMs, false, nowMs);
    return;
  }

  // Sol sec (< seuil d'arrosage) : respecter la fenêtre horaire non recommandée (11 h - 16 h)
  if (state.soilStatus == SoilStatus::DRY && !isAvoidedHour(state.simulatedHour)) {
    setPumpState(true, autoDurationMs, false, nowMs);
  }
}

// ==========================================
// 4. JSON, ROUTES HTTP & CONSOLE SÉRIE
// ==========================================
String buildStatusJson() {
  JsonDocument doc;
  doc["raw_adc"] = state.rawAdc;
  doc["humidity"] = state.humidityPercent;
  doc["water_threshold"] = state.waterThreshold;
  doc["stop_threshold"] = state.stopThreshold;
  doc["soil_status"] = statusToString(state.soilStatus);
  doc["pump_active"] = state.pumpActive;
  doc["manual_mode"] = state.manualMode;
  doc["recommended_duration_sec"] = state.recommendedDurationSec;
  doc["simulated_hour"] = state.simulatedHour;
  doc["avoided_hour"] = isAvoidedHour(state.simulatedHour);
  doc["crop"] = cropToString(state.crop);
  doc["soil"] = soilToString(state.soil);
  doc["stage"] = stageToString(state.stage);

  String output;
  serializeJson(doc, output);
  return output;
}

bool applyConfigJson(const String& body) {
  JsonDocument doc;
  DeserializationError err = deserializeJson(doc, body);
  if (err) return false;

  CropType nextCrop = state.crop;
  SoilType nextSoil = state.soil;
  GrowthStage nextStage = state.stage;
  int nextHour = state.simulatedHour;

  if (doc["crop"].is<const char*>()) {
    if (!parseCrop(String(doc["crop"].as<const char*>()), nextCrop)) return false;
  }
  if (doc["soil"].is<const char*>()) {
    if (!parseSoil(String(doc["soil"].as<const char*>()), nextSoil)) return false;
  }
  if (doc["stage"].is<const char*>()) {
    if (!parseStage(String(doc["stage"].as<const char*>()), nextStage)) return false;
  }
  if (doc["simulated_hour"].is<int>()) {
    int h = doc["simulated_hour"].as<int>();
    if (h < 0 || h > 23) return false;
    nextHour = h;
  }

  state.crop = nextCrop;
  state.soil = nextSoil;
  state.stage = nextStage;
  state.simulatedHour = nextHour;
  evaluateIrrigationLogic(millis());
  return true;
}

void handleRoot() {
  static const char INDEX_HTML[] PROGMEM = R"rawliteral(
<!DOCTYPE html>
<html lang="fr">
<head>
  <meta charset="UTF-8" />
  <meta name="viewport" content="width=device-width, initial-scale=1.0" />
  <title>Arrosage Intelligent ESP32</title>
</head>
<body>
  <h1>Systeme d'arrosage automatique ESP32 (V1)</h1>
  <pre id="status">Chargement...</pre>
  <script>
    async function refresh() {
      const r = await fetch('/api/status');
      const data = await r.json();
      document.getElementById('status').textContent = JSON.stringify(data, null, 2);
    }
    refresh();
    setInterval(refresh, 2000);
  </script>
</body>
</html>
)rawliteral";
  server.send(200, "text/html; charset=utf-8", INDEX_HTML);
}

void handleGetStatus() {
  server.send(200, "application/json; charset=utf-8", buildStatusJson());
}

void handlePostConfig() {
  if (!server.hasArg("plain") || !applyConfigJson(server.arg("plain"))) {
    server.send(400, "application/json", "{\"error\":\"Invalid configuration\"}");
    return;
  }
  server.send(200, "application/json; charset=utf-8", buildStatusJson());
}

void handleManualWater() {
  setPumpState(true, MAX_PUMP_DURATION_MS, true, millis());
  server.send(200, "application/json; charset=utf-8", buildStatusJson());
}

void handleStopPump() {
  setPumpState(false, 0, false, millis());
  server.send(200, "application/json; charset=utf-8", buildStatusJson());
}

void setupRoutes() {
  server.on("/", HTTP_GET, handleRoot);
  server.on("/api/status", HTTP_GET, handleGetStatus);
  server.on("/api/config", HTTP_POST, handlePostConfig);
  server.on("/water", HTTP_ANY, handleManualWater);
  server.on("/stop", HTTP_ANY, handleStopPump);
  server.onNotFound([]() {
    server.send(404, "application/json", "{\"error\":\"Not found\"}");
  });
}

void handleSerialCommand(const String& rawLine) {
  String cmd = rawLine;
  cmd.trim();
  if (cmd.length() == 0) return;

  String upper = cmd;
  upper.toUpperCase();

  if (upper == "STATUS") {
    Serial.println(buildStatusJson());
  } else if (upper == "WATER") {
    setPumpState(true, MAX_PUMP_DURATION_MS, true, millis());
    Serial.println(buildStatusJson());
  } else if (upper == "STOP") {
    setPumpState(false, 0, false, millis());
    Serial.println(buildStatusJson());
  } else if (upper.startsWith("CONFIG ")) {
    if (applyConfigJson(cmd.substring(7))) {
      Serial.println(buildStatusJson());
    } else {
      Serial.println(F("{\"error\":\"Invalid serial CONFIG JSON\"}"));
    }
  } else {
    Serial.println(F("Commandes: STATUS | WATER | STOP | CONFIG {\"crop\":\"tomato\",\"soil\":\"sandy\",\"stage\":\"fruiting\"}"));
  }
}

void pollSerial() {
  while (Serial.available() > 0) {
    char c = static_cast<char>(Serial.read());
    if (c == '\n') {
      handleSerialCommand(serialBuffer);
      serialBuffer = "";
    } else if (c != '\r') {
      serialBuffer += c;
    }
  }
}

void connectWiFi() {
  WiFi.mode(WIFI_STA);
  WiFi.begin(WIFI_SSID, WIFI_PASSWORD);
  unsigned long startAttempt = millis();
  while (WiFi.status() != WL_CONNECTED && (millis() - startAttempt < 15000UL)) {
    delay(250);
  }
  if (WiFi.status() == WL_CONNECTED) {
    Serial.print(F("Wi-Fi connecte. IP: "));
    Serial.println(WiFi.localIP());
  } else {
    Serial.println(F("Wi-Fi non connecte -> mode secours serie actif."));
  }
}

void setup() {
  Serial.begin(115200);
  analogReadResolution(12);

  pinMode(PIN_SOIL_POT, INPUT);
  pinMode(PIN_PUMP, OUTPUT);
  pinMode(PIN_LED_WET, OUTPUT);
  pinMode(PIN_LED_DRY, OUTPUT);

  digitalWrite(PIN_PUMP, LOW);
  digitalWrite(PIN_LED_WET, LOW);
  digitalWrite(PIN_LED_DRY, LOW);

  connectWiFi();
  setupRoutes();
  server.begin();

  state.rawAdc = analogRead(PIN_SOIL_POT);
  state.humidityPercent = readHumidityPercent(state.rawAdc);
  evaluateIrrigationLogic(millis());
}

void loop() {
  unsigned long nowMs = millis();

  server.handleClient();
  pollSerial();
  evaluateIrrigationLogic(nowMs);

  if (nowMs - state.lastReadMs >= READ_INTERVAL_MS) {
    state.lastReadMs = nowMs;
    state.rawAdc = analogRead(PIN_SOIL_POT);
    state.humidityPercent = readHumidityPercent(state.rawAdc);
    evaluateIrrigationLogic(nowMs);
    Serial.println(buildStatusJson());
  }
}