#include "store.hpp"

#include "resp.hpp"

#include <utility>

void KeyValueStore::set(const std::string& key, std::string value) {
  std::lock_guard<std::mutex> lock(mu_);
  data_[key] = std::move(value);
}

std::optional<std::string> KeyValueStore::get(const std::string& key) {
  std::lock_guard<std::mutex> lock(mu_);
  auto it = data_.find(key);
  if (it == data_.end()) return std::nullopt;
  return it->second;
}

long long KeyValueStore::del(const std::vector<std::string>& keys, size_t start_idx) {
  std::lock_guard<std::mutex> lock(mu_);
  long long removed = 0;
  for (size_t i = start_idx; i < keys.size(); ++i) {
    removed += static_cast<long long>(data_.erase(keys[i]));
  }
  return removed;
}

std::string handle_command(const std::vector<std::string>& args, KeyValueStore& store) {
  if (args.empty()) return encode_error("ERR empty command");

  std::string cmd = to_upper(args[0]);
  if (cmd == "PING") {
    if (args.size() == 2) return encode_bulk_string(args[1]);
    return encode_simple_string("PONG");
  }
  if (cmd == "ECHO") {
    if (args.size() != 2) {
      return encode_error("ERR wrong number of arguments for 'echo' command");
    }
    return encode_bulk_string(args[1]);
  }
  if (cmd == "SET") {
    if (args.size() != 3) {
      return encode_error("ERR wrong number of arguments for 'set' command");
    }
    store.set(args[1], args[2]);
    return encode_simple_string("OK");
  }
  if (cmd == "GET") {
    if (args.size() != 2) {
      return encode_error("ERR wrong number of arguments for 'get' command");
    }
    auto value = store.get(args[1]);
    return value ? encode_bulk_string(*value) : encode_null_bulk_string();
  }
  if (cmd == "DEL") {
    if (args.size() < 2) {
      return encode_error("ERR wrong number of arguments for 'del' command");
    }
    return encode_integer(store.del(args, 1));
  }
  return encode_error("ERR unknown command");
}
