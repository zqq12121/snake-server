#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>

#include <algorithm>
#include <chrono>
#include <csignal>
#include <cstring>
#include <iostream>
#include <string>
#include <thread>
#include <vector>

#include "common/logger.h"
#include "game/aoi_grid.h"
#include "game/game_server.h"
#include "game/game_world.h"
#include "net/buffer.h"
#include "net/timing_wheel.h"
#include "protocol/codec.h"

namespace {

int g_failures = 0;

#define EXPECT_TRUE(cond)                                                                      \
  do {                                                                                         \
    if (!(cond)) {                                                                             \
      std::cerr << "[FAIL] " << __FILE__ << ":" << __LINE__ << " EXPECT_TRUE(" #cond ")\n";   \
      ++g_failures;                                                                            \
    }                                                                                          \
  } while (0)

#define EXPECT_EQ(a, b)                                                                        \
  do {                                                                                         \
    const auto _a = (a);                                                                       \
    const auto _b = (b);                                                                       \
    if (!(_a == _b)) {                                                                         \
      std::cerr << "[FAIL] " << __FILE__ << ":" << __LINE__ << " EXPECT_EQ(" #a ", " #b        \
                << ") got " << _a << " vs " << _b << "\n";                                     \
      ++g_failures;                                                                            \
    }                                                                                          \
  } while (0)

void testBuffer() {
  snake::Buffer buf(16);
  EXPECT_EQ(buf.readableBytes(), 0u);

  std::string part1(12, 'A');
  buf.append(part1);
  EXPECT_EQ(buf.readableBytes(), 12u);

  buf.retrieve(8);
  EXPECT_EQ(buf.readableBytes(), 4u);
  EXPECT_EQ(buf.prependableBytes(), 8u);

  // Should compact internally without reallocating
  std::string part2(10, 'B');
  buf.append(part2);
  EXPECT_EQ(buf.readableBytes(), 14u);
  EXPECT_EQ(std::string(buf.peek(), 4), "AAAA");
  EXPECT_EQ(std::string(buf.peek() + 4, 10), part2);

  // Should grow beyond initial capacity cleanly
  std::string big(100, 'C');
  buf.append(big);
  EXPECT_EQ(buf.readableBytes(), 114u);
  buf.retrieveAll();
  EXPECT_EQ(buf.readableBytes(), 0u);
}

void testCodecStickyPartialAndInvalid() {
  snake::ByteWriter w1;
  w1.writeString("Alice");
  auto raw1 = snake::Codec::encode(snake::MsgId::kC2SLogin, 101, w1.data());

  snake::ByteWriter w2;
  w2.writeU64(9876543210ULL);
  auto raw2 = snake::Codec::encode(snake::MsgId::kC2SHeartbeat, 102, w2.data());

  // 1) Partial frame feeding (byte by byte)
  snake::Buffer buf;
  snake::Frame out;
  for (size_t i = 0; i + 1 < raw1.size(); ++i) {
    buf.append(&raw1[i], 1);
    EXPECT_TRUE(snake::Codec::tryDecode(buf, out) == snake::DecodeStatus::kIncomplete);
  }
  buf.append(&raw1.back(), 1);
  EXPECT_TRUE(snake::Codec::tryDecode(buf, out) == snake::DecodeStatus::kOk);
  EXPECT_TRUE(out.msg_id == snake::MsgId::kC2SLogin);
  EXPECT_EQ(out.seq, 101u);

  snake::ByteReader r1(out.payload);
  std::string name;
  EXPECT_TRUE(r1.readString(name));
  EXPECT_EQ(name, "Alice");

  // 2) Sticky frames (two frames concatenated in one buffer)
  buf.append(raw1);
  buf.append(raw2);
  EXPECT_TRUE(snake::Codec::tryDecode(buf, out) == snake::DecodeStatus::kOk);
  EXPECT_EQ(out.seq, 101u);
  EXPECT_TRUE(snake::Codec::tryDecode(buf, out) == snake::DecodeStatus::kOk);
  EXPECT_EQ(out.seq, 102u);
  EXPECT_EQ(buf.readableBytes(), 0u);

  // 3) Invalid magic rejected
  std::vector<uint8_t> bad_magic(12, 0xFF);
  buf.append(bad_magic);
  EXPECT_TRUE(snake::Codec::tryDecode(buf, out) == snake::DecodeStatus::kInvalid);
  buf.retrieveAll();

  // 4) Oversized payload length rejected (OOM DoS protection)
  snake::ByteWriter oversized;
  oversized.writeU16(snake::kProtocolMagic);
  oversized.writeU16(1);
  oversized.writeU32(1);
  oversized.writeU32(snake::kMaxPayloadSize + 1);
  buf.append(oversized.data());
  EXPECT_TRUE(snake::Codec::tryDecode(buf, out) == snake::DecodeStatus::kInvalid);
}

void testTimingWheel() {
  snake::TimingWheel wheel(8);
  std::vector<int> fired;

  wheel.schedule(1, [&]() { fired.push_back(1); });
  wheel.schedule(8, [&]() { fired.push_back(8); });
  auto cancelled_id = wheel.schedule(3, [&]() { fired.push_back(999); });
  // Multi-round timer (delay > num_slots)
  wheel.schedule(11, [&]() {
    fired.push_back(11);
    // Scheduling from inside a callback must be safe
    wheel.schedule(2, [&]() { fired.push_back(13); });
  });

  EXPECT_TRUE(wheel.cancel(cancelled_id));
  EXPECT_TRUE(!wheel.cancel(cancelled_id));

  for (int t = 1; t <= 13; ++t) {
    wheel.tick();
    if (t == 1) EXPECT_EQ(fired.size(), 1u);
    if (t == 3) EXPECT_EQ(fired.size(), 1u);  // cancelled did not fire
    if (t == 8) EXPECT_EQ(fired.size(), 2u);
    if (t == 11) EXPECT_EQ(fired.size(), 3u);
    if (t == 13) EXPECT_EQ(fired.size(), 4u);
  }

  std::vector<int> expected = {1, 8, 11, 13};
  EXPECT_TRUE(fired == expected);
  EXPECT_EQ(wheel.activeCount(), 0u);
}

void testAoiGrid() {
  snake::AoiGrid aoi(100, 100, 10);
  aoi.addSnake(1, 5, 5);    // cell (0,0)
  aoi.addSnake(2, 15, 12);  // cell (1,1) -> adjacent to (0,0)
  aoi.addSnake(3, 55, 55);  // cell (5,5) -> far away

  std::vector<uint32_t> near;
  aoi.queryNearbySnakes(5, 5, near);
  std::sort(near.begin(), near.end());
  EXPECT_EQ(near.size(), 2u);
  EXPECT_EQ(near[0], 1u);
  EXPECT_EQ(near[1], 2u);

  // Move snake 3 into adjacent cell (1,0)
  aoi.moveSnake(3, 18, 2);
  aoi.queryNearbySnakes(5, 5, near);
  std::sort(near.begin(), near.end());
  EXPECT_EQ(near.size(), 3u);

  aoi.removeSnake(2);
  aoi.queryNearbySnakes(5, 5, near);
  EXPECT_EQ(near.size(), 2u);
}

void testGameWorldMechanics() {
  snake::GameRulesConfig cfg;
  cfg.map_width = 40;
  cfg.map_height = 40;
  cfg.aoi_cell_size = 10;
  cfg.initial_snake_len = 4;
  cfg.max_food_count = 0;  // Disable random food for deterministic testing
  cfg.respawn_delay_ticks = 3;

  snake::GameWorld world(cfg, true, 123);
  const uint32_t p1 = world.addPlayer("Hero");
  const auto* s1 = world.findSnake(p1);
  EXPECT_TRUE(s1 != nullptr);
  EXPECT_TRUE(s1->alive);
  EXPECT_EQ(s1->body.size(), 4u);

  // 180-degree opposite turn (Right -> Left) must be ignored
  world.setInput(p1, snake::Direction::kLeft, false);
  const auto head_before = s1->body.front();

  // Place a golden berry (type 2: score 30, growth 2) directly ahead
  world.spawnFoodAt(static_cast<uint16_t>(head_before.x + 1), head_before.y, 2);

  std::vector<snake::DeathEvent> deaths;
  world.step(deaths);
  EXPECT_TRUE(deaths.empty());
  s1 = world.findSnake(p1);
  EXPECT_EQ(s1->body.front().x, static_cast<uint16_t>(head_before.x + 1));
  EXPECT_EQ(s1->score, 30u);

  // Next 2 ticks apply pending growth (+2 segments)
  world.step(deaths);
  world.step(deaths);
  s1 = world.findSnake(p1);
  EXPECT_EQ(s1->body.size(), 6u);

  // Drive straight into right wall until death
  bool died = false;
  for (int i = 0; i < 50; ++i) {
    world.step(deaths);
    if (!deaths.empty()) {
      died = true;
      EXPECT_EQ(deaths[0].victim_id, p1);
      EXPECT_EQ(deaths[0].reason, "hit_wall");
      break;
    }
  }
  EXPECT_TRUE(died);
  EXPECT_TRUE(!world.findSnake(p1)->alive);
  EXPECT_TRUE(world.foodCount() > 0u);  // Death dropped food

  // Respawn blocked during cooldown, allowed afterwards
  EXPECT_TRUE(!world.respawnPlayer(p1));
  for (int i = 0; i < 3; ++i) {
    world.step(deaths);
  }
  EXPECT_TRUE(world.respawnPlayer(p1));
  EXPECT_TRUE(world.findSnake(p1)->alive);
}

void testServerLoopbackIntegration() {
  snake::Logger::instance().setLevel(snake::LogLevel::kError);
  snake::ServerOptions opts;
  opts.host = "127.0.0.1";
  opts.port = 0;  // Ephemeral port
  opts.io_threads = 2;
  opts.tick_rate_override = 20;

  snake::GameServer server(opts);
  EXPECT_TRUE(server.start());
  const uint16_t port = server.boundPort();
  EXPECT_TRUE(port > 0);

  int fd = ::socket(AF_INET, SOCK_STREAM, 0);
  EXPECT_TRUE(fd >= 0);

  sockaddr_in addr{};
  addr.sin_family = AF_INET;
  addr.sin_port = htons(port);
  ::inet_pton(AF_INET, "127.0.0.1", &addr.sin_addr);
  EXPECT_EQ(::connect(fd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)), 0);

  // Send Login + Heartbeat back-to-back (sticky write)
  snake::ByteWriter login_w;
  login_w.writeString("Tester");
  auto login_pkt = snake::Codec::encode(snake::MsgId::kC2SLogin, 1, login_w.data());

  snake::ByteWriter hb_w;
  hb_w.writeU64(424242ULL);
  auto hb_pkt = snake::Codec::encode(snake::MsgId::kC2SHeartbeat, 2, hb_w.data());

  std::vector<uint8_t> combined = login_pkt;
  combined.insert(combined.end(), hb_pkt.begin(), hb_pkt.end());
  EXPECT_EQ(::send(fd, combined.data(), combined.size(), 0),
            static_cast<ssize_t>(combined.size()));

  struct timeval tv{};
  tv.tv_sec = 2;
  ::setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));

  snake::Buffer rx;
  bool got_login = false;
  bool got_hb = false;
  bool got_snap = false;

  const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
  while (!(got_login && got_hb && got_snap) && std::chrono::steady_clock::now() < deadline) {
    int err = 0;
    ssize_t n = rx.readFd(fd, err);
    if (n <= 0) break;
    snake::Frame f;
    while (snake::Codec::tryDecode(rx, f) == snake::DecodeStatus::kOk) {
      if (f.msg_id == snake::MsgId::kS2CLoginResp) {
        got_login = true;
      } else if (f.msg_id == snake::MsgId::kS2CHeartbeat) {
        snake::ByteReader r(f.payload);
        uint64_t ts = 0;
        EXPECT_TRUE(r.readU64(ts));
        EXPECT_EQ(ts, 424242ULL);
        got_hb = true;
      } else if (f.msg_id == snake::MsgId::kS2CWorldSnapshot) {
        got_snap = true;
      }
    }
  }

  EXPECT_TRUE(got_login);
  EXPECT_TRUE(got_hb);
  EXPECT_TRUE(got_snap);

  ::close(fd);
  server.stop();
}

}  // namespace

int main() {
  std::signal(SIGPIPE, SIG_IGN);

  struct TestCase {
    const char* name;
    void (*fn)();
  };

  const TestCase suite[] = {
      {"Buffer", testBuffer},
      {"CodecStickyPartialAndInvalid", testCodecStickyPartialAndInvalid},
      {"TimingWheel", testTimingWheel},
      {"AoiGrid", testAoiGrid},
      {"GameWorldMechanics", testGameWorldMechanics},
      {"ServerLoopbackIntegration", testServerLoopbackIntegration},
  };

  for (const auto& tc : suite) {
    const int before = g_failures;
    tc.fn();
    if (g_failures == before) {
      std::cout << "[PASS] " << tc.name << "\n";
    } else {
      std::cout << "[FAIL] " << tc.name << "\n";
    }
  }

  if (g_failures == 0) {
    std::cout << "All " << (sizeof(suite) / sizeof(suite[0])) << " test suites passed.\n";
    return 0;
  }
  std::cerr << g_failures << " assertion(s) failed.\n";
  return 1;
}
