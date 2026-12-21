import concurrent.futures
import socket
import statistics
import sys
import time

PORT = int(sys.argv[1]) if len(sys.argv) > 1 else 6379


def encode_cmd(*parts: str) -> bytes:
    out = [f"*{len(parts)}\r\n".encode()]
    for p in parts:
        b = p.encode()
        out.append(f"${len(b)}\r\n".encode() + b + b"\r\n")
    return b"".join(out)


def read_reply(sock: socket.socket, buf: bytearray) -> bytes:
    while True:
        idx = buf.find(b"\r\n")
        if idx != -1:
            line = bytes(buf[:idx])
            prefix = line[:1]
            if prefix in (b"+", b"-", b":"):
                del buf[: idx + 2]
                return line
            if prefix == b"$":
                n = int(line[1:])
                if n == -1:
                    del buf[: idx + 2]
                    return b""
                total = idx + 2 + n + 2
                if len(buf) >= total:
                    payload = bytes(buf[idx + 2 : idx + 2 + n])
                    del buf[:total]
                    return payload
            elif prefix == b"*":
                # Simple drain for small arrays in benchmark
                count = int(line[1:])
                del buf[: idx + 2]
                for _ in range(count):
                    read_reply(sock, buf)
                return b"ARRAY"
        chunk = sock.recv(65536)
        if not chunk:
            raise ConnectionError("closed")
        buf.extend(chunk)


def bench_seq(label: str, n: int, make_cmd):
    lat_ms = []
    buf = bytearray()
    with socket.create_connection(("127.0.0.1", PORT)) as s:
        s.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
        t0 = time.perf_counter()
        for i in range(n):
            cmd = make_cmd(i)
            s_t = time.perf_counter()
            s.sendall(cmd)
            read_reply(s, buf)
            lat_ms.append((time.perf_counter() - s_t) * 1000.0)
        elapsed = time.perf_counter() - t0
    lat_ms.sort()
    p50 = lat_ms[int(n * 0.50)]
    p95 = lat_ms[int(n * 0.95)]
    p99 = lat_ms[int(n * 0.99)]
    print(f"{label:<26} | {n/elapsed:10.0f} ops/s | p50={p50:.3f}ms p95={p95:.3f}ms p99={p99:.3f}ms")


def bench_pipeline(label: str, total: int, batch: int, make_cmd):
    buf = bytearray()
    with socket.create_connection(("127.0.0.1", PORT)) as s:
        s.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
        t0 = time.perf_counter()
        sent = 0
        while sent < total:
            cur = min(batch, total - sent)
            payload = b"".join(make_cmd(sent + j) for j in range(cur))
            s.sendall(payload)
            for _ in range(cur):
                read_reply(s, buf)
            sent += cur
        elapsed = time.perf_counter() - t0
    print(f"{label:<26} | {total/elapsed:10.0f} ops/s | batch={batch}, total={total}")


def bench_concurrent(threads: int, per_thread: int):
    def worker(tid: int):
        buf = bytearray()
        with socket.create_connection(("127.0.0.1", PORT)) as s:
            s.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
            for i in range(per_thread):
                k = f"c_{tid}_{i}"
                s.sendall(encode_cmd("SET", k, "val"))
                read_reply(s, buf)
                s.sendall(encode_cmd("GET", k))
                read_reply(s, buf)

    t0 = time.perf_counter()
    with concurrent.futures.ThreadPoolExecutor(max_workers=threads) as ex:
        list(ex.map(worker, range(threads)))
    elapsed = time.perf_counter() - t0
    total_ops = threads * per_thread * 2
    print(f"{f'Concurrent ({threads} clients)':<26} | {total_ops/elapsed:10.0f} ops/s | {total_ops} ops in {elapsed:.2f}s")


def main():
    bench_seq("PING (1 client)", 5000, lambda i: encode_cmd("PING"))
    bench_seq("SET (1 client)", 5000, lambda i: encode_cmd("SET", f"k_{i}", "hello_world"))
    bench_seq("GET (1 client)", 5000, lambda i: encode_cmd("GET", f"k_{i}"))
    bench_pipeline("SET (pipeline=64)", 20000, 64, lambda i: encode_cmd("SET", f"pk_{i}", "hello_world"))
    bench_pipeline("GET (pipeline=64)", 20000, 64, lambda i: encode_cmd("GET", f"pk_{i}"))
    bench_seq("ZADD (2000 items)", 2000, lambda i: encode_cmd("ZADD", "bench_z", str((i * 37) % 1000), f"m_{i}"))
    bench_seq("ZRANGE 0 99 (500x)", 500, lambda i: encode_cmd("ZRANGE", "bench_z", "0", "99"))
    bench_concurrent(8, 1000)


if __name__ == "__main__":
    main()
