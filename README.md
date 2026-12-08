# Rehab glove — Flask first

ESP32 DevKit firmware + local Python/Flask JSON backend. No website or hand visualizer is built yet, as requested. The live API is ready to drive a visualizer later. Four sensors cover index, middle, ring and pinky; there is no thumb measurement.

## Desktop app — no terminal

Double-click **Glove.pyw**, or the **Rehab Glove** Desktop shortcut on the configured computer. All controls are in a native window: **Connect**, **Live hand**, **Calibration**, **Sessions** and **User settings**. Python with Tkinter must be installed; missing Flask/serial components are installed behind a graphical progress screen on first launch. Keep internet connected for that first setup.

Power on the glove, choose Wi-Fi and press **Connect**. The app can join its Wi-Fi automatically using the saved network name/password. Credentials are loaded from the local firmware configuration; change them under **Connection settings** if needed. The first firmware upload is still required. Automatic Wi-Fi joining requires a working Windows Wi-Fi adapter and matching glove credentials; router mode can use the computer's existing network. The desktop app does not upload firmware itself.

Create a user with **New user**, then use **Calibration**: start, hold straight, capture, curl comfortably, capture and save. Everything is button-driven. **Live hand** shows a schematic that follows calibrated curl, plus raw readings and estimated angles. Without measured angle references it shows percentages. Demo mode includes steady calibration poses for trying the workflow without hardware.

**Sessions** records movement and shows experimental pattern matches or practice candidates. **User settings** stores approved practice limits. The app never arms assistance. Connection details, including the shared key and Wi-Fi password, are saved only in the ignored `.connection.json` file on this computer; keep that file private.

## Alternative terminal launcher

After uploading the firmware once, double-click **Start Glove.cmd**. Python 3.10+ must be installed and available on PATH. On the first launch, keep your computer connected to the internet while it installs missing dependencies into a local virtual environment. Once the connection menu appears, join **RehabGlove** Wi-Fi. On later launches, simply join RehabGlove Wi-Fi and double-click the launcher.

Press Enter for Wi-Fi. The default IP is already filled in. It reads the device key from your local firmware configuration when available; otherwise it asks once using hidden input. Connection settings are saved in `.connection.json` on this computer and excluded from Git. This file contains the shared device key in plaintext; keep it private. Option 4 replaces saved Wi-Fi settings.

Once connected, choose an existing user or type a new name, then use the menu to **calibrate**, view readings, record movement, identify a pattern or request practice candidates. No second terminal, environment variables or API commands are needed. USB is option 2 and automatically selects a single matching USB serial adapter; multiple adapters get a selection prompt. Demo is option 3. The launcher never arms assistance and sends STOP when exiting.

The one-time firmware upload and computer Wi-Fi join are still required. For a router connection, use its assigned glove IP once; AP+STA support is unchanged. Advanced manual commands follow below.

## Hardware and data flow

ESP32 samples at 20 Hz. Flask polls via Wi-Fi at up to 20 Hz, or reads USB serial at 115200 baud. SQLite saves profiles, calibrations and recorded sessions on the computer.

| Finger | Flex ADC | Servo signal |
|---|---|---|
| Index | GPIO32 | GPIO26 |
| Middle | GPIO33 | GPIO27 |
| Ring | GPIO34 | GPIO14 |
| Pinky | GPIO35 | GPIO25 |

For **each** flex sensor, wire a divider:

```text
3.3 V ---- flex sensor ----+---- 10 kΩ ---- GND
                          |
                         ADC
```

Use 3.3 V for these dividers, never a 5 V ADC signal. GPIO34/35 require external resistors; the 10 kΩ divider resistors provide them. With this divider arrangement readings normally decrease with bend. A 10 kΩ resistor works, but the useful ADC span depends on your sensor's actual resistance; check the raw readings before choosing thresholds. See [SparkFun's flex sensor divider guide](https://learn.sparkfun.com/tutorials/flex-sensor-hookup-guide).

Power servos from a separate supply rated for their model and combined stall current, with common ground to ESP32. Do not power four servos from the ESP32 3.3 V pin. Servo power and the mechanical release need their own physical cutoff/release arrangement.

## 1. Firmware and AP+STA Wi-Fi

Open `firmware/RehabGlove/RehabGlove.ino` in Arduino IDE. Select your original ESP32 Dev Module and install **ESP32Servo**. This pin mapping is not for ESP32-C3/S3.

Copy `firmware/RehabGlove/config.example.h` to `firmware/RehabGlove/config.h`, then edit `config.h`: router SSID/password, access-point password, and a long unique `DEVICE_KEY`. The local `config.h` is excluded from Git to keep real credentials out of commits. Leave `ALLOW_ASSISTANCE = false` during sensor setup.

Upload. Firmware starts both networks without waiting for the router:

- **STA:** joins your router. Connect the computer to that router and use the ESP32's router-assigned IP. The serial monitor prints it every 10 seconds while connected.
- **AP:** broadcasts `RehabGlove`, normally at `192.168.4.1`. Connect the computer directly to this AP and use that address. Your computer may show “no internet”; the local connection still works.

AP+STA does not automatically bridge the AP to the internet. Both interfaces expose the same sensor API. Use only a trusted local network: the prototype uses an HTTP shared key, not TLS. Never forward it to the internet.

## 2. Run Flask

From this folder in PowerShell:

```powershell
python -m venv .venv
.\.venv\Scripts\python.exe -m pip install -r requirements.txt
$env:GLOVE_DEVICE_KEY = 'the-same-key-you-set-in-config.h'
.\.venv\Scripts\python.exe app.py --esp32 192.168.4.1
```

For router mode, replace the address with the STA IP. Keep this terminal running. Flask listens only on `127.0.0.1:5000`; the computer connects outward to the ESP32, so you do not need to expose Flask on your network.

Alternatives:

```powershell
python app.py --port COM5       # USB instead of Wi-Fi; close Arduino serial monitor
python app.py --simulate        # Synthetic readings; no glove or servo commands
```

Project-local `.deps` are supported if present; a fresh installation should use the virtual environment above. Live JSON:

```powershell
Invoke-RestMethod http://127.0.0.1:5000/api/live
```

## 3. Guided baseline and curl calibration

Create a user in a second terminal, then run the calibration wizard:

```powershell
$user = Invoke-RestMethod http://127.0.0.1:5000/api/profiles -Method Post -ContentType 'application/json' -Body '{"name":"User 1"}'
python calibrate.py --profile $user.id
```

The wizard sends STOP, enters calibration mode, then asks:

1. **Keep your hand straight**, or at your comfortable starting position. Hold it still for 2 seconds, then press Enter. All four sensor baselines are captured together and assigned relative 0°.
2. **Curl comfortably** and hold for 2 seconds. Optionally enter four independently measured bend angles from baseline, e.g. `70,80,65,50`. Leave blank if you have no external angle measurement, then press Enter to capture.
3. Save. Assistance remains stopped. Recalibrate whenever glove placement changes.

One sensor running across a finger measures aggregate sensor bend. It cannot recover separate knuckle/joint angles. Two-point interpolation is an estimate; flex sensors, glove placement and ADC response are nonlinear. For more accurate angles, collect several reference points with a goniometer and fit a per-sensor curve.

```text
curl_fraction = (reading - straight_reading) / (curled_reading - straight_reading)
curl_percent = clamp(curl_fraction, 0, 1) × 100
estimated_angle = clamp(curl_fraction, 0, 1) × measured_curled_angle
```

This handles either ADC direction. Without a measured curled angle, the API returns `null` degrees and a valid curl percentage. A baseline taken at a bent starting posture is relative zero, not anatomical extension. Calibration rejects unstable poses and endpoint separations below 100 ADC counts; do not force additional movement to pass this check—check wiring or sensor suitability instead.

```powershell
Invoke-RestMethod "http://127.0.0.1:5000/api/live?profile_id=$($user.id)"
```

Returns `sample.raw`, `angles_deg`, `curl_percent`, `connected`, `fault` and `armed` state.

Calibration APIs for a future UI:

| Method | Path | Purpose/body |
|---|---|---|
| POST | `/api/profiles/1/calibration/start` | Stop assistance and start calibration |
| GET | `/api/calibration/status` | Get current step and user prompt |
| POST | `/api/calibration/baseline` | Capture all straight-hand readings |
| POST | `/api/calibration/curl` | `{}` for percentages, or `{"angles_deg":[70,80,65,50]}` |
| POST | `/api/calibration/capture` | Individual capture: `{"finger":0,"pose":"bent","angle_deg":70}`; finger 0–3, pose open/bent |
| POST | `/api/calibration/finish` | Validate and save all four calibrations |
| POST | `/api/calibration/cancel` | Leave previous saved calibration intact |

## 4. Record movement and train experimental user matching

With assistance disarmed, perform the same comfortable open/curl movement sequence for about 10 seconds, then save the preceding window:

```powershell
Invoke-RestMethod "http://127.0.0.1:5000/api/profiles/$($user.id)/sessions" -Method Post -ContentType 'application/json' -Body '{"seconds":10}'
```

Collect at least **three separate, nonoverlapping sessions per user**, for at least **two users**. Prefer multiple glove removals/reapplications and different days. Keep a separate evaluation set; do not treat training matches as evidence of accuracy.

The model is a small local nearest-centroid classifier, fitted from saved session statistics at prediction time: ADC mean, standard deviation, minimum and maximum per finger. No OpenAI API or cloud training is involved. For a new 10-second movement sequence:

```powershell
Invoke-RestMethod http://127.0.0.1:5000/api/identify -Method Post -ContentType 'application/json' -Body '{"seconds":10}'
Invoke-RestMethod http://127.0.0.1:5000/api/model
```

The result is a candidate profile or `match: null` if unknown/ambiguous. Thresholds are provisional and not validated on real users. Flex patterns vary with fit, fatigue and resistance; similar users can overlap. **This is not reliable biometric identity or authentication. Confirm the user manually**, then use that user's calibration. Never let an identity prediction select servo travel or treatment automatically.

Export a user's saved training samples and metadata:

```powershell
Invoke-RestMethod "http://127.0.0.1:5000/api/profiles/$($user.id)/export" | ConvertTo-Json -Depth 20 | Set-Content user-export.json
```

## 5. Range-based practice candidates

Suggestions require measured angle calibration on all four fingers and clinician-approved maximum bend angles. None are supplied by default. Store approved values with `PATCH /api/profiles/1`, body `{"limits":[...four approved angles...]}`. These limits only bound practice candidates; **they do not configure servo travel**.

`POST /api/profiles/1/suggestions` with `{"seconds":10}` reports observed min/max bend and movement range. Its provisional target is 80% of the observed excursion above the observed minimum, capped at the approved maximum. It withholds a target for movement under 5° or outside the calibrated ADC range. These are rule-based candidates for clinician review, not a learned treatment prescription, and there are no default repetitions or force settings. Stop practice if it causes new pain or worsens symptoms; see [NHS guidance](https://www.nhsinform.scot/illnesses-and-conditions/muscle-bone-and-joints/arm-shoulder-and-hand-problems/exercises-for-wrist-hand-and-finger-problems).

## 6. Assistance behavior and limits

The original mapping and **4-second hold / 2-second cooldown** are retained as nonblocking, independent per-finger state machines. Unlike `delay()`, this lets all sensors keep reporting and multiple fingers respond concurrently. Each finger must return past a release threshold before it can trigger again.

Assistance is disabled in firmware by default; servos start detached. Before enabling, establish the correct servo direction, pulse range, unloaded rest position, mechanically limited travel and independent emergency release. `0°→180°` is not assumed safe. There is no force/tension sensor or validated closed-loop joint controller in this prototype, so angle limits cannot guarantee safe pulling force. Bench testing is required before any use on a person.

GPIO23 is an optional **normally closed stop loop to GND**; if open/high it prevents arming and stops PWM. Passive calibration still works with this stop active. It is a software input, not a substitute for cutting servo power and mechanically releasing tendons. **PWM detachment does not guarantee that a servo releases tension.**

Only after appropriate testing, configure each servo's `REST_ANGLE`, `BEND_ANGLE`, pulse limits, sensor `THRESHOLD` and `BEND_INCREASES`, and set `ALLOW_ASSISTANCE=true`. Sensor thresholds and servo shaft angles are separate from estimated finger angles.

`POST /api/assist` accepts `{"command":"ARM"}`, `HEARTBEAT`, or `STOP`. An armed system needs a HEARTBEAT approximately every 200 ms; missing heartbeat for 800 ms disarms it. ARM alone deliberately times out. No automatic heartbeat client is started. Arming is rejected during calibration. HTTP requests and firmware scheduling can delay a software stop; this is not a certified realtime safety controller. A physical cutoff remains necessary.

`POST /api/stop` sends STOP; verify `armed=false` in live telemetry. Sensor rail readings also disarm the system, but this simple check cannot detect every disconnected or faulty flex sensor. No controller should infer safe force from these sensors alone.

## Verification

```powershell
python -m unittest discover -s tests -v
```

Tests cover reversed dividers, measured and unmeasured baseline calibration, weak/unstable capture rejection, assistance interlocks, stale/duplicate/rebooted/gapped telemetry, session export, experimental matching and bounded practice candidates. Synthetic tests do not establish medical accuracy or real-user identification performance. Hardware validation still requires your actual glove.

Development verification: 32 backend, launcher and desktop-service tests passed, including demo baseline/curl calibration through real local HTTP requests, reconnect/disconnect cleanup and Wi-Fi failure handling. The native desktop window was opened and visually inspected. Firmware compiled for `esp32:esp32:esp32` with ESP32 core 3.3.12 (937,303 bytes flash, 48,108 bytes globals). No firmware was uploaded and no physical glove or live AP/STA connection was tested.
