#include "unitedone/local_server.hpp"

#include <algorithm>
#include <cctype>
#include <cstring>
#include <sstream>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

namespace unitedone {

namespace {

#if defined(_WIN32)
using SocketHandle = SOCKET;
constexpr SocketHandle kInvalidSocket = INVALID_SOCKET;

void ensureWinsock() {
  static const bool initialized = [] {
    WSADATA data{};
    return WSAStartup(MAKEWORD(2, 2), &data) == 0;
  }();
  (void)initialized;
}

void closeSocket(SocketHandle socket) {
  if (socket != kInvalidSocket) closesocket(socket);
}

void disableSigpipe(SocketHandle) {}
#else
using SocketHandle = int;
constexpr SocketHandle kInvalidSocket = -1;

void ensureWinsock() {}

void closeSocket(SocketHandle socket) {
  if (socket != kInvalidSocket) ::close(socket);
}

void disableSigpipe(SocketHandle socket) {
#if defined(SO_NOSIGPIPE)
  int one = 1;
  ::setsockopt(socket, SOL_SOCKET, SO_NOSIGPIPE, reinterpret_cast<const char*>(&one),
               sizeof(one));
#else
  (void)socket;
#endif
}
#endif

std::string lowerAscii(std::string text) {
  for (char& ch : text) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
  return text;
}

std::string trim(std::string text) {
  size_t begin = 0;
  while (begin < text.size() && (text[begin] == ' ' || text[begin] == '\t' || text[begin] == '\r')) {
    ++begin;
  }
  size_t end = text.size();
  while (end > begin &&
         (text[end - 1] == ' ' || text[end - 1] == '\t' || text[end - 1] == '\r')) {
    --end;
  }
  return text.substr(begin, end - begin);
}

bool sendAll(SocketHandle socket, const std::string& data) {
  size_t sent = 0;
  while (sent < data.size()) {
#if defined(_WIN32)
    const int written =
        ::send(socket, data.data() + sent, static_cast<int>(data.size() - sent), 0);
#else
#if defined(MSG_NOSIGNAL)
    constexpr int kSendFlags = MSG_NOSIGNAL;
#else
    constexpr int kSendFlags = 0;
#endif
    const ssize_t written =
        ::send(socket, data.data() + sent, data.size() - sent, kSendFlags);
#endif
    if (written <= 0) return false;
    sent += static_cast<size_t>(written);
  }
  return true;
}

bool waitReadable(SocketHandle socket, int timeoutMs) {
  fd_set set;
  FD_ZERO(&set);
  FD_SET(socket, &set);
  timeval timeout{};
  timeout.tv_sec = timeoutMs / 1000;
  timeout.tv_usec = (timeoutMs % 1000) * 1000;
#if defined(_WIN32)
  return ::select(0, &set, nullptr, nullptr, &timeout) > 0;
#else
  return ::select(socket + 1, &set, nullptr, nullptr, &timeout) > 0;
#endif
}

const char* statusText(int status) {
  switch (status) {
    case 200: return "OK";
    case 204: return "No Content";
    case 400: return "Bad Request";
    case 401: return "Unauthorized";
    case 404: return "Not Found";
    case 405: return "Method Not Allowed";
    case 409: return "Conflict";
    case 413: return "Payload Too Large";
    case 422: return "Unprocessable Entity";
    case 500: return "Internal Server Error";
    default: return "OK";
  }
}

constexpr size_t kMaxRequestBytes = 4 * 1024 * 1024;

}  // namespace

LocalHttpServer::LocalHttpServer() = default;

LocalHttpServer::~LocalHttpServer() {
  stop();
}

bool LocalHttpServer::start(int port, Handler handler, std::string* error) {
  if (running_.load()) {
    if (error) *error = "server already running";
    return false;
  }
  ensureWinsock();

  SocketHandle listener = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
  if (listener == kInvalidSocket) {
    if (error) *error = "cannot create socket";
    return false;
  }
  disableSigpipe(listener);
  int reuse = 1;
  ::setsockopt(listener, SOL_SOCKET, SO_REUSEADDR, reinterpret_cast<const char*>(&reuse),
               sizeof(reuse));

  sockaddr_in address{};
  address.sin_family = AF_INET;
  address.sin_port = htons(static_cast<uint16_t>(port));
  address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  if (::bind(listener, reinterpret_cast<sockaddr*>(&address), sizeof(address)) != 0) {
    closeSocket(listener);
    if (error) *error = "cannot bind 127.0.0.1:" + std::to_string(port);
    return false;
  }
  if (::listen(listener, 8) != 0) {
    closeSocket(listener);
    if (error) *error = "cannot listen on socket";
    return false;
  }

  sockaddr_in bound{};
#if defined(_WIN32)
  int boundLength = sizeof(bound);
#else
  socklen_t boundLength = sizeof(bound);
#endif
  if (::getsockname(listener, reinterpret_cast<sockaddr*>(&bound), &boundLength) == 0) {
    port_ = ntohs(bound.sin_port);
  } else {
    port_ = port;
  }

  handler_ = std::move(handler);
  listenSocket_ = static_cast<intptr_t>(listener);
  stopRequested_.store(false);
  running_.store(true);
  thread_ = std::thread(&LocalHttpServer::run, this);
  return true;
}

void LocalHttpServer::stop() {
  if (!running_.load() && !thread_.joinable()) return;
  stopRequested_.store(true);
  if (thread_.joinable()) thread_.join();
  closeSocket(static_cast<SocketHandle>(listenSocket_));
  listenSocket_ = -1;
  running_.store(false);
}

void LocalHttpServer::run() {
  const SocketHandle listener = static_cast<SocketHandle>(listenSocket_);
  while (!stopRequested_.load()) {
    if (!waitReadable(listener, 150)) continue;
    sockaddr_in clientAddress{};
#if defined(_WIN32)
    int clientLength = sizeof(clientAddress);
#else
    socklen_t clientLength = sizeof(clientAddress);
#endif
    SocketHandle client =
        ::accept(listener, reinterpret_cast<sockaddr*>(&clientAddress), &clientLength);
    if (client == kInvalidSocket) continue;
    disableSigpipe(client);
    handleClient(static_cast<intptr_t>(client));
    closeSocket(client);
  }
  running_.store(false);
}

void LocalHttpServer::handleClient(intptr_t clientHandle) {
  const SocketHandle client = static_cast<SocketHandle>(clientHandle);
  std::string buffer;
  buffer.reserve(1024);
  char chunk[4096];
  size_t headerEnd = std::string::npos;
  while (headerEnd == std::string::npos) {
    if (!waitReadable(client, 3000)) return;
#if defined(_WIN32)
    const int got = ::recv(client, chunk, static_cast<int>(sizeof(chunk)), 0);
#else
    const ssize_t got = ::recv(client, chunk, sizeof(chunk), 0);
#endif
    if (got <= 0) return;
    buffer.append(chunk, static_cast<size_t>(got));
    headerEnd = buffer.find("\r\n\r\n");
    if (buffer.size() > kMaxRequestBytes && headerEnd == std::string::npos) return;
  }

  const std::string headerBlock = buffer.substr(0, headerEnd);
  std::string body = buffer.substr(headerEnd + 4);

  LocalHttpRequest request;
  std::istringstream headerStream(headerBlock);
  std::string line;
  if (!std::getline(headerStream, line)) return;
  if (!line.empty() && line.back() == '\r') line.pop_back();
  {
    std::istringstream requestLine(line);
    std::string version;
    requestLine >> request.method >> request.target >> version;
  }
  const size_t queryPos = request.target.find('?');
  if (queryPos == std::string::npos) {
    request.path = request.target;
  } else {
    request.path = request.target.substr(0, queryPos);
    request.query = request.target.substr(queryPos + 1);
  }

  size_t contentLength = 0;
  while (std::getline(headerStream, line)) {
    if (!line.empty() && line.back() == '\r') line.pop_back();
    const size_t colon = line.find(':');
    if (colon == std::string::npos) continue;
    const std::string key = lowerAscii(trim(line.substr(0, colon)));
    const std::string value = trim(line.substr(colon + 1));
    if (key.empty()) continue;
    request.headers[key] = value;
    if (key == "content-length") {
      try {
        contentLength = static_cast<size_t>(std::stoull(value));
      } catch (...) {
        contentLength = 0;
      }
    }
  }

  if (contentLength > kMaxRequestBytes) {
    LocalHttpResponse response;
    response.status = 413;
    response.body = "{\"ok\":false,\"error\":\"request body too large\"}";
    std::ostringstream out;
    out << "HTTP/1.1 " << response.status << " " << statusText(response.status) << "\r\n"
        << "Content-Type: " << response.contentType << "\r\n"
        << "Content-Length: " << response.body.size() << "\r\n"
        << "Connection: close\r\n\r\n"
        << response.body;
    sendAll(client, out.str());
    return;
  }

  while (body.size() < contentLength) {
    if (!waitReadable(client, 3000)) break;
#if defined(_WIN32)
    const int got = ::recv(client, chunk, static_cast<int>(sizeof(chunk)), 0);
#else
    const ssize_t got = ::recv(client, chunk, sizeof(chunk), 0);
#endif
    if (got <= 0) break;
    body.append(chunk, static_cast<size_t>(got));
  }
  if (body.size() > contentLength && contentLength > 0) body.resize(contentLength);
  request.body = std::move(body);

  LocalHttpResponse response;
  if (handler_) {
    try {
      response = handler_(request);
    } catch (const std::exception& exception) {
      response.status = 500;
      response.body = std::string("{\"ok\":false,\"error\":\"") + exception.what() + "\"}";
    } catch (...) {
      response.status = 500;
      response.body = "{\"ok\":false,\"error\":\"internal error\"}";
    }
  } else {
    response.status = 404;
    response.body = "{\"ok\":false,\"error\":\"no handler\"}";
  }

  std::ostringstream out;
  out << "HTTP/1.1 " << response.status << " " << statusText(response.status) << "\r\n"
      << "Content-Type: " << response.contentType << "\r\n"
      << "Content-Length: " << response.body.size() << "\r\n"
      << "Cache-Control: no-store\r\n"
      << "Connection: close\r\n";
  for (const auto& header : response.headers) {
    out << header.first << ": " << header.second << "\r\n";
  }
  out << "\r\n";
  sendAll(client, out.str() + response.body);
}

}  // namespace unitedone
