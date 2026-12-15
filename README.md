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

```mermaid
flowchart TD
    C["Client (redis-cli / TCP)"] -->|"RESP2 bytes"| M["main.cpp (accept loop + std::thread + read_buffer)"]
    M -->|"raw frame"| R["resp.cpp (parse_resp_array)"]
    R -->|"args vector"| S["store.cpp (handle_command + std::mutex)"]
    S --> H["hashtable.cpp (HMap progressive rehashing)"]
    S --> T["heap.cpp (MinHeap TTL deadlines)"]
    S --> Z["zset.cpp (AVL tree + HMap dual index)"]
    S -->|"async delete > 1000 items"| P["thread_pool.cpp (ThreadPool)"]
```

### Request & Async Cleanup Flow

```mermaid
sequenceDiagram
    participant Client
    participant Worker as "Client Thread (main.cpp)"
    participant RESP as "RESP2 Parser (resp.cpp)"
    participant Store as "KeyValueStore (store.cpp)"
    participant Pool as "ThreadPool (thread_pool.cpp)"

    Client->>Worker: "*4\r\n$3\r\nSET\r\n..."
    Worker->>RESP: parse_resp_array(read_buffer)
    RESP-->>Worker: ["SET", "k", "v", "PX", "5000"]
    Worker->>Store: handle_command(args)
    Store-->>Worker: "+OK\r\n"
    Worker-->>Client: "+OK\r\n"

    Client->>Worker: "DEL big_zset"
    Worker->>Store: handle_command(["DEL", "big_zset"])
    Store->>Pool: enqueue(delete zset)
    Store-->>Worker: ":1\r\n"
    Worker-->>Client: ":1\r\n"
```

## Supported Commands

| Category | Commands |
| :--- | :--- |
| **Connection** | `PING [message]`, `ECHO <message>` |
| **Strings & Keys** | `SET <key> <value> [EX seconds \| PX milliseconds]`, `GET <key>`, `DEL <key> [key ...]` |
| **Expiration (TTL)** | `EXPIRE <key> <seconds>`, `PEXPIRE <key> <ms>`, `TTL <key>`, `PTTL <key>`, `PERSIST <key>` |
| **Sorted Sets** | `ZADD <key> <score> <member> ...`, `ZREM <key> <member> ...`, `ZSCORE <key> <member>`, `ZCARD <key>`, `ZRANK <key> <member>`, `ZRANGE <key> <start> <stop> [WITHSCORES]`, `ZQUERY <key> <score> <name> <offset> <limit>` |

## RESP2 Protocol

| Prefix | Type | Example | Meaning |
| :--- | :--- | :--- | :--- |
| **`+`** | Simple String | `+PONG\r\n` | Short status reply (`OK`, `PONG`) |
| **`-`** | Error | `-ERR unknown command\r\n` | Error message |
| **`:`** | Integer | `:1\r\n` | Count / rank / TTL |
| **`$`** | Bulk String | `$3\r\nhey\r\n` (`$-1\r\n` = nil) | Exact-length string (safe for spaces/binary) |
| **`*`** | Array | `*2\r\n$4\r\nECHO\r\n$3\r\nhey\r\n` | How clients send commands: `["ECHO", "hey"]` |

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

## Future Extensions

- **Non-Blocking Event Loop:** Replace the thread-per-client model in `main.cpp` with a single-threaded `poll()` / `epoll` (or Asio) event loop to scale to thousands of concurrent idle connections without per-thread stack overhead.
- **Additional Redis Data Types:** Add Lists (`RPUSH`, `LPUSH`, `LRANGE`, `LPOP`, `BLPOP`), Hashes (`HSET`, `HGET`), and Streams (`XADD`, `XREAD`).
- **Persistence (RDB & AOF):** Support loading/saving RDB snapshots and Append-Only File logging for crash recovery.
- **Replication & Transactions:** Implement master–replica sync (`INFO`, `REPLCONF`, `PSYNC`) and atomic command batching (`MULTI`, `EXEC`, `DISCARD`).
