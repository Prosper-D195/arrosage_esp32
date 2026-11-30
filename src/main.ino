#include <Arduino.h>

// ==========================================
// 1. BROCHAGE & CONSTANTES DE SÉCURITÉ (V1)
// ==========================================
constexpr uint8_t PIN_SOIL_POT   = 34; // Entrée analogique (potentiomètre Wokwi)
constexpr uint8_t PIN_PUMP       = 25; // Commande pompe (LED ou relais)
constexpr uint8_t PIN_LED_WET    = 26; // Optionnel : LED verte (sol humide)
constexpr uint8_t PIN_LED_DRY    = 27; // Optionnel : LED rouge (sol sec)

constexpr uint16_t ADC_MIN_DRY   = 0;    // Valeur brute à 0 % d'humidité (à calibrer)
constexpr uint16_t ADC_MAX_WET   = 4095; // Valeur brute à 100 % d'humidité (ESP32 12 bits)

constexpr unsigned long READ_INTERVAL_MS      = 2000;  // Lecture toutes les 2 s
constexpr unsigned long MAX_PUMP_DURATION_MS  = 5000;  // Durée max de sécurité (5 s en simulation)
constexpr unsigned long MIN_WATER_INTERVAL_MS = 10000; // Délai minimal entre arrosages

// ==========================================
// 2. PARAMÈTRES MÉTIER (PRÉPARATION V1)
// ==========================================
enum class CropType : uint8_t {
  LETTUCE,
  TOMATO,
  PEPPER,
  ORNAMENTAL
};

enum class SoilType : uint8_t {
  SANDY,
  LOAMY,
  CLAYEY
};

enum class GrowthStage : uint8_t {
  SEEDLING,
  VEGETATIVE,
  FLOWERING,
  FRUITING,
  MATURATION
};

struct SystemState {
  int rawAdc = 0;
  int humidityPercent = 0;
  bool pumpActive = false;
  unsigned long lastReadMs = 0;
  unsigned long pumpStartMs = 0;
  unsigned long lastWaterEndMs = 0;
  CropType crop = CropType::TOMATO;
  SoilType soil = SoilType::LOAMY;
  GrowthStage stage = GrowthStage::VEGETATIVE;
};

SystemState state;

// ==========================================
// 3. FONCTIONS DE LECTURE & SÉCURITÉ
// ==========================================
int readHumidityPercent(int rawValue) {
  if (rawValue < static_cast<int>(ADC_MIN_DRY)) {
    rawValue = ADC_MIN_DRY;
  } else if (rawValue > static_cast<int>(ADC_MAX_WET)) {
    rawValue = ADC_MAX_WET;
  }

  long mapped = map(rawValue, ADC_MIN_DRY, ADC_MAX_WET, 0, 100);
  if (mapped < 0) mapped = 0;
  if (mapped > 100) mapped = 100;
  return static_cast<int>(mapped);
}

void setPumpState(bool active, unsigned long nowMs) {
  if (active && !state.pumpActive) {
    state.pumpActive = true;
    state.pumpStartMs = nowMs;
    digitalWrite(PIN_PUMP, HIGH);
  } else if (!active && state.pumpActive) {
    state.pumpActive = false;
    state.lastWaterEndMs = nowMs;
    digitalWrite(PIN_PUMP, LOW);
  }
}

void enforceSafetyLimits(unsigned long nowMs) {
  if (state.pumpActive && (nowMs - state.pumpStartMs >= MAX_PUMP_DURATION_MS)) {
    Serial.println(F("[SECURITE] Duree maximale de pompe atteinte -> arret automatique."));
    setPumpState(false, nowMs);
  }
}

void printStatusSerial() {
  Serial.print(F("ADC: "));
  Serial.print(state.rawAdc);
  Serial.print(F(" | Humidite: "));
  Serial.print(state.humidityPercent);
  Serial.print(F("% | Pompe: "));
  Serial.println(state.pumpActive ? F("ACTIVE") : F("ARRET"));
}

// ==========================================
// 4. INITIALISATION & BOUCLE NON BLOQUANTE
// ==========================================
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

  Serial.println(F("Systeme d'arrosage intelligent (V1 Wokwi) - Initialisation OK."));
}

void loop() {
  unsigned long nowMs = millis();

  enforceSafetyLimits(nowMs);

  if (nowMs - state.lastReadMs >= READ_INTERVAL_MS) {
    state.lastReadMs = nowMs;
    state.rawAdc = analogRead(PIN_SOIL_POT);
    state.humidityPercent = readHumidityPercent(state.rawAdc);
    printStatusSerial();
  }
}