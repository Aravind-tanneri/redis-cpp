#pragma once

#include "hashtable.hpp"
#include "heap.hpp"

#include <cstdint>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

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

  size_t size();

 private:
  HNode* lookup_alive(const std::string& key, uint64_t now);
  void remove_entry(HNode* node);

  std::mutex mu_;
  HMap db_;
  MinHeap ttl_heap_;
};

std::string handle_command(const std::vector<std::string>& args, KeyValueStore& store);
