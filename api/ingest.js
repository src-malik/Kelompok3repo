import { db } from "./_db.js";

// POST /api/ingest : dipanggil ESP32 Gateway
export default async function handler(req, res) {
  if (req.method !== "POST") return res.status(405).json({ error: "Gunakan POST" });
  const key = process.env.DEVICE_API_KEY;
  if (!key || req.headers["x-api-key"] !== key) return res.status(401).json({ error: "API key salah" });

  const b = req.body || {};
  const { jarak_air_cm: jarak, tinggi_air_cm: tinggi } = b;
  const valid = v => typeof v === "number" && v >= 0 && v <= 600;
  if (!valid(jarak) || !valid(tinggi)) return res.status(400).json({ error: "Data tidak valid" });

  const { error } = await db.from("readings").insert({
    seq: Number.isInteger(b.seq) ? b.seq : null,
    jarak_air_cm: jarak,
    tinggi_air_cm: tinggi,
    status: tinggi >= 150 ? "BAHAYA" : tinggi >= 100 ? "WASPADA" : "AMAN",
    rssi: Number.isFinite(b.rssi) ? Math.round(b.rssi) : null,
    snr: Number.isFinite(b.snr) ? b.snr : null
  });
  if (error) {
    console.error(error);
    return res.status(500).json({ error: "Gagal menyimpan" });
  }
  res.status(201).json({ ok: true });
}
