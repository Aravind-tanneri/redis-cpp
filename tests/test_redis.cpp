#include "../src/resp.hpp"
#include "../src/store.hpp"

#include <cassert>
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
  test_concurrent_kv_access();
  std::cout << "All Phase 1 regression tests passed!\n";
  return 0;
}
