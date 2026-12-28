#include "../src/avl.hpp"
#include "../src/hashtable.hpp"
#include "../src/heap.hpp"
#include "../src/resp.hpp"
#include "../src/store.hpp"
#include "../src/thread_pool.hpp"
#include "../src/zset.hpp"

#include <algorithm>
#include <atomic>
#include <cassert>
#include <chrono>
#include <cmath>
#include <iostream>
#include <string>
#include <thread>
#include <vector>

namespace {

void test_resp_parsing_and_pipelining() {
  std::vector<std::string> args;
  size_t consumed = 0;

  // Complete ECHO frame
  std::string msg = "*2\r\n$4\r\nEcHo\r\n$3\r\nhey\r\n";
  assert(parse_resp_array(msg, args, consumed) == ParseStatus::Ok);
  assert(consumed == msg.size());
  assert(args.size() == 2 && args[0] == "EcHo" && args[1] == "hey");

  // Binary-safe bulk string containing \r\n inside payload
  std::string crlf_payload = "*2\r\n$4\r\nECHO\r\n$5\r\na\r\nbc\r\n";
  assert(parse_resp_array(crlf_payload, args, consumed) == ParseStatus::Ok);
  assert(args[1] == "a\r\nbc");

  // Partial / incomplete frame
  std::string partial = "*2\r\n$4\r\nECHO\r\n$3\r\nh";
  assert(parse_resp_array(partial, args, consumed) == ParseStatus::Incomplete);

  // Pipelined frames
  std::string pipe = "*1\r\n$4\r\nPING\r\n*2\r\n$4\r\nECHO\r\n$0\r\n\r\n";
  assert(parse_resp_array(pipe, args, consumed) == ParseStatus::Ok);
  assert(args.size() == 1 && args[0] == "PING");
  pipe.erase(0, consumed);
  assert(parse_resp_array(pipe, args, consumed) == ParseStatus::Ok);
  assert(args.size() == 2 && args[0] == "ECHO" && args[1].empty());
  assert(consumed == pipe.size());

  // Malformed frames (non-throwing)
  assert(parse_resp_array("PING\r\n", args, consumed) == ParseStatus::Error);
  assert(parse_resp_array("*abc\r\n", args, consumed) == ParseStatus::Error);
  assert(parse_resp_array("*-1\r\n", args, consumed) == ParseStatus::Error);
  assert(parse_resp_array("*1\r\n$3\r\nPING\r\n", args, consumed) == ParseStatus::Error);

  // Oversized array count & bulk string length caps (OOM/DoS regression)
  std::string too_many_args = "*" + std::to_string(kMaxRespArrayLen + 1) + "\r\n";
  assert(parse_resp_array(too_many_args, args, consumed) == ParseStatus::Error);
  assert(args.empty() && consumed == 0);

  std::string too_large_bulk =
      "*1\r\n$" + std::to_string(kMaxRespBulkLen + 1) + "\r\n";
  assert(parse_resp_array(too_large_bulk, args, consumed) == ParseStatus::Error);
  assert(args.empty() && consumed == 0);

  // Exact bulk length cap is accepted by header validation (waits for bytes)
  std::string at_bulk_cap =
      "*1\r\n$" + std::to_string(kMaxRespBulkLen) + "\r\n";
  assert(parse_resp_array(at_bulk_cap, args, consumed) == ParseStatus::Incomplete);
  assert(args.empty() && consumed == 0);
}

void test_basic_commands() {
  KeyValueStore store;

  assert(handle_command({"ping"}, store) == "+PONG\r\n");
  assert(handle_command({"PING", "hello"}, store) == "$5\r\nhello\r\n");
  assert(handle_command({"echo", "world"}, store) == "$5\r\nworld\r\n");
  assert(handle_command({"ECHO", ""}, store) == "$0\r\n\r\n");
  assert(handle_command({"ECHO"}, store).rfind("-ERR", 0) == 0);

  assert(handle_command({"GET", "missing"}, store) == "$-1\r\n");
  assert(handle_command({"set", "foo", "bar"}, store) == "+OK\r\n");
  assert(handle_command({"get", "foo"}, store) == "$3\r\nbar\r\n");
  assert(handle_command({"SET", "foo", "baz"}, store) == "+OK\r\n");
  assert(handle_command({"GET", "foo"}, store) == "$3\r\nbaz\r\n");

  assert(handle_command({"SET", "k2", "v2"}, store) == "+OK\r\n");
  assert(handle_command({"DEL", "foo", "missing", "k2"}, store) == ":2\r\n");
  assert(handle_command({"GET", "foo"}, store) == "$-1\r\n");
  assert(handle_command({"GET", "k2"}, store) == "$-1\r\n");
}

void test_hashtable_progressive_rehashing() {
  struct TestNode : HNode {
    int key = 0;
    int val = 0;
  };
  auto eq = [](const HNode* a, const HNode* b) -> bool {
    return static_cast<const TestNode*>(a)->key == static_cast<const TestNode*>(b)->key;
  };
  auto destroy = [](HNode* n) { delete static_cast<TestNode*>(n); };

  HMap map;
  constexpr int kCount = 5000;
  bool saw_rehashing = false;

  for (int i = 0; i < kCount; ++i) {
    auto* node = new TestNode();
    node->key = i;
    node->val = i * 10;
    // Force periodic collisions on low bits while keeping distinct hcodes
    node->hcode = (i % 2 == 0) ? static_cast<uint64_t>(i) : str_hash(std::to_string(i));
    map.insert(node);
    if (map.is_rehashing()) saw_rehashing = true;
  }
  assert(saw_rehashing);
  assert(map.size() == kCount);

  // Verify lookups & deletions even mid-rehash
  for (int i = 0; i < kCount; i += 3) {
    TestNode q;
    q.key = i;
    q.hcode = (i % 2 == 0) ? static_cast<uint64_t>(i) : str_hash(std::to_string(i));
    HNode* found = map.pop(&q, eq);
    assert(found != nullptr);
    assert(static_cast<TestNode*>(found)->val == i * 10);
    delete static_cast<TestNode*>(found);
  }

  for (int i = 0; i < kCount; ++i) {
    TestNode q;
    q.key = i;
    q.hcode = (i % 2 == 0) ? static_cast<uint64_t>(i) : str_hash(std::to_string(i));
    HNode* found = map.lookup(&q, eq);
    if (i % 3 == 0) {
      assert(found == nullptr);
    } else {
      assert(found != nullptr);
      assert(static_cast<TestNode*>(found)->val == i * 10);
    }
  }

  map.clear(destroy);
  assert(map.size() == 0);
}

void test_min_heap_and_ttl() {
  MinHeap heap;
  size_t refs[5] = {MinHeap::kInvalidIdx, MinHeap::kInvalidIdx,
                    MinHeap::kInvalidIdx, MinHeap::kInvalidIdx,
                    MinHeap::kInvalidIdx};
  heap.push(50, &refs[0], nullptr);
  heap.push(20, &refs[1], nullptr);
  heap.push(40, &refs[2], nullptr);
  heap.push(10, &refs[3], nullptr);
  heap.push(30, &refs[4], nullptr);

  assert(heap.top().val == 10);
  heap.update(refs[0], 5);  // 50 -> 5
  assert(heap.top().val == 5);
  heap.erase(refs[3]);  // remove 10
  assert(refs[3] == MinHeap::kInvalidIdx);
  assert(heap.size() == 4);
  assert(heap.top().val == 5);

  KeyValueStore store;
  assert(handle_command({"TTL", "missing"}, store) == ":-2\r\n");
  assert(handle_command({"SET", "persist_k", "v"}, store) == "+OK\r\n");
  assert(handle_command({"TTL", "persist_k"}, store) == ":-1\r\n");

  // SET with PX expiration
  assert(handle_command({"SET", "temp", "val", "px", "60"}, store) == "+OK\r\n");
  assert(handle_command({"GET", "temp"}, store) == "$3\r\nval\r\n");
  assert(store.pttl("temp") > 0);

  // Overwriting without PX clears TTL
  assert(handle_command({"SET", "temp", "val2"}, store) == "+OK\r\n");
  assert(handle_command({"PTTL", "temp"}, store) == ":-1\r\n");

  // PEXPIRE + active & lazy expiry
  assert(handle_command({"PEXPIRE", "temp", "40"}, store) == ":1\r\n");
  assert(handle_command({"SET", "keep", "ok", "EX", "10"}, store) == "+OK\r\n");
  assert(handle_command({"PERSIST", "keep"}, store) == ":1\r\n");
  assert(handle_command({"TTL", "keep"}, store) == ":-1\r\n");

  std::this_thread::sleep_for(std::chrono::milliseconds(70));
  assert(handle_command({"GET", "temp"}, store) == "$-1\r\n");
  assert(handle_command({"TTL", "temp"}, store) == ":-2\r\n");
  assert(handle_command({"GET", "keep"}, store) == "$2\r\nok\r\n");
}

void verify_avl_invariants(const AVLNode* node, const AVLNode* expected_parent,
                           std::vector<std::pair<double, std::string>>& out) {
  if (!node) return;
  assert(node->parent == expected_parent);

  uint32_t lh = avl_height(node->left);
  uint32_t rh = avl_height(node->right);
  assert(lh <= rh + 1 && rh <= lh + 1);
  assert(node->height == 1 + std::max(lh, rh));
  assert(node->cnt == 1 + avl_cnt(node->left) + avl_cnt(node->right));

  verify_avl_invariants(node->left, node, out);
  const auto* z = static_cast<const ZNode*>(node);
  out.emplace_back(z->score, z->name);
  verify_avl_invariants(node->right, node, out);
}

void test_avl_and_zset() {
  ZSet zset;
  constexpr int kN = 600;
  for (int i = 0; i < kN; ++i) {
    double score = static_cast<double>((i * 37) % 100);
    assert(zset.add("m_" + std::to_string(i), score) == true);
  }
  assert(zset.size() == kN);

  // Verify AVL invariants and sorted order
  std::vector<std::pair<double, std::string>> sorted;
  verify_avl_invariants(zset.root(), nullptr, sorted);
  assert(sorted.size() == kN);
  assert(std::is_sorted(sorted.begin(), sorted.end()));

  // Update scores & delete half of the elements, re-verifying invariants
  for (int i = 0; i < kN; i += 2) {
    assert(zset.add("m_" + std::to_string(i), static_cast<double>(i % 13)) == false);
  }
  for (int i = 1; i < kN; i += 3) {
    assert(zset.rem("m_" + std::to_string(i)) == true);
  }
  assert(zset.rem("nonexistent") == false);

  sorted.clear();
  verify_avl_invariants(zset.root(), nullptr, sorted);
  assert(sorted.size() == zset.size());
  assert(std::is_sorted(sorted.begin(), sorted.end()));

  // Store-level ZADD / ZRANGE / ZRANK / ZSCORE / ZQUERY / ZREM / WRONGTYPE
  KeyValueStore store;
  assert(handle_command({"ZADD", "board", "10", "alice", "20", "bob", "10", "aaron"}, store) == ":3\r\n");
  assert(handle_command({"ZADD", "board", "5", "bob"}, store) == ":0\r\n");  // update existing
  assert(handle_command({"ZCARD", "board"}, store) == ":3\r\n");
  assert(handle_command({"ZRANK", "board", "bob"}, store) == ":0\r\n");
  assert(handle_command({"ZRANK", "board", "aaron"}, store) == ":1\r\n");
  assert(handle_command({"ZSCORE", "board", "alice"}, store) == "$2\r\n10\r\n");
  assert(handle_command({"ZRANGE", "board", "0", "-1"}, store) ==
         "*3\r\n$3\r\nbob\r\n$5\r\naaron\r\n$5\r\nalice\r\n");
  assert(handle_command({"ZQUERY", "board", "10", "aaron", "1", "2"}, store) ==
         "*2\r\n$5\r\nalice\r\n$2\r\n10\r\n");
  assert(handle_command({"ZREM", "board", "aaron", "missing"}, store) == ":1\r\n");
  assert(handle_command({"ZCARD", "board"}, store) == ":2\r\n");

  // WRONGTYPE guard
  assert(handle_command({"SET", "strkey", "v"}, store) == "+OK\r\n");
  assert(handle_command({"ZADD", "strkey", "1", "m"}, store).rfind("-WRONGTYPE", 0) == 0);
}

void test_thread_pool_and_async_cleanup() {
  std::atomic<int> counter{0};
  {
    ThreadPool pool(4);
    for (int i = 0; i < 200; ++i) {
      pool.enqueue([&counter]() { counter.fetch_add(1, std::memory_order_relaxed); });
    }
  }  // Destructor must drain all 200 tasks before joining
  assert(counter.load() == 200);

  // Trigger async cleanup of a >1000-element ZSet via DEL
  {
    KeyValueStore store;
    std::vector<std::pair<double, std::string>> bulk;
    bulk.reserve(1200);
    for (int i = 0; i < 1200; ++i) {
      bulk.emplace_back(static_cast<double>(i), "member_" + std::to_string(i));
    }
    auto add_res = store.zadd("big_zset", bulk);
    assert(add_res.status == StoreStatus::Ok && add_res.added == 1200);
    assert(handle_command({"DEL", "big_zset"}, store) == ":1\r\n");
    assert(handle_command({"ZCARD", "big_zset"}, store) == ":0\r\n");
  }
}

void test_all_stage_edge_cases() {
  KeyValueStore store;

  // Stage #RG2 / #WY1 / #QQ0: PING & ECHO edge cases
  assert(handle_command({"PING"}, store) == "+PONG\r\n");
  assert(handle_command({"pInG", "abc"}, store) == "$3\r\nabc\r\n");
  assert(handle_command({"eChO", "PromptWars"}, store) == "$10\r\nPromptWars\r\n");
  assert(handle_command({"ECHO", ""}, store) == "$0\r\n\r\n");
  assert(handle_command({"UNKNOWN"}, store).rfind("-ERR", 0) == 0);

  // Stage #LA7 + DEL + WRONGTYPE
  assert(handle_command({"SET", "a", "1"}, store) == "+OK\r\n");
  assert(handle_command({"GET", "a"}, store) == "$1\r\n1\r\n");
  assert(handle_command({"ZCARD", "a"}, store).rfind("-WRONGTYPE", 0) == 0);
  assert(handle_command({"ZSCORE", "a", "m"}, store).rfind("-WRONGTYPE", 0) == 0);
  assert(handle_command({"ZRANK", "a", "m"}, store).rfind("-WRONGTYPE", 0) == 0);
  assert(handle_command({"ZRANGE", "a", "0", "-1"}, store).rfind("-WRONGTYPE", 0) == 0);
  assert(handle_command({"ZREM", "a", "m"}, store).rfind("-WRONGTYPE", 0) == 0);
  assert(handle_command({"DEL", "a"}, store) == ":1\r\n");
  assert(handle_command({"GET", "a"}, store) == "$-1\r\n");

  // Chunked / partial RESP2 stream simulation
  std::string stream = "*3\r\n$3\r\nSET\r\n$3\r\nkey\r\n$5\r\nvalue\r\n*2\r\n$3\r\nGET\r\n$3\r\nkey\r\n";
  std::string buf;
  std::vector<std::string> replies;
  for (size_t i = 0; i < stream.size(); i += 7) {
    buf.append(stream.substr(i, 7));
    std::vector<std::string> args;
    size_t consumed = 0;
    while (!buf.empty()) {
      ParseStatus st = parse_resp_array(buf, args, consumed);
      if (st == ParseStatus::Incomplete) break;
      assert(st == ParseStatus::Ok);
      buf.erase(0, consumed);
      replies.push_back(handle_command(args, store));
    }
  }
  assert(buf.empty());
  assert(replies.size() == 2);
  assert(replies[0] == "+OK\r\n");
  assert(replies[1] == "$5\r\nvalue\r\n");

  // ZRANGE WITHSCORES & negative indices
  assert(handle_command({"ZADD", "scores", "10", "alice", "20", "bob", "15", "charlie"}, store) == ":3\r\n");
  assert(handle_command({"ZRANGE", "scores", "-2", "-1", "WITHSCORES"}, store) ==
         "*4\r\n$7\r\ncharlie\r\n$2\r\n15\r\n$3\r\nbob\r\n$2\r\n20\r\n");
  assert(handle_command({"ZSCORE", "scores", "missing"}, store) == "$-1\r\n");
  assert(handle_command({"ZRANK", "scores", "missing"}, store) == "$-1\r\n");
}

void test_concurrent_kv_access() {
  KeyValueStore store;
  constexpr int kThreads = 8;
  constexpr int kOps = 500;

  std::vector<std::thread> workers;
  for (int t = 0; t < kThreads; ++t) {
    workers.emplace_back([&, t]() {
      for (int i = 0; i < kOps; ++i) {
        std::string key = "k_" + std::to_string(t) + "_" + std::to_string(i);
        std::string val = "v_" + std::to_string(i);
        assert(handle_command({"SET", key, val}, store) == "+OK\r\n");
        assert(handle_command({"GET", key}, store) == encode_bulk_string(val));
      }
    });
  }
  for (auto& w : workers) w.join();

  for (int t = 0; t < kThreads; ++t) {
    for (int i = 0; i < kOps; ++i) {
      std::string key = "k_" + std::to_string(t) + "_" + std::to_string(i);
      std::string val = "v_" + std::to_string(i);
      assert(handle_command({"GET", key}, store) == encode_bulk_string(val));
    }
  }
}

}  // namespace

int main() {
  test_resp_parsing_and_pipelining();
  test_basic_commands();
  test_hashtable_progressive_rehashing();
  test_min_heap_and_ttl();
  test_avl_and_zset();
  test_thread_pool_and_async_cleanup();
  test_all_stage_edge_cases();
  test_concurrent_kv_access();
  std::cout << "All 8 regression suites passed!\n";
  return 0;
}
