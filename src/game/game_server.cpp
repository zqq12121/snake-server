#include "game/game_server.h"

#include <algorithm>
#include <chrono>
#include <iomanip>
#include <sstream>

#include "common/logger.h"
#include "protocol/codec.h"

namespace snake {

GameRulesConfig GameServer::buildRules(const ServerOptions& options) {
  GameRulesConfig cfg{};
  if (options.tick_rate_override > 0) {
    cfg.tick_rate_hz = options.tick_rate_override;
  }
  return cfg;
}

uint64_t GameServer::nowMs() {
  using namespace std::chrono;
  return static_cast<uint64_t>(
      duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count());
}

GameServer::GameServer(ServerOptions options)
    : options_(std::move(options)),
      world_(buildRules(options_), options_.aoi_enabled),
      tcp_server_(options_.host, options_.port, options_.io_threads),
      timing_wheel_(128) {
  heartbeat_timeout_ticks_ = static_cast<size_t>(world_.config().heartbeat_timeout_sec) *
                             static_cast<size_t>(world_.config().tick_rate_hz);

  tcp_server_.setConnectionCallback([this](const TcpConnectionPtr& c) { onTcpConnected(c); });
  tcp_server_.setMessageCallback(
      [this](const TcpConnectionPtr& c, Buffer& b) { onTcpMessage(c, b); });
  tcp_server_.setCloseCallback([this](const TcpConnectionPtr& c) { onTcpClosed(c); });
}

GameServer::~GameServer() { stop(); }

bool GameServer::start() {
  if (running_.exchange(true)) {
    return true;
  }
  if (!tcp_server_.start()) {
    running_.store(false);
    return false;
  }
  logic_thread_ = std::thread([this]() { logicLoop(); });
  LOG_INFO("GameServer started: map=" << world_.config().map_width << "x"
                                      << world_.config().map_height
                                      << ", tick_rate=" << world_.config().tick_rate_hz
                                      << "Hz, aoi=" << (world_.aoiEnabled() ? "ON" : "OFF"));
  return true;
}

void GameServer::stop() {
  if (!running_.exchange(false)) {
    return;
  }
  tcp_server_.stop();
  if (logic_thread_.joinable()) {
    logic_thread_.join();
  }
  LOG_INFO("GameServer stopped cleanly");
}

void GameServer::onTcpConnected(const TcpConnectionPtr& conn) {
  inbound_queue_.push(NetEvent{NetEventType::kConnected, conn->connId(), conn, Frame{}});
}

void GameServer::onTcpMessage(const TcpConnectionPtr& conn, Buffer& buf) {
  while (true) {
    Frame frame;
    const DecodeStatus st = Codec::tryDecode(buf, frame);
    if (st == DecodeStatus::kOk) {
      inbound_queue_.push(
          NetEvent{NetEventType::kPacket, conn->connId(), conn, std::move(frame)});
    } else if (st == DecodeStatus::kIncomplete) {
      break;
    } else {
      LOG_WARN("Invalid protocol frame from conn " << conn->connId() << " (" << conn->peerAddr()
                                                   << "), closing");
      conn->forceClose();
      break;
    }
  }
}

void GameServer::onTcpClosed(const TcpConnectionPtr& conn) {
  inbound_queue_.push(NetEvent{NetEventType::kDisconnected, conn->connId(), conn, Frame{}});
}

void GameServer::scheduleHeartbeatCheck(uint64_t conn_id, size_t delay_ticks) {
  auto it = sessions_.find(conn_id);
  if (it == sessions_.end()) return;

  if (it->second.heartbeat_timer != 0) {
    timing_wheel_.cancel(it->second.heartbeat_timer);
  }
  it->second.heartbeat_timer = timing_wheel_.schedule(delay_ticks, [this, conn_id]() {
    auto sit = sessions_.find(conn_id);
    if (sit == sessions_.end()) return;
    const uint32_t elapsed = world_.currentTick() - sit->second.last_active_tick;
    if (elapsed >= heartbeat_timeout_ticks_) {
      LOG_INFO("Heartbeat timeout for conn " << conn_id << " (player_id=" << sit->second.player_id
                                             << "), closing");
      sit->second.heartbeat_timer = 0;
      sit->second.conn->forceClose();
    } else {
      const size_t remaining = heartbeat_timeout_ticks_ - elapsed;
      sit->second.heartbeat_timer = 0;
      scheduleHeartbeatCheck(conn_id, std::max<size_t>(1, remaining));
    }
  });
}

void GameServer::sendFrame(Session& session, MsgId msg_id, const std::vector<uint8_t>& payload) {
  auto encoded = Codec::encode(msg_id, session.out_seq++, payload);
  metrics_.bytes_sent += encoded.size();
  ++metrics_.packets_sent;
  session.conn->send(std::move(encoded));
}

void GameServer::processNetEvents(std::vector<NetEvent>& events) {
  for (auto& ev : events) {
    switch (ev.type) {
      case NetEventType::kConnected: {
        Session s;
        s.conn_id = ev.conn_id;
        s.conn = ev.conn;
        s.last_active_tick = world_.currentTick();
        sessions_[ev.conn_id] = std::move(s);
        scheduleHeartbeatCheck(ev.conn_id, heartbeat_timeout_ticks_);
        LOG_DEBUG("Session connected: conn=" << ev.conn_id << " peer=" << ev.conn->peerAddr());
        break;
      }
      case NetEventType::kDisconnected: {
        auto it = sessions_.find(ev.conn_id);
        if (it != sessions_.end()) {
          if (it->second.heartbeat_timer != 0) {
            timing_wheel_.cancel(it->second.heartbeat_timer);
          }
          if (it->second.player_id != 0) {
            player_to_conn_.erase(it->second.player_id);
            world_.removePlayer(it->second.player_id);
          }
          sessions_.erase(it);
        }
        LOG_DEBUG("Session closed: conn=" << ev.conn_id);
        break;
      }
      case NetEventType::kPacket: {
        auto it = sessions_.find(ev.conn_id);
        if (it != sessions_.end()) {
          it->second.last_active_tick = world_.currentTick();
          handlePacket(it->second, ev.frame);
        }
        break;
      }
    }
  }
}

void GameServer::handlePacket(Session& session, const Frame& frame) {
  ByteReader reader(frame.payload);

  switch (frame.msg_id) {
    case MsgId::kC2SLogin: {
      std::string name;
      if (!reader.readString(name, 32)) {
        session.conn->forceClose();
        return;
      }
      if (session.player_id == 0) {
        session.player_id = world_.addPlayer(name);
        player_to_conn_[session.player_id] = session.conn_id;
        LOG_INFO("Player joined: id=" << session.player_id << " name=" << name
                                      << " online=" << world_.playerCount());
      }
      ByteWriter resp(16);
      resp.writeU32(session.player_id);
      resp.writeU16(world_.config().map_width);
      resp.writeU16(world_.config().map_height);
      resp.writeU16(world_.config().tick_rate_hz);
      sendFrame(session, MsgId::kS2CLoginResp, resp.data());
      break;
    }

    case MsgId::kC2SHeartbeat: {
      uint64_t client_ts = 0;
      if (!reader.readU64(client_ts)) {
        return;
      }
      ByteWriter pong(16);
      pong.writeU64(client_ts);
      pong.writeU64(nowMs());
      sendFrame(session, MsgId::kS2CHeartbeat, pong.data());
      break;
    }

    case MsgId::kC2SInput: {
      if (session.player_id == 0) return;
      uint8_t dir_raw = 0;
      uint8_t boost_raw = 0;
      if (!reader.readU8(dir_raw) || !reader.readU8(boost_raw) || dir_raw > 3) {
        return;
      }
      world_.setInput(session.player_id, static_cast<Direction>(dir_raw), boost_raw != 0);
      break;
    }

    case MsgId::kC2SRespawn: {
      if (session.player_id == 0) return;
      world_.respawnPlayer(session.player_id);
      break;
    }

    default:
      LOG_DEBUG("Unhandled msg_id=" << static_cast<uint16_t>(frame.msg_id)
                                    << " from conn=" << session.conn_id);
      break;
  }
}

void GameServer::broadcastSnapshots() {
  const size_t total_entities = world_.alivePlayerCount() + world_.foodCount();
  for (auto& kv : sessions_) {
    Session& s = kv.second;
    if (s.player_id == 0) continue;

    ByteWriter snap(512);
    size_t vis_snakes = 0;
    size_t vis_foods = 0;
    world_.buildSnapshotPayload(s.player_id, snap, &vis_snakes, &vis_foods);
    metrics_.visible_entity_sum += (vis_snakes + vis_foods);
    metrics_.full_entity_sum += total_entities;

    sendFrame(s, MsgId::kS2CWorldSnapshot, snap.data());
  }
}

void GameServer::broadcastLeaderboard() {
  ByteWriter lb(256);
  world_.buildLeaderboardPayload(lb);
  for (auto& kv : sessions_) {
    if (kv.second.player_id != 0) {
      sendFrame(kv.second, MsgId::kS2CLeaderboard, lb.data());
    }
  }
}

void GameServer::logicLoop() {
  using Clock = std::chrono::steady_clock;
  const auto tick_interval = std::chrono::microseconds(1000000 / world_.config().tick_rate_hz);
  const uint32_t report_interval_ticks = world_.config().tick_rate_hz * 5;

  std::vector<NetEvent> events;
  events.reserve(256);
  std::vector<DeathEvent> deaths;
  deaths.reserve(32);

  auto next_tick_time = Clock::now();

  while (running_.load(std::memory_order_acquire)) {
    const auto tick_start = Clock::now();

    inbound_queue_.drainTo(events);
    processNetEvents(events);

    world_.step(deaths);
    timing_wheel_.tick();

    // Send death notifications.
    for (const auto& d : deaths) {
      auto cit = player_to_conn_.find(d.victim_id);
      if (cit == player_to_conn_.end()) continue;
      auto sit = sessions_.find(cit->second);
      if (sit == sessions_.end()) continue;

      ByteWriter w(32);
      w.writeU32(d.killer_id);
      w.writeU32(d.final_score);
      w.writeString(d.reason);
      sendFrame(sit->second, MsgId::kS2CPlayerDead, w.data());
    }

    broadcastSnapshots();

    if (world_.currentTick() % world_.config().tick_rate_hz == 0) {
      broadcastLeaderboard();
    }

    const double tick_ms =
        std::chrono::duration<double, std::milli>(Clock::now() - tick_start).count();
    ++metrics_.ticks;
    metrics_.total_tick_ms += tick_ms;
    metrics_.max_tick_ms = std::max(metrics_.max_tick_ms, tick_ms);

    if (metrics_.ticks >= report_interval_ticks) {
      if (!sessions_.empty()) {
        const double avg_ms = metrics_.total_tick_ms / static_cast<double>(metrics_.ticks);
        const double secs =
            static_cast<double>(metrics_.ticks) / static_cast<double>(world_.config().tick_rate_hz);
        const double kbps = (static_cast<double>(metrics_.bytes_sent) / 1024.0) / secs;
        const double aoi_saved_pct =
            metrics_.full_entity_sum > 0
                ? (1.0 - static_cast<double>(metrics_.visible_entity_sum) /
                             static_cast<double>(metrics_.full_entity_sum)) *
                      100.0
                : 0.0;

        std::ostringstream oss;
        oss << std::fixed << std::setprecision(2) << "Metrics: online=" << world_.playerCount()
            << " alive=" << world_.alivePlayerCount() << " tick_avg=" << avg_ms
            << "ms tick_max=" << metrics_.max_tick_ms << "ms tx=" << kbps
            << "KB/s aoi_cull=" << aoi_saved_pct << "%";
        LOG_INFO(oss.str());
      }
      metrics_.reset();
    }

    next_tick_time += tick_interval;
    const auto now = Clock::now();
    if (next_tick_time > now) {
      std::this_thread::sleep_until(next_tick_time);
    } else {
      // Avoid spiral of death if overloaded; resync schedule.
      next_tick_time = now;
    }
  }
}

}  // namespace snake
