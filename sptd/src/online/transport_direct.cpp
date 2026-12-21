// Direct UDP: the fallback network, for a LAN or a host with its port forwarded (settings online_port, online_join).
//
// One UDP socket per player (online_port, 27090 by default; the next free one of eight when another copy on this PC
// has it). Every packet is [magic "SPTD"][wire version][type][from peer 8][to peer 8][body]:
//   DATA       a router frame for `to`; the host forwards one that is not for it (players who joined the same host
//              reach each other through it, so only the host needs an open port)
//   HELLO/ACK  learns a peer's address and name; PING/PONG measure the round trip and keep the peer alive
//   FIND       asks for the session a host advertises (broadcast on the LAN, and sent to online_join); ADVERT answers
//
// A player who sets online_join (the launcher's Join a game by address) is taken to that host's game once it answers,
// the way a Steam invite does; the host also shows in the game's match lists. No answer in 20 seconds (the joiner
// keeps asking for two minutes more: the host may still be on the way to their lobby), or an answer from another
// version of the port, is told to the player (online.h Notice).
//
// Players of one game who are not the host reach each other through the host, which forwards their packets. The host
// also introduces them (kIntro, with the address it sees each at), and they try the direct path (kPunch): a pair
// that gets a punch answered both ways talks directly from then on, a host's round trip shorter, and goes back to
// the relay if the direct path goes quiet. Behind routers that allow none of it, they just stay relayed.
//
// The wire version (kWire) and the packet header layout before it never change: a packet with another version still
// gets a VERSION answer, so players with mismatched ports are told instead of seeing nothing.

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
#include <tuple>
#include <utility>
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
#include <iphlpapi.h>
using SocketHandle = SOCKET;
constexpr SocketHandle kNoSocket = INVALID_SOCKET;
#else
#include <arpa/inet.h>
#include <fcntl.h>
#include <ifaddrs.h>
#include <net/if.h>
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
enum Type : uint8_t {
  kData = 1, kHello = 2, kHelloAck = 3, kFind = 4, kAdvert = 5, kPing = 6, kPong = 7,
  kVersion = 8,    // "this port speaks another wire version": body = the sender's Fingerprint()
  kIntro = 9,      // host to a player: another player it relays for, body = id (8), IPv4 (4), port (2) as it sees it
  kPunch = 10,     // player to player, trying the direct path: body = a token (8)
  kPunchAck = 11,  // the answer, from the address the punch reached: body = the same token
};
// Builds before kIntro ignore types 9-11: with one, two players simply stay relayed by the host.
constexpr auto kIntroEvery = std::chrono::seconds(5);
constexpr auto kPunchFor = std::chrono::seconds(6);
constexpr auto kPunchEvery = std::chrono::milliseconds(200);
constexpr auto kDirectQuiet = std::chrono::seconds(5);  // a direct path this quiet is given up for the relay
constexpr auto kJoinWarn = std::chrono::seconds(20);     // the player is told the host has not answered yet
constexpr auto kJoinGiveUp = std::chrono::seconds(140);  // and asking stops
constexpr auto kConnectTimeout = std::chrono::seconds(15);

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

// The broadcast address of every IPv4 network this PC is on (192.168.1.255 for 192.168.1.20/24), network byte order.
// 255.255.255.255 alone leaves Windows by one adapter only, so a PC with a VPN, Hyper-V, WSL or VirtualBox adapter
// could miss the games on its real network.
std::vector<uint32_t> SubnetBroadcasts() {
  std::vector<uint32_t> out;
  auto add = [&](uint32_t ip, uint32_t mask) {  // host byte order
    if (!ip || (ip >> 24) == 127 || mask == 0xFFFFFFFFu || !mask) return;
    if ((ip >> 16) == 0xA9FE) return;  // 169.254: no address from the network
    const uint32_t b = htonl(ip | ~mask);
    if (std::find(out.begin(), out.end(), b) == out.end()) out.push_back(b);
  };
#ifdef _WIN32
  ULONG size = 16 * 1024;
  std::vector<uint8_t> buf;
  ULONG rc = ERROR_BUFFER_OVERFLOW;
  for (int tries = 0; tries < 3 && rc == ERROR_BUFFER_OVERFLOW; ++tries) {
    buf.resize(size);
    rc = GetAdaptersAddresses(AF_INET, GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST | GAA_FLAG_SKIP_DNS_SERVER,
                              nullptr, reinterpret_cast<IP_ADAPTER_ADDRESSES*>(buf.data()), &size);
  }
  if (rc != NO_ERROR) return out;
  for (auto* a = reinterpret_cast<IP_ADAPTER_ADDRESSES*>(buf.data()); a; a = a->Next) {
    if (a->OperStatus != IfOperStatusUp || a->IfType == IF_TYPE_SOFTWARE_LOOPBACK) continue;
    for (auto* u = a->FirstUnicastAddress; u; u = u->Next) {
      if (u->Address.lpSockaddr->sa_family != AF_INET || u->OnLinkPrefixLength > 32) continue;
      const uint32_t ip = ntohl(reinterpret_cast<sockaddr_in*>(u->Address.lpSockaddr)->sin_addr.s_addr);
      const uint32_t mask = u->OnLinkPrefixLength ? 0xFFFFFFFFu << (32 - u->OnLinkPrefixLength) : 0;
      add(ip, mask);
    }
  }
#else
  ifaddrs* list = nullptr;
  if (getifaddrs(&list) != 0) return out;
  for (ifaddrs* i = list; i; i = i->ifa_next) {
    if (!i->ifa_addr || i->ifa_addr->sa_family != AF_INET || !i->ifa_netmask) continue;
    if (!(i->ifa_flags & IFF_UP) || (i->ifa_flags & IFF_LOOPBACK)) continue;
    add(ntohl(reinterpret_cast<sockaddr_in*>(i->ifa_addr)->sin_addr.s_addr),
        ntohl(reinterpret_cast<sockaddr_in*>(i->ifa_netmask)->sin_addr.s_addr));
  }
  freeifaddrs(list);
#endif
  return out;
}

// "host" or "host:port" (a name or an IPv4 address) to an address; the port defaults to `port`.
bool Resolve(std::string text, uint16_t port, sockaddr_in& out) {
  const char* space = " \t\r\n";
  text.erase(0, text.find_first_not_of(space));
  text.erase(text.find_last_not_of(space) + 1);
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

std::string ComputerName() {
  char name[256] = {};
  if (gethostname(name, sizeof(name) - 1) != 0) return "";
  std::string out;
  for (const char* p = name; *p; ++p)
    if (*p > ' ' && *p < 0x7F) out += *p;
  return out;
}

// The player's lasting id for direct games, kept in the user folder next to the saves with the name of the PC it
// was made on: a game folder copied to another PC (portable installs at a LAN party) makes its own, so the two
// players are not one to the network.
uint64_t StoredId(bool& stored) {
  std::mt19937_64 rng{std::random_device{}() ^ uint64_t(Clock::now().time_since_epoch().count())};
  const auto root = REX_PATHS().user_root.Get();
  const auto file = std::filesystem::path(root) / "online-id.txt";
  const std::string computer = ComputerName();
  stored = false;
  if (!root.empty()) {
    std::ifstream in(file);
    std::string text, made_on;
    if (in >> text) {
      in >> made_on;
      const uint64_t id = std::strtoull(text.c_str(), nullptr, 16);
      if (id && made_on == computer) {
        stored = true;
        return id;
      }
    }
  }
  uint64_t id = 0;
  while (!id) id = rng();
  if (!root.empty()) {
    std::error_code ec;
    std::filesystem::create_directories(root, ec);  // not there before the first save
    std::ofstream out(file);
    char text[24];
    std::snprintf(text, sizeof(text), "%016llX", static_cast<unsigned long long>(id));
    out << text << " " << computer << "\n";
    stored = bool(out);
  }
  return id;
}

// Test builds only (SPTD_DEV_AIDS): SPTD_NET_SIM="loss=10,delay=120,jitter=60,dup=3" makes this PC's sends act like
// a bad internet link: that percentage lost, each held for delay +/- jitter ms (so some arrive out of order), and that
// percentage sent twice. Every copy of the game on the PC sets its own, so both directions suffer. "wire=2" makes
// this copy speak another wire version, to see what players with mismatched ports are told.
struct NetSim {
  int loss = 0, delay = 0, jitter = 0, dup = 0, wire = 0;
  bool on = false;
};

NetSim ReadNetSim() {
  NetSim sim;
#if SPTD_DEV_AIDS
  const char* text = std::getenv("SPTD_NET_SIM");
  if (!text || !*text) return sim;
  std::string all = text;
  size_t p = 0;
  while (p < all.size()) {
    const size_t comma = std::min(all.find(',', p), all.size());
    const std::string item = all.substr(p, comma - p);
    const size_t eq = item.find('=');
    if (eq != std::string::npos) {
      const std::string key = item.substr(0, eq);
      const int value = std::max(0, std::atoi(item.c_str() + eq + 1));
      if (key == "loss") sim.loss = std::min(value, 100);
      else if (key == "delay") sim.delay = value;
      else if (key == "jitter") sim.jitter = value;
      else if (key == "dup") sim.dup = std::min(value, 100);
      else if (key == "wire") sim.wire = std::min(value, 255);
    }
    p = comma + 1;
  }
  sim.on = sim.loss || sim.delay || sim.jitter || sim.dup;
#endif
  return sim;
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
    sim_ = ReadNetSim();
    if (sim_.wire) {
      wire_ = uint8_t(sim_.wire);
      fingerprint_ = "sptd-net" + std::to_string(sim_.wire) + "-test";
      REXLOG_WARN("SPTD online: test network: speaking wire version {}", sim_.wire);
    }
    if (sim_.on)
      REXLOG_WARN("SPTD online: test network: {}% lost, {} +/- {} ms late, {}% twice", sim_.loss, sim_.delay,
                  sim_.jitter, sim_.dup);
    thread_ = std::thread([this] { Run(); });
    return true;
  }

  Network Kind() const override { return Network::Direct; }

  bool Send(uint64_t peer, const uint8_t* data, size_t size, bool) override {
    if (stop_) return false;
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
      if (p.state == PeerState::Unknown || p.state == PeerState::Lost) {
        p.state = PeerState::Connecting;
        p.since = Clock::now();
      }
      if (!p.known) return;
      to = p.address;
    }
    Packet(to, kHello, peer, reinterpret_cast<const uint8_t*>(name_.data()), name_.size());
  }

  void SetHost(uint64_t host) override {
    std::lock_guard lock(mutex_);
    if (host != hub_) REXLOG_INFO("SPTD online: the other players are reached through {:016X}", host);
    hub_ = host;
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
    const size_t size = kHeader + EncodeAdvert(advert).size();
    std::lock_guard lock(mutex_);
    if (!advertising_ || size != advert_size_)
      REXLOG_INFO("SPTD online: hosting a direct game on port {} (answer {} bytes{})", port_, size,
                  size > 1200 ? ", larger than the internet carries in one piece" : "");
    advert_size_ = size;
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
    // Asked three times over the search: a lost question, or a host that opens its lobby during the search, is
    // still found.
    const auto start = Clock::now();
    const auto until = start + std::chrono::milliseconds(std::min(timeout_ms, 1200));
    std::unique_lock lock(mutex_);
    for (int round = 0; round < 3 && !stop_; ++round) {
      lock.unlock();
      SendFind();
      lock.lock();
      const auto next = std::min(until, start + std::chrono::milliseconds(400 * (round + 1)));
      found_changed_.wait_until(lock, round == 2 ? until : next, [&] { return stop_.load(); });
    }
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
    Clock::time_point since{};  // when Connect started waiting for it
    std::string name;
    // Reached directly after an introduction (not the host): goes back to the relay when the direct path is quiet.
    bool direct = false;
    Clock::time_point direct_heard{};
    // Trying the direct path: where, with which token, until when.
    sockaddr_in candidate{};
    uint64_t token = 0;
    Clock::time_point punch_until{}, next_punch{};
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
    p[4] = wire_;
    p[5] = type;
    Put64(p.data() + 6, self_);
    Put64(p.data() + 14, dest);
    if (size) std::memcpy(p.data() + kHeader, body, size);
    return Raw(to, p);
  }

  bool Raw(const sockaddr_in& to, const std::vector<uint8_t>& p) {
    if (sim_.on) return Simulate(to, p);
    return Wire(to, p);
  }

  bool Wire(const sockaddr_in& to, const std::vector<uint8_t>& p) {
    return ::sendto(socket_, reinterpret_cast<const char*>(p.data()), int(p.size()), 0,
                    reinterpret_cast<const sockaddr*>(&to), sizeof(to)) == int(p.size());
  }

  // The test network (NetSim): the packet is lost, or held and sent later by the network thread (SendDue).
  bool Simulate(const sockaddr_in& to, const std::vector<uint8_t>& p) {
    std::lock_guard lock(sim_mutex_);
    std::uniform_int_distribution<int> percent(0, 99);
    if (percent(sim_rng_) < sim_.loss) return true;
    const int copies = percent(sim_rng_) < sim_.dup ? 2 : 1;
    for (int i = 0; i < copies; ++i) {
      int ms = sim_.delay;
      if (sim_.jitter) ms += std::uniform_int_distribution<int>(-sim_.jitter, sim_.jitter)(sim_rng_);
      held_.emplace(Clock::now() + std::chrono::milliseconds(std::max(0, ms)), std::make_pair(to, p));
    }
    return true;
  }

  void SendDue(Clock::time_point now) {
    std::vector<std::pair<sockaddr_in, std::vector<uint8_t>>> due;
    {
      std::lock_guard lock(sim_mutex_);
      while (!held_.empty() && held_.begin()->first <= now) {
        due.push_back(std::move(held_.begin()->second));
        held_.erase(held_.begin());
      }
    }
    for (auto& [to, p] : due) Wire(to, p);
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
      std::vector<uint32_t> broadcasts = SubnetBroadcasts();
      broadcasts.push_back(htonl(INADDR_BROADCAST));
      for (int i = 0; i < kPortRange; ++i) {
        sockaddr_in b{};
        b.sin_family = AF_INET;
        b.sin_port = htons(uint16_t(first + i));
        for (uint32_t address : broadcasts) {
          b.sin_addr.s_addr = address;
          targets.push_back(b);
        }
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
      if (n >= int(kHeader) && std::memcmp(buf.data(), "SPTD", 4) == 0) {
        if (buf[4] == wire_)
          Handle(from, Type(buf[5]), Get64(buf.data() + 6), Get64(buf.data() + 14), buf.data() + kHeader, n - kHeader);
        else
          OtherVersion(from, Type(buf[5]), Get64(buf.data() + 6), buf.data() + kHeader, n - kHeader);
      }
      const auto now = Clock::now();
      if (sim_.on) SendDue(now);
      if (joining_ && now >= next_join) {  // ask the host to join until it answers
        if (join_started_ == Clock::time_point{}) join_started_ = now;
        if (!join_warned_ && now - join_started_ >= kJoinWarn) {
          join_warned_ = true;
          NoAnswer();
        }
        if (now - join_started_ >= kJoinGiveUp) {
          joining_ = false;
          REXLOG_WARN("SPTD online: no answer from {}: stopped asking", AddressText(join_));
        } else {
          Packet(join_, kFind, 0, nullptr, 0);
          next_join = now + std::chrono::seconds(1);
        }
      }
      PunchTick(now);
      if (sinks_.tick) sinks_.tick();
      if (now >= next_tick) {
        Tick(now);
        next_tick = now + std::chrono::seconds(1);
      }
    }
  }

  // A packet from a port that speaks another wire version. A FIND from one is answered with VERSION (when hosting),
  // and a VERSION answer to our join tells the player why the join cannot work.
  void OtherVersion(const sockaddr_in& from, Type type, uint64_t sender, const uint8_t* body, size_t size) {
    if (sender == self_) return;
    if (type == kFind) {
      bool hosting;
      {
        std::lock_guard lock(mutex_);
        hosting = advertising_;
      }
      if (!hosting) return;
      const std::string& mine = fingerprint_;
      Packet(from, kVersion, sender, reinterpret_cast<const uint8_t*>(mine.data()), mine.size());
      return;
    }
    if (type != kVersion) return;
    std::string theirs;
    for (size_t i = 0; i < size && i < 32; ++i)
      if (body[i] >= 0x20 && body[i] < 0x7F) theirs += char(body[i]);
    if (joining_ && from.sin_addr.s_addr == join_.sin_addr.s_addr) {
      joining_ = false;
      Notice("This game is a different version",
             "The game at " + AddressText(from) + " runs a version of South Park: Let's Go Tower Defense Play! "
             "Recompiled that cannot play with this one (" + theirs + ", this is " + fingerprint_ +
             "). Both players need the latest version: update the port, then try again.");
    } else if (!told_version_) {
      told_version_ = true;
      REXLOG_WARN("SPTD online: a game at {} is another version of the port ({}; this is {})", AddressText(from),
                  theirs, fingerprint_);
    }
  }

  void NoAnswer() {
    const std::string where = AddressText(join_);
    Notice("No answer from " + where,
           "Nothing has answered at " + where + " yet. The game keeps trying for two more minutes.\n"
           "- Is the host waiting in an Xbox LIVE Game lobby (Create New Game)?\n"
           "- Are the address and port right? The port is 27090 unless the host changed it.\n"
           "- Over the internet the host must forward UDP port 27090 to their PC and let the game through "
           "their firewall.\n"
           "- On the same network, use the host's local address (192.168.x.x), or Quick Match.\n"
           "With Steam running for both players, a Steam invite needs none of this.");
  }

  // A host's introduction of `about` (at `where`) to the player at `to` (whose id is `dest`).
  void Introduce(const sockaddr_in& to, uint64_t dest, uint64_t about, const sockaddr_in& where) {
    uint8_t b[14];
    Put64(b, about);
    std::memcpy(b + 8, &where.sin_addr.s_addr, 4);
    std::memcpy(b + 12, &where.sin_port, 2);
    Packet(to, kIntro, dest, b, sizeof(b));
  }

  // Under mutex_: starts trying `p` at `at`; the token to punch with.
  uint64_t StartPunch(Peer& p, const sockaddr_in& at) {
    uint64_t token = 0;
    while (!token) token = token_rng_();
    const auto now = Clock::now();
    p.candidate = at;
    p.token = token;
    p.punch_until = now + kPunchFor;
    p.next_punch = now + kPunchEvery;
    return token;
  }

  // Every turn of the network thread: the punches still going.
  void PunchTick(Clock::time_point now) {
    std::vector<std::tuple<sockaddr_in, uint64_t, uint64_t>> punches;
    {
      std::lock_guard lock(mutex_);
      for (auto& [id, p] : peers_) {
        if (!p.token || p.known) continue;
        if (now >= p.punch_until) {
          p.token = 0;  // no direct path: stays relayed (introduced again later)
          continue;
        }
        if (now < p.next_punch) continue;
        p.next_punch = now + kPunchEvery;
        punches.emplace_back(p.candidate, id, p.token);
      }
    }
    for (auto& [at, id, token] : punches) Packet(at, kPunch, id, reinterpret_cast<const uint8_t*>(&token), 8);
  }

  void Tick(Clock::time_point now) {
    std::vector<std::pair<uint64_t, sockaddr_in>> ping;
    std::vector<uint64_t> lost;
    {
      std::lock_guard lock(mutex_);
      // A game not heard of for a minute has closed (or moved): no longer listed, queried or asked.
      for (auto it = advert_heard_.begin(); it != advert_heard_.end();) {
        if (now - it->second > std::chrono::seconds(60)) {
          adverts_.erase(it->first);
          found_.erase(it->first);
          it = advert_heard_.erase(it);
        } else {
          ++it;
        }
      }
      for (auto& [id, p] : peers_) {
        if (p.direct && now - p.direct_heard > kDirectQuiet) {
          p.direct = false;  // through the host again
          p.known = false;
          REXLOG_INFO("SPTD online: {:016X} is quiet on the direct path: through the host again", id);
          continue;
        }
        if (!p.known || p.state == PeerState::Unknown || p.state == PeerState::Lost) continue;
        if (p.state == PeerState::Connected && now - p.heard > std::chrono::seconds(15)) {
          p.state = PeerState::Lost;
          lost.push_back(id);
          continue;
        }
        if (p.state == PeerState::Connecting && p.since != Clock::time_point{} && now - p.since > kConnectTimeout) {
          p.state = PeerState::Lost;  // never answered: the game is told, rather than waiting on it for ever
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
      REXLOG_WARN("SPTD online: no word from peer {:016X} for 15 seconds", id);  // (or never, after Connect)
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
      p.direct_heard = Clock::now();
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
          bool introduce = false;
          {
            std::lock_guard lock(mutex_);
            Heard(sender, from, false);
            auto it = peers_.find(dest);
            if (it == peers_.end() || !it->second.known) return;
            to = it->second.address;
            auto& next = introduced_[{std::min(sender, dest), std::max(sender, dest)}];
            if (Clock::now() >= next) {
              next = Clock::now() + kIntroEvery;
              introduce = true;
            }
          }
          if (introduce) {  // each to the other: they may find a direct path
            Introduce(to, dest, sender, from);
            Introduce(from, sender, dest, to);
          }
          std::vector<uint8_t> p(kHeader + size);
          std::memcpy(p.data(), "SPTD", 4);
          p[4] = wire_;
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
        std::vector<std::pair<uint64_t, sockaddr_in>> others;
        {
          std::lock_guard lock(mutex_);
          Heard(sender, from, false);
          peers_[sender].name = std::string(reinterpret_cast<const char*>(body), std::min<size_t>(size, 15));
          // Hosting: a player joining connects here first. Introducing them to the players already in the game
          // now gives the direct paths time to open before the game connects them (it allows about a second).
          if (type == kHello && advertising_)
            for (auto& [id, p] : peers_)
              if (id != sender && p.known && p.state == PeerState::Connected) {
                auto& next = introduced_[{std::min(sender, id), std::max(sender, id)}];
                if (Clock::now() < next) continue;
                next = Clock::now() + kIntroEvery;
                others.emplace_back(id, p.address);
              }
        }
        if (type == kHello)
          Packet(from, kHelloAck, sender, reinterpret_cast<const uint8_t*>(name_.data()), name_.size());
        for (auto& [id, at] : others) {
          Introduce(at, id, sender, from);
          Introduce(from, sender, id, at);
        }
        return;
      }
      case kIntro: {  // from the host this player joined: another player of the game
        if (size < 14) return;
        const uint64_t other = Get64(body);
        sockaddr_in at{};
        at.sin_family = AF_INET;
        std::memcpy(&at.sin_addr.s_addr, body + 8, 4);
        std::memcpy(&at.sin_port, body + 12, 2);
        uint64_t token = 0;
        {
          std::lock_guard lock(mutex_);
          auto hub = peers_.find(hub_);
          if (!hub_ || sender != hub_ || hub == peers_.end() || !hub->second.known ||
              !SameAddress(hub->second.address, from) || other == self_ || other == hub_)
            return;
          Peer& p = peers_[other];
          if (p.known || (p.token && Clock::now() < p.punch_until)) return;  // direct already, or trying
          token = StartPunch(p, at);
        }
        Packet(at, kPunch, other, reinterpret_cast<const uint8_t*>(&token), 8);
        return;
      }
      case kPunch: {
        if (size < 8) return;
        Packet(from, kPunchAck, sender, body, 8);  // the token back, to where it came from
        uint64_t token = 0;
        {
          std::lock_guard lock(mutex_);
          if (sender == hub_ || !hub_) return;
          auto it = peers_.find(sender);  // only a player of this game (the game connected to it, or heard from it)
          if (it == peers_.end()) return;
          Peer& p = it->second;
          if (p.known || (p.token && Clock::now() < p.punch_until)) return;
          token = StartPunch(p, from);  // and try the other way, which opens this side's router too
        }
        Packet(from, kPunch, sender, reinterpret_cast<const uint8_t*>(&token), 8);
        return;
      }
      case kPunchAck: {
        if (size < 8) return;
        uint64_t token;
        std::memcpy(&token, body, 8);
        std::lock_guard lock(mutex_);
        auto it = peers_.find(sender);
        if (it == peers_.end() || !it->second.token || it->second.token != token || it->second.known) return;
        Peer& p = it->second;
        p.token = 0;
        p.address = from;
        p.known = true;
        p.direct = true;
        p.direct_heard = p.heard = Clock::now();
        REXLOG_INFO("SPTD online: reaching {:016X} directly at {} (not through the host)", sender, AddressText(from));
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
          advert_heard_[sender] = Clock::now();
          found_[sender] = a;
          if (joining_ && SameAddress(from, join_)) {
            joining_ = false;
            join_now = true;
            hub_ = sender;
          }
        }
        found_changed_.notify_all();
        if (join_now) {
          if (join_warned_) ClearNotice();  // the "no answer yet" notice is over
          sinks_.join(a);
        }
        return;
      }
      default:
        return;
    }
  }

  TransportSinks sinks_;
  NetSim sim_;
  std::mutex sim_mutex_;
  std::mt19937 sim_rng_{std::random_device{}()};
  std::multimap<Clock::time_point, std::pair<sockaddr_in, std::vector<uint8_t>>> held_;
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
  std::map<uint64_t, Advert> adverts_;  // every host that answered in the last minute, by peer
  std::map<uint64_t, Clock::time_point> advert_heard_;
  std::map<std::pair<uint64_t, uint64_t>, Clock::time_point> introduced_;  // host: pairs introduced, next time
  std::mt19937_64 token_rng_{std::random_device{}() ^ uint64_t(Clock::now().time_since_epoch().count())};
  std::map<uint64_t, Advert> found_;    // the answers to the current Find
  Advert advert_;
  bool advertising_ = false;
  uint64_t hub_ = 0;
  size_t advert_size_ = 0;
  uint8_t wire_ = kWire;                     // set before the network thread starts
  std::string fingerprint_ = Fingerprint();  // likewise
  sockaddr_in join_{};
  std::atomic<bool> joining_{false};
  Clock::time_point join_started_{};  // the network thread's own
  bool join_warned_ = false;          // the network thread's own
  bool told_version_ = false;         // the network thread's own
};

}  // namespace

std::unique_ptr<Transport> StartDirect(const TransportSinks& sinks, Identity& self, std::string& why) {
  auto t = std::make_unique<Direct>(sinks);
  if (!t->Open(self, why)) return nullptr;
  return t;
}

}  // namespace sptd::online
