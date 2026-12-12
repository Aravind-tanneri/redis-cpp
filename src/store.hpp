#pragma once

#include <mutex>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

class KeyValueStore {
 public:
  void set(const std::string& key, std::string value);
  std::optional<std::string> get(const std::string& key);
  long long del(const std::vector<std::string>& keys, size_t start_idx);

 private:
  std::mutex mu_;
  std::unordered_map<std::string, std::string> data_;
};

std::string handle_command(const std::vector<std::string>& args, KeyValueStore& store);
