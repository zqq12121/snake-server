#pragma once

#include <cstdint>
#include <deque>
#include <random>
#include <string>
#include <unordered_map>
#include <vector>

#include "game/aoi_grid.h"
#include "game/generated_config.h"
#include "protocol/codec.h"
#include "protocol/messages.h"

namespace snake {

struct Point {
  uint16_t x{0};
  uint16_t y{0};

  bool operator==(const Point& other) const { return x == other.x && y == other.y; }
};

struct Snake {
  uint32_t player_id{0};
  std::string name;
  std::deque<Point> body;  // front() is head
  Direction dir{Direction::kRight};
  Direction next_dir{Direction::kRight};
  bool alive{false};
  bool boosting{false};
  uint32_t boost_ticks{0};
  uint32_t score{0};
  uint32_t pending_growth{0};
  uint32_t death_tick{0};
};

struct Food {
  uint32_t food_id{0};
  uint8_t type_id{1};
  Point pos;
  uint32_t score{10};
  uint32_t growth{1};
};

struct DeathEvent {
  uint32_t victim_id{0};
  uint32_t killer_id{0};
  uint32_t final_score{0};
  std::string reason;
};

struct LeaderboardEntry {
  uint32_t player_id{0};
  std::string name;
  uint32_t score{0};
};

class GameWorld {
 public:
  explicit GameWorld(GameRulesConfig config = GameRulesConfig{}, bool aoi_enabled = true,
                     uint32_t seed = 42);

  uint32_t addPlayer(const std::string& name);
  void removePlayer(uint32_t player_id);
  void setInput(uint32_t player_id, Direction dir, bool boost);
  bool respawnPlayer(uint32_t player_id);

  // Advances world simulation by 1 tick.
  void step(std::vector<DeathEvent>& out_deaths);

  // Serializes a viewer-specific AOI snapshot into ByteWriter.
  void buildSnapshotPayload(uint32_t viewer_id, ByteWriter& out,
                            size_t* out_visible_snakes = nullptr,
                            size_t* out_visible_foods = nullptr) const;

  std::vector<LeaderboardEntry> topLeaderboard() const;
  void buildLeaderboardPayload(ByteWriter& out) const;

  const GameRulesConfig& config() const { return config_; }
  uint32_t currentTick() const { return current_tick_; }
  bool aoiEnabled() const { return aoi_enabled_; }
  size_t playerCount() const { return snakes_.size(); }
  size_t alivePlayerCount() const;
  size_t foodCount() const { return foods_.size(); }

  // Exposed for deterministic testing
  const Snake* findSnake(uint32_t player_id) const;
  uint32_t spawnFoodAt(uint16_t x, uint16_t y, uint8_t type_id);

 private:
  static uint32_t packPos(uint16_t x, uint16_t y) {
    return (static_cast<uint32_t>(x) << 16) | static_cast<uint32_t>(y);
  }
  static bool isOpposite(Direction a, Direction b);
  static bool stepPoint(Point p, Direction d, uint16_t w, uint16_t h, Point& out);

  void spawnSnakeBody(Snake& snake);
  void replenishFood();
  uint8_t pickRandomFoodType();
  void dropDeathFood(const Snake& snake);
  void removeFoodById(uint32_t food_id);

  GameRulesConfig config_;
  bool aoi_enabled_;
  AoiGrid aoi_;
  std::mt19937 rng_;

  uint32_t current_tick_{0};
  uint32_t next_player_id_{1};
  uint32_t next_food_id_{1};

  std::unordered_map<uint32_t, Snake> snakes_;
  std::unordered_map<uint32_t, Food> foods_;
  std::unordered_map<uint32_t, uint32_t> food_pos_to_id_;  // packPos(x, y) -> food_id
};

}  // namespace snake
