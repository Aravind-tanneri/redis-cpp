#include "hashtable.hpp"

#include <cassert>

uint64_t str_hash(std::string_view sv) {
  // 64-bit FNV-1a hash
  uint64_t h = 0xcbf29ce484222325ULL;
  for (unsigned char c : sv) {
    h ^= c;
    h *= 0x100000001b3ULL;
  }
  return h;
}

void HTab::init(size_t capacity) {
  assert(capacity > 0 && ((capacity - 1) & capacity) == 0);
  buckets.assign(capacity, nullptr);
  mask = capacity - 1;
  size = 0;
}

void HTab::insert(HNode* node) {
  size_t pos = node->hcode & mask;
  node->next = buckets[pos];
  buckets[pos] = node;
  ++size;
}

HNode** HTab::lookup(const HNode* key, bool (*eq)(const HNode*, const HNode*)) {
  if (buckets.empty()) return nullptr;
  size_t pos = key->hcode & mask;
  HNode** from = &buckets[pos];
  while (*from != nullptr) {
    HNode* cur = *from;
    if (cur->hcode == key->hcode && eq(cur, key)) {
      return from;
    }
    from = &cur->next;
  }
  return nullptr;
}

HNode* HTab::detach(HNode** from) {
  HNode* node = *from;
  *from = node->next;
  node->next = nullptr;
  --size;
  return node;
}

void HTab::reset() {
  buckets.clear();
  buckets.shrink_to_fit();
  mask = 0;
  size = 0;
}

void HMap::help_rehashing() {
  size_t work = 0;
  while (work < kRehashingWork && older_.size > 0) {
    HNode** from = &older_.buckets[migrate_pos_];
    if (*from == nullptr) {
      ++migrate_pos_;
      continue;
    }
    newer_.insert(older_.detach(from));
    ++work;
  }
  if (older_.size == 0 && !older_.buckets.empty()) {
    older_.reset();
    migrate_pos_ = 0;
  }
}

void HMap::trigger_rehashing() {
  assert(older_.buckets.empty());
  older_ = std::move(newer_);
  newer_.init((older_.mask + 1) * 2);
  migrate_pos_ = 0;
}

HNode* HMap::lookup(const HNode* key, EqFn eq) {
  help_rehashing();
  HNode** from = newer_.lookup(key, eq);
  if (from == nullptr) {
    from = older_.lookup(key, eq);
  }
  return from ? *from : nullptr;
}

void HMap::insert(HNode* node) {
  if (newer_.buckets.empty()) {
    newer_.init(4);
  }
  newer_.insert(node);

  if (older_.buckets.empty()) {
    size_t threshold = (newer_.mask + 1) * kMaxLoadFactor;
    if (newer_.size >= threshold) {
      trigger_rehashing();
    }
  }
  help_rehashing();
}

HNode* HMap::pop(const HNode* key, EqFn eq) {
  help_rehashing();
  if (HNode** from = newer_.lookup(key, eq)) {
    return newer_.detach(from);
  }
  if (HNode** from = older_.lookup(key, eq)) {
    return older_.detach(from);
  }
  return nullptr;
}

void HMap::clear(DestroyFn destroy_fn) {
  auto clear_tab = [destroy_fn](HTab& tab) {
    for (HNode* node : tab.buckets) {
      while (node != nullptr) {
        HNode* next = node->next;
        node->next = nullptr;
        if (destroy_fn) destroy_fn(node);
        node = next;
      }
    }
    tab.reset();
  };
  clear_tab(newer_);
  clear_tab(older_);
  migrate_pos_ = 0;
}
