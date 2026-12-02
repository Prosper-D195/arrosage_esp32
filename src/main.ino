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
  <title>Arrosage Automatique Intelligent — ESP32</title>
  <style>
    :root {
      --bg: #f4f7f5;
      --surface: #ffffff;
      --text: #1b2420;
      --muted: #5c6b64;
      --border: #d9e2dc;
      --primary: #1f6f43;
      --primary-hover: #175734;
      --water: #1b6ca8;
      --water-hover: #145382;
      --stop: #b83227;
      --stop-hover: #93251c;
      --ok: #1f6f43;
      --dry: #b76e00;
      --wet: #1b6ca8;
      --critical: #b83227;
    }

    * {
      box-sizing: border-box;
    }

    body {
      margin: 0;
      font-family: system-ui, -apple-system, BlinkMacSystemFont, "Segoe UI", Roboto, sans-serif;
      background: var(--bg);
      color: var(--text);
      line-height: 1.5;
    }

    .container {
      max-width: 1040px;
      margin: 0 auto;
      padding: 1.5rem 1rem 3rem;
    }

    .header {
      display: flex;
      flex-wrap: wrap;
      justify-content: space-between;
      align-items: flex-start;
      gap: 1rem;
      margin-bottom: 1.25rem;
    }

    .header h1 {
      margin: 0;
      font-size: 1.65rem;
    }

    .subtitle {
      margin: 0.25rem 0 0;
      color: var(--muted);
      font-size: 0.95rem;
    }

    .meta {
      display: flex;
      flex-direction: column;
      align-items: flex-end;
      gap: 0.35rem;
    }

    .badge {
      display: inline-block;
      padding: 0.25rem 0.65rem;
      border-radius: 999px;
      font-size: 0.8rem;
      font-weight: 600;
    }

    .badge-neutral {
      background: #e2e8e4;
      color: var(--text);
    }

    .badge-ok {
      background: #dcf2e5;
      color: var(--ok);
    }

    .badge-error {
      background: #fde3e0;
      color: var(--critical);
    }

    .alert {
      background: #fde3e0;
      border: 1px solid #f5b7b1;
      color: var(--critical);
      padding: 0.85rem 1rem;
      border-radius: 8px;
      margin-bottom: 1.25rem;
    }

    .hidden {
      display: none;
    }

    .grid-metrics {
      display: grid;
      grid-template-columns: repeat(auto-fit, minmax(240px, 1fr));
      gap: 1rem;
      margin-bottom: 1rem;
    }

    .grid-panels {
      display: grid;
      grid-template-columns: repeat(auto-fit, minmax(320px, 1fr));
      gap: 1rem;
    }

    .card {
      background: var(--surface);
      border: 1px solid var(--border);
      border-radius: 12px;
      padding: 1.2rem;
      box-shadow: 0 2px 6px rgba(0, 0, 0, 0.04);
    }

    .card h2 {
      margin: 0 0 0.75rem;
      font-size: 1.1rem;
    }

    .metric-large {
      margin: 0.25rem 0;
      font-size: 2.2rem;
      font-weight: 700;
    }

    .metric-status {
      margin: 0.25rem 0;
      font-size: 1.5rem;
      font-weight: 700;
    }

    .metric-sub {
      margin: 0.4rem 0 0;
      color: var(--muted);
      font-size: 0.9rem;
    }

    .status-ok { color: var(--ok); }
    .status-dry { color: var(--dry); }
    .status-wet { color: var(--wet); }
    .status-critical { color: var(--critical); }

    .pump-on { color: var(--water); }
    .pump-off { color: var(--muted); }

    .form {
      display: flex;
      flex-direction: column;
      gap: 0.9rem;
    }

    .field {
      display: flex;
      flex-direction: column;
      gap: 0.35rem;
    }

    label {
      font-weight: 600;
      font-size: 0.92rem;
    }

    select,
    input[type="number"] {
      padding: 0.6rem 0.7rem;
      border: 1px solid var(--border);
      border-radius: 8px;
      font-size: 0.95rem;
      background: #fff;
      color: var(--text);
    }

    .hint {
      color: var(--muted);
      font-size: 0.82rem;
    }

    .actions {
      display: flex;
      flex-wrap: wrap;
      gap: 0.75rem;
      margin-top: 0.5rem;
    }

    .btn {
      border: none;
      border-radius: 8px;
      padding: 0.7rem 1rem;
      font-size: 0.95rem;
      font-weight: 600;
      color: #fff;
      cursor: pointer;
      transition: background-color 0.15s ease;
    }

    .btn-primary { background: var(--primary); }
    .btn-primary:hover { background: var(--primary-hover); }

    .btn-water { background: var(--water); }
    .btn-water:hover { background: var(--water-hover); }

    .btn-stop { background: var(--stop); }
    .btn-stop:hover { background: var(--stop-hover); }

    .feedback {
      margin: 0.2rem 0 0;
      font-size: 0.88rem;
      min-height: 1.2rem;
      color: var(--muted);
    }

    .summary-box {
      margin-top: 1.25rem;
      padding-top: 1rem;
      border-top: 1px solid var(--border);
    }

    .summary-box h3 {
      margin: 0 0 0.4rem;
      font-size: 1rem;
    }

    @media (max-width: 600px) {
      .meta {
        align-items: flex-start;
      }

      .actions .btn {
        width: 100%;
      }
    }
  </style>
</head>
<body>
  <main class="container">
    <header class="header">
      <div>
        <h1>Arrosage Intelligent ESP32</h1>
        <p class="subtitle">Supervision &amp; logique métier agricole — Simulation Wokwi</p>
      </div>
      <div class="meta">
        <span id="connection-badge" class="badge badge-neutral">Connexion...</span>
        <small id="last-update">Dernière mise à jour : --:--:--</small>
      </div>
    </header>

    <section id="error-banner" class="alert hidden" role="alert">
      <strong>Erreur de communication :</strong>
      <span id="error-message">Impossible de joindre l'API de l'ESP32.</span>
    </section>

    <section class="grid-metrics">
      <article class="card">
        <h2>Humidité du sol</h2>
        <p id="humidity-value" class="metric-large">-- %</p>
        <p class="metric-sub">Brut ADC : <span id="raw-adc">--</span></p>
      </article>

      <article class="card">
        <h2>État du sol</h2>
        <p id="soil-status-value" class="metric-status status-ok">Correct</p>
        <p class="metric-sub">
          Seuil arrosage : <strong id="water-threshold">-- %</strong> |
          Seuil arrêt : <strong id="stop-threshold">-- %</strong>
        </p>
      </article>

      <article class="card">
        <h2>État de la pompe</h2>
        <p id="pump-status-value" class="metric-status pump-off">Arrêtée</p>
        <p class="metric-sub">
          Durée recommandée : <strong id="recommended-duration">-- s</strong>
        </p>
      </article>
    </section>

    <section class="grid-panels">
      <article class="card">
        <h2>Configuration agricole</h2>
        <form id="config-form" class="form">
          <div class="field">
            <label for="crop-select">Culture</label>
            <select id="crop-select" name="crop">
              <option value="lettuce">Laitue</option>
              <option value="tomato" selected>Tomate</option>
              <option value="pepper">Poivron</option>
              <option value="ornamental">Plante ornementale</option>
            </select>
          </div>

          <div class="field">
            <label for="soil-select">Type de sol</label>
            <select id="soil-select" name="soil">
              <option value="sandy">Sableux</option>
              <option value="loamy" selected>Limoneux</option>
              <option value="clayey">Argileux</option>
            </select>
          </div>

          <div class="field">
            <label for="stage-select">Stade de croissance</label>
            <select id="stage-select" name="stage">
              <option value="seedling">Semis</option>
              <option value="vegetative" selected>Croissance végétative</option>
              <option value="flowering">Floraison</option>
              <option value="fruiting">Fructification</option>
              <option value="maturation">Maturation</option>
            </select>
          </div>

          <div class="field">
            <label for="hour-input">Heure simulée (0–23 h)</label>
            <input id="hour-input" name="simulated_hour" type="number" min="0" max="23" value="8" />
            <small class="hint">Créneau 11 h – 16 h déconseillé sauf humidité critique (inférieure à 25 %).</small>
          </div>

          <button type="submit" class="btn btn-primary">Enregistrer la configuration</button>
          <p id="config-feedback" class="feedback" aria-live="polite"></p>
        </form>
      </article>

      <article class="card">
        <h2>Contrôle manuel de la pompe</h2>
        <p class="panel-desc">
          L’arrosage manuel active la pompe pendant la durée maximale de sécurité (5 s en simulation) ou jusqu’à un arrêt manuel immédiat.
        </p>
        <div class="actions">
          <button id="btn-water" type="button" class="btn btn-water">Arroser maintenant</button>
          <button id="btn-stop" type="button" class="btn btn-stop">Arrêter la pompe</button>
        </div>
        <div class="summary-box">
          <h3>Recommandation &amp; contexte</h3>
          <p id="recommendation-text">Chargement des recommandations...</p>
        </div>
      </article>
    </section>
  </main>

  <script>
    const POLL_INTERVAL_MS = 2000;

    const SOIL_LABELS = {
      dry: "Sec",
      ok: "Correct",
      wet: "Humide",
      critical: "Critique"
    };

    const els = {
      badge: document.getElementById("connection-badge"),
      lastUpdate: document.getElementById("last-update"),
      errorBanner: document.getElementById("error-banner"),
      errorMessage: document.getElementById("error-message"),
      humidityValue: document.getElementById("humidity-value"),
      rawAdc: document.getElementById("raw-adc"),
      soilStatusValue: document.getElementById("soil-status-value"),
      waterThreshold: document.getElementById("water-threshold"),
      stopThreshold: document.getElementById("stop-threshold"),
      pumpStatusValue: document.getElementById("pump-status-value"),
      recommendedDuration: document.getElementById("recommended-duration"),
      recommendationText: document.getElementById("recommendation-text"),
      configForm: document.getElementById("config-form"),
      cropSelect: document.getElementById("crop-select"),
      soilSelect: document.getElementById("soil-select"),
      stageSelect: document.getElementById("stage-select"),
      hourInput: document.getElementById("hour-input"),
      configFeedback: document.getElementById("config-feedback"),
      btnWater: document.getElementById("btn-water"),
      btnStop: document.getElementById("btn-stop")
    };

    let isUserEditingForm = false;

    [els.cropSelect, els.soilSelect, els.stageSelect, els.hourInput].forEach((input) => {
      input.addEventListener("focus", () => {
        isUserEditingForm = true;
      });
      input.addEventListener("blur", () => {
        setTimeout(() => {
          isUserEditingForm = false;
        }, 300);
      });
    });

    function formatNow() {
      const now = new Date();
      return now.toLocaleString("fr-FR", {
        day: "2-digit",
        month: "2-digit",
        year: "numeric",
        hour: "2-digit",
        minute: "2-digit",
        second: "2-digit"
      });
    }

    function setConnectionState(connected, detail = "") {
      if (connected) {
        els.badge.textContent = "Connecté";
        els.badge.className = "badge badge-ok";
        els.errorBanner.classList.add("hidden");
        els.lastUpdate.textContent = `Dernière mise à jour : ${formatNow()}`;
      } else {
        els.badge.textContent = "Déconnecté";
        els.badge.className = "badge badge-error";
        els.errorMessage.textContent =
          detail || "Impossible de communiquer avec l'ESP32. Vérifiez la simulation Wokwi et la passerelle réseau.";
        els.errorBanner.classList.remove("hidden");
      }
    }

    function buildRecommendation(data) {
      if (data.pump_active && data.manual_mode) {
        return "Arrosage manuel en cours (durée maximale de sécurité : 5 s en simulation).";
      }
      if (data.pump_active) {
        return `Arrosage automatique en cours (${data.recommended_duration_sec} s recommandées).`;
      }
      if (data.soil_status === "critical") {
        return `Humidité critique (inférieure à 25 %) : arrosage immédiat requis (${data.recommended_duration_sec} s recommandées), même en journée.`;
      }
      if (data.soil_status === "dry" && data.avoided_hour) {
        return `Sol sec (${data.humidity} % inférieur à ${data.water_threshold} %), mais créneau 11 h – 16 h évité pour limiter l'évaporation sauf passage sous 25 %.`;
      }
      if (data.soil_status === "dry") {
        return `Sol sec (${data.humidity} % inférieur à ${data.water_threshold} %) : arrosage automatique recommandé pendant ${data.recommended_duration_sec} s.`;
      }
      if (data.soil_status === "wet") {
        return `Humidité satisfaisante (${data.humidity} % supérieur ou égal à ${data.stop_threshold} %) : aucun arrosage requis.`;
      }
      return `Humidité dans la plage correcte (${data.water_threshold} % – ${data.stop_threshold} %) : état de la pompe maintenu par hystérésis.`;
    }

    function renderStatus(data) {
      els.humidityValue.textContent = `${data.humidity} %`;
      els.rawAdc.textContent = data.raw_adc ?? "--";

      const statusKey = ["dry", "ok", "wet", "critical"].includes(data.soil_status)
        ? data.soil_status
        : "ok";
      els.soilStatusValue.textContent = SOIL_LABELS[statusKey];
      els.soilStatusValue.className = `metric-status status-${statusKey}`;

      els.waterThreshold.textContent = `${data.water_threshold} %`;
      els.stopThreshold.textContent = `${data.stop_threshold} %`;
      els.recommendedDuration.textContent = `${data.recommended_duration_sec} s`;

      if (data.pump_active) {
        els.pumpStatusValue.textContent = data.manual_mode ? "Active (Manuel)" : "Active (Auto)";
        els.pumpStatusValue.className = "metric-status pump-on";
      } else {
        els.pumpStatusValue.textContent = "Arrêtée";
        els.pumpStatusValue.className = "metric-status pump-off";
      }

      if (!isUserEditingForm) {
        if (data.crop) els.cropSelect.value = data.crop;
        if (data.soil) els.soilSelect.value = data.soil;
        if (data.stage) els.stageSelect.value = data.stage;
        if (typeof data.simulated_hour === "number") els.hourInput.value = data.simulated_hour;
      }

      els.recommendationText.textContent = buildRecommendation(data);
      setConnectionState(true);
    }

    async function fetchStatus() {
      try {
        const response = await fetch("/api/status", { cache: "no-store" });
        if (!response.ok) {
          throw new Error(`Code HTTP ${response.status}`);
        }
        const data = await response.json();
        renderStatus(data);
      } catch (err) {
        setConnectionState(false, `Échec de lecture de /api/status (${err.message}).`);
      }
    }

    els.configForm.addEventListener("submit", async (event) => {
      event.preventDefault();
      const payload = {
        crop: els.cropSelect.value,
        soil: els.soilSelect.value,
        stage: els.stageSelect.value,
        simulated_hour: Number.parseInt(els.hourInput.value, 10)
      };

      try {
        const response = await fetch("/api/config", {
          method: "POST",
          headers: { "Content-Type": "application/json" },
          body: JSON.stringify(payload)
        });
        if (!response.ok) {
          throw new Error(`Code HTTP ${response.status}`);
        }
        const data = await response.json();
        renderStatus(data);
        els.configFeedback.textContent = "Configuration enregistrée.";
      } catch (err) {
        els.configFeedback.textContent = "Erreur lors de l'envoi de la configuration.";
        setConnectionState(false, `Échec de mise à jour sur /api/config (${err.message}).`);
      }
    });

    els.btnWater.addEventListener("click", async () => {
      try {
        const response = await fetch("/water", { method: "POST" });
        if (!response.ok) {
          throw new Error(`Code HTTP ${response.status}`);
        }
        const data = await response.json();
        renderStatus(data);
      } catch (err) {
        setConnectionState(false, `Échec de la commande /water (${err.message}).`);
      }
    });

    els.btnStop.addEventListener("click", async () => {
      try {
        const response = await fetch("/stop", { method: "POST" });
        if (!response.ok) {
          throw new Error(`Code HTTP ${response.status}`);
        }
        const data = await response.json();
        renderStatus(data);
      } catch (err) {
        setConnectionState(false, `Échec de la commande /stop (${err.message}).`);
      }
    });

    fetchStatus();
    setInterval(fetchStatus, POLL_INTERVAL_MS);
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