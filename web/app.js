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
    return `Humidité critique (< 25 %) : arrosage immédiat requis (${data.recommended_duration_sec} s recommandées), même en journée.`;
  }
  if (data.soil_status === "dry" && data.avoided_hour) {
    return `Sol sec (${data.humidity} % < ${data.water_threshold} %), mais créneau 11 h – 16 h évité pour limiter l'évaporation sauf passage sous 25 %.`;
  }
  if (data.soil_status === "dry") {
    return `Sol sec (${data.humidity} % < ${data.water_threshold} %) : arrosage automatique recommandé pendant ${data.recommended_duration_sec} s.`;
  }
  if (data.soil_status === "wet") {
    return `Humidité satisfaisante (${data.humidity} % >= ${data.stop_threshold} %) : aucun arrosage requis.`;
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