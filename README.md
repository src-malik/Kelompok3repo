# Ewarning: backend Vercel + Supabase

Alur: Arduino Uno + sensor → LoRa → ESP32 → POST /api/ingest → Supabase → GET /api/data → website

## 1. Supabase
1. Buat project di supabase.com.
2. Buka SQL Editor, tempel isi `supabase/schema.sql`, lalu Run.
3. Catat **Project URL**, dan buat/salin **Secret key** (`sb_secret_...`) di Settings > API Keys.

## 2. Vercel
1. Upload isi folder ini ke repository GitHub.
2. Di vercel.com: Add New > Project > pilih repository (Framework: Other).
3. Isi Environment Variables sesuai `.env.example`. DEVICE_API_KEY Anda buat sendiri.
4. Deploy. Jika variabel diubah, lakukan Redeploy.

## 3. ESP32
Di `esp32_gateway.ino`, isi `API_URL` (domain production, bukan preview) dan `API_KEY` (sama dengan DEVICE_API_KEY), lalu upload.
Wi-Fi harus punya akses internet.

## 4. Tes tanpa alat
    curl -X POST https://NAMA.vercel.app/api/ingest -H "x-api-key: KUNCI" -H "Content-Type: application/json" -d '{"jarak_air_cm":80,"tinggi_air_cm":120}'
Website harus menampilkan status WASPADA.

## Catatan
- Secret key hanya disimpan di Vercel, jangan di website atau ESP32.
- `/api/data` bersifat publik (siapa pun bisa melihat data).
- Data masuk tiap 5 detik (±17 ribu baris/hari). Bersihkan berkala:
  `delete from readings where created_at < now() - interval '30 days';`
- Cek batas kuota paket gratis Vercel jika website dibuka terus-menerus.
