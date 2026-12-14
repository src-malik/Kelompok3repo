const POLL_MS = 5000;
const reducedMotion = window.matchMedia("(prefers-reduced-motion: reduce)").matches;
const $ = id => document.getElementById(id);

const state = {
  history: [],
  latest: null,
  simulation: false,
  simulationTimer: null,
  busy: false,
  seqTimestamps: new Map(),
  connected: false,
  muted: true,
  audio: null,
  alarmTimer: null,
  chart: null,
  liveLatest: null,
  liveHistory: null
};

const fmt = value => Number.isFinite(Number(value)) ? Number(value).toFixed(1) : "-";
const setText = (element, text) => {
  if (element && element.textContent !== text) element.textContent = text;
};

const timestampMs = value => {
  const n = Number(value);
  if (!Number.isFinite(n) || n <= 0) return Date.now();
  return n < 1e12 ? n * 1000 : n;
};

const resolveTimestampMs = (data, key = "") => {
  const rawTs = Number(data.timestamp ?? data.updated_at);
  if (Number.isFinite(rawTs) && rawTs >= 1e9) return rawTs < 1e12 ? rawTs * 1000 : rawTs;
  const seqKey = data.seq != null ? String(data.seq) : "";
  if (seqKey && state.seqTimestamps.has(seqKey)) return state.seqTimestamps.get(seqKey);
  const ageMs = Number(data.age_ms);
  const computed = Number.isFinite(ageMs) && ageMs >= 0
    ? Date.now() - ageMs
    : (Number.isFinite(Number(key)) && Number(key) >= 1e9 ? timestampMs(key) : Date.now());
  if (seqKey) {
    state.seqTimestamps.set(seqKey, computed);
    if (state.seqTimestamps.size > 50) {
      const oldestKey = state.seqTimestamps.keys().next().value;
      state.seqTimestamps.delete(oldestKey);
    }
  }
  return computed;
};

const dateText = value => new Date(timestampMs(value)).toLocaleString("id-ID", {
  dateStyle: "medium",
  timeStyle: "medium"
});

const toCm = (cmVal, mVal) => {
  const cm = Number(cmVal);
  if (Number.isFinite(cm)) return cm;
  const m = Number(mVal);
  return Number.isFinite(m) ? Math.round(m * 1000) / 10 : NaN;
};

const statusOf = (data, tinggiCm) => {
  const explicit = String(data.status || "").toUpperCase();
  if (["AMAN", "WASPADA", "BAHAYA"].includes(explicit)) return explicit;
  return tinggiCm >= 150 ? "BAHAYA" : tinggiCm >= 100 ? "WASPADA" : "AMAN";
};

const normalize = (data, key = "") => {
  const tinggi_air_cm = toCm(data.tinggi_air_cm, data.tinggi_air_m);
  const jarak_air_cm = toCm(data.jarak_air_cm, data.jarak_air_m);
  return {
    ...data,
    timestamp: resolveTimestampMs(data, key),
    tinggi_air_cm,
    jarak_air_cm,
    rssi: Number(data.rssi),
    snr: Number(data.snr),
    status: statusOf(data, tinggi_air_cm)
  };
};

function setChipState(element, stateName) {
  if (element) element.dataset.state = stateName;
}

function initChart() {
  if (typeof Chart === "undefined") {
    console.error("Chart.js tidak termuat. Grafik tidak dapat ditampilkan.");
    return;
  }
  const canvas = $("water-chart");
  if (!canvas) return;
  const ctx = canvas.getContext("2d");
  const fill = ctx.createLinearGradient(0, 0, 0, 320);
  fill.addColorStop(0, "rgba(169, 197, 215, .18)");
  fill.addColorStop(1, "rgba(169, 197, 215, 0)");

  state.chart = new Chart(ctx, {
    type: "line",
    data: {
      labels: [],
      datasets: [
        {
          label: "Tinggi air (cm)",
          data: [],
          borderColor: "#a9c5d7",
          backgroundColor: fill,
          borderWidth: 2,
          pointRadius: 2.5,
          pointHoverRadius: 4,
          pointBackgroundColor: "#a9c5d7",
          pointBorderColor: "#151f29",
          pointBorderWidth: 2,
          tension: 0.32,
          fill: true
        },
        {
          label: "Waspada (100 cm)",
          data: [],
          borderColor: "#f5c56b",
          borderDash: [5, 5],
          pointRadius: 0,
          borderWidth: 1.5,
          fill: false
        },
        {
          label: "Bahaya (150 cm)",
          data: [],
          borderColor: "#ff9b95",
          borderDash: [5, 5],
          pointRadius: 0,
          borderWidth: 1.5,
          fill: false
        }
      ]
    },
    options: {
      responsive: true,
      maintainAspectRatio: false,
      animation: reducedMotion ? false : { duration: 350 },
      interaction: { intersect: false, mode: "index" },
      color: "#9aabb8",
      font: { family: "Manrope, Segoe UI, Arial, sans-serif" },
      scales: {
        y: {
          beginAtZero: true,
          suggestedMax: 200,
          border: { color: "#2b3b49" },
          grid: { color: "rgba(189, 203, 213, .08)" },
          ticks: { color: "#9aabb8", padding: 8, font: { size: 10 } },
          title: { display: true, text: "cm", color: "#9aabb8", font: { size: 10 } }
        },
        x: {
          border: { color: "#2b3b49" },
          grid: { display: false },
          ticks: { maxTicksLimit: 8, color: "#9aabb8", padding: 8, font: { size: 10 } }
        }
      },
      plugins: {
        legend: {
          position: "bottom",
          align: "start",
          labels: {
            color: "#bdcbd5",
            usePointStyle: true,
            boxWidth: 7,
            boxHeight: 7,
            padding: 16,
            font: { size: 10.5 }
          }
        },
        tooltip: {
          backgroundColor: "#1b2834",
          borderColor: "#3d3d3d",
          borderWidth: 1,
          titleColor: "#f2f2f2",
          bodyColor: "#bdcbd5",
          padding: 10,
          displayColors: true,
          boxWidth: 7,
          boxHeight: 7,
          usePointStyle: true
        }
      }
    }
  });
}

function renderChart() {
  if (!state.chart) return;
  const rows = [...state.history]
    .sort((a, b) => timestampMs(a.timestamp) - timestampMs(b.timestamp))
    .slice(-20);
  const labels = rows.map(d =>
    new Date(timestampMs(d.timestamp)).toLocaleTimeString("id-ID", {
      hour: "2-digit",
      minute: "2-digit",
      second: "2-digit"
    })
  );
  state.chart.data.labels = labels;
  state.chart.data.datasets[0].data = rows.map(d => Number(d.tinggi_air_cm) || 0);
  state.chart.data.datasets[1].data = rows.map(() => 100);
  state.chart.data.datasets[2].data = rows.map(() => 150);
  state.chart.update("none");
}

function renderTable() {
  const rows = [...state.history]
    .sort((a, b) => timestampMs(b.timestamp) - timestampMs(a.timestamp))
    .slice(0, 10);
  const body = $("history-table");
  if (!body) return;
  body.replaceChildren();
  if (!rows.length) {
    const tr = body.insertRow();
    const td = tr.insertCell();
    td.colSpan = 5;
    td.className = "empty-state";
    td.textContent = "Belum ada pembacaan. Data akan muncul saat alat mengirim pengukuran.";
    return;
  }
  for (const item of rows) {
    const tr = body.insertRow();
    const values = [
      dateText(item.timestamp),
      `${fmt(item.tinggi_air_cm)} cm`,
      `${fmt(item.jarak_air_cm)} cm`,
      item.status,
      `${fmt(item.rssi)} dBm`
    ];
    values.forEach((value, index) => {
      const td = tr.insertCell();
      if (index === 0) td.className = "cell-time";
      if (index === 3) {
        const tone = item.status === "BAHAYA" ? "danger" : item.status === "WASPADA" ? "watch" : "safe";
        const tag = document.createElement("span");
        tag.className = "status-tag";
        tag.dataset.tone = tone;
        const dot = document.createElement("span");
        dot.className = "status-dot";
        dot.setAttribute("aria-hidden", "true");
        tag.append(dot, document.createTextNode(value));
        td.appendChild(tag);
      } else {
        td.textContent = value;
      }
    });
  }
}

function setAlarm(active) {
  const button = $("alarm-button");
  if (!button) return;
  button.classList.toggle("hidden", !active);
  button.dataset.muted = String(state.muted);
  button.setAttribute("aria-pressed", String(!state.muted));
  setText($("alarm-label"), state.muted ? "Aktifkan alarm" : "Matikan alarm");
  if (active && !state.muted) {
    if (state.alarmTimer) return;
    state.alarmTimer = setInterval(() => {
      try {
        state.audio ||= new (window.AudioContext || window.webkitAudioContext)();
        if (state.audio.state === "suspended") state.audio.resume();
        const oscillator = state.audio.createOscillator();
        const gain = state.audio.createGain();
        oscillator.frequency.value = 880;
        gain.gain.value = 0.08;
        oscillator.connect(gain);
        gain.connect(state.audio.destination);
        oscillator.start();
        oscillator.stop(state.audio.currentTime + 0.18);
      } catch (error) {
        console.warn("Alarm audio unavailable:", error);
      }
    }, 850);
  } else if (state.alarmTimer) {
    clearInterval(state.alarmTimer);
    state.alarmTimer = null;
  }
}

function render() {
  if (!state.latest) return;
  const d = state.latest;
  const status = d.status;
  const tone = status.toLowerCase();
  const height = Number(d.tinggi_air_cm);
  const heightPct = Number.isFinite(height) ? Math.min(100, Math.max(0, (height / 200) * 100)) : 0;

  setText($("height-value"), fmt(d.tinggi_air_cm));
  setText($("distance-value"), fmt(d.jarak_air_cm));
  setText($("rssi-value"), fmt(d.rssi));
  setText($("snr-value"), fmt(d.snr));

  const bar = $("height-bar");
  if (bar) {
    bar.style.width = `${heightPct}%`;
    bar.dataset.status = tone;
    const meterValue = Number.isFinite(height) ? Math.min(200, Math.max(0, height)) : 0;
    bar.parentElement.setAttribute("aria-valuenow", String(meterValue));
  }

  const card = $("alert-card");
  if (card) card.dataset.status = tone;
  setText($("alert-status"), status);
  setText(
    $("alert-description"),
    status === "BAHAYA"
      ? "Tinggi muka air mencapai atau melewati ambang bahaya 150 cm."
      : status === "WASPADA"
        ? "Tinggi muka air berada pada rentang 100 sampai 149 cm."
        : "Tinggi muka air di bawah ambang waspada 100 cm."
  );

  const rssi = Number(d.rssi);
  const signal = rssi >= -70 ? 4 : rssi >= -90 ? 3 : rssi >= -110 ? 2 : 1;
  const signalText = ["", "Lemah", "Cukup", "Baik", "Sangat Baik"][signal];
  setText($("signal-label"), signalText);
  const signalBars = $("signal-bars");
  if (signalBars) {
    signalBars.dataset.level = String(signal);
    signalBars.setAttribute("aria-label", `Kekuatan sinyal: ${signalText}`);
  }

  setText($("last-updated"), `Pembaruan terakhir: ${dateText(d.timestamp)}`);
  setText($("timestamp-label"), dateText(d.timestamp));

  renderTable();
  renderChart();
  setAlarm(status === "BAHAYA");
  updateDeviceStatus();
}

function updateDeviceStatus() {
  const fresh = state.latest && Date.now() - timestampMs(state.latest.timestamp) < 30000;
  const online = Boolean(fresh);
  setText($("device-state"), online ? "Online" : "Offline");
  const detail = $("device-detail");
  if (detail) {
    detail.textContent = online ? "Online" : "Offline";
    detail.dataset.state = online ? "online" : "offline";
  }
  setChipState($("device-dot"), online ? "online" : "offline");
}

function setHistory(data) {
  const entries = Array.isArray(data) ? data.map((v, i) => [String(i), v]) : Object.entries(data || {});
  state.history = entries
    .filter(([, v]) => v && typeof v === "object")
    .map(([k, v]) => normalize(v, k))
    .slice(-20);
  if (state.latest && !state.history.length && !state.history.some(x => timestampMs(x.timestamp) === timestampMs(state.latest.timestamp))) {
    state.history.push(state.latest);
  }
  state.history = state.history.slice(-20);
  renderTable();
  renderChart();
}

function acceptLatest(data) {
  if (!data || typeof data !== "object") return;
  state.latest = normalize(data);
  const index = state.history.findIndex(x => timestampMs(x.timestamp) === timestampMs(state.latest.timestamp));
  if (index >= 0) state.history[index] = state.latest;
  else state.history.push(state.latest);
  state.history = state.history.slice(-20);
  render();
}

function simulate() {
  const height = Math.round((35 + Math.random() * 140 + (Math.random() < 0.2 ? 45 : 0)) * 10) / 10;
  const row = normalize({
    tinggi_air_cm: height,
    jarak_air_cm: Math.max(5, 200 - height),
    status: height >= 150 ? "BAHAYA" : height >= 100 ? "WASPADA" : "AMAN",
    rssi: -65 - Math.random() * 45,
    snr: -2 + Math.random() * 15,
    timestamp: Math.floor(Date.now() / 1000)
  });
  acceptLatest(row);
}

function exportCsv() {
  const rows = [...state.history]
    .sort((a, b) => timestampMs(b.timestamp) - timestampMs(a.timestamp))
    .slice(0, 20);
  if (!rows.length) {
    alert("Belum ada data untuk diekspor.");
    return;
  }
  const quote = value => `"${String(value ?? "").replaceAll('"', '""')}"`;
  const csv = [
    ["Waktu", "Tinggi Air (cm)", "Jarak Sensor (cm)", "Status", "RSSI (dBm)", "SNR (dB)"],
    ...rows.map(d => [dateText(d.timestamp), d.tinggi_air_cm, d.jarak_air_cm, d.status, d.rssi, d.snr])
  ]
    .map(row => row.map(quote).join(","))
    .join("\r\n");
  const url = URL.createObjectURL(new Blob(["\uFEFF" + csv], { type: "text/csv;charset=utf-8" }));
  const a = document.createElement("a");
  a.href = url;
  a.download = `ews-hilir-${new Date().toISOString().slice(0, 10)}.csv`;
  a.click();
  URL.revokeObjectURL(url);
}

function setSimulationLabel(active) {
  setText($("simulate-label"), `Mode Simulasi: ${active ? "Hidup" : "Mati"}`);
  const btn = $("simulate-button");
  if (btn) btn.setAttribute("aria-pressed", String(active));
}

if ($("alarm-button")) {
  $("alarm-button").addEventListener("click", async () => {
    state.muted = !state.muted;
    if (!state.muted) {
      try {
        state.audio ||= new (window.AudioContext || window.webkitAudioContext)();
        await state.audio.resume();
      } catch (error) {
        console.warn("Audio context unavailable:", error);
      }
    }
    setAlarm(state.latest?.status === "BAHAYA");
  });
}

if ($("simulate-button")) {
  $("simulate-button").addEventListener("click", () => {
    state.simulation = !state.simulation;
    setSimulationLabel(state.simulation);
    if (state.simulation) {
      setText($("source-label"), "Simulasi lokal");
      clearInterval(state.simulationTimer);
      simulate();
      state.simulationTimer = setInterval(simulate, 3000);
    } else {
      clearInterval(state.simulationTimer);
      state.simulationTimer = null;
      setText($("source-label"), "Server Vercel + Supabase");
      if (state.liveHistory) setHistory(state.liveHistory);
      if (state.liveLatest) acceptLatest(state.liveLatest);
      pollServer();
    }
  });
}

if ($("csv-button")) {
  $("csv-button").addEventListener("click", exportCsv);
}

function initNavigation() {
  const links = [...document.querySelectorAll(".rail-link")];
  const sections = links.map(link => document.getElementById(link.dataset.section)).filter(Boolean);
  const activate = id => {
    links.forEach(link => {
      const active = link.dataset.section === id;
      link.classList.toggle("is-active", active);
      if (active) link.setAttribute("aria-current", "page");
      else link.removeAttribute("aria-current");
    });
  };
  let ticking = false;
  let activeLock = false;
  let lockTimer = null;
  const updateActive = () => {
    if (activeLock) {
      ticking = false;
      return;
    }
    const marker = window.scrollY + 140;
    const atBottom = window.scrollY + window.innerHeight >= document.documentElement.scrollHeight - 2;
    let current = atBottom ? sections[sections.length - 1] : sections[0];
    if (!atBottom) {
      for (const section of sections) {
        if (section.getBoundingClientRect().top + window.scrollY <= marker) current = section;
      }
    }
    if (current) activate(current.id);
    ticking = false;
  };
  window.addEventListener("scroll", () => {
    if (ticking) return;
    ticking = true;
    requestAnimationFrame(updateActive);
  }, { passive: true });

  const releaseLock = () => {
    activeLock = false;
    clearTimeout(lockTimer);
    lockTimer = null;
  };
  ["wheel", "touchstart", "pointerdown", "keydown"].forEach(type => {
    window.addEventListener(type, releaseLock, { passive: true });
  });

  links.forEach(link => {
    link.addEventListener("click", event => {
      const target = document.getElementById(link.dataset.section);
      if (!target) return;
      event.preventDefault();
      activeLock = true;
      clearTimeout(lockTimer);
      lockTimer = setTimeout(releaseLock, 1200);
      target.scrollIntoView({ behavior: reducedMotion ? "auto" : "smooth", block: "start" });
      try {
        history.replaceState(null, "", `#${target.id}`);
      } catch (error) {
        console.warn("History update unavailable:", error);
      }
      activate(target.id);
    });
  });
  updateActive();
}

function initChartWhenReady() {
  if (typeof Chart !== "undefined") {
    initChart();
    renderChart();
    return;
  }
  window.addEventListener("load", () => {
    initChart();
    renderChart();
  }, { once: true });
}

async function pollServer() {
  if (state.busy) return;
  state.busy = true;
  try {
    const response = await fetch("/api/data", { cache: "no-store", signal: AbortSignal.timeout(8000) });
    if (!response.ok) throw new Error(`HTTP ${response.status}`);
    const payload = await response.json();
    setText($("gateway-state"), "Terhubung");
    setChipState($("gateway-dot"), "online");
    if (payload.hasData) {
      state.liveHistory = payload.history;
      state.liveLatest = payload.latest;
    }
    if (!state.simulation) {
      setText($("source-label"), payload.hasData ? "Server Vercel + Supabase" : "Menunggu data dari alat");
      if (payload.hasData) {
        setHistory(payload.history);
        acceptLatest(payload.latest);
      }
    }
  } catch (error) {
    console.warn("Poll error:", error);
    setText($("gateway-state"), "Terputus");
    setChipState($("gateway-dot"), "error");
  } finally {
    state.busy = false;
  }
}

initChartWhenReady();
initNavigation();
setInterval(updateDeviceStatus, 1000);
pollServer();
setInterval(() => { if (!document.hidden) pollServer(); }, POLL_MS);
