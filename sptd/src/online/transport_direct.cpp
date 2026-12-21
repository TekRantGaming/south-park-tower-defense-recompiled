// Direct UDP: the fallback network, for a LAN or a host with its port forwarded (settings online_port, online_join).
//
// One UDP socket per player (online_port, 27090 by default; the next free one of eight when another copy on this PC
// has it). Every packet is [magic "SPTD"][wire version][type][from peer 8][to peer 8][body]:
//   DATA       a router frame for `to`; the host forwards one that is not for it (players who joined the same host
//              reach each other through it, so only the host needs an open port)
//   HELLO/ACK  learns a peer's address and name; PING/PONG measure the round trip and keep the peer alive
//   FIND       asks for the session a host advertises (broadcast on the LAN, and sent to online_join); ADVERT answers
//
// A player who sets online_join (the launcher's Join by IP) is taken to that host's game once it answers, the way a
// Steam invite does; the host also shows in the game's match lists.

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <mutex>
#include <random>
#include <string>
#include <thread>
#include <vector>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
using SocketHandle = SOCKET;
constexpr SocketHandle kNoSocket = INVALID_SOCKET;
#else
#include <arpa/inet.h>
#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>
using SocketHandle = int;
constexpr SocketHandle kNoSocket = -1;
#endif

#include <rex/logging/logger.h>
#include <rex/path_settings.h>

#include "../settings.h"
#include "transport.h"

namespace sptd::online {
namespace {

using Clock = std::chrono::steady_clock;

constexpr uint8_t kWire = 1;
constexpr size_t kHeader = 4 + 1 + 1 + 8 + 8;
constexpr int kPortRange = 8;
enum Type : uint8_t { kData = 1, kHello = 2, kHelloAck = 3, kFind = 4, kAdvert = 5, kPing = 6, kPong = 7 };

void Put64(uint8_t* p, uint64_t v) {
  for (int i = 0; i < 8; ++i) p[i] = uint8_t(v >> (56 - 8 * i));
}
uint64_t Get64(const uint8_t* p) {
  uint64_t v = 0;
  for (int i = 0; i < 8; ++i) v = v << 8 | p[i];
  return v;
}

std::string AddressText(const sockaddr_in& a) {
  char text[32];
  const uint32_t ip = ntohl(a.sin_addr.s_addr);
  std::snprintf(text, sizeof(text), "%u.%u.%u.%u:%u", ip >> 24, (ip >> 16) & 255, (ip >> 8) & 255, ip & 255,
                ntohs(a.sin_port));
  return text;
}

bool SameAddress(const sockaddr_in& a, const sockaddr_in& b) {
  return a.sin_addr.s_addr == b.sin_addr.s_addr && a.sin_port == b.sin_port;
}

// "host" or "host:port" (a name or an IPv4 address) to an address; the port defaults to `port`.
bool Resolve(const std::string& text, uint16_t port, sockaddr_in& out) {
  std::string host = text;
  if (auto colon = text.rfind(':'); colon != std::string::npos) {
    host = text.substr(0, colon);
    port = uint16_t(std::atoi(text.c_str() + colon + 1));
  }
  addrinfo hints{}, *result = nullptr;
  hints.ai_family = AF_INET;
  hints.ai_socktype = SOCK_DGRAM;
  if (host.empty() || getaddrinfo(host.c_str(), nullptr, &hints, &result) != 0 || !result) return false;
  out = *reinterpret_cast<sockaddr_in*>(result->ai_addr);
  out.sin_port = htons(port);
  freeaddrinfo(result);
  return port != 0;
}

// The player's lasting id for direct games, kept in the user folder next to the saves.
uint64_t StoredId(bool& stored) {
  std::mt19937_64 rng{std::random_device{}() ^ uint64_t(Clock::now().time_since_epoch().count())};
  const auto root = REX_PATHS().user_root.Get();
  const auto file = std::filesystem::path(root) / "online-id.txt";
  stored = false;
  if (!root.empty()) {
    std::ifstream in(file);
    std::string text;
    if (in >> text) {
      const uint64_t id = std::strtoull(text.c_str(), nullptr, 16);
      if (id) {
        stored = true;
        return id;
      }
    }
  }
  uint64_t id = 0;
  while (!id) id = rng();
  if (!root.empty()) {
    std::ofstream out(file);
    char text[24];
    std::snprintf(text, sizeof(text), "%016llX", static_cast<unsigned long long>(id));
    out << text << "\n";
    stored = bool(out);
  }
  return id;
}

class Direct final : public Transport {
 public:
  Direct(const TransportSinks& sinks) : sinks_(sinks) {}
  ~Direct() override { Shutdown(); }

  bool Open(Identity& self, std::string& why) {
#ifdef _WIN32
    WSADATA data;
    if (WSAStartup(MAKEWORD(2, 2), &data) != 0) return why = "Winsock did not start", false;
    wsa_ = true;
#endif
    const uint16_t first = uint16_t(Settings().online_port.Get());
    for (int i = 0; i < kPortRange && socket_ == kNoSocket; ++i) {
      SocketHandle s = ::socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
      if (s == kNoSocket) break;
      int yes = 1;
      setsockopt(s, SOL_SOCKET, SO_BROADCAST, reinterpret_cast<const char*>(&yes), sizeof(yes));
      sockaddr_in a{};
      a.sin_family = AF_INET;
      a.sin_port = htons(uint16_t(first + i));
      a.sin_addr.s_addr = htonl(INADDR_ANY);
      if (::bind(s, reinterpret_cast<sockaddr*>(&a), sizeof(a)) == 0) {
        socket_ = s;
        port_ = uint16_t(first + i);
      } else {
        Close(s);
      }
    }
    if (socket_ == kNoSocket) return why = "no free UDP port from " + std::to_string(first), false;
#ifdef _WIN32
    DWORD timeout = 20;
    setsockopt(socket_, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&timeout), sizeof(timeout));
    // A send to a closed port must not end the receives (Windows reports it on the next recvfrom).
    BOOL off = FALSE;
    DWORD bytes = 0;
    WSAIoctl(socket_, _WSAIOW(IOC_VENDOR, 12), &off, sizeof(off), nullptr, 0, &bytes, nullptr, nullptr);
#else
    timeval timeout{0, 20000};
    setsockopt(socket_, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout));
#endif
    bool stored = false;
    self.peer = StoredId(stored);
    if (port_ != first) {  // another copy on this PC has the first port (and the stored id): a fresh id
      std::mt19937_64 rng{std::random_device{}() ^ port_};
      self.peer = rng() | 1;
    }
    std::string name = Settings().online_name.Get();
    if (name.empty())
      if (const char* user = std::getenv(
#ifdef _WIN32
              "USERNAME"
#else
              "USER"
#endif
              ))
        name = user;
    self.name = CleanName(name);
    self_ = self.peer;
    name_ = self.name;
    REXLOG_INFO("SPTD online: direct UDP on port {} (id {:016X}{})", port_, self_,
                port_ != first ? ", a second copy on this PC" : "");

    const std::string join = Settings().online_join.Get();
    if (!join.empty()) {
      if (Resolve(join, first, join_)) {
        joining_ = true;
        REXLOG_INFO("SPTD online: joining the direct game at {}", AddressText(join_));
      } else {
        REXLOG_WARN("SPTD online: \"{}\" is not an address this PC can reach (online_join)", join);
      }
    }
    thread_ = std::thread([this] { Run(); });
    return true;
  }

  Network Kind() const override { return Network::Direct; }

  bool Send(uint64_t peer, const uint8_t* data, size_t size, bool) override {
    sockaddr_in to{};
    {
      std::lock_guard lock(mutex_);
      auto it = peers_.find(peer);
      if (it != peers_.end() && it->second.known) {
        to = it->second.address;
      } else if (hub_ && hub_ != peer) {  // through the host
        auto hub = peers_.find(hub_);
        if (hub == peers_.end() || !hub->second.known) return false;
        to = hub->second.address;
      } else {
        return false;
      }
    }
    return Packet(to, kData, peer, data, size);
  }

  void Connect(uint64_t peer) override {
    sockaddr_in to{};
    {
      std::lock_guard lock(mutex_);
      Peer& p = peers_[peer];
      if (p.state == PeerState::Unknown || p.state == PeerState::Lost) p.state = PeerState::Connecting;
      if (!p.known) return;
      to = p.address;
      if (adverts_.count(peer)) hub_ = peer;  // the host the game joins: others are reached through it
    }
    Packet(to, kHello, peer, reinterpret_cast<const uint8_t*>(name_.data()), name_.size());
  }

  void Disconnect(uint64_t peer) override {
    std::lock_guard lock(mutex_);
    if (auto it = peers_.find(peer); it != peers_.end()) it->second.state = PeerState::Unknown;
  }

  PeerState State(uint64_t peer) const override {
    std::lock_guard lock(mutex_);
    auto it = peers_.find(peer);
    if (it == peers_.end()) return hub_ ? PeerState::Connected : PeerState::Unknown;
    return it->second.state;
  }

  int PingMs(uint64_t peer) const override {
    std::lock_guard lock(mutex_);
    auto it = peers_.find(peer);
    return it == peers_.end() ? 0 : it->second.ping_ms;
  }

  void Advertise(const Advert& advert) override {
    std::lock_guard lock(mutex_);
    advert_ = advert;
    advertising_ = true;
  }

  void Unadvertise() override {
    std::lock_guard lock(mutex_);
    advertising_ = false;
  }

  std::vector<Advert> Find(int timeout_ms) override {
    {
      std::lock_guard lock(mutex_);
      found_.clear();
    }
    SendFind();
    const auto until = Clock::now() + std::chrono::milliseconds(std::min(timeout_ms, 1200));
    std::unique_lock lock(mutex_);
    found_changed_.wait_until(lock, until, [&] { return stop_.load(); });
    std::vector<Advert> out;
    for (auto& [host, a] : found_) out.push_back(a);
    return out;
  }

  bool Query(uint64_t host, Advert& out, int) override {
    std::lock_guard lock(mutex_);
    auto it = adverts_.find(host);
    if (it == adverts_.end()) return false;
    out = it->second;
    return true;
  }

  void Shutdown() override {
    if (stop_.exchange(true)) return;
    found_changed_.notify_all();
    if (thread_.joinable()) thread_.join();
    if (socket_ != kNoSocket) Close(socket_);
    socket_ = kNoSocket;
#ifdef _WIN32
    if (wsa_) WSACleanup();
#endif
  }

 private:
  struct Peer {
    sockaddr_in address{};
    bool known = false;
    PeerState state = PeerState::Unknown;
    int ping_ms = 0;
    Clock::time_point heard{};
    std::string name;
  };

  static void Close(SocketHandle s) {
#ifdef _WIN32
    closesocket(s);
#else
    close(s);
#endif
  }

  bool Packet(const sockaddr_in& to, Type type, uint64_t dest, const uint8_t* body, size_t size) {
    std::vector<uint8_t> p(kHeader + size);
    std::memcpy(p.data(), "SPTD", 4);
    p[4] = kWire;
    p[5] = type;
    Put64(p.data() + 6, self_);
    Put64(p.data() + 14, dest);
    if (size) std::memcpy(p.data() + kHeader, body, size);
    return Raw(to, p);
  }

  bool Raw(const sockaddr_in& to, const std::vector<uint8_t>& p) {
    return ::sendto(socket_, reinterpret_cast<const char*>(p.data()), int(p.size()), 0,
                    reinterpret_cast<const sockaddr*>(&to), sizeof(to)) == int(p.size());
  }

  void SendFind() {
    std::vector<sockaddr_in> targets;
    {
      std::lock_guard lock(mutex_);
      if (joining_ || join_.sin_port) targets.push_back(join_);
      for (auto& [id, p] : peers_)
        if (p.known && adverts_.count(id)) targets.push_back(p.address);
    }
    if (Settings().online_lan.Get()) {
      const uint16_t first = uint16_t(Settings().online_port.Get());
      for (int i = 0; i < kPortRange; ++i) {
        sockaddr_in b{};
        b.sin_family = AF_INET;
        b.sin_port = htons(uint16_t(first + i));
        b.sin_addr.s_addr = htonl(INADDR_BROADCAST);
        targets.push_back(b);
        b.sin_addr.s_addr = htonl(INADDR_LOOPBACK);  // copies on this PC (a broadcast may not come back)
        if (first + i != port_) targets.push_back(b);
      }
    }
    for (auto& t : targets) Packet(t, kFind, 0, nullptr, 0);
  }

  void Run() {
    std::vector<uint8_t> buf(65536);
    auto next_tick = Clock::now();
    auto next_join = Clock::now();
    while (!stop_) {
      sockaddr_in from{};
#ifdef _WIN32
      int from_len = sizeof(from);
#else
      socklen_t from_len = sizeof(from);
#endif
      const int n = int(::recvfrom(socket_, reinterpret_cast<char*>(buf.data()), int(buf.size()), 0,
                                   reinterpret_cast<sockaddr*>(&from), &from_len));
      if (n >= int(kHeader) && std::memcmp(buf.data(), "SPTD", 4) == 0 && buf[4] == kWire)
        Handle(from, Type(buf[5]), Get64(buf.data() + 6), Get64(buf.data() + 14), buf.data() + kHeader, n - kHeader);
      const auto now = Clock::now();
      if (joining_ && now >= next_join) {  // ask the host to join until it answers
        Packet(join_, kFind, 0, nullptr, 0);
        next_join = now + std::chrono::seconds(1);
      }
      if (now >= next_tick) {
        Tick(now);
        next_tick = now + std::chrono::seconds(1);
      }
    }
  }

  void Tick(Clock::time_point now) {
    std::vector<std::pair<uint64_t, sockaddr_in>> ping;
    std::vector<uint64_t> lost;
    {
      std::lock_guard lock(mutex_);
      for (auto& [id, p] : peers_) {
        if (!p.known || p.state == PeerState::Unknown || p.state == PeerState::Lost) continue;
        if (p.state == PeerState::Connected && now - p.heard > std::chrono::seconds(15)) {
          p.state = PeerState::Lost;
          lost.push_back(id);
          continue;
        }
        ping.emplace_back(id, p.address);
      }
    }
    for (auto& [id, a] : ping) {
      uint8_t t[8];
      Put64(t, uint64_t(std::chrono::duration_cast<std::chrono::microseconds>(now.time_since_epoch()).count()));
      Packet(a, kPing, id, t, 8);
    }
    for (uint64_t id : lost) {
      REXLOG_WARN("SPTD online: no word from peer {:016X} for 15 seconds", id);
      sinks_.lost(id);
    }
  }

  void Heard(uint64_t from, const sockaddr_in& address, bool relayed) {
    Peer& p = peers_[from];
    if (!relayed) {
      if (!p.known || !SameAddress(p.address, address))
        REXLOG_INFO("SPTD online: peer {:016X} at {}", from, AddressText(address));
      p.address = address;
      p.known = true;
    }
    p.heard = Clock::now();
    p.state = PeerState::Connected;
  }

  void Handle(const sockaddr_in& from, Type type, uint64_t sender, uint64_t dest, const uint8_t* body, size_t size) {
    if (sender == self_) return;  // our own broadcast
    switch (type) {
      case kData: {
        if (dest != self_) {  // for another player of this host's game: forwarded
          sockaddr_in to{};
          {
            std::lock_guard lock(mutex_);
            Heard(sender, from, false);
            auto it = peers_.find(dest);
            if (it == peers_.end() || !it->second.known) return;
            to = it->second.address;
          }
          std::vector<uint8_t> p(kHeader + size);
          std::memcpy(p.data(), "SPTD", 4);
          p[4] = kWire;
          p[5] = kData;
          Put64(p.data() + 6, sender);
          Put64(p.data() + 14, dest);
          std::memcpy(p.data() + kHeader, body, size);
          Raw(to, p);
          return;
        }
        {
          std::lock_guard lock(mutex_);
          // A packet relayed by the host comes from the host's address, not the sender's.
          const bool relayed = hub_ && hub_ != sender && peers_.count(hub_) && peers_[hub_].known &&
                               SameAddress(peers_[hub_].address, from);
          Heard(sender, from, relayed);
        }
        sinks_.receive(sender, body, size);
        return;
      }
      case kHello:
      case kHelloAck: {
        {
          std::lock_guard lock(mutex_);
          Heard(sender, from, false);
          peers_[sender].name = std::string(reinterpret_cast<const char*>(body), std::min<size_t>(size, 15));
        }
        if (type == kHello)
          Packet(from, kHelloAck, sender, reinterpret_cast<const uint8_t*>(name_.data()), name_.size());
        return;
      }
      case kPing:
        Packet(from, kPong, sender, body, size);
        {
          std::lock_guard lock(mutex_);
          Heard(sender, from, false);
        }
        return;
      case kPong: {
        if (size < 8) return;
        const int64_t sent = int64_t(Get64(body));
        const int64_t now =
            std::chrono::duration_cast<std::chrono::microseconds>(Clock::now().time_since_epoch()).count();
        std::lock_guard lock(mutex_);
        Heard(sender, from, false);
        peers_[sender].ping_ms = int(std::clamp<int64_t>((now - sent) / 1000, 1, 5000));
        return;
      }
      case kFind: {
        std::vector<uint8_t> advert;
        {
          std::lock_guard lock(mutex_);
          if (!advertising_) return;
          advert = EncodeAdvert(advert_);
        }
        Packet(from, kAdvert, sender, advert.data(), advert.size());
        return;
      }
      case kAdvert: {
        Advert a;
        if (!DecodeAdvert(body, size, a) || a.host != sender) return;
        bool join_now = false;
        {
          std::lock_guard lock(mutex_);
          Peer& p = peers_[sender];
          if (!p.known) REXLOG_INFO("SPTD online: {}'s game at {}", a.host_name, AddressText(from));
          p.address = from;
          p.known = true;
          p.name = a.host_name;
          adverts_[sender] = a;
          found_[sender] = a;
          if (joining_ && SameAddress(from, join_)) {
            joining_ = false;
            join_now = true;
            hub_ = sender;
          }
        }
        found_changed_.notify_all();
        if (join_now) sinks_.join(a);
        return;
      }
      default:
        return;
    }
  }

  TransportSinks sinks_;
  SocketHandle socket_ = kNoSocket;
  uint16_t port_ = 0;
  bool wsa_ = false;
  uint64_t self_ = 0;
  std::string name_;
  std::thread thread_;
  std::atomic<bool> stop_{false};

  mutable std::mutex mutex_;
  std::condition_variable found_changed_;
  std::map<uint64_t, Peer> peers_;
  std::map<uint64_t, Advert> adverts_;  // every host that answered, by peer
  std::map<uint64_t, Advert> found_;    // the answers to the current Find
  Advert advert_;
  bool advertising_ = false;
  uint64_t hub_ = 0;
  sockaddr_in join_{};
  std::atomic<bool> joining_{false};
};

}  // namespace

std::unique_ptr<Transport> StartDirect(const TransportSinks& sinks, Identity& self, std::string& why) {
  auto t = std::make_unique<Direct>(sinks);
  if (!t->Open(self, why)) return nullptr;
  return t;
}

}  // namespace sptd::online
