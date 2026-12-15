import shlex
import socket
import sys


def encode_resp(parts: list[str]) -> bytes:
    out = [f"*{len(parts)}\r\n".encode()]
    for part in parts:
        b = part.encode()
        out.append(f"${len(b)}\r\n".encode() + b + b"\r\n")
    return b"".join(out)


def read_line(sock: socket.socket, buf: bytearray) -> bytes:
    while True:
        idx = buf.find(b"\r\n")
        if idx != -1:
            line = bytes(buf[:idx])
            del buf[: idx + 2]
            return line
        chunk = sock.recv(4096)
        if not chunk:
            raise ConnectionError("Server closed connection")
        buf.extend(chunk)


def read_exact(sock: socket.socket, buf: bytearray, n: int) -> bytes:
    while len(buf) < n:
        chunk = sock.recv(4096)
        if not chunk:
            raise ConnectionError("Server closed connection")
        buf.extend(chunk)
    data = bytes(buf[:n])
    del buf[:n]
    return data


def decode_resp(sock: socket.socket, buf: bytearray):
    line = read_line(sock, buf)
    prefix, body = line[:1], line[1:]
    if prefix == b"+":
        return body.decode()
    if prefix == b"-":
        return f"(error) {body.decode()}"
    if prefix == b":":
        return f"(integer) {int(body)}"
    if prefix == b"$":
        length = int(body)
        if length == -1:
            return "(nil)"
        data = read_exact(sock, buf, length)
        read_exact(sock, buf, 2)  # \r\n
        return f'"{data.decode()}"'
    if prefix == b"*":
        count = int(body)
        return [decode_resp(sock, buf) for _ in range(count)]
    return line.decode()


def main():
    host = sys.argv[1] if len(sys.argv) > 1 else "127.0.0.1"
    port = int(sys.argv[2]) if len(sys.argv) > 2 else 6379
    buf = bytearray()

    with socket.create_connection((host, port)) as sock:
        print(f"Connected to {host}:{port} (type 'quit' to exit)")
        while True:
            try:
                raw = input("127.0.0.1:6379> ").strip()
            except (EOFError, KeyboardInterrupt):
                print()
                break
            if not raw:
                continue
            if raw.lower() in {"quit", "exit"}:
                break
            parts = shlex.split(raw)
            sock.sendall(encode_resp(parts))
            reply = decode_resp(sock, buf)
            if isinstance(reply, list):
                for i, item in enumerate(reply, 1):
                    print(f"{i}) {item}")
            else:
                print(reply)


if __name__ == "__main__":
    main()
