# ESP32 BMS Live Dashboard (Wokwi Simulation)

Simple real-time Battery Management System (BMS) dashboard for your **Wokwi ESP32 simulation**, built to run **both** on:
- **Localhost (`http://localhost:3000`)** via Node.js (`server.js` listening on MQTT TCP `1883` + Server-Sent Events)
- **GitHub Pages (`https://<username>.github.io/<repo>/`)** long-term with zero backend server (automatically connects via Secure WebSockets `wss://`)

---

## Project Files

| File | Purpose |
| --- | --- |
| `c` | Wokwi ESP32 Arduino sketch (reads 4 potentiometers, drives LCD + LEDs, publishes JSON telemetry via Serial & MQTT) |
| `diagram` | Wokwi `diagram.json` circuit wiring (ESP32, 4 potentiometers, 20x4 I2C LCD, Red/Green LEDs) |
| `libraries.txt` | Wokwi library list (`LiquidCrystal I2C`, `ArduinoJson`, `PubSubClient`) |
| `server.js` | Localhost Express + MQTT TCP subscriber + SSE stream server |
| `index.html` | Simple live dashboard UI (auto-switches between Localhost SSE and GitHub Pages Direct WSS MQTT) |
| `vendor/mqtt.min.js` | Bundled browser MQTT library so GitHub Pages never breaks from external CDN issues |

---

## Hardware / Wokwi Pin Mapping

- **Cell 1 (`pot1`)** -> `GPIO 32`
- **Cell 2 (`pot2`)** -> `GPIO 33`
- **Cell 3 (`pot4`)** -> `GPIO 34`
- **Cell 4 (`pot3`)** -> `GPIO 35`
- **20x4 I2C LCD (`0x27`)** -> `SDA: GPIO 21`, `SCL: GPIO 22`
- **Red LED** -> `GPIO 25` (ON when `WARNING` or `CRITICAL`)
- **Green LED** -> `GPIO 26` (ON when `NORMAL`)

### Thresholds in `c`
- **Cell Voltage Range**: `2.50 V` – `4.30 V`
- **CRITICAL**: Any cell `< 3.00 V` or imbalance `>= 0.50 V`
- **WARNING**: Imbalance `>= 0.20 V` or SOC `< 25%`
- **NORMAL**: Otherwise

---

## 1. Run Locally on Localhost (`http://localhost:3000`)

```bash
npm install
npm start
```

Open **`http://localhost:3000`** in your browser, then start your Wokwi simulation.

---

## 2. Host on GitHub Pages (Long-Term Live Web Dashboard)

1. Push this project folder to a GitHub repository (`main` branch).
2. In your GitHub repo, go to **Settings -> Pages**.
3. Under **Build and deployment**:
   - Source: **Deploy from a branch**
   - Branch: **`main`** and folder **`/ (root)`** -> click **Save**.
4. Open your live GitHub Pages URL: `https://<your-username>.github.io/<your-repo-name>/`.
5. Start your Wokwi simulation anytime (even months later) — the dashboard connects automatically via `wss://broker.emqx.io:8084/mqtt`, `wss://broker.hivemq.com:8884/mqtt`, and `wss://test.mosquitto.org:8081` and displays live values immediately.

---

## Wokwi Setup Checklist

1. Paste `c` into Wokwi's **`sketch.ino`** tab.
2. Paste `diagram` into Wokwi's **`diagram.json`** tab.
3. Add the 3 libraries in Wokwi Library Manager (matching `libraries.txt`):
   - `LiquidCrystal I2C`
   - `ArduinoJson`
   - `PubSubClient`
4. Click **Start Simulation** and check the Serial Monitor:
   - `"wifi": true`, `"mqtt": true`, `"mqttState": 0` confirms Wokwi is actively publishing to `priya-enterprise-bms/esp32-wokwi-01/telemetry`.
