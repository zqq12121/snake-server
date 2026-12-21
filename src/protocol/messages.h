#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

namespace snake {

constexpr uint16_t kProtocolMagic = 0x534E;  // 'S', 'N'
constexpr size_t kFrameHeaderSize = 12;
constexpr uint32_t kMaxPayloadSize = 64 * 1024;  // 64 KiB cap to prevent OOM DoS

enum class MsgId : uint16_t {
  kC2SLogin = 1,
  kS2CLoginResp = 2,
  kC2SHeartbeat = 3,
  kS2CHeartbeat = 4,
  kC2SInput = 5,
  kC2SRespawn = 6,
  kS2CWorldSnapshot = 7,
  kS2CLeaderboard = 8,
  kS2CPlayerDead = 9,
};

enum class Direction : uint8_t {
  kUp = 0,
  kDown = 1,
  kLeft = 2,
  kRight = 3,
};

struct Frame {
  MsgId msg_id{MsgId::kC2SHeartbeat};
  uint32_t seq{0};
  std::vector<uint8_t> payload;
};

}  // namespace snake
