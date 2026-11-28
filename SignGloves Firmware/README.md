# SignGloves firmware

Two glove nodes (left/right) stream flex + IMU data over ESP-NOW to the central box. The box classifies the sign with
a small neural network, shows it on the OLED and speaks it through the MAX98357A using **Hack Club AI** text-to-speech.
You train it yourself, either on the box (web UI) or on a PC.

```
 left glove  ──ESP-NOW─┐                      ┌─> OLED (SSD1306/SH1106)
 right glove ──ESP-NOW─┴─> central ESP32 ─ML──┼─> MAX98357A + speaker  <── Hack Club AI TTS (cached on SD)
   MCP3008 (5 flex) + MPU6050                 └─> Wi-Fi AP + web UI (record / calibrate / train / settings)
```

## Pin map (read from your KiCad files)

| Board | Part | ESP32 pins |
|---|---|---|
| Glove | MCP3008 (CH0..4 = Flex1..5) | CS 5, CLK 18, MISO 19, MOSI 23 (VSPI) |
| Glove | MPU6050 | SDA 21, SCL 22 (addr 0x68; 0x69 also probed) |
| Hub | OLED 128x64 I2C | SDA 21, SCL 22, addr 0x3C |
| Hub | MAX98357A | BCLK 26, LRC 25, DIN 33 |
| Hub | microSD | CS 4, CLK 18, MISO 19, MOSI 23 |

Pins are constants at the top of `src/glove/main.cpp` and `src/hub/config.h`. The OLED is assumed to be an SSD1306;
if the picture is shifted/garbled (1.3" modules are often SH1106) uncomment `-DOLED_SH1106` in `platformio.ini`.

## Build & flash (PlatformIO)

```bash
pip install platformio
pio run -e glove_left  -t upload     # plug in the LEFT glove ESP32
pio run -e glove_right -t upload     # plug in the RIGHT glove ESP32
pio run -e hub         -t upload     # plug in the central box ESP32
pio device monitor
```
Pinned to Arduino-ESP32 2.0.17 (`espressif32@6.9.0`). Do not bump to Arduino-ESP32 3.x without porting the ESP-NOW callbacks and I2S driver.

## First run

1. Power the hub and both gloves. Gloves find the hub automatically (they scan Wi-Fi channels 1–13; the hub follows
   your router's channel, so no pairing). Glove LED: fast blink = searching, short flash every 2 s = linked.
   Keep each glove still for ~2 s at power-up (gyro zeroing).
2. Join Wi-Fi **SignGloves** (password `signgloves`) and open **http://192.168.4.1**. The OLED also shows the address.
3. **Settings:** enter your router Wi-Fi and your Hack Club AI key (https://ai.hackclub.com → sign in → create key).
   The hub reboots and joins your router (then also reachable at `http://signgloves.local`).
   Speech needs the internet; everything else works offline.
4. **Calibrate** flex sensors (bend all fingers fully for 6 s).
5. **Record** signs: type the word that should be spoken, press Record, get ready during the 3 s countdown,
   perform the sign for 3.5 s. Do 3+ takes per sign, in slightly different hand positions.
   Record a **`_rest`** label with relaxed hands — labels starting with `_` are never spoken, and passing through it
   is what lets you say the same word twice.
6. **Train** on the hub (≈1 min) — or on a PC (below). The OLED then shows recognised signs and the speaker says them.
7. **Pre-cache label voices** once while online: each word is synthesised once, saved to the SD card
   (or flash if there is no card) and afterwards plays instantly and offline.

## Training on a PC (more data, better accuracy)

```bash
pip install -r tools/requirements.txt
python tools/signgloves.py sync --host 192.168.4.1     # pull dataset -> train -> push model
```
Or step by step: `pull`, `train dataset.csv -o model.bin --hidden 48`, `push model.bin`, `inspect model.bin`.
The hub trains on at most 450 samples (RAM limit, balanced subsample); the PC uses the whole dataset (up to 3000 on the hub).
Both write the same `SGM1` model file (`lib/sgcore/mlp.h`).

## How recognition works

* Gloves: 50 Hz, 5 flex (4x oversampled) + IMU. A gravity-direction filter (gyro + accelerometer) gives orientation
  with no angle wrap-around; sent together with gyro rates.
* Hub fuses both hands into 22 channels (flex 0–1 after calibration, gravity xyz, gyro xyz per hand) and keeps a 1 s window.
  66 features: mean, std and start→end change of every channel — so one model handles both static signs (letters)
  and moving signs (words).
* Classifier: 66 → 24..48 ReLU → softmax, z-score inputs. Inference 10 Hz. A sign is accepted when 4 of the last 5
  predictions agree with mean confidence ≥ threshold, and is not repeated until another stable label (e.g. `_rest`) appears.
* Speak mode: *each sign immediately*, or *phrase* (words collected, spoken after a pause).

## Hack Club AI TTS details

Uses the Replicate-compatible proxy documented at https://docs.ai.hackclub.com/guide/replicate.html:
`POST https://ai.hackclub.com/proxy/v1/replicate/models/minimax/speech-02-turbo/predictions` with `Prefer: wait`,
requesting `audio_format: wav, sample_rate: 16000, mono`. The WAV URL in `output` is streamed straight into I2S (no MP3 decoder
needed) and into the cache. Model/voice/rate are in `config.h` and the web UI.

Things I could not verify without your key/hardware — check these first if speech fails (the web UI shows the last TTS error):
* If `Prefer: wait` does not return a finished prediction the firmware polls `…/replicate/predictions/<id>`; that path is the
  standard Replicate one and is assumed to be proxied.
* TLS uses `setInsecure()` (no certificate check) because root CAs rotate. Your API key travels over TLS but the server is not
  authenticated; for hardening embed a CA bundle.
* The web UI has no password (the Wi-Fi AP does). Do not expose the hub to the internet.

## Layout

```
src/glove/        glove firmware (one binary, HAND_ID from build env)
src/hub/          hub: link.cpp (Wi-Fi+ESP-NOW) recog.cpp (window/ML/record/train) audio.cpp (I2S+TTS)
                  ui.cpp (OLED) web.cpp+webpage.h (web UI) store.cpp (dataset) settings.cpp
lib/protocol/     packet format shared by gloves and hub
lib/sgcore/       portable C++: features, MLP + trainer, stabiliser (unit-tested on a PC)
tools/signgloves.py   PC trainer/CLI        test/run_tests.py   host tests (python3 test/run_tests.py)
```

## Status / honesty

* Host tests pass (feature maths vs numpy, model file round trip both ways, trainer convergence, stabiliser, corrupt-model rejection).
* All firmware sources were syntax/type-checked against the real Arduino-ESP32 2.0.17 headers, but I could not run a full
  PlatformIO build or flash hardware, so expect to fix small things on first compile and to tune on real gloves
  (flex orientation, confidence threshold, sign timing).
