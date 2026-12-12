#pragma once

#include "hashtable.hpp"
#include "heap.hpp"
#include "thread_pool.hpp"
#include "zset.hpp"

#include <cstdint>
#include <mutex>
#include <optional>
#include <string>
#include <utility>
#include <vector>

enum class StoreStatus { Ok, NotFound, WrongType };

struct ZAddResult {
  StoreStatus status = StoreStatus::Ok;
  long long added = 0;
};

struct ZRemResult {
  StoreStatus status = StoreStatus::Ok;
  long long removed = 0;
};

struct ZScoreResult {
  StoreStatus status = StoreStatus::Ok;
  std::optional<double> score;
};

struct ZCardResult {
  StoreStatus status = StoreStatus::Ok;
  long long count = 0;
};

struct ZRankResult {
  StoreStatus status = StoreStatus::Ok;
  std::optional<size_t> rank;
};

struct ZRangeResult {
  StoreStatus status = StoreStatus::Ok;
  std::vector<std::pair<std::string, double>> items;
};

class KeyValueStore {
 public:
  KeyValueStore() = default;
  ~KeyValueStore();

  KeyValueStore(const KeyValueStore&) = delete;
  KeyValueStore& operator=(const KeyValueStore&) = delete;

  void set(const std::string& key, std::string value,
           std::optional<int64_t> ttl_ms = std::nullopt);
  std::optional<std::string> get(const std::string& key);
  long long del(const std::vector<std::string>& keys, size_t start_idx);

  bool expire(const std::string& key, int64_t ttl_ms);
  long long pttl(const std::string& key);
  bool persist(const std::string& key);
  size_t expire_due_keys(size_t max_work = 64);

  ZAddResult zadd(const std::string& key,
                  const std::vector<std::pair<double, std::string>>& items);
  ZRemResult zrem(const std::string& key,
                  const std::vector<std::string>& members,
                  size_t start_idx);
  ZScoreResult zscore(const std::string& key, const std::string& member);
  ZCardResult zcard(const std::string& key);
  ZRankResult zrank(const std::string& key, const std::string& member);
  ZRangeResult zrange(const std::string& key, int64_t start, int64_t stop);
  ZRangeResult zquery(const std::string& key, double score,
                      const std::string& name, int64_t offset, size_t limit);

  size_t size();

 private:
  HNode* lookup_alive(const std::string& key, uint64_t now);
  void remove_entry(HNode* node);

  static constexpr size_t kLargeContainerSize = 1000;

  std::mutex mu_;
  ThreadPool cleanup_pool_{2};
  HMap db_;
  MinHeap ttl_heap_;
};

std::string handle_command(const std::vector<std::string>& args, KeyValueStore& store);
