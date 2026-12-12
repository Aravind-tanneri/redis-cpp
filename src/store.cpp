#include "store.hpp"

#include "resp.hpp"

#include <charconv>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <iomanip>
#include <sstream>
#include <utility>

namespace {

enum class EntryType { Str, ZSet };

struct Entry : HNode {
  std::string key;
  EntryType type = EntryType::Str;
  std::string val;
  ZSet* zset = nullptr;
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

bool parse_double(const std::string& s, double& out) {
  if (s.empty()) return false;
  char* end = nullptr;
  out = std::strtod(s.c_str(), &end);
  return end == s.c_str() + s.size() && !std::isnan(out);
}

std::string format_double(double val) {
  std::ostringstream oss;
  oss << std::setprecision(15) << val;
  return oss.str();
}

const char* kWrongTypeErr = "WRONGTYPE Operation against a key holding the wrong kind of value";

bool entry_eq(const HNode* lhs, const HNode* rhs) {
  const auto* a = static_cast<const Entry*>(lhs);
  const auto* b = static_cast<const Entry*>(rhs);
  return a->key == b->key;
}

void entry_destroy(HNode* node) {
  auto* entry = static_cast<Entry*>(node);
  delete entry->zset;
  delete entry;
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
    auto* doomed = static_cast<Entry*>(popped);
    if (doomed->zset && doomed->zset->size() > kLargeContainerSize) {
      ZSet* zs = doomed->zset;
      doomed->zset = nullptr;
      cleanup_pool_.enqueue([zs]() { delete zs; });
    }
    entry_destroy(doomed);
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
    if (entry->type == EntryType::ZSet) {
      if (entry->zset && entry->zset->size() > kLargeContainerSize) {
        ZSet* zs = entry->zset;
        cleanup_pool_.enqueue([zs]() { delete zs; });
      } else {
        delete entry->zset;
      }
      entry->zset = nullptr;
      entry->type = EntryType::Str;
    }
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
  auto* entry = static_cast<const Entry*>(node);
  if (entry->type != EntryType::Str) return std::nullopt;
  return entry->val;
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

ZAddResult KeyValueStore::zadd(const std::string& key,
                               const std::vector<std::pair<double, std::string>>& items) {
  std::lock_guard<std::mutex> lock(mu_);
  uint64_t now = now_ms();
  HNode* node = lookup_alive(key, now);

  Entry* entry = nullptr;
  if (!node) {
    entry = new Entry();
    entry->key = key;
    entry->type = EntryType::ZSet;
    entry->zset = new ZSet();
    entry->hcode = str_hash(key);
    db_.insert(entry);
  } else {
    entry = static_cast<Entry*>(node);
    if (entry->type != EntryType::ZSet) {
      return {StoreStatus::WrongType, 0};
    }
  }

  long long added = 0;
  for (const auto& [score, member] : items) {
    if (entry->zset->add(member, score)) ++added;
  }
  return {StoreStatus::Ok, added};
}

ZRemResult KeyValueStore::zrem(const std::string& key,
                               const std::vector<std::string>& members,
                               size_t start_idx) {
  std::lock_guard<std::mutex> lock(mu_);
  HNode* node = lookup_alive(key, now_ms());
  if (!node) return {StoreStatus::NotFound, 0};

  auto* entry = static_cast<Entry*>(node);
  if (entry->type != EntryType::ZSet) return {StoreStatus::WrongType, 0};

  long long removed = 0;
  for (size_t i = start_idx; i < members.size(); ++i) {
    if (entry->zset->rem(members[i])) ++removed;
  }
  if (entry->zset->size() == 0) {
    remove_entry(entry);
  }
  return {StoreStatus::Ok, removed};
}

ZScoreResult KeyValueStore::zscore(const std::string& key, const std::string& member) {
  std::lock_guard<std::mutex> lock(mu_);
  HNode* node = lookup_alive(key, now_ms());
  if (!node) return {StoreStatus::NotFound, std::nullopt};

  auto* entry = static_cast<Entry*>(node);
  if (entry->type != EntryType::ZSet) return {StoreStatus::WrongType, std::nullopt};
  return {StoreStatus::Ok, entry->zset->score(member)};
}

ZCardResult KeyValueStore::zcard(const std::string& key) {
  std::lock_guard<std::mutex> lock(mu_);
  HNode* node = lookup_alive(key, now_ms());
  if (!node) return {StoreStatus::NotFound, 0};

  auto* entry = static_cast<Entry*>(node);
  if (entry->type != EntryType::ZSet) return {StoreStatus::WrongType, 0};
  return {StoreStatus::Ok, static_cast<long long>(entry->zset->size())};
}

ZRankResult KeyValueStore::zrank(const std::string& key, const std::string& member) {
  std::lock_guard<std::mutex> lock(mu_);
  HNode* node = lookup_alive(key, now_ms());
  if (!node) return {StoreStatus::NotFound, std::nullopt};

  auto* entry = static_cast<Entry*>(node);
  if (entry->type != EntryType::ZSet) return {StoreStatus::WrongType, std::nullopt};
  return {StoreStatus::Ok, entry->zset->rank(member)};
}

ZRangeResult KeyValueStore::zrange(const std::string& key, int64_t start, int64_t stop) {
  std::lock_guard<std::mutex> lock(mu_);
  HNode* node = lookup_alive(key, now_ms());
  if (!node) return {StoreStatus::NotFound, {}};

  auto* entry = static_cast<Entry*>(node);
  if (entry->type != EntryType::ZSet) return {StoreStatus::WrongType, {}};
  return {StoreStatus::Ok, entry->zset->range(start, stop)};
}

ZRangeResult KeyValueStore::zquery(const std::string& key, double score,
                                   const std::string& name, int64_t offset, size_t limit) {
  std::lock_guard<std::mutex> lock(mu_);
  HNode* node = lookup_alive(key, now_ms());
  if (!node) return {StoreStatus::NotFound, {}};

  auto* entry = static_cast<Entry*>(node);
  if (entry->type != EntryType::ZSet) return {StoreStatus::WrongType, {}};
  return {StoreStatus::Ok, entry->zset->query(score, name, offset, limit)};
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
  if (cmd == "ZADD") {
    if (args.size() < 4 || (args.size() - 2) % 2 != 0) {
      return encode_error("ERR wrong number of arguments for 'zadd' command");
    }
    std::vector<std::pair<double, std::string>> items;
    for (size_t i = 2; i < args.size(); i += 2) {
      double score = 0.0;
      if (!parse_double(args[i], score)) {
        return encode_error("ERR value is not a valid float");
      }
      items.emplace_back(score, args[i + 1]);
    }
    auto res = store.zadd(args[1], items);
    if (res.status == StoreStatus::WrongType) return encode_error(kWrongTypeErr);
    return encode_integer(res.added);
  }
  if (cmd == "ZREM") {
    if (args.size() < 3) {
      return encode_error("ERR wrong number of arguments for 'zrem' command");
    }
    auto res = store.zrem(args[1], args, 2);
    if (res.status == StoreStatus::WrongType) return encode_error(kWrongTypeErr);
    return encode_integer(res.removed);
  }
  if (cmd == "ZSCORE") {
    if (args.size() != 3) {
      return encode_error("ERR wrong number of arguments for 'zscore' command");
    }
    auto res = store.zscore(args[1], args[2]);
    if (res.status == StoreStatus::WrongType) return encode_error(kWrongTypeErr);
    return res.score ? encode_bulk_string(format_double(*res.score))
                     : encode_null_bulk_string();
  }
  if (cmd == "ZCARD") {
    if (args.size() != 2) {
      return encode_error("ERR wrong number of arguments for 'zcard' command");
    }
    auto res = store.zcard(args[1]);
    if (res.status == StoreStatus::WrongType) return encode_error(kWrongTypeErr);
    return encode_integer(res.count);
  }
  if (cmd == "ZRANK") {
    if (args.size() != 3) {
      return encode_error("ERR wrong number of arguments for 'zrank' command");
    }
    auto res = store.zrank(args[1], args[2]);
    if (res.status == StoreStatus::WrongType) return encode_error(kWrongTypeErr);
    return res.rank ? encode_integer(static_cast<long long>(*res.rank))
                    : encode_null_bulk_string();
  }
  if (cmd == "ZRANGE") {
    if (args.size() != 4 && args.size() != 5) {
      return encode_error("ERR wrong number of arguments for 'zrange' command");
    }
    int64_t start = 0;
    int64_t stop = 0;
    if (!parse_int64(args[2], start) || !parse_int64(args[3], stop)) {
      return encode_error("ERR value is not an integer or out of range");
    }
    bool with_scores = false;
    if (args.size() == 5) {
      if (to_upper(args[4]) != "WITHSCORES") {
        return encode_error("ERR syntax error");
      }
      with_scores = true;
    }
    auto res = store.zrange(args[1], start, stop);
    if (res.status == StoreStatus::WrongType) return encode_error(kWrongTypeErr);
    std::vector<std::string> flat;
    for (const auto& [member, score] : res.items) {
      flat.push_back(member);
      if (with_scores) flat.push_back(format_double(score));
    }
    return encode_array(flat);
  }
  if (cmd == "ZQUERY") {
    if (args.size() != 6) {
      return encode_error("ERR wrong number of arguments for 'zquery' command");
    }
    double score = 0.0;
    int64_t offset = 0;
    int64_t limit = 0;
    if (!parse_double(args[2], score) || !parse_int64(args[4], offset) ||
        !parse_int64(args[5], limit) || limit < 0) {
      return encode_error("ERR invalid zquery arguments");
    }
    auto res = store.zquery(args[1], score, args[3], offset, static_cast<size_t>(limit));
    if (res.status == StoreStatus::WrongType) return encode_error(kWrongTypeErr);
    std::vector<std::string> flat;
    for (const auto& [member, sc] : res.items) {
      flat.push_back(member);
      flat.push_back(format_double(sc));
    }
    return encode_array(flat);
  }
  return encode_error("ERR unknown command");
}
