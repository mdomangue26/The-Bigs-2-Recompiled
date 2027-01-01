// thebigs2 - match relay (relay.h; server side: relevo_tb2.py).

#include "relay.h"

#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <arpa/inet.h>
#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <thread>

#include <rex/logging/log_category.h>

#include "online.h"
#include "openjam.h"

namespace tb2::relay {
namespace {

#ifdef _WIN32
using Socket = SOCKET;
using Length = int;
constexpr Socket kNoSocket = INVALID_SOCKET;
void Close(Socket& s) {
  if (s != kNoSocket) closesocket(s);
  s = kNoSocket;
}
void Blocking(Socket s, bool blocking) {
  u_long on = blocking ? 0 : 1;
  ioctlsocket(s, FIONBIO, &on);
}
bool InProgress() { return WSAGetLastError() == WSAEWOULDBLOCK; }
constexpr int kSendFlags = 0;
#else
using Socket = int;
using Length = socklen_t;
constexpr Socket kNoSocket = -1;
void Close(Socket& s) {
  if (s != kNoSocket) close(s);
  s = kNoSocket;
}
void Blocking(Socket s, bool blocking) {
  const int flags = fcntl(s, F_GETFL, 0);
  fcntl(s, F_SETFL, blocking ? flags & ~O_NONBLOCK : flags | O_NONBLOCK);
}
bool InProgress() { return errno == EINPROGRESS; }
constexpr int kSendFlags = MSG_NOSIGNAL;
#endif

using Clock = std::chrono::steady_clock;
using std::chrono::milliseconds;
using std::chrono::seconds;

constexpr uint16_t kRelayPort = 3662;
constexpr uint32_t kLoopback = 0x7F000001;
constexpr size_t kMaxPacket = 1500;

// What the game's hooks need to know about the session in progress.
struct Route {
  std::mutex lock;
  uint32_t direct_ip = 0;  // direct join: the host's real address
  uint16_t link_port = 0;  // relayed: the local ends
  uint16_t picture_port = 0;
  unsigned owner = 0;  // the session that wrote it
};
Route& R() {
  static Route* route = new Route;  // never destroyed: threads outlive main
  return *route;
}
std::atomic<unsigned> g_session{0};
std::atomic<unsigned> g_join{0};  // changes to end the previous join
std::atomic<uint16_t> g_join_port{0};

sockaddr_in Address(uint32_t ip, uint16_t port) {
  sockaddr_in a{};
  a.sin_family = AF_INET;
  a.sin_addr.s_addr = htonl(ip);
  a.sin_port = htons(port);
  return a;
}

// A socket bound to 127.0.0.1 (or any, for the relay) on a free port.
Socket Bound(int type, uint32_t ip, uint16_t* port) {
  Socket s = socket(AF_INET, type, 0);
  if (s == kNoSocket) return s;
  sockaddr_in a = Address(ip, 0);
  Length length = sizeof(a);
  if (bind(s, reinterpret_cast<sockaddr*>(&a), sizeof(a)) != 0 ||
      getsockname(s, reinterpret_cast<sockaddr*>(&a), &length) != 0) {
    Close(s);
    return kNoSocket;
  }
  if (port) *port = ntohs(a.sin_port);
  return s;
}

bool Readable(Socket s, milliseconds wait) {
  fd_set set;
  FD_ZERO(&set);
  FD_SET(s, &set);
  timeval tv{static_cast<long>(wait.count() / 1000), static_cast<long>(wait.count() % 1000 * 1000)};
  return select(static_cast<int>(s) + 1, &set, nullptr, nullptr, &tv) > 0;
}

Socket Connect(uint32_t ip, uint16_t port, milliseconds wait) {
  Socket s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
  if (s == kNoSocket) return s;
  Blocking(s, false);
  const sockaddr_in to = Address(ip, port);
  if (connect(s, reinterpret_cast<const sockaddr*>(&to), sizeof(to)) != 0) {
    if (!InProgress()) {
      Close(s);
      return s;
    }
    fd_set write, error;
    FD_ZERO(&write);
    FD_ZERO(&error);
    FD_SET(s, &write);
    FD_SET(s, &error);
    timeval tv{static_cast<long>(wait.count() / 1000),
               static_cast<long>(wait.count() % 1000 * 1000)};
    int failed = 0;
    Length length = sizeof(failed);
    if (select(static_cast<int>(s) + 1, nullptr, &write, &error, &tv) <= 0 || FD_ISSET(s, &error) ||
        getsockopt(s, SOL_SOCKET, SO_ERROR, reinterpret_cast<char*>(&failed), &length) != 0 ||
        failed) {
      Close(s);
      return s;
    }
  }
  Blocking(s, true);
  const int on = 1;
  setsockopt(s, IPPROTO_TCP, TCP_NODELAY, reinterpret_cast<const char*>(&on), sizeof(on));
  return s;
}

bool SendAll(Socket s, const char* data, size_t size) {
  for (size_t sent = 0; sent < size;) {
    const auto n = send(s, data + sent, static_cast<int>(size - sent), kSendFlags);
    if (n <= 0) return false;
    sent += static_cast<size_t>(n);
  }
  return true;
}
bool SendText(Socket s, const std::string& text) { return SendAll(s, text.data(), text.size()); }

// One line, byte by byte: what follows it belongs to the game.
std::string ReadLine(Socket s, seconds wait) {
  const auto until = Clock::now() + wait;
  std::string line;
  while (line.size() < 200) {
    const auto left = std::chrono::duration_cast<milliseconds>(until - Clock::now());
    char c = 0;
    if (left.count() <= 0 || !Readable(s, left) || recv(s, &c, 1, 0) != 1) return {};
    if (c == '\n') return line;
    line += c;
  }
  return {};
}

uint32_t Resolve(const std::string& server) {
  addrinfo hints{};
  hints.ai_family = AF_INET;
  addrinfo* res = nullptr;
  if (getaddrinfo(server.c_str(), nullptr, &hints, &res) != 0 || !res) return 0;
  const uint32_t ip = ntohl(reinterpret_cast<sockaddr_in*>(res->ai_addr)->sin_addr.s_addr);
  freeaddrinfo(res);
  return ip;
}

// "GO <16 hex digits>" -> the UDP key.
bool Key(const std::string& line, uint8_t (&key)[8]) {
  if (line.size() != 19 || line.compare(0, 3, "GO ") != 0) return false;
  for (int i = 0; i < 8; ++i)
    key[i] = static_cast<uint8_t>(std::strtoul(line.substr(3 + 2 * i, 2).c_str(), nullptr, 16));
  return true;
}

// One session: the Game Room's TCP stream between `game` and `peer`, and, when
// it goes through the relay, the datagrams. `join` is 0 for a host session.
struct Bridge {
  Socket game = kNoSocket, peer = kNoSocket;
  Socket udp = kNoSocket, link = kNoSocket, picture = kNoSocket;
  uint16_t link_port = 0, picture_port = 0;
  sockaddr_in relay{}, game_link{}, game_picture{};
  uint8_t key[8] = {};
  bool host = false;
  unsigned id = ++g_session;

  ~Bridge() {
    {
      Route& r = R();
      std::lock_guard lock(r.lock);
      // direct_ip stays until the next join: the game may connect the link late.
      if (r.owner == id) r.link_port = 0, r.picture_port = 0, r.owner = 0;
    }
    Close(game);
    Close(peer);
    Close(udp);
    Close(link);
    Close(picture);
  }

  bool OpenDatagrams(uint32_t relay_ip) {
    relay = Address(relay_ip, kRelayPort);
    udp = Bound(SOCK_DGRAM, 0, nullptr);
    link = Bound(SOCK_DGRAM, kLoopback, &link_port);
    picture = Bound(SOCK_DGRAM, kLoopback, &picture_port);
    game_link = Address(kLoopback, tb2::online::kGamePort);
    // Only the host knows where the game listens for pictures.
    game_picture = Address(kLoopback, host ? tb2::online::kSessionPort : 0);
    return udp != kNoSocket && link != kNoSocket && picture != kNoSocket;
  }

  void Publish(uint32_t direct_ip) {
    Route& r = R();
    std::lock_guard lock(r.lock);
    r.direct_ip = direct_ip;
    r.link_port = udp == kNoSocket ? 0 : link_port;
    r.picture_port = udp == kNoSocket || host ? 0 : picture_port;
    r.owner = id;
  }

  void ToRelay(uint8_t channel, const char* data, size_t size) {
    char out[13 + kMaxPacket];
    std::memcpy(out, "TBR1", 4);
    std::memcpy(out + 4, key, 8);
    out[12] = static_cast<char>(channel);
    if (size) std::memcpy(out + 13, data, size);
    sendto(udp, out, static_cast<int>(13 + size), 0, reinterpret_cast<const sockaddr*>(&relay),
           sizeof(relay));
  }

  // Until both the stream is closed and the game has been quiet for 15 s.
  void Run(unsigned join) {
    Clock::time_point hello{}, heard = Clock::now();
    char data[kMaxPacket + 8];
    while (!join || join == g_join.load()) {
      const bool stream = game != kNoSocket;
      if (!stream && (udp == kNoSocket || Clock::now() - heard > seconds(15))) return;
      if (udp != kNoSocket && Clock::now() - hello >= seconds(1)) {
        hello = Clock::now();
        ToRelay(0, nullptr, 0);
      }
      fd_set set;
      FD_ZERO(&set);
      Socket top = 0;
      for (Socket s : {game, peer, udp, link, picture}) {
        if (s == kNoSocket) continue;
        FD_SET(s, &set);
        top = (std::max)(top, s);
      }
      timeval tv{0, 200000};
      if (select(static_cast<int>(top) + 1, &set, nullptr, nullptr, &tv) <= 0) continue;

      auto pass = [&](Socket from, Socket to) {
        const auto n = recv(from, data, sizeof(data), 0);
        return n > 0 && SendAll(to, data, static_cast<size_t>(n));
      };
      if (stream && ((FD_ISSET(game, &set) && !pass(game, peer)) ||
                     (FD_ISSET(peer, &set) && !pass(peer, game)))) {
        Close(game);
        Close(peer);
        heard = Clock::now();
        continue;
      }
      if (udp == kNoSocket) continue;

      auto from_game = [&](Socket s, sockaddr_in& seen, uint8_t channel) {
        sockaddr_in from{};
        Length length = sizeof(from);
        const auto n = recvfrom(s, data, sizeof(data), 0, reinterpret_cast<sockaddr*>(&from), &length);
        if (n <= 0 || static_cast<size_t>(n) > kMaxPacket ||
            from.sin_addr.s_addr != htonl(kLoopback))
          return;
        seen = from;
        heard = Clock::now();
        ToRelay(channel, data, static_cast<size_t>(n));
      };
      if (FD_ISSET(link, &set)) from_game(link, game_link, 1);
      if (FD_ISSET(picture, &set)) from_game(picture, game_picture, 2);
      if (FD_ISSET(udp, &set)) {
        sockaddr_in from{};
        Length length = sizeof(from);
        const auto n = recvfrom(udp, data, sizeof(data), 0, reinterpret_cast<sockaddr*>(&from), &length);
        if (n <= 5 || from.sin_addr.s_addr != relay.sin_addr.s_addr ||
            from.sin_port != relay.sin_port || std::memcmp(data, "TBR1", 4) != 0)
          continue;
        const bool is_link = data[4] == 1;
        const sockaddr_in& to = is_link ? game_link : game_picture;
        if ((is_link || data[4] == 2) && to.sin_port)
          sendto(is_link ? link : picture, data + 5, static_cast<int>(n - 5), 0,
                 reinterpret_cast<const sockaddr*>(&to), sizeof(to));
      }
    }
  }
};

// A joiner arrived at the relay while we host: our end of it.
void Serve(std::string server, std::string token, std::string id) {
  Bridge b;
  b.host = true;
  const uint32_t ip = Resolve(server);
  b.peer = Connect(ip, kRelayPort, seconds(5));
  if (b.peer == kNoSocket || !SendText(b.peer, "TB2R DATA " + token + " " + id + "\n") ||
      !Key(ReadLine(b.peer, seconds(10)), b.key)) {
    REXLOG_WARN("Online: relay, couldn't answer the other player");
    return;
  }
  b.game = Connect(kLoopback, tb2::online::kSessionPort, seconds(3));
  if (b.game == kNoSocket || !b.OpenDatagrams(ip)) {
    REXLOG_WARN("Online: relay, no Game Room to take the other player to");
    return;
  }
  b.Publish(0);
  REXLOG_INFO("Online: the other player comes through the relay");
  b.Run(0);
  REXLOG_INFO("Online: relay session ended");
}

// The host's side: wait at the relay while we have a Game Room or a match.
void Wait() {
  Socket control = kNoSocket;
  std::string joined_as;  // the token the control connection used
  Clock::time_point retry{}, heard{};
  for (;;) {
    std::string server, token;
    const bool wanted = tb2::online::CurrentRole() == tb2::online::Role::kHost &&
                        tb2::openjam::HostSession(server, token);
    if (control != kNoSocket && (!wanted || token != joined_as || Clock::now() - heard > seconds(60)))
      Close(control);
    if (!wanted) {
      std::this_thread::sleep_for(milliseconds(500));
      continue;
    }
    if (control == kNoSocket) {
      if (Clock::now() < retry) {
        std::this_thread::sleep_for(milliseconds(500));
        continue;
      }
      retry = Clock::now() + seconds(5);
      control = Connect(Resolve(server), kRelayPort, seconds(5));
      if (control == kNoSocket || !SendText(control, "TB2R HOST " + token + "\n") ||
          ReadLine(control, seconds(10)) != "OK") {
        Close(control);
        continue;
      }
      joined_as = token;
      heard = Clock::now();
      REXLOG_INFO("Online: waiting at the relay too");
    }
    if (!Readable(control, milliseconds(500))) continue;
    const std::string line = ReadLine(control, seconds(5));
    heard = Clock::now();
    if (line.empty())
      Close(control);
    else if (line.rfind("JOIN ", 0) == 0)
      std::thread(Serve, server, token, line.substr(5)).detach();
  }
}

// The joiner's side: take the game's connection and find the way to the host.
void Accept(Socket listener, unsigned join, std::string server, std::string token,
            std::string host, uint32_t peer_ip) {
  while (join == g_join.load()) {
    if (!Readable(listener, milliseconds(200))) continue;
    Bridge b;
    b.game = accept(listener, nullptr, nullptr);
    if (b.game == kNoSocket) break;
    // TB2_RELAY_ONLY: skip the direct try (tests).
    if (!std::getenv("TB2_RELAY_ONLY"))
      b.peer = Connect(peer_ip, tb2::online::kSessionPort, seconds(3));
    if (b.peer != kNoSocket) {
      REXLOG_INFO("Online: connected to the host directly");
      b.Publish(peer_ip);
    } else {
      const uint32_t ip = Resolve(server);
      b.peer = Connect(ip, kRelayPort, seconds(5));
      if (b.peer == kNoSocket || !SendText(b.peer, "TB2R JOIN " + token + " " + host + "\n") ||
          !Key(ReadLine(b.peer, seconds(15)), b.key) || !b.OpenDatagrams(ip)) {
        REXLOG_WARN("Online: the host didn't answer, directly or through the relay");
        continue;  // closes the game's connection
      }
      REXLOG_INFO("Online: connected to the host through the relay");
      b.Publish(0);
    }
    b.Run(join);
    REXLOG_INFO("Online: the connection to the host ended");
  }
  Close(listener);
}

}  // namespace

void WatchHosting() {
  static std::once_flag once;
  std::call_once(once, [] { std::thread(Wait).detach(); });
}

void StopJoining() {
  ++g_join;
  g_join_port = 0;
  Route& r = R();
  std::lock_guard lock(r.lock);
  r.direct_ip = 0, r.link_port = 0, r.picture_port = 0, r.owner = 0;
}

uint16_t Join(const std::string& host, uint32_t peer_ip) {
  StopJoining();
  std::string server, token;
  if (host.empty() || !tb2::openjam::Session(server, token)) return 0;
  uint16_t port = 0;
  Socket listener = Bound(SOCK_STREAM, kLoopback, &port);
  if (listener == kNoSocket || listen(listener, 2) != 0) {
    Close(listener);
    return 0;
  }
  g_join_port = port;
  std::thread(Accept, listener, g_join.load(), server, token, host, peer_ip).detach();
  return port;
}

uint16_t JoinPort() { return g_join_port.load(); }

bool RouteLink(uint32_t& ip, uint16_t& port) {
  Route& r = R();
  std::lock_guard lock(r.lock);
  if (r.link_port) {
    ip = kLoopback;
    port = r.link_port;
    return true;
  }
  if (r.direct_ip) ip = r.direct_ip;
  return false;
}

uint16_t PicturePort() {
  Route& r = R();
  std::lock_guard lock(r.lock);
  return r.picture_port;
}

}  // namespace tb2::relay
