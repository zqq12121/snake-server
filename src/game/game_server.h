#pragma once

#include <atomic>
#include <cstdint>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

#include "common/mpsc_queue.h"
#include "game/game_world.h"
#include "net/tcp_server.h"
#include "net/timing_wheel.h"
#include "protocol/messages.h"

namespace snake {

struct ServerOptions {
  std::string host{"0.0.0.0"};
  uint16_t port{9000};
  int io_threads{2};
  bool aoi_enabled{true};
  uint16_t tick_rate_override{0};
};

// Orchestrates Multi-Reactor network I/O threads with a single-threaded fixed-tick
// game logic thread via MpscQueue and TimingWheel.
class GameServer {
 public:
  explicit GameServer(ServerOptions options);
  ~GameServer();

  GameServer(const GameServer&) = delete;
  GameServer& operator=(const GameServer&) = delete;

  bool start();
  void stop();

  uint16_t boundPort() const { return tcp_server_.boundPort(); }

 private:
  enum class NetEventType {
    kConnected,
    kDisconnected,
    kPacket,
  };

  struct NetEvent {
    NetEventType type;
    uint64_t conn_id;
    TcpConnectionPtr conn;
    Frame frame;
  };

  struct Session {
    uint64_t conn_id{0};
    TcpConnectionPtr conn;
    uint32_t player_id{0};
    uint32_t last_active_tick{0};
    TimingWheel::TimerId heartbeat_timer{0};
    uint32_t out_seq{1};
  };

  struct TickMetrics {
    uint64_t ticks{0};
    double total_tick_ms{0.0};
    double max_tick_ms{0.0};
    uint64_t bytes_sent{0};
    uint64_t packets_sent{0};
    uint64_t visible_entity_sum{0};
    uint64_t full_entity_sum{0};

    void reset() {
      ticks = 0;
      total_tick_ms = 0.0;
      max_tick_ms = 0.0;
      bytes_sent = 0;
      packets_sent = 0;
      visible_entity_sum = 0;
      full_entity_sum = 0;
    }
  };

  static GameRulesConfig buildRules(const ServerOptions& options);
  static uint64_t nowMs();

  void onTcpConnected(const TcpConnectionPtr& conn);
  void onTcpMessage(const TcpConnectionPtr& conn, Buffer& buf);
  void onTcpClosed(const TcpConnectionPtr& conn);

  void logicLoop();
  void processNetEvents(std::vector<NetEvent>& events);
  void handlePacket(Session& session, const Frame& frame);
  void scheduleHeartbeatCheck(uint64_t conn_id, size_t delay_ticks);
  void sendFrame(Session& session, MsgId msg_id, const std::vector<uint8_t>& payload);
  void broadcastSnapshots();
  void broadcastLeaderboard();

  ServerOptions options_;
  GameWorld world_;
  TcpServer tcp_server_;
  TimingWheel timing_wheel_;
  MpscQueue<NetEvent> inbound_queue_;

  std::atomic<bool> running_{false};
  std::thread logic_thread_;

  // Owned exclusively by logic_thread_ (lock-free access in game loop).
  std::unordered_map<uint64_t, Session> sessions_;
  std::unordered_map<uint32_t, uint64_t> player_to_conn_;
  size_t heartbeat_timeout_ticks_{150};
  TickMetrics metrics_;
};

}  // namespace snake
