# Silong Hamuros — ESP32-S3 + AHT30 + Rain + Motor → Flutter App

**Status:** Starter integration kit for TESTING, not a verified hardware deployment. GPIO mapping is proposed from the team's design. Check your actual board silk-screen, sensor variants, power constraints, and polarity.

**Includes:** `Silong_Hamuros_ESP32S3_Test.ino` (Arduino sketch), `backend_test.js` (minimal Node.js 20+ test server, no dependencies). The GitHub Flutter app is separate; the separate original project backend was not available for inspection. The test server implements the snapshot request and token scheme expected by `lib/controller.dart` in the public mobile repository.

## 1. Power OFF: wire as follows

| AHT30 | ESP32-S3 |
|---|---|
| VCC | 3V3 |
| GND | GND |
| SDA | GPIO8 |
| SCL | GPIO9 |

AHT30's I2C address is normally `0x38`. The sketch reads via direct I2C, validates the CRC, and outputs Celsius and relative humidity. No additional sensor library required.

| Rain module (FC-37/YL-83-type, verify yours) | ESP32-S3 |
|---|---|
| VCC | 3V3 only for first test |
| GND | GND |
| AO | GPIO4 (ADC) |
| DO | GPIO5 (digital) |

**IMPORTANT:** Different rain sensor modules may invert DO. The default sketch assumes **DO LOW = rain**, but this is a test hypothesis. Verify by leaving sensor dry, then touching just the sensing plate with a drop of water, and adjust the module trimmer / `RAIN_WET_WHEN_DO_LOW` if needed. Analog raw is an ADC value, not automatically a rainfall percentage. Keep electronics and electrical connections dry.

| TB6612FNG channel A | ESP32-S3 or motor supply |
|---|---|
| VCC (logic) | ESP32-S3 3V3 |
| GND | ESP32-S3 GND; share with 6V motor supply negative |
| AIN1 | GPIO10 |
| AIN2 | GPIO11 |
| PWMA | GPIO12 |
| STBY | GPIO13 |
| VM | Verified 6V motor supply (e.g. calibrated MT3608 VOUT+) |
| AO1, AO2 | The two JGY-370 brushed DC motor wires |
| BIN1, BIN2, PWMB | Tie LOW if present/unused; leave BO outputs unused |

**DO NOT** run motor from ESP32 3V3/5V or from an ESP32 GPIO. Set MT3608 output to 6.0 V **before** connecting the motor supply. Check boost-converter input/output current rating, motor stall current, common ground, adequate motor power wiring, and driver thermal rating. If motor stalls or boost voltage collapses, switch off. For first movement test, **remove the mechanical cover/roller load**. This code makes only **350 ms jogs**, not a full opening/closing cycle. There are no physical limit switches or position sensors in this test.

## 2. Start the TEST server on a computer (same Wi-Fi as phone and ESP32)

Install Node.js 20 or later. In a terminal in this folder:

**Linux / macOS:**
```bash
export APP_TOKEN='your-random-app-token-at-least-16-chars'
export DEVICE_TOKEN='your-DIFFERENT-device-token-at-least-16-chars'
node backend_test.js
```

**Windows PowerShell:**
```powershell
$env:APP_TOKEN="your-random-app-token-at-least-16-chars"
$env:DEVICE_TOKEN="your-DIFFERENT-device-token-at-least-16-chars"
node backend_test.js
```

Do not publish credentials, use two different random secrets, and keep the dev server on a trusted LAN. Test with `http://localhost:8787/health` in the computer browser. Find the computer's LAN IPv4 address (Linux `hostname -I`, Windows `ipconfig`). It will look like **192.168.1.100** (EXAMPLE only). The router and firewall must allow TCP port **8787** between the phone, computer, and ESP32. Use the **computer's** IP, not the ESP32 IP.

## 3. Flash ESP32-S3 firmware

In Arduino IDE install ESP32 by Espressif (Board Manager) and select the actual ESP32-S3 board/port. Open `Silong_Hamuros_ESP32S3_Test.ino`. Edit at the top:

- `WIFI_SSID`, `WIFI_PASSWORD` — same local network as computer.
- `SERVER_BASE` = `http://<COMPUTER_LAN_IP>:8787` (replace the example IP).
- `DEVICE_TOKEN` = same as the server's `DEVICE_TOKEN` (NOT `APP_TOKEN`).
- Inspect/confirm `RAIN_WET_WHEN_DO_LOW` on your specific module.

Upload. Open Serial Monitor at **115200 baud**. Look for `AHT30 I2C 0x38: detected`, rain DO/AO and readings. Every ~5 seconds see `SERVER POST telemetry -> HTTP 200` if connected. If no Wi-Fi settings are entered, sketch works **offline in Serial Monitor**.

**Motor check:** ONLY after verifying dry rain reading, motor driver wiring, separate 6V motor power, and that motor is DETACHED from roller. Type `f`, `r`, or `s` followed by Send in Serial Monitor: a 350ms forward jog, reverse jog, or stop. Do not use on a powered/loaded roller or with fingers near moving parts.

## 4. Connect the existing Silong Hamuros Flutter app

In the app screenshot: `Settings` → `Device connection`:

- **Server URL:** `http://<COMPUTER_LAN_IP>:8787` (physical phone and laptop must access the same local network).
- **App access token:** the server's `APP_TOKEN`, never `DEVICE_TOKEN`.
- Tap **Connect**, then **Refresh readings**, or wait for the 15-second poll.

The existing Flutter `lib/controller.dart` fetches `GET /v1/snapshot` with `Authorization: Bearer <APP_TOKEN>`. The test backend implements that exact response shape. You should see live temperature/humidity and rain status if the sensor readings reach the server. The sample weight remains `—` because HX711 is intentionally excluded for now. Cover position stays **unknown** without physical position sensors.

**Android transport:** This repository's README states debug builds can connect to HTTP LAN servers; **release builds require HTTPS**. If your installed APK is a release build, a plain `http://` URL will be rejected. Run debug build or deploy backend behind genuine HTTPS later; the sketch intentionally refuses HTTPS without a trusted root CA certificate (`ROOT_CA_PEM`). Avoid TLS verification bypass with real tokens.

## 5. Optional app motor buttons — ONLY for unloaded bench tests

Remote app cover commands are **OFF by default**. The default firmware can only jog from Serial Monitor, and the backend will reject cover commands. This avoids moving a cover without limit switches or position feedback.

If a supervised, **disconnected** motor must be tested through the Flutter buttons, TWO explicit opt-ins are necessary:
1. Set firmware `ALLOW_REMOTE_BENCH_JOG = true` and re-upload.
2. Start backend with `ENABLE_BENCH_COMMANDS=1` in its environment.

App `open` and `close` each trigger at most a **350ms bench jog**; they do NOT mean fully open/fully closed. These options must NOT be left enabled for operating the real cover. Add limit switches, mechanical stops, current fault detection, actual cover position sensing, startup-safe logic, and well-tested rain fail-safes before allowing automatic/remote roller travel.

## 6. Troubleshooting

- **AHT30 NOT FOUND:** Check 3V3, GND, GPIO8/9 I2C wires, and sensor module address 0x38; try shorter wires. Some AHT30 modules require breakout pullups (typically already fitted).
- **AHT CRC READ FAILED:** Check power stability/I2C contacts; don't infer valid readings.
- **Rain DO always same:** Calibrate trimpot; inspect which module/polarity you have, test dry and wet. A digital threshold alone does not measure rainfall rate.
- **HTTP -1/connection failed:** Check server process is running, computer firewall and IP, same LAN, Wi-Fi client isolation, and token. Avoid the Android emulator `10.0.2.2` for ESP32: use real computer LAN IP.
- **HTTP 401:** Device token mismatch (firmware) or app token mismatch (Flutter). They are DIFFERENT secrets.
- **Flutter says no server connected:** Use a reachable URL and app token, start Node server first. Verify `http://<computer-ip>:8787/health` in the phone browser.
- **Rain OK but motor does not move:** Check 6V VM at the driver under load, shared GND, STBY and PWMA, motor channel AO1/AO2, and that you issued `f` or `r`. Inspect for overheating. Don't bypass motor driver.
- **App controls disabled:** This is intended for the initial test. `fault=bench_motor_only` disables unsafe automatic actions.

## 7. Current limits

- This kit provides a **local test server**, not the original backend, production database, HTTPS hosting, long-term telemetry store, moisture-sensing, HX711, alerts persistence, or full command-processing workflow.
- Firmware is a starting point for ESP32-S3 with a standard AHT30 I2C sensor and FC-37/YL-83-type rain module. Board/module specifics must be verified physically. It is not bench-tested here and not compiled against your exact toolchain.
- Never use unattended motor operation with this bench firmware. No limit switches, motor current telemetry, or cover-state sensing are implemented.

Sources: the current repository `Wardennnnnnn/Silong-Hamuros` `README.md` and `lib/controller.dart`; AHT30 manufacturer datasheet (AOSONG); Toshiba TB6612FNG datasheet.
