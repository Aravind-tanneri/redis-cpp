#pragma once

#include <cstddef>
#include <cstdint>
#include <string_view>
#include <vector>

struct HNode {
  HNode* next = nullptr;
  uint64_t hcode = 0;
};

uint64_t str_hash(std::string_view sv);

struct HTab {
  std::vector<HNode*> buckets;
  size_t mask = 0;
  size_t size = 0;

  void init(size_t capacity);
  void insert(HNode* node);
  HNode** lookup(const HNode* key, bool (*eq)(const HNode*, const HNode*));
  HNode* detach(HNode** from);
  void reset();
};

// Hash map using progressive rehashing across two tables (Ch. 08-08b).
class HMap {
 public:
  using EqFn = bool (*)(const HNode*, const HNode*);
  using DestroyFn = void (*)(HNode*);

  HMap() = default;
  HMap(const HMap&) = delete;
  HMap& operator=(const HMap&) = delete;

  HNode* lookup(const HNode* key, EqFn eq);
  void insert(HNode* node);
  HNode* pop(const HNode* key, EqFn eq);
  void clear(DestroyFn destroy_fn = nullptr);

  size_t size() const { return newer_.size + older_.size; }
  bool is_rehashing() const { return !older_.buckets.empty(); }

 private:
  void help_rehashing();
  void trigger_rehashing();

  static constexpr size_t kMaxLoadFactor = 8;
  static constexpr size_t kRehashingWork = 128;

  HTab newer_;
  HTab older_;
  size_t migrate_pos_ = 0;
};
