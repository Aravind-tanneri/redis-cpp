#include "heap.hpp"

#include <cassert>
#include <utility>

void MinHeap::swap_items(size_t a, size_t b) {
  if (a == b) return;
  std::swap(items_[a], items_[b]);
  if (items_[a].ref) *items_[a].ref = a;
  if (items_[b].ref) *items_[b].ref = b;
}

void MinHeap::heap_up(size_t pos) {
  while (pos > 0) {
    size_t parent = (pos - 1) / 2;
    if (items_[parent].val <= items_[pos].val) break;
    swap_items(pos, parent);
    pos = parent;
  }
}

void MinHeap::heap_down(size_t pos) {
  size_t n = items_.size();
  while (true) {
    size_t left = pos * 2 + 1;
    size_t right = left + 1;
    size_t smallest = pos;

    if (left < n && items_[left].val < items_[smallest].val) {
      smallest = left;
    }
    if (right < n && items_[right].val < items_[smallest].val) {
      smallest = right;
    }
    if (smallest == pos) break;

    swap_items(pos, smallest);
    pos = smallest;
  }
}

void MinHeap::push(uint64_t val, size_t* ref, void* owner) {
  size_t pos = items_.size();
  items_.push_back(HeapItem{val, ref, owner});
  if (ref) *ref = pos;
  heap_up(pos);
}

void MinHeap::update(size_t pos, uint64_t new_val) {
  assert(pos < items_.size());
  uint64_t old_val = items_[pos].val;
  items_[pos].val = new_val;
  if (new_val < old_val) {
    heap_up(pos);
  } else if (new_val > old_val) {
    heap_down(pos);
  }
}

void MinHeap::erase(size_t pos) {
  assert(pos < items_.size());
  size_t last = items_.size() - 1;
  size_t* removed_ref = items_[pos].ref;

  if (pos != last) {
    items_[pos] = items_[last];
    if (items_[pos].ref) *items_[pos].ref = pos;
  }
  items_.pop_back();
  if (removed_ref) *removed_ref = kInvalidIdx;

  if (pos < items_.size()) {
    heap_up(pos);
    heap_down(pos);
  }
}
