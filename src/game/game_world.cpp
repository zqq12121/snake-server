#include "game/game_world.h"

#include <algorithm>
#include <unordered_set>

namespace snake {

GameWorld::GameWorld(GameRulesConfig config, bool aoi_enabled, uint32_t seed)
    : config_(config),
      aoi_enabled_(aoi_enabled),
      aoi_(config.map_width, config.map_height, config.aoi_cell_size),
      rng_(seed) {
  replenishFood();
}

bool GameWorld::isOpposite(Direction a, Direction b) {
  return (a == Direction::kUp && b == Direction::kDown) ||
         (a == Direction::kDown && b == Direction::kUp) ||
         (a == Direction::kLeft && b == Direction::kRight) ||
         (a == Direction::kRight && b == Direction::kLeft);
}

bool GameWorld::stepPoint(Point p, Direction d, uint16_t w, uint16_t h, Point& out) {
  int nx = static_cast<int>(p.x);
  int ny = static_cast<int>(p.y);
  switch (d) {
    case Direction::kUp:
      --ny;
      break;
    case Direction::kDown:
      ++ny;
      break;
    case Direction::kLeft:
      --nx;
      break;
    case Direction::kRight:
      ++nx;
      break;
  }
  if (nx < 0 || nx >= static_cast<int>(w) || ny < 0 || ny >= static_cast<int>(h)) {
    return false;
  }
  out = Point{static_cast<uint16_t>(nx), static_cast<uint16_t>(ny)};
  return true;
}

uint32_t GameWorld::addPlayer(const std::string& name) {
  const uint32_t pid = next_player_id_++;
  Snake s;
  s.player_id = pid;
  s.name = name.empty() ? ("Player_" + std::to_string(pid)) : name.substr(0, 24);
  spawnSnakeBody(s);
  const Point head = s.body.front();
  snakes_[pid] = std::move(s);
  aoi_.addSnake(pid, head.x, head.y);
  return pid;
}

void GameWorld::removePlayer(uint32_t player_id) {
  aoi_.removeSnake(player_id);
  snakes_.erase(player_id);
}

void GameWorld::setInput(uint32_t player_id, Direction dir, bool boost) {
  auto it = snakes_.find(player_id);
  if (it == snakes_.end() || !it->second.alive) {
    return;
  }
  if (!isOpposite(it->second.dir, dir)) {
    it->second.next_dir = dir;
  }
  it->second.boosting = boost;
}

bool GameWorld::respawnPlayer(uint32_t player_id) {
  auto it = snakes_.find(player_id);
  if (it == snakes_.end() || it->second.alive) {
    return false;
  }
  if (current_tick_ - it->second.death_tick < config_.respawn_delay_ticks) {
    return false;
  }
  spawnSnakeBody(it->second);
  const Point head = it->second.body.front();
  aoi_.addSnake(player_id, head.x, head.y);
  return true;
}

void GameWorld::spawnSnakeBody(Snake& snake) {
  std::unordered_set<uint32_t> occupied;
  for (const auto& kv : snakes_) {
    if (!kv.second.alive) continue;
    for (const auto& pt : kv.second.body) {
      occupied.insert(packPos(pt.x, pt.y));
    }
  }

  const uint16_t margin = std::max<uint16_t>(config_.initial_snake_len + 2, 4);
  const uint16_t min_x = std::min<uint16_t>(margin, config_.map_width / 2);
  const uint16_t max_x = config_.map_width > margin ? config_.map_width - margin : min_x;
  const uint16_t min_y = std::min<uint16_t>(margin, config_.map_height / 2);
  const uint16_t max_y = config_.map_height > margin ? config_.map_height - margin : min_y;

  std::uniform_int_distribution<uint16_t> dist_x(min_x, std::max(min_x, max_x));
  std::uniform_int_distribution<uint16_t> dist_y(min_y, std::max(min_y, max_y));

  Point head{static_cast<uint16_t>(config_.map_width / 2),
             static_cast<uint16_t>(config_.map_height / 2)};

  for (int attempt = 0; attempt < 32; ++attempt) {
    const uint16_t hx = dist_x(rng_);
    const uint16_t hy = dist_y(rng_);
    bool clear = true;
    for (uint16_t i = 0; i < config_.initial_snake_len; ++i) {
      if (hx < i || occupied.count(packPos(static_cast<uint16_t>(hx - i), hy))) {
        clear = false;
        break;
      }
    }
    if (clear) {
      head = Point{hx, hy};
      break;
    }
  }

  snake.body.clear();
  for (uint16_t i = 0; i < config_.initial_snake_len; ++i) {
    const uint16_t sx = head.x >= i ? static_cast<uint16_t>(head.x - i) : 0;
    snake.body.push_back(Point{sx, head.y});
  }
  snake.dir = Direction::kRight;
  snake.next_dir = Direction::kRight;
  snake.alive = true;
  snake.boosting = false;
  snake.boost_ticks = 0;
  snake.score = 0;
  snake.pending_growth = 0;
}

void GameWorld::step(std::vector<DeathEvent>& out_deaths) {
  out_deaths.clear();
  ++current_tick_;

  // Collect alive player ids in deterministic order.
  std::vector<uint32_t> alive_ids;
  alive_ids.reserve(snakes_.size());
  for (const auto& kv : snakes_) {
    if (kv.second.alive) {
      alive_ids.push_back(kv.first);
    }
  }
  std::sort(alive_ids.begin(), alive_ids.end());

  struct PendingDeath {
    uint32_t victim_id;
    uint32_t killer_id;
    std::string reason;
  };
  std::vector<PendingDeath> pending_deaths;
  std::unordered_set<uint32_t> doomed;

  auto advanceOneSubStep = [&](uint32_t pid) {
    if (doomed.count(pid)) return;
    auto& snake = snakes_[pid];
    if (!snake.alive || snake.body.empty()) return;

    snake.dir = snake.next_dir;
    Point next_head{};
    if (!stepPoint(snake.body.front(), snake.dir, config_.map_width, config_.map_height,
                   next_head)) {
      doomed.insert(pid);
      pending_deaths.push_back(PendingDeath{pid, 0, "hit_wall"});
      return;
    }

    snake.body.push_front(next_head);
    if (snake.pending_growth > 0) {
      --snake.pending_growth;
    } else {
      snake.body.pop_back();
    }

    // Check food consumption at new head.
    const uint32_t head_key = packPos(next_head.x, next_head.y);
    auto food_it = food_pos_to_id_.find(head_key);
    if (food_it != food_pos_to_id_.end()) {
      const uint32_t fid = food_it->second;
      auto f = foods_.find(fid);
      if (f != foods_.end()) {
        snake.score += f->second.score;
        snake.pending_growth += f->second.growth;
      }
      removeFoodById(fid);
    }
  };

  // Phase 1: Move all snakes (boost grants an extra step at the cost of body length).
  for (uint32_t pid : alive_ids) {
    auto& snake = snakes_[pid];
    const bool can_boost =
        snake.boosting && snake.body.size() > static_cast<size_t>(config_.initial_snake_len);
    const int steps = can_boost ? 2 : 1;
    for (int s = 0; s < steps; ++s) {
      advanceOneSubStep(pid);
    }
    if (can_boost && !doomed.count(pid)) {
      ++snake.boost_ticks;
      if (snake.boost_ticks % 3 == 0 &&
          snake.body.size() > static_cast<size_t>(config_.initial_snake_len)) {
        const Point dropped = snake.body.back();
        snake.body.pop_back();
        spawnFoodAt(dropped.x, dropped.y, 4);  // death_drop / boost trail
      }
    } else {
      snake.boost_ticks = 0;
    }
  }

  // Phase 2: Build body-segment occupancy table for O(1) collision checks.
  // Maps packed (x, y) -> owner player_id (excludes heads; head-to-head checked separately).
  std::unordered_map<uint32_t, uint32_t> body_owner;
  std::unordered_map<uint32_t, std::vector<uint32_t>> head_owners;
  for (uint32_t pid : alive_ids) {
    if (doomed.count(pid)) continue;
    const auto& snake = snakes_[pid];
    if (snake.body.empty()) continue;

    head_owners[packPos(snake.body.front().x, snake.body.front().y)].push_back(pid);
    for (size_t i = 1; i < snake.body.size(); ++i) {
      body_owner[packPos(snake.body[i].x, snake.body[i].y)] = pid;
    }
  }

  for (uint32_t pid : alive_ids) {
    if (doomed.count(pid)) continue;
    const auto& snake = snakes_[pid];
    const uint32_t hkey = packPos(snake.body.front().x, snake.body.front().y);

    // Hit another snake's body (or own body)
    auto bit = body_owner.find(hkey);
    if (bit != body_owner.end()) {
      doomed.insert(pid);
      if (bit->second == pid) {
        pending_deaths.push_back(PendingDeath{pid, 0, "hit_self"});
      } else {
        pending_deaths.push_back(PendingDeath{pid, bit->second, "hit_snake"});
      }
      continue;
    }

    // Head-to-head collision: both die
    auto hit = head_owners.find(hkey);
    if (hit != head_owners.end() && hit->second.size() > 1) {
      uint32_t other = 0;
      for (uint32_t cand : hit->second) {
        if (cand != pid) {
          other = cand;
          break;
        }
      }
      doomed.insert(pid);
      pending_deaths.push_back(PendingDeath{pid, other, "head_on_collision"});
    }
  }

  // Phase 3: Apply deaths, award kill bonus, drop food, and update AOI.
  for (const auto& pd : pending_deaths) {
    auto it = snakes_.find(pd.victim_id);
    if (it == snakes_.end() || !it->second.alive) continue;

    Snake& victim = it->second;
    const uint32_t final_score = victim.score;
    victim.alive = false;
    victim.boosting = false;
    victim.death_tick = current_tick_;

    aoi_.removeSnake(victim.player_id);
    dropDeathFood(victim);

    if (pd.killer_id != 0 && pd.killer_id != pd.victim_id) {
      auto kit = snakes_.find(pd.killer_id);
      if (kit != snakes_.end() && kit->second.alive) {
        kit->second.score += 50;
      }
    }

    out_deaths.push_back(DeathEvent{pd.victim_id, pd.killer_id, final_score, pd.reason});
  }

  for (uint32_t pid : alive_ids) {
    auto it = snakes_.find(pid);
    if (it != snakes_.end() && it->second.alive && !it->second.body.empty()) {
      const Point head = it->second.body.front();
      aoi_.moveSnake(pid, head.x, head.y);
    }
  }

  replenishFood();
}

void GameWorld::dropDeathFood(const Snake& snake) {
  for (size_t i = 0; i < snake.body.size(); i += 2) {
    if (foods_.size() >= static_cast<size_t>(config_.max_food_count) + 50) {
      break;
    }
    spawnFoodAt(snake.body[i].x, snake.body[i].y, 4);
  }
}

uint32_t GameWorld::spawnFoodAt(uint16_t x, uint16_t y, uint8_t type_id) {
  if (x >= config_.map_width || y >= config_.map_height) {
    return 0;
  }
  const uint32_t key = packPos(x, y);
  if (food_pos_to_id_.count(key)) {
    return 0;
  }
  const FoodTypeDef* def = findFoodType(type_id);
  if (!def) {
    def = &kFoodTypes[0];
  }

  const uint32_t fid = next_food_id_++;
  Food food;
  food.food_id = fid;
  food.type_id = def->food_id;
  food.pos = Point{x, y};
  food.score = def->score;
  food.growth = def->growth;

  foods_[fid] = food;
  food_pos_to_id_[key] = fid;
  aoi_.addFood(fid, x, y);
  return fid;
}

void GameWorld::removeFoodById(uint32_t food_id) {
  auto it = foods_.find(food_id);
  if (it == foods_.end()) {
    return;
  }
  food_pos_to_id_.erase(packPos(it->second.pos.x, it->second.pos.y));
  aoi_.removeFood(food_id);
  foods_.erase(it);
}

uint8_t GameWorld::pickRandomFoodType() {
  uint32_t total = 0;
  for (const auto& def : kFoodTypes) {
    total += def.spawn_weight;
  }
  if (total == 0) {
    return kFoodTypes[0].food_id;
  }
  std::uniform_int_distribution<uint32_t> dist(0, total - 1);
  uint32_t r = dist(rng_);
  for (const auto& def : kFoodTypes) {
    if (def.spawn_weight == 0) continue;
    if (r < def.spawn_weight) {
      return def.food_id;
    }
    r -= def.spawn_weight;
  }
  return kFoodTypes[0].food_id;
}

void GameWorld::replenishFood() {
  std::uniform_int_distribution<uint16_t> dist_x(0, config_.map_width - 1);
  std::uniform_int_distribution<uint16_t> dist_y(0, config_.map_height - 1);

  int attempts = 0;
  const int max_attempts = static_cast<int>(config_.max_food_count) * 2;
  while (foods_.size() < config_.max_food_count && attempts < max_attempts) {
    ++attempts;
    const uint16_t x = dist_x(rng_);
    const uint16_t y = dist_y(rng_);
    if (food_pos_to_id_.count(packPos(x, y))) {
      continue;
    }
    spawnFoodAt(x, y, pickRandomFoodType());
  }
}

void GameWorld::buildSnapshotPayload(uint32_t viewer_id, ByteWriter& out,
                                     size_t* out_visible_snakes,
                                     size_t* out_visible_foods) const {
  auto viewer_it = snakes_.find(viewer_id);
  const bool self_alive = (viewer_it != snakes_.end() && viewer_it->second.alive);
  const uint32_t self_score = (viewer_it != snakes_.end()) ? viewer_it->second.score : 0;

  uint16_t view_x = config_.map_width / 2;
  uint16_t view_y = config_.map_height / 2;
  if (self_alive && !viewer_it->second.body.empty()) {
    view_x = viewer_it->second.body.front().x;
    view_y = viewer_it->second.body.front().y;
  }

  std::vector<uint32_t> visible_snake_ids;
  std::vector<uint32_t> visible_food_ids;

  if (aoi_enabled_) {
    aoi_.queryNearbySnakes(view_x, view_y, visible_snake_ids);
    aoi_.queryNearbyFoods(view_x, view_y, visible_food_ids);
  } else {
    visible_snake_ids.reserve(snakes_.size());
    for (const auto& kv : snakes_) {
      if (kv.second.alive) visible_snake_ids.push_back(kv.first);
    }
    visible_food_ids.reserve(foods_.size());
    for (const auto& kv : foods_) {
      visible_food_ids.push_back(kv.first);
    }
  }

  if (out_visible_snakes) *out_visible_snakes = visible_snake_ids.size();
  if (out_visible_foods) *out_visible_foods = visible_food_ids.size();

  out.writeU32(current_tick_);
  out.writeU32(viewer_id);
  out.writeU8(self_alive ? 1 : 0);
  out.writeU32(self_score);

  // Filter to existing alive snakes.
  std::vector<const Snake*> visible_snakes;
  visible_snakes.reserve(visible_snake_ids.size());
  for (uint32_t pid : visible_snake_ids) {
    auto it = snakes_.find(pid);
    if (it != snakes_.end() && it->second.alive) {
      visible_snakes.push_back(&it->second);
    }
  }

  out.writeU16(static_cast<uint16_t>(visible_snakes.size()));
  for (const Snake* s : visible_snakes) {
    out.writeU32(s->player_id);
    out.writeString(s->name);
    out.writeU32(s->score);
    out.writeU8(static_cast<uint8_t>(s->dir));
    out.writeU8(s->boosting ? 1 : 0);
    out.writeU16(static_cast<uint16_t>(s->body.size()));
    for (const auto& pt : s->body) {
      out.writeU16(pt.x);
      out.writeU16(pt.y);
    }
  }

  std::vector<const Food*> visible_foods;
  visible_foods.reserve(visible_food_ids.size());
  for (uint32_t fid : visible_food_ids) {
    auto it = foods_.find(fid);
    if (it != foods_.end()) {
      visible_foods.push_back(&it->second);
    }
  }

  out.writeU16(static_cast<uint16_t>(visible_foods.size()));
  for (const Food* f : visible_foods) {
    out.writeU32(f->food_id);
    out.writeU8(f->type_id);
    out.writeU16(f->pos.x);
    out.writeU16(f->pos.y);
  }
}

std::vector<LeaderboardEntry> GameWorld::topLeaderboard() const {
  std::vector<LeaderboardEntry> entries;
  entries.reserve(snakes_.size());
  for (const auto& kv : snakes_) {
    entries.push_back(LeaderboardEntry{kv.second.player_id, kv.second.name, kv.second.score});
  }

  const size_t top_n = std::min<size_t>(config_.leaderboard_top_n, entries.size());
  std::partial_sort(entries.begin(), entries.begin() + static_cast<ptrdiff_t>(top_n), entries.end(),
                    [](const LeaderboardEntry& a, const LeaderboardEntry& b) {
                      if (a.score != b.score) return a.score > b.score;
                      return a.player_id < b.player_id;
                    });
  entries.resize(top_n);
  return entries;
}

void GameWorld::buildLeaderboardPayload(ByteWriter& out) const {
  auto top = topLeaderboard();
  out.writeU32(static_cast<uint32_t>(snakes_.size()));
  out.writeU16(static_cast<uint16_t>(top.size()));
  for (const auto& e : top) {
    out.writeU32(e.player_id);
    out.writeString(e.name);
    out.writeU32(e.score);
  }
}

size_t GameWorld::alivePlayerCount() const {
  size_t count = 0;
  for (const auto& kv : snakes_) {
    if (kv.second.alive) ++count;
  }
  return count;
}

const Snake* GameWorld::findSnake(uint32_t player_id) const {
  auto it = snakes_.find(player_id);
  return it != snakes_.end() ? &it->second : nullptr;
}

}  // namespace snake
