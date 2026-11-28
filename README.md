# SignGloves

**A pair of gloves that watch your hands and say what you're signing out loud.**

Flex sensors on every finger, a motion sensor on each wrist, three little ESP32 brains, and a neural network small enough to live on a microcontroller. You sign, the box in front of you shows the word on a screen and says it through a speaker. No phone, no laptop, no camera needed.


## Table of contents

- [Why I made this](#why-i-made-this)
- [What you get](#what-you-get)
- [Using it](#using-it)
- [The hardware](#the-hardware)
- [3D printed cases](#3d-printed-cases)
- [PCBs](#pcbs)
- [Firmware](#firmware)
- [Honest status](#honest-status)
- [Bill of materials](#bill-of-materials)

## Why I made this

Most people can't understand sign language, and most Deaf and hard of hearing people are expected to just deal with that. I wanted to see if I could build something that closes a tiny piece of that gap with parts that cost less than a nice dinner, and that you can teach your own signs instead of being stuck with someone else's vocabulary.

That last part is the whole point. Sign languages differ from country to country, and even person to person. So nothing here is hard-coded: you record your own signs, train the model right on the device, and it learns *your* hands.

(Also, I really wanted to see whether I could get a neural net running on an ESP32 without it catching fire. So far, so good on paper.)

## What you get

- **Two gloves**, one per hand, each with 5 flex sensors, an MPU6050 motion sensor and its own ESP32.
- **A central box** that collects both hands, runs the recognition, shows the result on an OLED and speaks it.
- **A charging box** based on a TP4056 so you aren't swapping batteries in and out like it's 2009.
- **A web UI** the box hosts itself: calibrate, record signs, train, change settings. Works from a phone.
- **Train it anywhere**: on the box (about a minute) or on a PC for better accuracy.
- **Fully wireless gloves** over ESP-NOW. No pairing step, they just find the box.

## How it works (the short version)

```
 left glove  ──ESP-NOW────┐                      ┌─> OLED
 right glove ──ESP-NOW────┴─> central ESP32 ─ML──┼─> MAX98357A + speaker
 MCP3008 (5 flex) + MPU6050                      └─> Wi-Fi AP + web UI
```

1. Each glove reads its 5 flex sensors through an MCP3008 ADC and an MPU6050 at **50 Hz**, mixes the gyro and accelerometer into a clean gravity direction, and fires that to the box over ESP-NOW.
2. The box merges both hands into **22 channels** and keeps a rolling 1-second window.
3. From that window it builds **66 features** (mean, spread and start-to-end change of each channel). That means one model handles both still signs (like letters) and moving ones (like words).
4. A small neural network (66 inputs → 24 to 48 hidden → one output per sign) guesses 10 times a second.
5. A sign only counts when 4 of the last 5 guesses agree with enough confidence, so it doesn't spam words while your hand is in transit.
6. The word goes to the OLED, and a text-to-speech call turns it into audio. Each word is only synthesized once and then cached, so repeat words play instantly and offline.


## Using it

1. Switch on the box and both gloves. Keep each glove still for about 2 seconds so the gyro can zero itself. The glove LED blinks fast while searching and flashes briefly every 2 seconds once linked.
2. On your phone, join the Wi-Fi network **SignGloves** (password `signgloves`) and open **http://192.168.1**. The OLED shows the address too.
3. Go to **Settings** and enter your hoke Wi-Fi nd your Hack Club AI key. The box restarts and comes on `http://signgloves.local`. Speech needs internet, everything else works without it.
4. **Calibrate** the flex sensors:bend every finger all the way for upto 6 seconds.
5. **Record** all your signs. Type the word, and click Record, use the 3 second countdown to get ready. Do minimum 3 takes per sign, make sure to vary your hand positions slightly.
6. Record a label called `_rest` with your hands relaxed. Anything starting with `_` is not spoken, and passing through '_rest' is how you say the same word twice in a row.
7. **Train** on the box, or on your PC.
8. Pre-Cache the voices once online, then sign away (lol).

## Training on a PC (Better)

```python
pip install -r "SignGloves Firmware/tools/requirements.txt"
python "SignGloves Firmware/tools/signgloves.py" sync --host 192.168.4.1
```
This pulls your dataset off the box, trains on the whole thing, and sends the model back. The box can only train upto 450 samples because of RAM (did someone say ram?), but your PC doesn't have that problem.

## The Hardware

Three boards, all powered by the same 30-pin ESP32 DevKit module.

| Board | What's on it? |
| --- | --- |
| Glove PCB (x2) | ESP32, MCP3008, MPU6050, Screw terminals for the flex snsors, LiPo connector |
| Central box PCB | ESP32, 0.96 OLED, MAX98357A amp, MicroSD module, LiPo Connector |
| Charger PCB | TP4056 charging module with a battery screw terminal |

Each flex sensor is with a voltage divider with a 10k resistor, and the MCP3008 reads the midpoint, Bend the finger, resistance goes up, the reading goes up.


## 3D Printed Cases

Each unit has a base and a cover, printed in two parts. The glove cases sits on the back of each hand, the central box lives on a desk.

<table>
  <tr>
    <th align="center">Left glove</th><th align="center">Right glove</th><th align="center">Central box</th>
  </tr>
  <tr>
    <td><img src="images/case-left-exploded.png" alt="Left glove case, exploded"></td>
    <td><img src="images/case-right-exploded.png" alt="Right glove case, exploded"></td>
    <td><img src="images/case-central-exploded.png" alt="Central box case, exploded"></td>
  </tr>
  <tr>
    <td><img src="images/case-left-closed.png" alt="Left glove case, closed"></td>
    <td><img src="images/case-right-closed.png" alt="Right glove case, closed"></td>
    <td><img src="images/case-central-closed.png" alt="Central box case, closed"></td>
  </tr>
</table>

The STL files are in [3D Models](<SignGloves Case>)
You can modify them [here](https://www.tinkercad.com/things/eDGJXiWOXsm-signgloves)

## PCBs

Designed in KiCad. All source files are in [KiCAD Source Files](<SignGloves KiCad>)

### Schematics
<table>
  <tr>
    <th align="center">Left glove</th><th align="center">Right glove</th><th align="center">Central box</th>
  </tr>
  <tr>
    <td><img src="images/schematics_left.png" alt="Left glove schematics, 3D"></td>
    <td><img src="images/schematics_right.png" alt="Right glove schematics, 3D"></td>
    <td><img src="images/schematics_central.png" alt="Central box schematics, 3D"></td>
  </tr>
</table>

### PCB
<td><img src="images/pcb.png" alt="Left glove schematics, 3D"></td>

### 3D View
<table>
  <tr>
    <th align="center">Left glove</th><th align="center">Right glove</th><th align="center">Central box</th>
  </tr>
  <tr>
    <td><img src="images/pcb-lefthand-3d.png" alt="Left glove PCB, 3D"></td>
    <td><img src="images/pcb-righthand-3d.png" alt="Right glove PCB, 3D"></td>
    <td><img src="images/pcb-centralbox-3d.png" alt="Central box PCB, 3D"></td>
  </tr>
</table>

## Firmware

Written for PlatformIO. One glove binary built teice with different hand ID, and the hub firmware.

```python
pip install platformio
cd "SignGloves Firmware"
pio run -e glove_left  -t upload    # left glove plugged in
pio run -e glove_right -t upload    # right glove plugged in
pio run -e hub         -t upload    # central box plugged in
pio device monitor
```

## Honest status
I'm not going to pretend this is more finished than it is.

- The recognition maths, model file format, trainer and stabilizer have host tests (python3 SignGloves\ Firmware/test/run_tests.py) and they pass.
- The firmware was type-checked against the real Arduino-ESP32 2.0.17 headers, but a full PlatformIO build and a flash onto real hardware hasn't been done yet. Expect to fix small things on the first compile.
- Flex sensor orientation, the confidence threshold and sign timing will need tuning on real gloves.
- The text-to-speech path follows the Hack Club AI docs, but hasn't been tested with a live key. If speech fails, the web UI shows the last TTS error.
- The web UI has no password (the Wi-Fi network does). Don't put the box on the open internet.
- TLS for the speech request skips certificate checking. Your key is encrypted in transit, but the server isn't verified.

## Bill of materials
 
Prices in USD. The same list is in `bomshell-bom.csv`.
 
| Item | Qty | Unit | Total | Store |
|---|---|---|---|---|
| Custom PCB prototype (1.6 mm, HASL) | 5 | 5.16 | 25.80 | JLCPCB |
| 10x flex sensors set | 1 | 32.92 | 32.92 | AliExpress |
| MCP3008 ADC | 2 | 2.64 | 5.27 | AliExpress |
| ESP32 Type-C CH340C 30-pin | 3 | 1.55 | 4.65 | AliExpress |
| MPU-6050 accelerometer/gyro module | 2 | 2.15 | 4.30 | duino.lk |
| OLED 0.96" 128x64 I2C | 1 | 2.06 | 2.06 | duino.lk |
| 10k ohm resistors (10 pcs) | 1 | 0.04 | 0.04 | duino.lk |
| 4.7k ohm resistors (10 pcs) | 1 | 0.04 | 0.04 | duino.lk |
| TP4056 Type-C charger module | 1 | 0.28 | 0.28 | duino.lk |
| 250 mAh 3.7 V LiPo (351423P) | 3 | 1.31 | 3.94 | duino.lk |
| Screw terminals | 15 | 0.09 | 1.34 | duino.lk |
| Slide switch, 6-pin | 3 | 0.11 | 0.34 | duino.lk |
| Compression gloves | 2 | 3.67 | 7.34 | AliExpress |
| 3D printing | 1 | 10.00 | 10.00 | Rysera 3DP |
| Brass threaded inserts M3/M4/M5 (10 pcs) | 1 | 0.66 | 0.66 | duino.lk |
| M3 screws and nuts | 10 | 0.01 | 0.07 | duino.lk |
| MAX98357 I2S amplifier | 1 | 1.37 | 1.37 | duino.lk |
| MicroSD card module | 1 | 1.00 | 1.00 | duino.lk |
| | | **Subtotal** | **101.44** | |
| | | Shipping | 28.28 | |
| | | Taxes | 30.00 | |
| | | **Grand total** | **159.72** | |