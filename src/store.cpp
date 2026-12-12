#include "store.hpp"

#include "resp.hpp"

#include <utility>

namespace {

struct Entry : HNode {
  std::string key;
  std::string val;
};

bool entry_eq(const HNode* lhs, const HNode* rhs) {
  const auto* a = static_cast<const Entry*>(lhs);
  const auto* b = static_cast<const Entry*>(rhs);
  return a->key == b->key;
}

void entry_destroy(HNode* node) {
  delete static_cast<Entry*>(node);
}

}  // namespace

KeyValueStore::~KeyValueStore() {
  std::lock_guard<std::mutex> lock(mu_);
  db_.clear(entry_destroy);
}

void KeyValueStore::set(const std::string& key, std::string value) {
  std::lock_guard<std::mutex> lock(mu_);
  Entry lookup_key;
  lookup_key.key = key;
  lookup_key.hcode = str_hash(key);

  if (HNode* node = db_.lookup(&lookup_key, entry_eq)) {
    static_cast<Entry*>(node)->val = std::move(value);
    return;
  }

  auto* entry = new Entry();
  entry->key = key;
  entry->val = std::move(value);
  entry->hcode = lookup_key.hcode;
  db_.insert(entry);
}

std::optional<std::string> KeyValueStore::get(const std::string& key) {
  std::lock_guard<std::mutex> lock(mu_);
  Entry lookup_key;
  lookup_key.key = key;
  lookup_key.hcode = str_hash(key);

  HNode* node = db_.lookup(&lookup_key, entry_eq);
  if (!node) return std::nullopt;
  return static_cast<const Entry*>(node)->val;
}

long long KeyValueStore::del(const std::vector<std::string>& keys, size_t start_idx) {
  std::lock_guard<std::mutex> lock(mu_);
  long long removed = 0;
  for (size_t i = start_idx; i < keys.size(); ++i) {
    Entry lookup_key;
    lookup_key.key = keys[i];
    lookup_key.hcode = str_hash(keys[i]);
    if (HNode* node = db_.pop(&lookup_key, entry_eq)) {
      entry_destroy(node);
      ++removed;
    }
  }
  return removed;
}

size_t KeyValueStore::size() {
  std::lock_guard<std::mutex> lock(mu_);
  return db_.size();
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
