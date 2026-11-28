// SignGloves — GLOVE firmware (same binary logic for left and right hand; HAND_ID set by build env).
//
// Hardware (from SignGloves KiCad, lefthand/righthand.kicad_pcb):
//   MCP3008 10-bit ADC on VSPI : CS=GPIO5  CLK=GPIO18  DOUT(MISO)=GPIO19  DIN(MOSI)=GPIO23
//        CH0..CH4 = Flex1..Flex5   (3V3 -> flex -> node -> 10k -> GND ; resistance rises when bent => value rises)
//   MPU6050 on I2C            : SDA=GPIO21  SCL=GPIO22  (addr 0x68, AD0 floating/low; 0x69 also probed)
//   On-board LED              : GPIO2
//
// Job: sample 5 flex + IMU at 50 Hz, fuse a drift-free gravity vector, stream frames over ESP-NOW to the hub.
// Link: the hub lives on whatever Wi-Fi channel its router uses, so the glove scans channels 1..13 sending
//       HELLO until a hub BEACON answers, then streams unicast (falls back to broadcast if unicast is not ACKed).
#include <Arduino.h>
#include <SPI.h>
#include <Wire.h>
#include <WiFi.h>
#include <esp_now.h>
#include <esp_wifi.h>
#include <math.h>
#include "protocol.h"

#ifndef HAND_ID
#error "Build with -DHAND_ID=0 (left) or -DHAND_ID=1 (right) — use env:glove_left / env:glove_right"
#endif
#if ESP_ARDUINO_VERSION_MAJOR != 2
#error "This firmware is pinned to Arduino-ESP32 2.x (platformio.ini: espressif32@6.9.0)"
#endif

constexpr int PIN_MCP_CS = 5, PIN_SCK = 18, PIN_MISO = 19, PIN_MOSI = 23;
constexpr int PIN_SDA = 21, PIN_SCL = 22;
constexpr int PIN_LED = 2;

constexpr uint32_t BEACON_TIMEOUT_MS = 2500;   // hub beacons every 500 ms
constexpr uint8_t  ADC_OVERSAMPLE    = 4;      // flex value = sum of 4 conversions  -> 0..4092
constexpr float    ACC_TRUST_ALPHA   = 0.02f;  // how hard the accelerometer pulls the gravity estimate
constexpr int      GYRO_CALIB_SAMPLES = 100;

static SPIClass  spi(VSPI);
static const uint8_t BCAST[6] = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};

static volatile bool     linked = false;
static volatile uint32_t lastBeaconMs = 0;
static volatile uint8_t  hubChannel = 1;
static uint8_t           hubMac[6] = {0};
static volatile bool     newHub = false;
static volatile uint8_t  cmdPending = 0, cmdArg = 0;
static volatile uint16_t sendFailStreak = 0;
static bool              useBroadcast = false;
static uint8_t           searchChannel = 1;
static uint32_t          framePeriodUs = 20000;   // 50 Hz

static uint8_t imuAddr = 0;
static bool    imuOk = false;

static uint16_t mcpRead(uint8_t ch) {
  spi.beginTransaction(SPISettings(1000000, MSBFIRST, SPI_MODE0));
  digitalWrite(PIN_MCP_CS, LOW);
  spi.transfer(0x01);                              // start bit
  uint8_t hi = spi.transfer(0x80 | (ch << 4));     // single-ended, channel
  uint8_t lo = spi.transfer(0x00);
  digitalWrite(PIN_MCP_CS, HIGH);
  spi.endTransaction();
  return ((hi & 0x03) << 8) | lo;
}

static bool i2cWrite(uint8_t reg, uint8_t val) {
  Wire.beginTransmission(imuAddr);
  Wire.write(reg); Wire.write(val);
  return Wire.endTransmission() == 0;
}

static bool imuInit() {
  Wire.begin(PIN_SDA, PIN_SCL);
  Wire.setClock(400000);
  for (uint8_t a : {(uint8_t)0x68, (uint8_t)0x69}) {
    Wire.beginTransmission(a);
    if (Wire.endTransmission() == 0) { imuAddr = a; break; }
  }
  if (!imuAddr) return false;
  i2cWrite(0x6B, 0x80); delay(100);                // reset
  bool ok = i2cWrite(0x6B, 0x01);                  // wake, clock = gyro X PLL
  delay(10);
  ok &= i2cWrite(0x1A, 0x03);                      // DLPF ~44 Hz
  ok &= i2cWrite(0x19, 0x04);                      // 200 Hz internal sample rate
  ok &= i2cWrite(0x1B, 0x08);                      // gyro  +-500 dps  (65.5 LSB/dps)
  ok &= i2cWrite(0x1C, 0x08);                      // accel +-4 g      (8192 LSB/g)
  return ok;
}

struct ImuRaw { float ax, ay, az, gx, gy, gz; };    // g, deg/s

static bool imuRead(ImuRaw& r) {
  Wire.beginTransmission(imuAddr);
  Wire.write(0x3B);
  if (Wire.endTransmission(false) != 0) return false;
  if (Wire.requestFrom((int)imuAddr, 14, (int)true) != 14) return false;
  int16_t v[7];
  for (int i = 0; i < 7; i++) { uint8_t h = Wire.read(), l = Wire.read(); v[i] = (int16_t)((h << 8) | l); }
  r.ax = v[0] / 8192.0f; r.ay = v[1] / 8192.0f; r.az = v[2] / 8192.0f;
  r.gx = v[4] / 65.5f;   r.gy = v[5] / 65.5f;   r.gz = v[6] / 65.5f;
  return true;
}

// Body-frame gravity vector g evolves as dg/dt = -w x g (w = angular rate, rad/s); the accelerometer pulls
// it back when |a| ~ 1 g.  Gives pitch+roll without angle wrap-around or gimbal problems.
static float gv[3] = {0, 0, 1};
static float gyroBias[3] = {0, 0, 0};
static bool  calibrating = true;
static int   calibCount = 0;
static float calibSum[3] = {0, 0, 0};

static void startGyroCalib() { calibrating = true; calibCount = 0; calibSum[0] = calibSum[1] = calibSum[2] = 0; }

static void fuse(const ImuRaw& r, float dt, float gyro[3]) {
  gyro[0] = r.gx - gyroBias[0]; gyro[1] = r.gy - gyroBias[1]; gyro[2] = r.gz - gyroBias[2];
  const float D2R = 0.017453293f;
  float wx = gyro[0] * D2R, wy = gyro[1] * D2R, wz = gyro[2] * D2R;
  float nx = gv[0] - (wy * gv[2] - wz * gv[1]) * dt;
  float ny = gv[1] - (wz * gv[0] - wx * gv[2]) * dt;
  float nz = gv[2] - (wx * gv[1] - wy * gv[0]) * dt;
  float am = sqrtf(r.ax * r.ax + r.ay * r.ay + r.az * r.az);
  if (am > 0.8f && am < 1.2f) {                    // trust accel only when it is ~pure gravity
    float k = ACC_TRUST_ALPHA;
    nx = (1 - k) * nx + k * (r.ax / am);
    ny = (1 - k) * ny + k * (r.ay / am);
    nz = (1 - k) * nz + k * (r.az / am);
  }
  float n = sqrtf(nx * nx + ny * ny + nz * nz);
  if (n < 1e-6f) { nx = 0; ny = 0; nz = 1; n = 1; }
  gv[0] = nx / n; gv[1] = ny / n; gv[2] = nz / n;
}

static void handleRecv(const uint8_t* mac, const uint8_t* data, int len) {
  if (sg::headerOk(data, len, sg::PKT_BEACON) && len >= (int)sizeof(sg::Beacon)) {
    const sg::Beacon* b = reinterpret_cast<const sg::Beacon*>(data);
    if (memcmp(hubMac, mac, 6) != 0) { memcpy(hubMac, mac, 6); newHub = true; }
    hubChannel = b->channel;
    lastBeaconMs = millis();
    linked = true;
  } else if (sg::headerOk(data, len, sg::PKT_CMD) && len >= (int)sizeof(sg::Cmd)) {
    const sg::Cmd* c = reinterpret_cast<const sg::Cmd*>(data);
    if (c->h.hand == HAND_ID || c->h.hand == sg::HAND_HUB) { cmdArg = c->arg; cmdPending = c->cmd; }
  }
}
static void onRecv(const uint8_t* mac, const uint8_t* data, int len) { handleRecv(mac, data, len); }
static void onSent(const uint8_t*, esp_now_send_status_t st) {
  if (st == ESP_NOW_SEND_SUCCESS) sendFailStreak = 0; else if (sendFailStreak < 65000) sendFailStreak++;
}

static void addPeer(const uint8_t* mac) {
  if (esp_now_is_peer_exist(mac)) return;
  esp_now_peer_info_t p;
  memset(&p, 0, sizeof p);
  memcpy(p.peer_addr, mac, 6);
  p.channel = 0;                    // 0 = follow the radio's current channel
  p.ifidx = WIFI_IF_STA;
  p.encrypt = false;
  esp_now_add_peer(&p);
}

static void radioInit() {
  WiFi.mode(WIFI_STA);
  WiFi.disconnect();
  esp_wifi_set_ps(WIFI_PS_NONE);                   // modem sleep would make us miss beacons
  if (esp_now_init() != ESP_OK) { delay(500); ESP.restart(); }
  esp_now_register_recv_cb(onRecv);
  esp_now_register_send_cb(onSent);
  addPeer(BCAST);
}

static void ledSet(bool on) { digitalWrite(PIN_LED, on ? HIGH : LOW); }

static void searchHub() {
  linked = false;
  useBroadcast = false;
  uint32_t lastBlink = 0; bool led = false;
  while (!linked) {
    searchChannel = (searchChannel % 13) + 1;
    esp_wifi_set_channel(searchChannel, WIFI_SECOND_CHAN_NONE);
    sg::Hello h;
    sg::fillHeader(h.h, sg::PKT_HELLO, HAND_ID);
    h.ver = sg::PROTO_VER;
    esp_now_send(BCAST, reinterpret_cast<uint8_t*>(&h), sizeof h);
    uint32_t t0 = millis();
    while (!linked && millis() - t0 < 45) delay(1);
    if (millis() - lastBlink > 100) { led = !led; ledSet(led); lastBlink = millis(); }
  }
  searchChannel = hubChannel;
  esp_wifi_set_channel(hubChannel, WIFI_SECOND_CHAN_NONE);
  addPeer(hubMac);
  sendFailStreak = 0;
  lastBeaconMs = millis();
  Serial.printf("[link] hub found on channel %u\n", hubChannel);
}

static uint16_t seq = 0;
static uint32_t nextFrameUs = 0;
static uint32_t identifyUntil = 0;
static bool adcOkFlag = true;

void setup() {
  Serial.begin(115200);
  pinMode(PIN_LED, OUTPUT);
  pinMode(PIN_MCP_CS, OUTPUT);
  digitalWrite(PIN_MCP_CS, HIGH);
  spi.begin(PIN_SCK, PIN_MISO, PIN_MOSI, -1);
  imuOk = imuInit();
  Serial.printf("\nSignGloves glove firmware — %s hand — IMU %s (0x%02X)\n",
                HAND_ID == 0 ? "LEFT" : "RIGHT", imuOk ? "OK" : "MISSING", imuAddr);
  radioInit();
  startGyroCalib();
  nextFrameUs = micros();
}

static void handleCommands() {
  uint8_t c = cmdPending;
  if (!c) return;
  cmdPending = 0;
  switch (c) {
    case sg::CMD_CALIB_GYRO: startGyroCalib(); break;
    case sg::CMD_IDENTIFY:   identifyUntil = millis() + 2000; break;
    case sg::CMD_SET_RATE:
      if (cmdArg >= 10 && cmdArg <= 100) framePeriodUs = 1000000UL / cmdArg;
      break;
  }
}

void loop() {
  if (!linked || (millis() - lastBeaconMs > BEACON_TIMEOUT_MS)) {
    searchHub();
    nextFrameUs = micros();
  }
  if (newHub) { newHub = false; addPeer(hubMac); }
  handleCommands();

  int32_t wait = (int32_t)(nextFrameUs - micros());
  if (wait > 2000) { delay((wait - 1000) / 1000); return; }
  if (wait > 0) { delayMicroseconds(wait); }
  uint32_t now = micros();
  nextFrameUs += framePeriodUs;
  if ((int32_t)(now - nextFrameUs) > (int32_t)(5 * framePeriodUs)) nextFrameUs = now + framePeriodUs;   // fell behind: resync
  float dt = framePeriodUs * 1e-6f;

  sg::Data d;
  memset(&d, 0, sizeof d);
  sg::fillHeader(d.h, sg::PKT_DATA, HAND_ID);
  uint8_t zeros = 0, maxes = 0;
  for (uint8_t ch = 0; ch < 5; ch++) {
    uint16_t sum = 0;
    for (uint8_t k = 0; k < ADC_OVERSAMPLE; k++) sum += mcpRead(ch);
    d.flex[ch] = sum;
    if (sum == 0) zeros++;
    if (sum >= 1023 * ADC_OVERSAMPLE) maxes++;
  }
  adcOkFlag = !(zeros == 5 || maxes == 5);

  ImuRaw r;
  float gyro[3] = {0, 0, 0};
  bool gotImu = imuOk && imuRead(r);
  if (gotImu) {
    if (calibrating) {
      if (fabsf(r.gx) > 40 || fabsf(r.gy) > 40 || fabsf(r.gz) > 40) { calibCount = 0; calibSum[0] = calibSum[1] = calibSum[2] = 0; }
      else {
        calibSum[0] += r.gx; calibSum[1] += r.gy; calibSum[2] += r.gz;
        if (++calibCount >= GYRO_CALIB_SAMPLES) {
          for (int i = 0; i < 3; i++) gyroBias[i] = calibSum[i] / calibCount;
          calibrating = false;
        }
      }
    }
    fuse(r, dt, gyro);
    d.acc[0] = (int16_t)lroundf(r.ax * 1000); d.acc[1] = (int16_t)lroundf(r.ay * 1000); d.acc[2] = (int16_t)lroundf(r.az * 1000);
    for (int i = 0; i < 3; i++) d.gyro[i] = (int16_t)constrain(lroundf(gyro[i] * 10), -32000, 32000);
    for (int i = 0; i < 3; i++) d.grav[i] = (int16_t)lroundf(gv[i] * 10000);
  } else if (imuOk) {
    // transient I2C error: try to recover the bus next frame
    Wire.end(); Wire.begin(PIN_SDA, PIN_SCL); Wire.setClock(400000);
  }
  d.seq = seq++;
  d.t_ms = millis();
  d.flags = (gotImu ? sg::FLAG_IMU_OK : 0) | (adcOkFlag ? sg::FLAG_ADC_OK : 0) |
            (calibrating ? sg::FLAG_GYRO_CALIB : 0) | (useBroadcast ? sg::FLAG_BROADCAST : 0);

  if (!useBroadcast && sendFailStreak > 25) useBroadcast = true;      // unicast not ACKed: fall back
  esp_now_send(useBroadcast ? BCAST : hubMac, reinterpret_cast<uint8_t*>(&d), sizeof d);

  bool led;
  if (millis() < identifyUntil) led = (millis() / 100) % 2;
  else if (calibrating)         led = (millis() / 250) % 2;
  else                          led = (millis() % 2000) < 40;
  ledSet(led);
}
