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

**Protocol Limits (`src/resp.hpp`):**
- Max array elements (`kMaxRespArrayLen`): **`1,048,576`** (`1M` args) — rejected before `args.reserve(...)` to prevent OOM/DoS.
- Max bulk string length (`kMaxRespBulkLen`): **`512 MiB`** (matches Redis's `proto-max-bulk-len`) — rejected immediately on header parse.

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
├── scripts/
│   ├── cli.py             # Interactive Python RESP2 client
│   └── bench_redis.py     # Throughput & latency benchmark suite
└── tests/
    └── test_redis.cpp     # Unit & regression test suite (8 suites)
```

### How Each Module Helps `main.cpp`

`src/main.cpp` handles only TCP socket I/O, per-client `std::thread`s, `read_buffer` framing, and `write_buffer` batching—delegating everything else to focused `.hpp`/`.cpp` modules:

| Module | How It Supports `main.cpp` |
| :--- | :--- |
| **`resp.hpp/.cpp`** | Turns raw TCP byte chunks from `main.cpp` into parsed `args` via zero-copy `std::string_view` (`parse_resp_array`), and formats RESP2 replies (`+OK`, `$len`, `:int`, `*array`). |
| **`store.hpp/.cpp`** | Provides `KeyValueStore` (protected by `std::mutex`) and `handle_command(args, store)` so `main.cpp` never touches storage or command logic directly. |
| **`hashtable.hpp/.cpp`** | Powers `KeyValueStore::db_` with an intrusive `HMap` that migrates 128 nodes per operation, keeping `main.cpp` client threads free of resize latency spikes. |
| **`heap.hpp/.cpp`** | Gives `store.cpp` an indexed `MinHeap` (`size_t* ref`) to expire keys (`PX`/`EX`/`TTL`) in $O(1)$ peek / $O(\log N)$ cancel without blocking `main.cpp` I/O loops. |
| **`avl.hpp/.cpp` & `zset.hpp/.cpp`** | Backs `ZADD`/`ZRANK`/`ZRANGE`/`ZQUERY` in `store.cpp` with a dual-indexed `ZSet` (AVL tree + `HMap`) so sorted-set queries stay $O(\log N)$. |
| **`thread_pool.hpp/.cpp`** | Offloads freeing large `ZSet`s (`> 1,000` items) to background workers so `DEL` in `main.cpp` returns immediately without holding the store mutex. |

## Running & Testing

### 1. Start the Server

**Windows (MSYS2 / MinGW g++):**
```powershell
g++ -std=c++23 -Wall -Wextra -Werror -pthread `
  src/main.cpp src/resp.cpp src/hashtable.cpp src/heap.cpp `
  src/avl.cpp src/zset.cpp src/thread_pool.cpp src/store.cpp `
  -lws2_32 -o redis_server.exe
.\redis_server.exe
```

**Linux / CodeCrafters:**
```sh
./your_program.sh
```

### 2. Connect with `scripts/cli.py`

Open a second terminal (and optionally a third to demo concurrent clients):
```sh
python scripts/cli.py
```
*(Optional custom host/port: `python scripts/cli.py 127.0.0.1 6379`. Type `quit` or `exit` to disconnect.)*

### 3. Supported Command Examples

```text
# Connection
PING
PING "hello"
ECHO "hello prompt wars"

# Strings & Keys
SET name alice
GET name
SET temp_key 123 EX 10
SET fast_key 456 PX 5000
DEL name temp_key

# Expiration (TTL)
SET session abc
EXPIRE session 30
TTL session
PEXPIRE session 5000
PTTL session
PERSIST session

# Sorted Sets (ZSet)
ZADD board 10 alice 20 bob 15 charlie
ZCARD board
ZSCORE board charlie
ZRANK board charlie
ZRANGE board 0 -1
ZRANGE board 0 -1 WITHSCORES
ZQUERY board 10 alice 1 2
ZREM board alice
```

### 4. Run Automated Tests

**CodeCrafters remote tests:**
```sh
codecrafters test
```

**Local C++23 unit & regression tests:**

```sh
g++ -std=c++23 -Wall -Wextra -Werror -pthread \
  tests/test_redis.cpp \
  src/resp.cpp src/hashtable.cpp src/heap.cpp \
  src/avl.cpp src/zset.cpp src/thread_pool.cpp src/store.cpp \
  -o test_redis
./test_redis
```

## Benchmarks

Measured on Windows loopback (`127.0.0.1:6379`, compiled with `g++ -std=c++23 -O3`) using a Python RESP2 benchmark client:

### Effect of `write_buffer` Batching + Zero-Copy `read_offset` Parsing

| Workload | Before Batching | After Batching | Speedup |
| :--- | ---: | ---: | ---: |
| **`SET` (pipeline=64, 20k ops)** | 19,620 ops/s | **115,354 ops/s** | **5.9x** |
| **`GET` (pipeline=64, 20k ops)** | 10,863 ops/s | **122,567 ops/s** | **11.3x** |

### Side-by-Side Comparison vs. Official Redis (Linux & Windows)

#### 1. Linux Loopback (`redis:alpine` container, `redis-benchmark -t ping_mbulk,set,get -n 50000 -P 64 -q`)

| Command (`pipeline=64`) | This C++23 Server (`-O3`, `std::thread`) | Official Redis (`redis:alpine`, `epoll`) |
| :--- | ---: | ---: |
| **`PING_MBULK`** | **1,042,667 req/s** (`p50=1.29 ms`) | 834,133 req/s (`p50=1.78 ms`) |
| **`SET`** | 538,151 req/s (`p50=3.81 ms`) | **667,307 req/s** (`p50=3.73 ms`) |
| **`GET`** | 807,226 req/s (`p50=3.50 ms`) | **1,614,452 req/s** (`p50=1.13 ms`) |

> On native Linux, official Redis (`epoll`, zero `std::mutex` contention, `jemalloc`) leads on `SET` and `GET`, while our minimal `PING_MBULK` path (no store lock) reaches **1.04M req/s**.

#### 2. Native Windows Loopback (`-O3` vs. Native Redis `8.12.2` MSYS2)

| Command (`pipeline=64`) | This C++23 Server (`-O3`) | Native Redis `8.12.2` (MSYS2) |
| :--- | ---: | ---: |
| **`PING_MBULK`** | **641,641 req/s** (`p50=2.15 ms`) | 602,988 req/s (`p50=4.36 ms`) |
| **`SET`** | **532,425 req/s** (`p50=4.40 ms`) | 255,347 req/s (`p50=10.84 ms`) |
| **`GET`** | **1,000,960 req/s** (`p50=2.66 ms`) | 549,978 req/s (`p50=5.12 ms`) |

#### 3. `bench_redis.py` on Windows (Single-Client, ZSet, & Concurrent)

| Workload | This C++23 Server (`-O3`) | Native Redis `8.12.2` (MSYS2) |
| :--- | ---: | ---: |
| **`PING` (1 client, 5k ops)** | **28,071 ops/s** (`p50=0.025 ms`) | 7,627 ops/s (`p50=0.104 ms`) |
| **`SET` (1 client, 5k ops)** | **33,271 ops/s** (`p50=0.024 ms`) | 12,227 ops/s (`p50=0.065 ms`) |
| **`GET` (1 client, 5k ops)** | **30,958 ops/s** (`p50=0.026 ms`) | 3,860 ops/s (`p50=0.186 ms`) |
| **`ZADD` (2,000 items)** | **34,662 ops/s** (`p50=0.025 ms`) | 5,427 ops/s (`p50=0.165 ms`) |
| **`ZRANGE 0 99` (500 ops)** | **11,220 ops/s** (`p50=0.080 ms`) | 2,975 ops/s (`p50=0.294 ms`) |
| **Concurrent (8 clients, 16k ops)** | **67,845 ops/s** | 29,473 ops/s |

> **Context:** On Windows, our server uses native Winsock2 (`-lws2_32`) directly and omits Redis's persistence/ACL/cluster/stats hooks, whereas `Redis 8.12.2` runs through an MSYS2 POSIX emulation layer. On Linux with `epoll`, official Redis scales far better under thousands of idle connections.

## Future Extensions

- **Non-Blocking Event Loop:** Replace the thread-per-client model in `main.cpp` with a single-threaded `poll()` / `epoll` (or Asio) event loop to scale to thousands of concurrent idle connections without per-thread stack overhead.
- **Additional Redis Data Types:** Add Lists (`RPUSH`, `LPUSH`, `LRANGE`, `LPOP`, `BLPOP`), Hashes (`HSET`, `HGET`), and Streams (`XADD`, `XREAD`).
- **Persistence (RDB & AOF):** Support loading/saving RDB snapshots and Append-Only File logging for crash recovery.
- **Replication & Transactions:** Implement master–replica sync (`INFO`, `REPLCONF`, `PSYNC`) and atomic command batching (`MULTI`, `EXEC`, `DISCARD`).

## References

- [**codecrafters-io/build-your-own-x**](https://github.com/codecrafters-io/build-your-own-x) — The most-starred repository on GitHub, curating the *Build Your Own Redis* guides.
- [**Build Your Own Redis with C/C++**](https://build-your-own.org/redis/) — Systems blueprint for the incremental-rehashing `HMap`, indexed `MinHeap` TTLs, `AVL`/`ZSet`, and `ThreadPool`.
- [**CodeCrafters — Build Your Own Redis**](https://codecrafters.io/challenges/redis) — RESP2 protocol stages and automated test runner.
- [**Redis RESP2 Protocol Specification**](https://redis.io/docs/latest/develop/reference/protocol-spec/) — Wire protocol framing reference.

## License

This project is licensed under the [MIT License](LICENSE).
