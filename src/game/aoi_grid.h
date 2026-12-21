#pragma once

#include <cstdint>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace snake {

// 9-grid Area of Interest (AOI) spatial partitioning manager.
// Reduces broadcast complexity from O(N^2) to O(N * k) where k is local density.
class AoiGrid {
 public:
  AoiGrid(uint16_t map_width, uint16_t map_height, uint16_t cell_size);

  void addSnake(uint32_t player_id, uint16_t x, uint16_t y);
  void moveSnake(uint32_t player_id, uint16_t new_x, uint16_t new_y);
  void removeSnake(uint32_t player_id);

  void addFood(uint32_t food_id, uint16_t x, uint16_t y);
  void removeFood(uint32_t food_id);

  // Queries entities in the 3x3 grid neighborhood centered on (x, y).
  void queryNearbySnakes(uint16_t x, uint16_t y, std::vector<uint32_t>& out) const;
  void queryNearbyFoods(uint16_t x, uint16_t y, std::vector<uint32_t>& out) const;

  int cols() const { return cols_; }
  int rows() const { return rows_; }

 private:
  struct Cell {
    std::unordered_set<uint32_t> snakes;
    std::unordered_set<uint32_t> foods;
  };

  int cellIndex(uint16_t x, uint16_t y) const;
  void cellCoords(uint16_t x, uint16_t y, int& cx, int& cy) const;

  uint16_t map_width_;
  uint16_t map_height_;
  uint16_t cell_size_;
  int cols_;
  int rows_;

  std::vector<Cell> cells_;
  std::unordered_map<uint32_t, int> snake_cell_;
  std::unordered_map<uint32_t, int> food_cell_;
};

}  // namespace snake
