#include "game/aoi_grid.h"

#include <algorithm>

namespace snake {

AoiGrid::AoiGrid(uint16_t map_width, uint16_t map_height, uint16_t cell_size)
    : map_width_(map_width),
      map_height_(map_height),
      cell_size_(std::max<uint16_t>(1, cell_size)),
      cols_(std::max(1, (static_cast<int>(map_width_) + cell_size_ - 1) / cell_size_)),
      rows_(std::max(1, (static_cast<int>(map_height_) + cell_size_ - 1) / cell_size_)),
      cells_(static_cast<size_t>(cols_ * rows_)) {}

void AoiGrid::cellCoords(uint16_t x, uint16_t y, int& cx, int& cy) const {
  cx = std::clamp(static_cast<int>(x) / static_cast<int>(cell_size_), 0, cols_ - 1);
  cy = std::clamp(static_cast<int>(y) / static_cast<int>(cell_size_), 0, rows_ - 1);
}

int AoiGrid::cellIndex(uint16_t x, uint16_t y) const {
  int cx = 0;
  int cy = 0;
  cellCoords(x, y, cx, cy);
  return cy * cols_ + cx;
}

void AoiGrid::addSnake(uint32_t player_id, uint16_t x, uint16_t y) {
  removeSnake(player_id);
  const int idx = cellIndex(x, y);
  cells_[static_cast<size_t>(idx)].snakes.insert(player_id);
  snake_cell_[player_id] = idx;
}

void AoiGrid::moveSnake(uint32_t player_id, uint16_t new_x, uint16_t new_y) {
  const int new_idx = cellIndex(new_x, new_y);
  auto it = snake_cell_.find(player_id);
  if (it == snake_cell_.end()) {
    cells_[static_cast<size_t>(new_idx)].snakes.insert(player_id);
    snake_cell_[player_id] = new_idx;
    return;
  }
  if (it->second == new_idx) {
    return;
  }
  cells_[static_cast<size_t>(it->second)].snakes.erase(player_id);
  cells_[static_cast<size_t>(new_idx)].snakes.insert(player_id);
  it->second = new_idx;
}

void AoiGrid::removeSnake(uint32_t player_id) {
  auto it = snake_cell_.find(player_id);
  if (it == snake_cell_.end()) {
    return;
  }
  cells_[static_cast<size_t>(it->second)].snakes.erase(player_id);
  snake_cell_.erase(it);
}

void AoiGrid::addFood(uint32_t food_id, uint16_t x, uint16_t y) {
  removeFood(food_id);
  const int idx = cellIndex(x, y);
  cells_[static_cast<size_t>(idx)].foods.insert(food_id);
  food_cell_[food_id] = idx;
}

void AoiGrid::removeFood(uint32_t food_id) {
  auto it = food_cell_.find(food_id);
  if (it == food_cell_.end()) {
    return;
  }
  cells_[static_cast<size_t>(it->second)].foods.erase(food_id);
  food_cell_.erase(it);
}

void AoiGrid::queryNearbySnakes(uint16_t x, uint16_t y, std::vector<uint32_t>& out) const {
  out.clear();
  int cx = 0;
  int cy = 0;
  cellCoords(x, y, cx, cy);

  const int min_x = std::max(0, cx - 1);
  const int max_x = std::min(cols_ - 1, cx + 1);
  const int min_y = std::max(0, cy - 1);
  const int max_y = std::min(rows_ - 1, cy + 1);

  for (int gy = min_y; gy <= max_y; ++gy) {
    for (int gx = min_x; gx <= max_x; ++gx) {
      const auto& bucket = cells_[static_cast<size_t>(gy * cols_ + gx)].snakes;
      out.insert(out.end(), bucket.begin(), bucket.end());
    }
  }
}

void AoiGrid::queryNearbyFoods(uint16_t x, uint16_t y, std::vector<uint32_t>& out) const {
  out.clear();
  int cx = 0;
  int cy = 0;
  cellCoords(x, y, cx, cy);

  const int min_x = std::max(0, cx - 1);
  const int max_x = std::min(cols_ - 1, cx + 1);
  const int min_y = std::max(0, cy - 1);
  const int max_y = std::min(rows_ - 1, cy + 1);

  for (int gy = min_y; gy <= max_y; ++gy) {
    for (int gx = min_x; gx <= max_x; ++gx) {
      const auto& bucket = cells_[static_cast<size_t>(gy * cols_ + gx)].foods;
      out.insert(out.end(), bucket.begin(), bucket.end());
    }
  }
}

}  // namespace snake
