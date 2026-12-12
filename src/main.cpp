#include "resp.hpp"
#include "store.hpp"

#include <cerrno>
#include <cstring>
#include <iostream>
#include <string>
#include <thread>
#include <vector>
#include <unistd.h>
#include <sys/types.h>
#include <sys/socket.h>
#include <arpa/inet.h>
#include <netdb.h>

namespace {

bool send_all(int fd, const std::string& data) {
  size_t sent = 0;
  while (sent < data.size()) {
    ssize_t n = send(fd, data.data() + sent, data.size() - sent, 0);
    if (n < 0) {
      if (errno == EINTR) continue;
      return false;
    }
    sent += static_cast<size_t>(n);
  }
  return true;
}

void handle_client(int client_fd, KeyValueStore& store) {
  char buffer[4096];
  std::string read_buffer;

  while (true) {
    ssize_t bytes_received = recv(client_fd, buffer, sizeof(buffer), 0);
    if (bytes_received <= 0) break;

    read_buffer.append(buffer, static_cast<size_t>(bytes_received));

    std::vector<std::string> args;
    size_t consumed = 0;
    bool should_close = false;

    while (!read_buffer.empty()) {
      ParseStatus status = parse_resp_array(read_buffer, args, consumed);
      if (status == ParseStatus::Incomplete) break;
      if (status == ParseStatus::Error) {
        send_all(client_fd, encode_error("ERR invalid RESP request"));
        should_close = true;
        break;
      }

      read_buffer.erase(0, consumed);
      std::string response = handle_command(args, store);
      if (!send_all(client_fd, response)) {
        should_close = true;
        break;
      }
    }

    if (should_close) break;
  }

  close(client_fd);
}

}  // namespace

int main(int argc, char** argv) {
  (void)argc;
  (void)argv;

  // Flush after every std::cout / std::cerr
  std::cout << std::unitbuf;
  std::cerr << std::unitbuf;

  int server_fd = socket(AF_INET, SOCK_STREAM, 0);
  if (server_fd < 0) {
    std::cerr << "Failed to create server socket\n";
    return 1;
  }

  // Since the tester restarts your program quite often, setting SO_REUSEADDR
  // ensures that we don't run into 'Address already in use' errors.
  int reuse = 1;
  if (setsockopt(server_fd, SOL_SOCKET, SO_REUSEADDR, &reuse, sizeof(reuse)) < 0) {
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

    int client_fd = accept(server_fd, (struct sockaddr*)&client_addr, &client_addr_len);
    if (client_fd < 0) {
      std::cerr << "accept failed\n";
      continue;
    }
    std::cout << "Client connected\n";

    std::thread client_thread([client_fd, &store]() {
      handle_client(client_fd, store);
    });
    client_thread.detach();
  }

  close(server_fd);
  return 0;
}
