[![progress-banner](https://backend.codecrafters.io/progress/redis/ca44efc4-f729-43d2-860a-5b58ef42e37b)](https://app.codecrafters.io/users/Aravind-tanneri?r=2qF)

# Redis in C++23

A multi-threaded, RESP2-compatible Redis server written in C++23, combining the **CodeCrafters "Build Your Own Redis"** challenge with custom systems data structures from [**Build Your Own Redis with C/C++**](https://build-your-own.org/redis/).

## Features

- **Concurrent TCP Server:** POSIX socket server on port `6379` handling multiple concurrent clients via `std::thread` with per-connection stream framing (`read_buffer` + `send_all`).
- **RESP2 Wire Protocol:** Non-throwing, binary-safe parser and encoders for Simple Strings, Errors, Integers, Bulk Strings, Null Bulk Strings (`$-1\r\n`), and Arrays.
- **Incremental-Rehashing Hash Map (`HMap`):** Intrusive open-chained hash table migrating up to 128 entries per operation across `newer_` / `older_` tables to avoid $O(N)$ resize latency spikes.
- **Min-Heap TTL Expiration (`MinHeap`):** Indexed intrusive min-heap supporting $O(\log N)$ expiration updates/cancellations, lazy expiry on reads, and active background sweeps (`expire_due_keys`).
- **Sorted Sets (`ZSet`):** Dual-indexed structure combining an intrusive **AVL tree** (augmented with subtree `cnt` for $O(\log N)$ rank and offset queries) with an `HMap` for $O(1)$ member score lookup.
- **Async Cleanup (`ThreadPool`):** Worker thread pool that frees large `ZSet` containers (>1,000 items) asynchronously off the mutex-protected request path.

## Architecture

```text
Client (redis-cli / TCP)
   │  RESP2 bytes (*2\r\n$4\r\nECHO\r\n$3\r\nhey\r\n)
   ▼
main.cpp (accept loop + std::thread per client + read_buffer)
   │
   ▼
resp.cpp (parse_resp_array -> vector<string> args)
   │
   ▼
store.cpp (handle_command + std::mutex)
   ├──► hashtable.cpp (HMap progressive rehashing)
   ├──► heap.cpp      (MinHeap TTL deadlines)
   ├──► zset.cpp      (AVL tree + HMap dual index)
   └──► thread_pool.cpp (async destruction of large ZSets)
```

## Supported Commands

| Category | Commands |
| :--- | :--- |
| **Connection** | `PING [message]`, `ECHO <message>` |
| **Strings & Keys** | `SET <key> <value> [EX seconds \| PX milliseconds]`, `GET <key>`, `DEL <key> [key ...]` |
| **Expiration (TTL)** | `EXPIRE <key> <seconds>`, `PEXPIRE <key> <ms>`, `TTL <key>`, `PTTL <key>`, `PERSIST <key>` |
| **Sorted Sets** | `ZADD <key> <score> <member> ...`, `ZREM <key> <member> ...`, `ZSCORE <key> <member>`, `ZCARD <key>`, `ZRANK <key> <member>`, `ZRANGE <key> <start> <stop> [WITHSCORES]`, `ZQUERY <key> <score> <name> <offset> <limit>` |

## Project Structure

```text
.
├── CMakeLists.txt
├── your_program.sh
├── src/
│   ├── main.cpp           # TCP listener, accept loop, per-client threads
│   ├── resp.hpp/.cpp      # RESP2 parser and encoders
│   ├── store.hpp/.cpp     # Thread-safe KeyValueStore & command dispatcher
│   ├── hashtable.hpp/.cpp # Intrusive HNode / HTab / progressive HMap
│   ├── heap.hpp/.cpp      # Indexed intrusive MinHeap for TTLs
│   ├── avl.hpp/.cpp       # Intrusive AVL tree with subtree counts
│   ├── zset.hpp/.cpp      # Sorted Set (AVL + HMap)
│   └── thread_pool.hpp/.cpp # Worker pool for async cleanup
└── tests/
    └── test_redis.cpp     # Unit & regression test suite
```

## Running & Testing

### Build & Run Server (Linux / CodeCrafters)

```sh
./your_program.sh
```

Or run the CodeCrafters test suite:

```sh
codecrafters test
```

### Run Local Unit & Regression Tests (C++23)

```sh
g++ -std=c++23 -Wall -Wextra -Werror -pthread \
  tests/test_redis.cpp \
  src/resp.cpp src/hashtable.cpp src/heap.cpp \
  src/avl.cpp src/zset.cpp src/thread_pool.cpp src/store.cpp \
  -o test_redis
./test_redis
```
