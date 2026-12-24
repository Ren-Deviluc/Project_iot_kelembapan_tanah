# 🌱 Pengukur Suhu & Kelembapan Tanah Berbasis IoT

Sistem monitoring suhu dan kelembapan tanah berbasis **ESP32** dengan kontrol pompa penyiraman otomatis. Data sensor dikirim melalui **MQTT** ke broker publik HiveMQ, kemudian ditampilkan dan dikendalikan melalui dashboard **Node-RED**.

Proyek ini disimulasikan menggunakan **Wokwi**: potensiometer mewakili sensor kelembapan tanah, sedangkan sensor NTC mewakili sensor suhu tanah.

![ESP32](https://img.shields.io/badge/ESP32-DevKit%20V4-blue)
![Wokwi](https://img.shields.io/badge/Simulasi-Wokwi-green)
![MQTT](https://img.shields.io/badge/MQTT-HiveMQ-orange)
![Node-RED](https://img.shields.io/badge/Dashboard-Node--RED-red)

## ✨ Fitur Utama

- Membaca kelembapan tanah (0–100%) dan suhu tanah (°C) setiap 300 ms.
- Menggunakan rata-rata bergerak 5 sampel agar pembacaan sensor lebih stabil.
- Menampilkan suhu, kelembapan, status tanah, mode, dan status pompa pada LCD 16×2 I2C.
- Mengirim telemetri JSON ke MQTT setiap 1,5 detik dan setiap kali terjadi peristiwa penting.
- **Penyiraman otomatis dengan histeresis:**
  - Pompa menyala saat kelembapan berada di bawah batas kering.
  - Pompa mati saat kelembapan mencapai batas stop siram.
- Kontrol pompa manual melalui tombol fisik dan dashboard Node-RED.
- Pengaturan batas kering, batas stop siram, dan batas suhu panas dari dashboard.
- Konfigurasi threshold dan mode otomatis tersimpan di flash ESP32 menggunakan `Preferences`, sehingga tidak hilang saat perangkat restart.
- Indikator LED:
  - Hijau: kondisi tanah optimal.
  - Merah berkedip: tanah kering atau suhu terlalu panas.
  - Biru: pompa sedang menyala.
- Buzzer sebagai alarm suhu panas dan bunyi konfirmasi saat pompa atau pengaturan berubah.
- Dashboard Node-RED berisi gauge suhu, gauge kelembapan, grafik riwayat, status perangkat, kontrol pompa, slider threshold, dan log peristiwa.
- Koneksi WiFi dan MQTT bersifat non-blocking serta melakukan reconnect otomatis.

## 🏗️ Arsitektur Sistem

```text
Potensiometer (kelembapan) ─┐
                            ├──> ESP32 ──> LCD, LED, buzzer, relay pompa
Sensor NTC (suhu) ──────────┘      │
                                   │ MQTT
                                   ▼
                         broker.hivemq.com:1883
                                   │
                                   ▼
                         Dashboard Node-RED
                    (gauge, grafik, kontrol, log)
```

ESP32 mempublikasikan data sensor ke broker MQTT. Node-RED berlangganan data tersebut untuk ditampilkan pada dashboard, lalu mengirim perintah kontrol kembali ke ESP32 melalui topik MQTT perintah.

## 🧩 Komponen

| Komponen | Fungsi |
|---|---|
| ESP32 DevKit V4 | Mikrokontroler utama |
| Potensiometer | Simulasi sensor kelembapan tanah |
| Sensor suhu NTC (beta 3950) | Mengukur suhu tanah |
| LCD 16×2 I2C | Menampilkan data dan status sistem |
| Relay module | Mengendalikan pompa penyiraman |
| Push button | Menyalakan/mematikan pompa secara manual |
| LED hijau, merah, dan biru | Indikator status tanah, peringatan, dan pompa |
| Resistor 220 Ω (3 buah) | Pembatas arus LED |
| Buzzer | Alarm dan bunyi konfirmasi |

## 🔌 Pemetaan Pin ESP32

| Pin ESP32 | Terhubung ke | Keterangan |
|---:|---|---|
| GPIO 34 | Potensiometer `SIG` | Input analog kelembapan tanah |
| GPIO 35 | Sensor NTC `OUT` | Input analog suhu tanah |
| GPIO 21 | LCD `SDA` | Komunikasi I2C |
| GPIO 22 | LCD `SCL` | Komunikasi I2C |
| GPIO 18 | Relay `IN` | Kontrol pompa, aktif HIGH |
| GPIO 13 | Push button | Tombol pompa manual, `INPUT_PULLUP` |
| GPIO 19 | LED biru | Indikator pompa menyala |
| GPIO 25 | LED hijau | Indikator kondisi optimal |
| GPIO 26 | LED merah | Indikator kering/panas |
| GPIO 23 | Buzzer | Alarm dan konfirmasi |

Rangkaian lengkapnya tersedia pada file [`diagram.json`](diagram.json).

## 🌡️ Logika Kondisi Tanah

Nilai default threshold:

| Pengaturan | Default | Rentang dari dashboard |
|---|---:|---:|
| Batas kering (`minMoisture`) | 35% | 10–60% |
| Batas stop siram (`maxMoisture`) | 70% | 45–95% |
| Batas suhu panas (`maxTemp`) | 35°C | 25–55°C |

Status kelembapan:

| Kondisi | Status |
|---|---|
| Kelembapan < batas kering | `KERING` |
| Kelembapan > 85% | `TERLALU BASAH` |
| Selain kondisi di atas | `OPTIMAL` |

Status suhu:

| Kondisi | Status |
|---|---|
| Suhu ≥ batas suhu panas | `PANAS` |
| Suhu ≤ 15°C | `DINGIN` |
| Selain kondisi di atas | `NORMAL` |

Pada mode otomatis, pompa menyala ketika tanah kering dan baru mati setelah kelembapan mencapai batas stop siram. Selisih kedua batas ini disebut **histeresis** dan mencegah pompa menyala-mati terlalu cepat di sekitar satu nilai threshold.

Menekan tombol fisik atau tombol Pompa ON/OFF pada dashboard akan mengubah sistem ke mode manual. Mode otomatis dapat diaktifkan kembali melalui switch **Penyiraman Otomatis** pada dashboard.

## 📡 Komunikasi MQTT

Konfigurasi default:

```text
Broker : broker.hivemq.com
Port   : 1883
WiFi   : Wokwi-GUEST
```

### Topik yang dipublikasikan ESP32

| Topik | Isi |
|---|---|
| `projek_iot_ku/tanah/telemetry` | Data sensor dan status sistem dalam format JSON |
| `projek_iot_ku/tanah/status` | Status utama: `KERING`, `OPTIMAL`, `TERLALU BASAH`, atau `PANAS` |
| `projek_iot_ku/tanah/log` | Pesan peristiwa, misalnya pompa menyala atau suhu terlalu panas |

Contoh payload telemetri:

```json
{
  "soilTemp": 26.0,
  "soilMoisture": 50,
  "status": "OPTIMAL",
  "tempStatus": "NORMAL",
  "pump": false,
  "autoMode": true,
  "minMoisture": 35,
  "maxMoisture": 70,
  "maxTemp": 35.0,
  "event": "Sistem monitoring tanah aktif"
}
```

### Topik perintah ke ESP32

| Topik | Payload | Fungsi |
|---|---|---|
| `projek_iot_ku/tanah/cmd/pump` | `ON` / `OFF` | Mengendalikan pompa secara manual |
| `projek_iot_ku/tanah/cmd/auto` | `AUTO` / `MANUAL` | Mengubah mode penyiraman |
| `projek_iot_ku/tanah/cmd/min_moisture` | Angka 10–60 | Mengubah batas kering (%) |
| `projek_iot_ku/tanah/cmd/max_moisture` | Angka 45–95 | Mengubah batas stop siram (%) |
| `projek_iot_ku/tanah/cmd/max_temp` | Angka 25–55 | Mengubah batas suhu panas (°C) |

## ▶️ Cara Menjalankan Simulasi di Wokwi

1. Buat proyek baru di [Wokwi](https://wokwi.com/) menggunakan board **ESP32**.
2. Salin isi [`sketch.ino`](sketch.ino) ke editor program Wokwi.
3. Salin isi [`diagram.json`](diagram.json) ke tab `diagram.json` pada proyek Wokwi.
4. Tambahkan library berikut, atau sesuaikan dengan isi [`libraries.txt`](libraries.txt):
   - `PubSubClient`
   - `ArduinoJson`
   - `LiquidCrystal I2C`
5. Jalankan simulasi.
6. Geser potensiometer **Soil Moisture** untuk mengubah kelembapan tanah.
7. Ubah nilai suhu pada sensor NTC untuk mensimulasikan perubahan suhu tanah.
8. Perhatikan LCD, LED, relay, buzzer, dan Serial Monitor dengan baud rate `115200`.

Pada LCD, tanda `[M]` berarti ESP32 sudah terhubung ke MQTT. Tanda `[!]` berarti koneksi MQTT belum tersambung.

## 📊 Cara Menjalankan Dashboard Node-RED

1. Pastikan Node-RED sudah terpasang dan berjalan.
2. Pasang paket dashboard `node-red-dashboard` melalui **Manage palette** apabila node `ui_gauge`, `ui_chart`, dan node dashboard lainnya belum tersedia.
3. Buka menu Node-RED, pilih **Import**, lalu impor file [`nodered-flow.json`](nodered-flow.json).
4. Klik **Deploy**.
5. Buka dashboard Node-RED, umumnya di:

   ```text
   http://localhost:1880/ui
   ```

6. Jalankan simulasi Wokwi. Gauge, grafik, status, dan log akan mulai menerima data dari ESP32.

Dashboard menyediakan:

- Gauge suhu tanah 0–60°C.
- Gauge kelembapan tanah 0–100%.
- Grafik riwayat suhu dan kelembapan.
- Status kelembapan, suhu, pompa, dan mode penyiraman.
- Switch mode penyiraman otomatis.
- Tombol **Pompa ON** dan **Pompa OFF**.
- Slider batas kering, batas stop siram, dan batas suhu panas.
- Log monitoring dan penyiraman dengan waktu WIB.

## 🧪 Skenario Pengujian

| Pengujian | Cara | Hasil yang diharapkan |
|---|---|---|
| Tanah kering | Turunkan potensiometer hingga kelembapan < 35% | Status `KERING`, LED merah berkedip, relay dan LED biru menyala pada mode otomatis |
| Kelembapan tercapai | Naikkan potensiometer hingga kelembapan ≥ 70% | Pompa otomatis mati |
| Tanah terlalu basah | Naikkan kelembapan hingga > 85% | Status `TERLALU BASAH` |
| Suhu panas | Naikkan suhu NTC hingga ≥ 35°C | Status `PANAS`, LED merah berkedip cepat, buzzer berbunyi |
| Kontrol manual | Tekan tombol fisik atau Pompa ON/OFF di dashboard | Pompa berubah dan mode menjadi manual |
| Ubah threshold | Geser slider pada dashboard | Threshold ESP32 berubah, tampil di LCD, dan tersimpan di flash |

## 📁 Struktur File

```text
.
├── sketch.ino          # Program utama ESP32
├── diagram.json        # Rangkaian simulasi Wokwi
├── libraries.txt       # Daftar library Arduino/Wokwi
├── nodered-flow.json   # Flow dan dashboard Node-RED
└── README.md           # Dokumentasi proyek
```

## ⚙️ Penyesuaian untuk Perangkat Nyata

Konfigurasi WiFi dan MQTT berada di bagian atas [`sketch.ino`](sketch.ino):

```cpp
const char* WIFI_SSID = "Wokwi-GUEST";
const char* WIFI_PASS = "";
const char* MQTT_HOST = "broker.hivemq.com";
const uint16_t MQTT_PORT = 1883;
```

Untuk penggunaan pada perangkat nyata:

- Ganti SSID dan password WiFi sesuai jaringan yang digunakan.
- Ganti potensiometer dengan sensor kelembapan tanah analog dan lakukan kalibrasi nilai kering/basah.
- Pastikan karakteristik sensor NTC sesuai dengan nilai beta `3950`, atau sesuaikan konstanta `NTC_BETA`.
- Periksa apakah modul relay yang digunakan aktif HIGH atau aktif LOW.
- Gunakan catu daya dan rangkaian pengaman yang sesuai apabila relay mengendalikan pompa bertegangan tinggi.
- Broker publik HiveMQ tidak menggunakan autentikasi pada konfigurasi ini. Untuk penggunaan produksi, gunakan broker pribadi dengan username, password, dan koneksi TLS, serta gunakan topik yang unik.

## 🛠️ Troubleshooting

### LCD menampilkan `[!]`

ESP32 belum terhubung ke MQTT. Periksa koneksi WiFi, alamat broker, port `1883`, dan pesan kesalahan pada Serial Monitor.

### Dashboard Node-RED tidak menerima data

Pastikan simulasi Wokwi berjalan, LCD menampilkan `[M]`, flow Node-RED sudah di-**Deploy**, dan node MQTT berstatus connected.

### Node dashboard tidak ditemukan saat impor

Pasang paket `node-red-dashboard` melalui **Manage palette**, kemudian impor kembali `nodered-flow.json`.

### Pompa tidak menyala otomatis

Pastikan switch **Penyiraman Otomatis** aktif dan kelembapan berada di bawah batas kering. Kontrol manual dari tombol fisik maupun dashboard akan mengubah sistem menjadi mode manual.

## 📚 Library yang Digunakan

- [PubSubClient](https://github.com/knolleary/pubsubclient) — komunikasi MQTT.
- [ArduinoJson](https://arduinojson.org/) — pembuatan payload telemetri JSON.
- [LiquidCrystal I2C](https://github.com/johnrickman/LiquidCrystal_I2C) — pengendalian LCD 16×2 melalui I2C.
