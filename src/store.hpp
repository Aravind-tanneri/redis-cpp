#pragma once

#include "hashtable.hpp"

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

  void set(const std::string& key, std::string value);
  std::optional<std::string> get(const std::string& key);
  long long del(const std::vector<std::string>& keys, size_t start_idx);
  size_t size();

 private:
  std::mutex mu_;
  HMap db_;
};

std::string handle_command(const std::vector<std::string>& args, KeyValueStore& store);
