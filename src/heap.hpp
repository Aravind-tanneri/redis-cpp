#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

struct HeapItem {
  uint64_t val = 0;
  size_t* ref = nullptr;
  void* owner = nullptr;
};

// Indexed intrusive min-heap supporting O(log N) update and erase via `ref` (Ch. 13).
class MinHeap {
 public:
  static constexpr size_t kInvalidIdx = static_cast<size_t>(-1);

  size_t size() const { return items_.size(); }
  bool empty() const { return items_.empty(); }
  const HeapItem& top() const { return items_[0]; }
  const HeapItem& at(size_t idx) const { return items_[idx]; }

  void push(uint64_t val, size_t* ref, void* owner);
  void update(size_t pos, uint64_t new_val);
  void erase(size_t pos);

 private:
  void heap_up(size_t pos);
  void heap_down(size_t pos);
  void swap_items(size_t a, size_t b);

  std::vector<HeapItem> items_;
};
