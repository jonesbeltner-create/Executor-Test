#pragma once

#include <atomic>
#include <cstdint>
#include <functional>
#include <map>
#include <string>
#include <thread>

#include "unitedone/export.hpp"

namespace unitedone {

struct LocalHttpRequest {
  std::string method;
  std::string target;
  std::string path;
  std::string query;
  std::map<std::string, std::string> headers;
  std::string body;
};

struct LocalHttpResponse {
  int status = 200;
  std::string contentType = "application/json";
  std::string body;
  std::map<std::string, std::string> headers;
};

// Minimal single-threaded HTTP/1.1 server bound to 127.0.0.1, used by the
// iOS/Android test console (Safari / Chrome on the same device). No external
// dependencies: POSIX sockets on Apple/Android/Linux, Winsock on Windows.
class LocalHttpServer {
 public:
  using Handler = std::function<LocalHttpResponse(const LocalHttpRequest&)>;

  LocalHttpServer();
  ~LocalHttpServer();
  LocalHttpServer(const LocalHttpServer&) = delete;
  LocalHttpServer& operator=(const LocalHttpServer&) = delete;

  // Binds 127.0.0.1:port (0 picks an ephemeral port). Returns false on failure.
  bool start(int port, Handler handler, std::string* error = nullptr);
  void stop();
  bool running() const { return running_.load(); }
  int port() const { return port_; }

 private:
  void run();
  void handleClient(intptr_t clientSocket);

  std::thread thread_;
  std::atomic<bool> running_{false};
  std::atomic<bool> stopRequested_{false};
  int port_ = 0;
  intptr_t listenSocket_ = -1;
  Handler handler_;
};

}  // namespace unitedone
