// SignGloves — wire protocol shared by the glove firmware and the central hub.
// All structs are packed, little-endian (native ESP32).  Max ESP-NOW payload is 250 bytes.
#pragma once
#include <stdint.h>

namespace sg {

constexpr uint32_t NET_KEY = 0x564C4753u;   // "SGLV" — frames without this key are ignored (cheap isolation
                                            // from other ESP-NOW devices; this is NOT encryption).
constexpr uint8_t  PROTO_VER = 1;

enum PacketType : uint8_t {
  PKT_HELLO  = 1,   // glove -> broadcast : "is a hub on this channel?"
  PKT_BEACON = 2,   // hub   -> broadcast : "I'm here, on this channel"
  PKT_DATA   = 3,   // glove -> hub       : one sensor frame
  PKT_CMD    = 4,   // hub   -> glove     : command
};

enum Hand : uint8_t { HAND_LEFT = 0, HAND_RIGHT = 1, HAND_HUB = 0xFF };

enum DataFlags : uint8_t {
  FLAG_IMU_OK      = 1 << 0,   // MPU6050 responding
  FLAG_ADC_OK      = 1 << 1,   // MCP3008 responding (not all-zero / all-max)
  FLAG_GYRO_CALIB  = 1 << 2,   // glove is currently measuring gyro bias — keep the hand still
  FLAG_BROADCAST   = 1 << 3,   // frame was sent as broadcast (unicast path failed)
};

enum Command : uint8_t {
  CMD_CALIB_GYRO = 1,          // re-measure gyro bias (hold hand still ~1 s)
  CMD_IDENTIFY   = 2,          // blink the on-board LED for 2 s
  CMD_SET_RATE   = 3,          // arg = frames per second (10..100)
};

#pragma pack(push, 1)

struct Header {
  uint32_t key;      // NET_KEY
  uint8_t  type;     // PacketType
  uint8_t  hand;     // Hand
};

struct Hello {
  Header  h;
  uint8_t ver;       // PROTO_VER
};

struct Beacon {
  Header  h;         // h.hand = HAND_HUB
  uint8_t channel;   // Wi-Fi channel the hub is on
  uint8_t ver;
};

// One sensor frame.  Units are chosen so everything fits int16 with useful resolution.
struct Data {
  Header   h;
  uint16_t seq;          // wraps; used for loss statistics
  uint32_t t_ms;         // glove millis()
  uint16_t flex[5];      // MCP3008 CH0..CH4, sum of 4 conversions -> 0..4092 (thumb..pinky in wiring order Flex1..Flex5)
  int16_t  acc[3];       // raw accel, milli-g (x,y,z)
  int16_t  gyro[3];      // bias-corrected gyro, 0.1 deg/s (x,y,z)
  int16_t  grav[3];      // fused gravity direction (unit vector * 10000), body frame — continuous, no angle wrap
  uint8_t  flags;        // DataFlags
};

struct Cmd {
  Header  h;
  uint8_t cmd;
  uint8_t arg;
};

#pragma pack(pop)

static_assert(sizeof(Data) <= 250, "ESP-NOW payload limit");

inline void fillHeader(Header& h, PacketType t, uint8_t hand) {
  h.key = NET_KEY; h.type = t; h.hand = hand;
}
inline bool headerOk(const uint8_t* d, int len, PacketType want) {
  if (len < (int)sizeof(Header)) return false;
  const Header* h = reinterpret_cast<const Header*>(d);
  return h->key == NET_KEY && h->type == want;
}

}  // namespace sg
