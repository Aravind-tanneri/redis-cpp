#include "resp.hpp"
#include "store.hpp"

#include <cerrno>
#include <cstddef>
#include <cstring>
#include <iostream>
#include <string>
#include <thread>
#include <vector>
#include <algorithm>
#include <limits>

#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
using SocketFd = SOCKET;
constexpr SocketFd kInvalidSocket = INVALID_SOCKET;
inline void close_socket(SocketFd fd) { closesocket(fd); }
#else
#include <arpa/inet.h>
#include <netdb.h>
#include <sys/socket.h>
#include <sys/types.h>
#include <unistd.h>
using SocketFd = int;
constexpr SocketFd kInvalidSocket = -1;
inline void close_socket(SocketFd fd) { close(fd); }
#endif

namespace {

bool send_all(SocketFd fd, const std::string& data) {
  size_t sent = 0;
  while (sent < data.size()) {
    size_t remaining =data.size()-sent;
#ifdef _WIN32
    
    int chunk = static_cast<int>(std::min<size_t>(remaining,std::numeric_limits<int>::max()));
    int n = send(fd, data.data() + sent, chunk, 0);
    if (n == SOCKET_ERROR) return false;
#else
    ssize_t n = send(fd, data.data() + sent, data.size() - sent, 0);
    if (n < 0) {
      if (errno == EINTR) continue;
      return false;
    }
#endif
    sent += static_cast<size_t>(n);
  }
  return true;
}

void handle_client(SocketFd client_fd, KeyValueStore& store) {
  char buffer[65536];
  std::string read_buffer;
  std::string write_buffer;

  while (true) {
#ifdef _WIN32
    int bytes_received = recv(client_fd, buffer, sizeof(buffer), 0);
#else
    ssize_t bytes_received = recv(client_fd, buffer, sizeof(buffer), 0);
#endif
    if (bytes_received <= 0) break;

    read_buffer.append(buffer, static_cast<size_t>(bytes_received));

    std::vector<std::string> args;
    size_t read_offset = 0;
    size_t consumed = 0;
    bool should_close = false;

    while (read_offset < read_buffer.size()) {
      std::string_view view(read_buffer.data() + read_offset,
                            read_buffer.size() - read_offset);
      ParseStatus status = parse_resp_array(view, args, consumed);
      if (status == ParseStatus::Incomplete) break;
      if (status == ParseStatus::Error) {
        write_buffer += encode_error("ERR invalid RESP request");
        should_close = true;
        break;
      }

      read_offset += consumed;
      write_buffer += handle_command(args, store);
    }

    if (!write_buffer.empty()) {
      if (!send_all(client_fd, write_buffer)) {
        should_close = true;
      }
      write_buffer.clear();
    }

    if (read_offset == read_buffer.size()) {
      read_buffer.clear();
    } else if (read_offset > 0) {
      read_buffer.erase(0, read_offset);
    }

    if (should_close) break;
  }

  close_socket(client_fd);
}

}  // namespace

int main(int argc, char** argv) {
  (void)argc;
  (void)argv;

  // Flush after every std::cout / std::cerr
  std::cout << std::unitbuf;
  std::cerr << std::unitbuf;

#ifdef _WIN32
  WSADATA wsa_data;
  if (WSAStartup(MAKEWORD(2, 2), &wsa_data) != 0) {
    std::cerr << "WSAStartup failed\n";
    return 1;
  }
#endif

  SocketFd server_fd = socket(AF_INET, SOCK_STREAM, 0);
  if (server_fd == kInvalidSocket) {
    std::cerr << "Failed to create server socket\n";
    return 1;
  }

  // Since the tester restarts your program quite often, setting SO_REUSEADDR
  // ensures that we don't run into 'Address already in use' errors.
  int reuse = 1;
  if (setsockopt(server_fd, SOL_SOCKET, SO_REUSEADDR,
                 reinterpret_cast<const char*>(&reuse), sizeof(reuse)) < 0) {
    std::cerr << "setsockopt failed\n";
    return 1;
  }

  struct sockaddr_in server_addr {};
  server_addr.sin_family = AF_INET;
  server_addr.sin_addr.s_addr = INADDR_ANY;
  server_addr.sin_port = htons(6379);

  if (bind(server_fd, (struct sockaddr*)&server_addr, sizeof(server_addr)) != 0) {
    std::cerr << "Failed to bind to port 6379\n";
    return 1;
  }

  int connection_backlog = 128;
  if (listen(server_fd, connection_backlog) != 0) {
    std::cerr << "listen failed\n";
    return 1;
  }

  KeyValueStore store;
  std::cout << "Waiting for clients to connect...\n";

  while (true) {
    struct sockaddr_in client_addr {};
    socklen_t client_addr_len = sizeof(client_addr);

    SocketFd client_fd = accept(server_fd, (struct sockaddr*)&client_addr, &client_addr_len);
    if (client_fd == kInvalidSocket) {
      std::cerr << "accept failed\n";
      continue;
    }
    std::cout << "Client connected\n";

    std::thread client_thread([client_fd, &store]() {
      handle_client(client_fd, store);
    });
    client_thread.detach();
  }

  close_socket(server_fd);
#ifdef _WIN32
  WSACleanup();
#endif
  return 0;
}
