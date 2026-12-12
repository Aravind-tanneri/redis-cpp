#include "store.hpp"

#include "resp.hpp"

#include <charconv>
#include <chrono>
#include <utility>

namespace {

struct Entry : HNode {
  std::string key;
  std::string val;
  size_t heap_idx = MinHeap::kInvalidIdx;
};

uint64_t now_ms() {
  using namespace std::chrono;
  return static_cast<uint64_t>(
      duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count());
}

bool parse_int64(const std::string& s, int64_t& out) {
  if (s.empty()) return false;
  auto [ptr, ec] = std::from_chars(s.data(), s.data() + s.size(), out);
  return ec == std::errc{} && ptr == s.data() + s.size();
}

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

void KeyValueStore::remove_entry(HNode* node) {
  auto* entry = static_cast<Entry*>(node);
  if (entry->heap_idx != MinHeap::kInvalidIdx) {
    ttl_heap_.erase(entry->heap_idx);
  }
  Entry lookup_key;
  lookup_key.key = entry->key;
  lookup_key.hcode = entry->hcode;
  if (HNode* popped = db_.pop(&lookup_key, entry_eq)) {
    entry_destroy(popped);
  }
}

HNode* KeyValueStore::lookup_alive(const std::string& key, uint64_t now) {
  Entry lookup_key;
  lookup_key.key = key;
  lookup_key.hcode = str_hash(key);
  HNode* node = db_.lookup(&lookup_key, entry_eq);
  if (!node) return nullptr;

  auto* entry = static_cast<Entry*>(node);
  if (entry->heap_idx != MinHeap::kInvalidIdx &&
      ttl_heap_.at(entry->heap_idx).val <= now) {
    remove_entry(node);
    return nullptr;
  }
  return node;
}

void KeyValueStore::set(const std::string& key, std::string value,
                        std::optional<int64_t> ttl_ms) {
  std::lock_guard<std::mutex> lock(mu_);
  uint64_t now = now_ms();

  Entry lookup_key;
  lookup_key.key = key;
  lookup_key.hcode = str_hash(key);

  HNode* existing = db_.lookup(&lookup_key, entry_eq);
  if (existing) {
    auto* entry = static_cast<Entry*>(existing);
    entry->val = std::move(value);
    if (ttl_ms.has_value()) {
      uint64_t deadline = now + static_cast<uint64_t>(*ttl_ms);
      if (entry->heap_idx != MinHeap::kInvalidIdx) {
        ttl_heap_.update(entry->heap_idx, deadline);
      } else {
        ttl_heap_.push(deadline, &entry->heap_idx, entry);
      }
    } else if (entry->heap_idx != MinHeap::kInvalidIdx) {
      ttl_heap_.erase(entry->heap_idx);
    }
    return;
  }

  auto* entry = new Entry();
  entry->key = key;
  entry->val = std::move(value);
  entry->hcode = lookup_key.hcode;
  db_.insert(entry);
  if (ttl_ms.has_value()) {
    ttl_heap_.push(now + static_cast<uint64_t>(*ttl_ms), &entry->heap_idx, entry);
  }
}

std::optional<std::string> KeyValueStore::get(const std::string& key) {
  std::lock_guard<std::mutex> lock(mu_);
  HNode* node = lookup_alive(key, now_ms());
  if (!node) return std::nullopt;
  return static_cast<const Entry*>(node)->val;
}

long long KeyValueStore::del(const std::vector<std::string>& keys, size_t start_idx) {
  std::lock_guard<std::mutex> lock(mu_);
  uint64_t now = now_ms();
  long long removed = 0;
  for (size_t i = start_idx; i < keys.size(); ++i) {
    if (HNode* node = lookup_alive(keys[i], now)) {
      remove_entry(node);
      ++removed;
    }
  }
  return removed;
}

bool KeyValueStore::expire(const std::string& key, int64_t ttl_ms) {
  std::lock_guard<std::mutex> lock(mu_);
  uint64_t now = now_ms();
  HNode* node = lookup_alive(key, now);
  if (!node) return false;

  if (ttl_ms <= 0) {
    remove_entry(node);
    return true;
  }

  auto* entry = static_cast<Entry*>(node);
  uint64_t deadline = now + static_cast<uint64_t>(ttl_ms);
  if (entry->heap_idx != MinHeap::kInvalidIdx) {
    ttl_heap_.update(entry->heap_idx, deadline);
  } else {
    ttl_heap_.push(deadline, &entry->heap_idx, entry);
  }
  return true;
}

long long KeyValueStore::pttl(const std::string& key) {
  std::lock_guard<std::mutex> lock(mu_);
  uint64_t now = now_ms();
  HNode* node = lookup_alive(key, now);
  if (!node) return -2;

  auto* entry = static_cast<Entry*>(node);
  if (entry->heap_idx == MinHeap::kInvalidIdx) return -1;

  uint64_t deadline = ttl_heap_.at(entry->heap_idx).val;
  return deadline > now ? static_cast<long long>(deadline - now) : 0;
}

bool KeyValueStore::persist(const std::string& key) {
  std::lock_guard<std::mutex> lock(mu_);
  HNode* node = lookup_alive(key, now_ms());
  if (!node) return false;

  auto* entry = static_cast<Entry*>(node);
  if (entry->heap_idx == MinHeap::kInvalidIdx) return false;
  ttl_heap_.erase(entry->heap_idx);
  return true;
}

size_t KeyValueStore::expire_due_keys(size_t max_work) {
  std::lock_guard<std::mutex> lock(mu_);
  uint64_t now = now_ms();
  size_t expired = 0;

  while (expired < max_work && !ttl_heap_.empty() && ttl_heap_.top().val <= now) {
    auto* entry = static_cast<Entry*>(ttl_heap_.top().owner);
    remove_entry(entry);
    ++expired;
  }
  return expired;
}

size_t KeyValueStore::size() {
  std::lock_guard<std::mutex> lock(mu_);
  return db_.size();
}

std::string handle_command(const std::vector<std::string>& args, KeyValueStore& store) {
  if (args.empty()) return encode_error("ERR empty command");

  store.expire_due_keys(16);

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
    if (args.size() != 3 && args.size() != 5) {
      return encode_error("ERR syntax error");
    }
    std::optional<int64_t> ttl_ms;
    if (args.size() == 5) {
      std::string opt = to_upper(args[3]);
      int64_t raw_ttl = 0;
      if (!parse_int64(args[4], raw_ttl)) {
        return encode_error("ERR value is not an integer or out of range");
      }
      if (raw_ttl <= 0) {
        return encode_error("ERR invalid expire time in 'set' command");
      }
      if (opt == "PX") {
        ttl_ms = raw_ttl;
      } else if (opt == "EX") {
        ttl_ms = raw_ttl * 1000;
      } else {
        return encode_error("ERR syntax error");
      }
    }
    store.set(args[1], args[2], ttl_ms);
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
  if (cmd == "EXPIRE" || cmd == "PEXPIRE") {
    if (args.size() != 3) {
      return encode_error("ERR wrong number of arguments");
    }
    int64_t val = 0;
    if (!parse_int64(args[2], val)) {
      return encode_error("ERR value is not an integer or out of range");
    }
    int64_t ttl_ms = (cmd == "EXPIRE") ? val * 1000 : val;
    return encode_integer(store.expire(args[1], ttl_ms) ? 1 : 0);
  }
  if (cmd == "TTL" || cmd == "PTTL") {
    if (args.size() != 2) {
      return encode_error("ERR wrong number of arguments");
    }
    long long ms = store.pttl(args[1]);
    if (ms < 0) return encode_integer(ms);
    return encode_integer(cmd == "PTTL" ? ms : (ms + 500) / 1000);
  }
  if (cmd == "PERSIST") {
    if (args.size() != 2) {
      return encode_error("ERR wrong number of arguments for 'persist' command");
    }
    return encode_integer(store.persist(args[1]) ? 1 : 0);
  }
  return encode_error("ERR unknown command");
}
