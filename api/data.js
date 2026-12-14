import { db } from "./_db.js";

// GET /api/data : dibaca website
export default async function handler(req, res) {
  if (req.method !== "GET") return res.status(405).json({ error: "Gunakan GET" });
  const { data, error } = await db.from("readings").select("*")
    .order("created_at", { ascending: false }).limit(20);
  if (error) {
    console.error(error);
    return res.status(500).json({ error: "Gagal membaca database" });
  }
  const history = data.reverse().map(({ id, created_at, ...r }) => ({ ...r, timestamp: Date.parse(created_at) }));
  res.setHeader("Cache-Control", "no-store");
  res.status(200).json({ hasData: history.length > 0, latest: history.at(-1) ?? null, history });
}
