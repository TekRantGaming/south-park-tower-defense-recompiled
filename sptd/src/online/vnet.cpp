// The virtual network the game's Xbox LIVE mode runs on.
//
// The game talks to the other players with the stock XDK socket calls (socket, bind, WSASendTo, overlapped
// WSARecvFrom, select...) and names them by XNADDR, which XNetXnAddrToInAddr turns into an IPv4 address. While a
// network is up (online.cpp), every one of those calls is answered here and never reaches a host socket:
//
//   - each player has an XNADDR that carries their peer id (the SteamID, or the direct id), so the same XNADDR names
//     the same player on every PC; each PC gives the peers it meets its own 10.x.y.z address;
//   - a datagram the game sends to a peer's address goes over the transport as [Frame::Game][sequence][run][from port]
//     [to port][data] (all of the WSABUFs, so VDP's length prefix travels as the game wrote it) and lands in the socket
//     bound to that port on the peer's PC, with the sender's address as the source (the playbook's chapter 15: a
//     reply goes back to where the game sent);
//   - in the order it was sent, with no gaps when it can be helped: the game's protocol was made for Xbox LIVE and
//     drops a joining player's connection when its packets cross or one goes missing (807A1002: the host sends a
//     joining player several at once). A datagram that arrives ahead of its turn waits (up to kHoldMs) for the ones
//     before it, then all go to the game in order; only one that never comes leaves a gap. Late copies and second
//     copies are dropped. `run` is random per start of the game, so a peer who restarts starts a new sequence;
//   - QoS lookups are answered at once, with the host's XNetQosListen data from its advert and the transport's ping.
//
// With online=off (or no network) every call is forwarded to the SDK as before.

#include "vnet.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstring>
#include <deque>
#include <map>
#include <memory>
#include <mutex>
#include <random>
#include <string>
#include <utility>
#include <vector>

#include <rex/app/app.h>
#include <rex/logging/logger.h>

#include "guest.h"
#include "net_trace.h"
#include "online.h"
#include "router.h"
#include "sdk_forward.h"
#include "sessions.h"
#include "transport.h"

namespace sptd::online::vnet {
namespace {

constexpr uint32_t kWsaEWouldBlock = 10035, kWsaENotSock = 10038, kWsaEAddrInUse = 10048, kWsaEFault = 10014,
                   kWsaEMsgSize = 10040, kWsaIoPending = 997, kWsaIoIncomplete = 996, kWsaOperationAborted = 995;
constexpr uint32_t kSocketError = 0xFFFFFFFFu;
constexpr uint32_t kFionbio = 0x8004667E, kFionread = 0x4004667F;
constexpr uint32_t kSoBroadcast = 0x0020;
constexpr uint32_t kLoopback = 0x7F000001, kBroadcast = 0xFFFFFFFF;
constexpr size_t kQueueLimit = 512;

struct Datagram {
  uint32_t from_addr = 0;
  uint16_t from_port = 0;
  std::vector<uint8_t> data;
};

// An overlapped WSARecvFrom that waits for a datagram.
// A receive left waiting. As in Winsock, the WSABUF array and the flags word belong to the call (the game keeps them on
// its stack, and that stack is reused once the call returns): the buffers are captured here and the flags are never
// written later. Only the data buffers, from, fromlen and the overlapped must stay valid until the receive completes.
struct PendingRecv {
  std::vector<std::pair<uint32_t, uint32_t>> bufs;  // (length, guest address)
  uint32_t from_ptr = 0, fromlen_ptr = 0, overlapped = 0;
};

struct Socket {
  uint32_t handle = 0;
  uint16_t port = 0;
  bool nonblocking = false;
  std::deque<Datagram> queue;
  std::deque<PendingRecv> pending;
};

std::mutex g_mutex;
std::condition_variable g_arrived;  // a datagram was queued (select and blocking receives wait on it)
std::map<uint32_t, std::shared_ptr<Socket>> g_sockets;
std::map<uint16_t, std::shared_ptr<Socket>> g_ports;
uint32_t g_next_handle = 0x5D7D0001;
uint16_t g_next_ephemeral = 0xC000;

std::map<uint64_t, uint32_t> g_peer_address;
std::map<uint32_t, uint64_t> g_address_peer;

std::vector<uint8_t> g_qos_listen;
std::map<uint64_t, std::vector<uint8_t>> g_qos_of_host;

// Ordering (see the top): what each peer is sent next, and what each peer's packets wait for. Under g_order_mutex,
// which is taken before g_mutex.
constexpr auto kHold = std::chrono::milliseconds(100);
struct Held {
  std::chrono::steady_clock::time_point arrived;
  std::vector<uint8_t> frame;  // [from port][to port][data]
};
struct Incoming {
  uint32_t run = 0, next = 1;  // the run, and the sequence the game gets next
  std::map<uint32_t, Held> held;
  uint64_t late = 0, gaps = 0;
};
std::mutex g_order_mutex;
std::map<uint64_t, uint32_t> g_next_sequence;
std::map<uint64_t, Incoming> g_incoming;
std::atomic<bool> g_any_held{false};
const uint32_t g_run = [] {
  uint32_t r = 0;
  std::random_device device;
  while (!r) r = device();
  return r;
}();

thread_local uint32_t t_error = 0;

bool On() { return Active() != Network::Off && ActiveTransport() != nullptr; }

// A trace line, sampled per call site (the polls every frame must not use up the others' lines).
void Trace(const char* what, uint32_t a, uint32_t b, uint32_t c, uint32_t r, const std::vector<uint8_t>* data = nullptr) {
  if (!NetTraceEnabled()) return;
  static std::mutex m;
  static std::map<const char*, std::atomic<uint32_t>> counts;
  std::atomic<uint32_t>* count;
  {
    std::lock_guard lock(m);
    count = &counts[what];
  }
  if (!NetTraceSample(*count)) return;
  std::string hex;
  if (data)
    for (size_t i = 0; i < data->size() && i < 256; ++i) { static const char* d = "0123456789ABCDEF"; hex += d[(*data)[i] >> 4]; hex += d[(*data)[i] & 15]; }
  REXLOG_INFO("NET vnet {}({:08X} {:08X} {:08X}) = {:08X} {}", what, a, b, c, r, hex);
}

uint32_t Fail(PPCContext& ctx, uint32_t error) {
  t_error = error;
  ctx.r3.u64 = kSocketError;
  return error;
}

// The 9th and later arguments: the low word of the 8 byte stack slots past the register save area.
uint32_t StackArg(PPCContext& ctx, int slot) { return guest::Load32(ctx.r1.u32 + 0x54 + uint32_t(slot - 8) * 8); }

std::shared_ptr<Socket> Find(uint32_t handle) {
  auto it = g_sockets.find(handle);
  return it == g_sockets.end() ? nullptr : it->second;
}

std::vector<std::pair<uint32_t, uint32_t>> ReadBufs(uint32_t bufs, uint32_t count) {
  std::vector<std::pair<uint32_t, uint32_t>> out;
  for (uint32_t i = 0; i < count && i < 64; ++i) out.emplace_back(guest::Load32(bufs + i * 8), guest::Load32(bufs + i * 8 + 4));
  return out;
}

// Scatters a datagram over the game's buffers; returns the bytes stored (the rest is cut, as UDP does).
uint32_t Scatter(const std::vector<std::pair<uint32_t, uint32_t>>& bufs, const std::vector<uint8_t>& data,
                 bool& truncated) {
  size_t done = 0;
  for (const auto& [len, buf] : bufs) {
    if (done >= data.size()) break;
    const size_t n = std::min<size_t>(len, data.size() - done);
    if (n) guest::Write(buf, data.data() + done, n);
    done += n;
  }
  truncated = done < data.size();
  return uint32_t(done);
}

void StoreFrom(uint32_t from_ptr, uint32_t fromlen_ptr, const Datagram& d) {
  if (from_ptr) {
    guest::Store16(from_ptr, 2);  // AF_INET
    guest::Store16(from_ptr + 2, d.from_port);
    guest::Store32(from_ptr + 4, d.from_addr);
    std::memset(guest::Ptr(from_ptr + 8), 0, 8);
  }
  if (fromlen_ptr) guest::Store32(fromlen_ptr, 16);
}

// Finishes an overlapped receive; under g_mutex. Writes go to guest memory, then the game's event is set.
void Complete(const PendingRecv& p, const Datagram& d) {
  Trace("WSARecvFrom completes", p.overlapped, uint32_t(d.data.size()), guest::Load32(p.overlapped + 0x10), 0);
  bool truncated = false;
  const uint32_t n = Scatter(p.bufs, d.data, truncated);
  StoreFrom(p.from_ptr, p.fromlen_ptr, d);
  guest::Store32(p.overlapped + 4, n);
  guest::Store32(p.overlapped, truncated ? kWsaEMsgSize : 0);
  guest::SetEvent(guest::Load32(p.overlapped + 0x10));
}

void Queue(Socket& s, Datagram&& d) {
  if (!s.pending.empty()) {
    const PendingRecv p = s.pending.front();
    s.pending.pop_front();
    Complete(p, d);
    return;
  }
  if (s.queue.size() >= kQueueLimit) s.queue.pop_front();
  s.queue.push_back(std::move(d));
  g_arrived.notify_all();
}

uint32_t HashAddress(uint64_t peer) {
  uint64_t h = peer * 0x9E3779B97F4A7C15ull;
  h ^= h >> 29;
  uint32_t a = 0x0A000000u | uint32_t(h & 0x00FFFFFF);
  if ((a & 0xFF) == 0 || (a & 0xFF) == 0xFF) a ^= 0x11;  // never a network or broadcast address
  return a;
}

uint32_t SelfAddress() { return AddressOf(Self().peer); }


}  // namespace

// --- addresses --------------------------------------------------------------------------------------------------

uint32_t AddressOf(uint64_t peer) {
  std::lock_guard lock(g_mutex);
  if (auto it = g_peer_address.find(peer); it != g_peer_address.end()) return it->second;
  uint32_t a = HashAddress(peer);
  while (g_address_peer.count(a)) a = 0x0A000000u | ((a + 1) & 0x00FFFFFF);
  g_peer_address[peer] = a;
  g_address_peer[a] = peer;
  return a;
}

uint64_t PeerOfAddress(uint32_t address) {
  std::lock_guard lock(g_mutex);
  auto it = g_address_peer.find(address);
  return it == g_address_peer.end() ? 0 : it->second;
}

// XNADDR: ina and inaOnline the player's address on their own PC, wPortOnline 3074, abEnet a locally administered
// MAC from the peer id, abOnline = peer id (8) + "SPTD" + the network (1) + zeros.
void SelfXnAddr(uint8_t out[kXnAddrSize]) {
  std::memset(out, 0, kXnAddrSize);
  const uint64_t peer = Self().peer;
  const uint32_t a = SelfAddress();
  guest::Put32(out + 0, a);
  guest::Put32(out + 4, a);
  guest::Put16(out + 8, 3074);
  out[10] = 0x02;
  for (int i = 0; i < 5; ++i) out[11 + i] = uint8_t(peer >> (8 * (4 - i)));
  guest::Put64(out + 16, peer);
  std::memcpy(out + 24, "SPTD", 4);
  out[28] = uint8_t(Active());
}

uint64_t PeerOfXnAddr(const uint8_t x[kXnAddrSize]) {
  if (std::memcmp(x + 24, "SPTD", 4) != 0) return 0;
  return guest::Get64(x + 16);
}

void RememberHostQos(uint64_t host, const std::vector<uint8_t>& qos) {
  std::lock_guard lock(g_mutex);
  g_qos_of_host[host] = qos;
}

std::vector<uint8_t> QosListenData() {
  std::lock_guard lock(g_mutex);
  return g_qos_listen;
}

// --- datagrams from the transport --------------------------------------------------------------------------------

// One datagram ([from port][to port][data]) to the socket on its port; under g_order_mutex for a peer's.
void DeliverNow(uint64_t from, const uint8_t* data, size_t size) {
  if (size < 4) return;
  Datagram d;
  d.from_port = guest::Get16(data);
  const uint16_t to_port = guest::Get16(data + 2);
  d.from_addr = from == Self().peer ? SelfAddress() : AddressOf(from);
  d.data.assign(data + 4, data + size);
  Trace("deliver", d.from_addr, (uint32_t(d.from_port) << 16) | to_port, uint32_t(d.data.size()), 0, &d.data);
  std::lock_guard lock(g_mutex);
  auto it = g_ports.find(to_port);
  if (it != g_ports.end()) Queue(*it->second, std::move(d));
  else Trace("deliver: no socket on the port", to_port, 0, 0, 0);
}

namespace {

// Under g_order_mutex: hands `in`'s waiting datagrams that are next in line to the game.
void Release(uint64_t from, Incoming& in) {
  while (!in.held.empty() && in.held.begin()->first == in.next) {
    DeliverNow(from, in.held.begin()->second.frame.data(), in.held.begin()->second.frame.size());
    in.held.erase(in.held.begin());
    ++in.next;
  }
}

}  // namespace

void Deliver(uint64_t from, const uint8_t* data, size_t size) {
  if (size < 12 || rex::app::IsShutdownRequested()) return;  // closing: the title's memory is about to go
  if (from == Self().peer) return DeliverNow(from, data + 8, size - 8);
  const uint32_t sequence = guest::Get32(data), run = guest::Get32(data + 4);
  std::lock_guard lock(g_order_mutex);
  Incoming& in = g_incoming[from];
  if (in.run != run) {  // a new start of that peer's game (or the first word from it)
    in = Incoming{};
    in.run = run;
  }
  const int32_t ahead = int32_t(sequence - in.next);
  if (ahead < 0 || in.held.count(sequence)) {
    if (in.late++ % 500 == 0)
      REXLOG_INFO("SPTD online: a packet from {:016X} came late or twice and was dropped ({} so far)", from, in.late);
    return;
  }
  if (ahead == 0) {
    DeliverNow(from, data + 8, size - 8);
    ++in.next;
  } else {
    in.held[sequence] = Held{std::chrono::steady_clock::now(), std::vector<uint8_t>(data + 8, data + size)};
    g_any_held = true;
    if (in.held.size() > 64) {  // far behind: give up on the gap
      in.next = in.held.begin()->first;
      ++in.gaps;
    }
  }
  Release(from, in);
}

void Tick() {
  if (!g_any_held) return;
  const auto now = std::chrono::steady_clock::now();
  std::lock_guard lock(g_order_mutex);
  bool any = false;
  for (auto& [from, in] : g_incoming) {
    if (in.held.empty()) continue;
    if (now - in.held.begin()->second.arrived >= kHold) {  // the missing one is lost: on without it
      if (in.gaps++ % 100 == 0)
        REXLOG_INFO("SPTD online: a packet from {:016X} never came ({} so far)", from, in.gaps);
      in.next = in.held.begin()->first;
      Release(from, in);
    }
    any = any || !in.held.empty();
  }
  g_any_held = any;
}

void PeerLost(uint64_t peer) { REXLOG_INFO("SPTD online: lost the connection to peer {:016X}", peer); }

}  // namespace sptd::online::vnet

using namespace sptd::online;
using namespace sptd::online::vnet;
namespace guest = sptd::online::guest;

// --- sockets (r3 is the caller type in every NetDll_ export) ------------------------------------------------------

SPTD_OVERRIDE_EXPORT(__imp__NetDll_socket) {
  guest::SetBase(base);
  if (!On()) return SPTD_FORWARD();
  std::lock_guard lock(g_mutex);
  auto s = std::make_shared<Socket>();
  s->handle = g_next_handle++;
  g_sockets[s->handle] = s;
  Trace("socket", ctx.r4.u32, ctx.r5.u32, ctx.r6.u32, s->handle);
  ctx.r3.u64 = s->handle;
}

SPTD_OVERRIDE_EXPORT(__imp__NetDll_bind) {
  if (!On()) return SPTD_FORWARD();
  const uint32_t handle = ctx.r4.u32, name = ctx.r5.u32;
  std::lock_guard lock(g_mutex);
  auto s = Find(handle);
  if (!s) return void(Fail(ctx, kWsaENotSock));
  uint16_t port = name ? guest::Load16(name + 2) : 0;
  if (port == 0) {
    while (g_ports.count(g_next_ephemeral)) g_next_ephemeral = g_next_ephemeral >= 0xFFF0 ? 0xC000 : g_next_ephemeral + 1;
    port = g_next_ephemeral++;
  } else if (g_ports.count(port)) {
    return void(Fail(ctx, kWsaEAddrInUse));
  }
  if (s->port) g_ports.erase(s->port);
  s->port = port;
  g_ports[port] = s;
  Trace("bind", handle, port, 0, 0);
  ctx.r3.u64 = 0;
}

SPTD_OVERRIDE_EXPORT(__imp__NetDll_closesocket) {
  if (!On()) return SPTD_FORWARD();
  const uint32_t handle = ctx.r4.u32;
  std::lock_guard lock(g_mutex);
  auto s = Find(handle);
  if (!s) return void(Fail(ctx, kWsaENotSock));
  for (const PendingRecv& p : s->pending) {
    guest::Store32(p.overlapped + 4, 0);
    guest::Store32(p.overlapped, kWsaOperationAborted);
    guest::SetEvent(guest::Load32(p.overlapped + 0x10));
  }
  if (s->port) g_ports.erase(s->port);
  g_sockets.erase(handle);
  g_arrived.notify_all();
  Trace("closesocket", handle, 0, 0, 0);
  ctx.r3.u64 = 0;
}

SPTD_OVERRIDE_EXPORT(__imp__NetDll_setsockopt) {
  if (!On()) return SPTD_FORWARD();
  std::lock_guard lock(g_mutex);
  if (!Find(ctx.r4.u32)) return void(Fail(ctx, kWsaENotSock));
  Trace("setsockopt", ctx.r4.u32, ctx.r5.u32, ctx.r6.u32, 0);
  ctx.r3.u64 = 0;  // SO_BROADCAST, buffer sizes, VDP options: nothing to change here
  (void)kSoBroadcast;
}

SPTD_OVERRIDE_EXPORT(__imp__NetDll_ioctlsocket) {
  if (!On()) return SPTD_FORWARD();
  const uint32_t handle = ctx.r4.u32, cmd = ctx.r5.u32, arg = ctx.r6.u32;
  std::lock_guard lock(g_mutex);
  auto s = Find(handle);
  if (!s) return void(Fail(ctx, kWsaENotSock));
  if (cmd == kFionbio && arg) s->nonblocking = guest::Load32(arg) != 0;
  if (cmd == kFionread && arg) guest::Store32(arg, s->queue.empty() ? 0 : uint32_t(s->queue.front().data.size()));
  ctx.r3.u64 = 0;
}

namespace {

// Sends one datagram from a socket; under no lock.
void SendDatagram(uint16_t from_port, uint32_t to_addr, uint16_t to_port, std::vector<uint8_t>&& payload) {
  std::vector<uint8_t> frame(13 + payload.size());
  frame[0] = uint8_t(Frame::Game);
  guest::Put32(frame.data() + 5, g_run);
  guest::Put16(frame.data() + 9, from_port);
  guest::Put16(frame.data() + 11, to_port);
  std::memcpy(frame.data() + 13, payload.data(), payload.size());
  const uint32_t self = SelfAddress();
  if (to_addr == self || to_addr == kLoopback) {
    Deliver(Self().peer, frame.data() + 1, frame.size() - 1);
    return;
  }
  if (to_addr == kBroadcast) return;  // system link only; the LIVE mode never broadcasts
  const uint64_t peer = PeerOfAddress(to_addr);
  if (!peer) return;
  {
    std::lock_guard lock(g_order_mutex);
    guest::Put32(frame.data() + 1, ++g_next_sequence[peer]);
  }
  if (Transport* t = ActiveTransport()) t->Send(peer, frame.data(), frame.size(), false);
}

std::vector<uint8_t> Gather(uint32_t bufs, uint32_t count) {
  std::vector<uint8_t> out;
  for (uint32_t i = 0; i < count; ++i) {
    const uint32_t len = guest::Load32(bufs + i * 8), buf = guest::Load32(bufs + i * 8 + 4);
    if (len && buf) out.insert(out.end(), guest::Ptr(buf), guest::Ptr(buf) + len);
  }
  return out;
}

}  // namespace

// WSASendTo(caller, s, bufs, count, sent*, flags, to, tolen, [overlapped, completion])
SPTD_OVERRIDE_EXPORT(__imp__NetDll_WSASendTo) {
  if (!On()) return SPTD_FORWARD();
  const uint32_t handle = ctx.r4.u32, bufs = ctx.r5.u32, count = ctx.r6.u32, sent = ctx.r7.u32, to = ctx.r9.u32;
  const uint32_t overlapped = StackArg(ctx, 8);
  uint16_t from_port;
  {
    std::lock_guard lock(g_mutex);
    auto s = Find(handle);
    if (!s) return void(Fail(ctx, kWsaENotSock));
    if (!s->port) {  // sending from an unbound socket binds it, as Winsock does
      while (g_ports.count(g_next_ephemeral)) ++g_next_ephemeral;
      s->port = g_next_ephemeral++;
      g_ports[s->port] = s;
    }
    from_port = s->port;
  }
  if (!to || !bufs) return void(Fail(ctx, kWsaEFault));
  std::vector<uint8_t> payload = Gather(bufs, count);
  const uint32_t n = uint32_t(payload.size());
  const uint32_t to_addr = guest::Load32(to + 4);
  const uint16_t to_port = guest::Load16(to + 2);
  Trace("WSASendTo", handle, to_addr, to_port, n, &payload);
  if (NetTraceEnabled() && n <= 8) {  // short control packets: who sent them (the guest's saved return addresses)
    char hex[12];
    std::snprintf(hex, sizeof(hex), "%08X", uint32_t(ctx.lr));
    std::string chain = hex;
    uint32_t sp = ctx.r1.u32;
    for (int i = 0; i < 12; ++i) {
      const uint32_t prev = guest::Load32(sp);
      if (prev <= sp || prev - sp > 0x10000) break;
      std::snprintf(hex, sizeof(hex), " %08X", guest::Load32(prev - 8));
      chain += hex;
      sp = prev;
    }
    REXLOG_INFO("NET vnet short packet sent from {}", chain);
  }
  SendDatagram(from_port, to_addr, to_port, std::move(payload));
  if (sent) guest::Store32(sent, n);
  if (overlapped) {
    guest::Store32(overlapped + 4, n);
    guest::Store32(overlapped, 0);
    guest::SetEvent(guest::Load32(overlapped + 0x10));
  }
  ctx.r3.u64 = 0;
}

// WSARecvFrom(caller, s, bufs, count, recvd*, flags*, from, fromlen*, [overlapped, completion])
SPTD_OVERRIDE_EXPORT(__imp__NetDll_WSARecvFrom) {
  if (!On()) return SPTD_FORWARD();
  const uint32_t handle = ctx.r4.u32, bufs = ctx.r5.u32, count = ctx.r6.u32, recvd = ctx.r7.u32;
  const uint32_t flags = ctx.r8.u32, from = ctx.r9.u32, fromlen = ctx.r10.u32, overlapped = StackArg(ctx, 8);
  std::unique_lock lock(g_mutex);
  auto s = Find(handle);
  if (!s) return void(Fail(ctx, kWsaENotSock));
  if (!bufs) return void(Fail(ctx, kWsaEFault));
  if (!s->queue.empty() && s->pending.empty()) {
    Datagram d = std::move(s->queue.front());
    s->queue.pop_front();
    bool truncated = false;
    const uint32_t n = Scatter(ReadBufs(bufs, count), d.data, truncated);
    StoreFrom(from, fromlen, d);
    if (flags) guest::Store32(flags, 0);
    if (recvd) guest::Store32(recvd, n);
    if (overlapped) {
      guest::Store32(overlapped + 4, n);
      guest::Store32(overlapped, truncated ? kWsaEMsgSize : 0);
      guest::SetEvent(guest::Load32(overlapped + 0x10));
    }
    Trace("WSARecvFrom now", handle, n, overlapped, 0);
    if (truncated) return void(Fail(ctx, kWsaEMsgSize));
    ctx.r3.u64 = 0;
    return;
  }
  Trace("WSARecvFrom waits", handle, overlapped, s->nonblocking, 0);
  if (overlapped) {
    // One receive waits per socket, as in the SDK: the game posts its receive again while it waits, and the new one
    // takes the place of the old (two would each take a datagram into the same buffer).
    guest::Store32(overlapped + 4, 0);
    guest::Store32(overlapped, kWsaIoIncomplete);
    guest::ResetEvent(guest::Load32(overlapped + 0x10));
    s->pending.clear();
    s->pending.push_back({ReadBufs(bufs, count), from, fromlen, overlapped});
    return void(Fail(ctx, kWsaIoPending));
  }
  if (s->nonblocking) return void(Fail(ctx, kWsaEWouldBlock));
  g_arrived.wait(lock, [&] { return !s->queue.empty() || !g_sockets.count(handle); });
  if (s->queue.empty()) return void(Fail(ctx, kWsaENotSock));
  Datagram d = std::move(s->queue.front());
  s->queue.pop_front();
  bool truncated = false;
  const uint32_t n = Scatter(ReadBufs(bufs, count), d.data, truncated);
  StoreFrom(from, fromlen, d);
  if (flags) guest::Store32(flags, 0);
  if (recvd) guest::Store32(recvd, n);
  ctx.r3.u64 = 0;
}

// recvfrom(caller, s, buf, len, flags, from, fromlen*)
SPTD_OVERRIDE_EXPORT(__imp__NetDll_recvfrom) {
  if (!On()) return SPTD_FORWARD();
  const uint32_t handle = ctx.r4.u32, buf = ctx.r5.u32, len = ctx.r6.u32, from = ctx.r8.u32, fromlen = ctx.r9.u32;
  std::unique_lock lock(g_mutex);
  auto s = Find(handle);
  if (!s) return void(Fail(ctx, kWsaENotSock));
  Trace("recvfrom", handle, uint32_t(s->queue.size()), s->nonblocking, 0);
  if (s->queue.empty()) {
    if (s->nonblocking) return void(Fail(ctx, kWsaEWouldBlock));
    g_arrived.wait(lock, [&] { return !s->queue.empty() || !g_sockets.count(handle); });
    if (s->queue.empty()) return void(Fail(ctx, kWsaENotSock));
  }
  Datagram d = std::move(s->queue.front());
  s->queue.pop_front();
  const uint32_t n = uint32_t(std::min<size_t>(len, d.data.size()));
  if (n) guest::Write(buf, d.data.data(), n);
  StoreFrom(from, fromlen, d);
  if (n < d.data.size()) return void(Fail(ctx, kWsaEMsgSize));
  ctx.r3.u64 = n;
}

// WSAGetOverlappedResult(caller, s, overlapped, transferred*, wait, flags*)
SPTD_OVERRIDE_EXPORT(__imp__NetDll_WSAGetOverlappedResult) {
  if (!On()) return SPTD_FORWARD();
  const uint32_t overlapped = ctx.r5.u32, transferred = ctx.r6.u32, wait = ctx.r7.u32, flags = ctx.r8.u32;
  std::unique_lock lock(g_mutex);
  uint32_t status = guest::Load32(overlapped);
  while (status == kWsaIoIncomplete && wait) {
    g_arrived.wait_for(lock, std::chrono::milliseconds(50));
    status = guest::Load32(overlapped);
  }
  Trace("WSAGetOverlappedResult", overlapped, status, guest::Load32(overlapped + 4), wait);
  if (status == kWsaIoIncomplete) {
    t_error = kWsaIoIncomplete;
    ctx.r3.u64 = 0;
    return;
  }
  if (transferred) guest::Store32(transferred, guest::Load32(overlapped + 4));
  if (flags) guest::Store32(flags, 0);
  if (status) {
    t_error = status;
    ctx.r3.u64 = 0;
    return;
  }
  ctx.r3.u64 = 1;
}

SPTD_OVERRIDE_EXPORT(__imp__NetDll_WSAGetLastError) {
  if (!On()) return SPTD_FORWARD();
  ctx.r3.u64 = t_error;
}

// select(caller, nfds, readfds, writefds, exceptfds, timeout): fd_set = count (4) + 64 handles.
SPTD_OVERRIDE_EXPORT(__imp__NetDll_select) {
  if (!On()) return SPTD_FORWARD();
  const uint32_t readfds = ctx.r5.u32, writefds = ctx.r6.u32, exceptfds = ctx.r7.u32, timeout = ctx.r8.u32;
  auto ready = [&](bool store) {
    uint32_t total = 0;
    if (readfds) {
      const uint32_t n = std::min<uint32_t>(guest::Load32(readfds), 64);
      uint32_t kept = 0;
      for (uint32_t i = 0; i < n; ++i) {
        const uint32_t h = guest::Load32(readfds + 4 + i * 4);
        auto s = Find(h);
        if (s && !s->queue.empty()) {
          if (store) guest::Store32(readfds + 4 + kept * 4, h);
          ++kept;
        }
      }
      if (store) guest::Store32(readfds, kept);
      total += kept;
    }
    if (writefds) total += std::min<uint32_t>(guest::Load32(writefds), 64);  // always writable
    return total;
  };
  std::unique_lock lock(g_mutex);
  if (!ready(false) && !(writefds && guest::Load32(writefds))) {
    if (!timeout) {
      g_arrived.wait(lock, [&] { return ready(false) > 0; });
    } else {
      const auto ms = std::chrono::milliseconds(uint64_t(guest::Load32(timeout)) * 1000 + guest::Load32(timeout + 4) / 1000);
      g_arrived.wait_for(lock, ms, [&] { return ready(false) > 0; });
    }
  }
  const uint32_t total = ready(true);
  Trace("select", readfds ? guest::Load32(readfds) : 0, writefds ? 1 : 0, timeout, total);
  if (exceptfds) guest::Store32(exceptfds, 0);
  ctx.r3.u64 = total;
}

// --- XNet ---------------------------------------------------------------------------------------------------------

namespace {
constexpr uint32_t kXnAddrEthernet = 0x02, kXnAddrStatic = 0x04, kXnAddrGateway = 0x20, kXnAddrDns = 0x40,
                   kXnAddrOnline = 0x80;
constexpr uint32_t kConnectIdle = 0, kConnectConnected = 2, kConnectLost = 3;
}  // namespace

SPTD_OVERRIDE_EXPORT(__imp__NetDll_XNetGetTitleXnAddr) {
  guest::SetBase(base);
  if (!On()) return SPTD_FORWARD();
  const uint32_t out = ctx.r4.u32;
  if (out) {
    uint8_t x[kXnAddrSize];
    SelfXnAddr(x);
    guest::Write(out, x, kXnAddrSize);
  }
  ctx.r3.u64 = kXnAddrEthernet | kXnAddrStatic | kXnAddrGateway | kXnAddrDns | kXnAddrOnline;
}

// XNetXnAddrToInAddr(caller, xnaddr*, xnkid*, in_addr*)
SPTD_OVERRIDE_EXPORT(__imp__NetDll_XNetXnAddrToInAddr) {
  if (!On()) return SPTD_FORWARD();
  const uint32_t xna = ctx.r4.u32, out = ctx.r6.u32;
  if (!xna || !out) {
    ctx.r3.u64 = 0x80070057;  // E_INVALIDARG
    return;
  }
  uint8_t x[kXnAddrSize];
  guest::Read(xna, x, kXnAddrSize);
  const uint64_t peer = PeerOfXnAddr(x);
  if (!peer) {
    const std::vector<uint8_t> bytes(x, x + kXnAddrSize);
    Trace("XNetXnAddrToInAddr not ours", xna, ctx.r5.u32, 0, 0x80070057, &bytes);
    ctx.r3.u64 = 0x80070057;
    return;
  }
  const uint32_t a = AddressOf(peer);
  guest::Store32(out, a);
  Trace("XNetXnAddrToInAddr", uint32_t(peer >> 32), uint32_t(peer), 0, a);
  ctx.r3.u64 = 0;
}

// XNetInAddrToXnAddr(caller, in_addr, xnaddr*, xnkid*)
SPTD_OVERRIDE_EXPORT(__imp__NetDll_XNetInAddrToXnAddr) {
  if (!On()) return SPTD_FORWARD();
  const uint32_t a = ctx.r4.u32, out = ctx.r5.u32, kid = ctx.r6.u32;
  const uint64_t peer = a == SelfAddress() ? Self().peer : PeerOfAddress(a);
  if (!peer || !out) {
    ctx.r3.u64 = 0x80070057;
    return;
  }
  uint8_t x[kXnAddrSize] = {};
  guest::Put32(x + 0, a);
  guest::Put32(x + 4, a);
  guest::Put16(x + 8, 3074);
  x[10] = 0x02;
  for (int i = 0; i < 5; ++i) x[11 + i] = uint8_t(peer >> (8 * (4 - i)));
  guest::Put64(x + 16, peer);
  std::memcpy(x + 24, "SPTD", 4);
  x[28] = uint8_t(Active());
  guest::Write(out, x, kXnAddrSize);
  if (kid) guest::Store64(kid, sessions::CurrentKid());  // the session the peer is registered under
  Trace("XNetInAddrToXnAddr", a, uint32_t(peer >> 32), uint32_t(peer), 0);
  ctx.r3.u64 = 0;
}

SPTD_OVERRIDE_EXPORT(__imp__NetDll_XNetConnect) {
  if (!On()) return SPTD_FORWARD();
  const uint64_t peer = PeerOfAddress(ctx.r4.u32);
  if (peer)
    if (Transport* t = ActiveTransport()) t->Connect(peer);
  Trace("XNetConnect", ctx.r4.u32, 0, 0, 0);
  ctx.r3.u64 = 0;
}

SPTD_OVERRIDE_EXPORT(__imp__NetDll_XNetGetConnectStatus) {
  if (!On()) return SPTD_FORWARD();
  const uint32_t a = ctx.r4.u32;
  uint32_t status = kConnectConnected;
  if (a != SelfAddress()) {
    const uint64_t peer = PeerOfAddress(a);
    Transport* t = ActiveTransport();
    if (!peer || !t) status = kConnectIdle;
    else if (t->State(peer) == PeerState::Lost) status = kConnectLost;
  }
  Trace("XNetGetConnectStatus", a, 0, 0, status);
  ctx.r3.u64 = status;
}

// Keys and address registrations: the transports secure and route the traffic, so these only succeed.
SPTD_OVERRIDE_EXPORT(__imp__NetDll_XNetRegisterKey) {
  if (!On()) return SPTD_FORWARD();
  ctx.r3.u64 = 0;
}
SPTD_OVERRIDE_EXPORT(__imp__NetDll_XNetReplaceKey) {
  if (!On()) return SPTD_FORWARD();
  ctx.r3.u64 = 0;
}
SPTD_OVERRIDE_EXPORT(__imp__NetDll_XNetUnregisterInAddr) {
  if (!On()) return SPTD_FORWARD();
  if (const uint64_t peer = PeerOfAddress(ctx.r4.u32))
    if (Transport* t = ActiveTransport()) t->Disconnect(peer);
  ctx.r3.u64 = 0;
}

// XNetQosListen(caller, xnkid*, data*, size, bits per second, flags)
SPTD_OVERRIDE_EXPORT(__imp__NetDll_XNetQosListen) {
  if (!On()) return SPTD_FORWARD();
  const uint32_t data = ctx.r5.u32, size = ctx.r6.u32, flags = ctx.r8.u32;
  constexpr uint32_t kSetData = 0x04, kRelease = 0x10;
  {
    std::lock_guard lock(g_mutex);
    if (flags & kSetData) g_qos_listen.assign(guest::Ptr(data), guest::Ptr(data) + (data ? size : 0));
    if (flags & kRelease) g_qos_listen.clear();
  }
  Trace("XNetQosListen", size, flags, 0, 0);
  if (flags & (kSetData | kRelease)) sessions::QosDataChanged();
  ctx.r3.u64 = 0;
}

// XNetQosLookup(caller, cxna, apxna, apxnkid, apxnkey, cina, aina, aServiceId | stack: cProbes (slot 8), bps, flags,
// hEvent (slot 11), ppxnqos (slot 12))
SPTD_OVERRIDE_EXPORT(__imp__NetDll_XNetQosLookup) {
  if (!On()) return SPTD_FORWARD();
  const uint32_t cxna = ctx.r4.u32, apxna = ctx.r5.u32, cina = ctx.r8.u32;
  const uint32_t probes = StackArg(ctx, 8), event = StackArg(ctx, 11), out = StackArg(ctx, 12);
  const uint32_t count = cxna + cina;
  // XNQOS: count, pending, then 24 byte XNQOSINFO entries; the data blobs follow in the same block.
  std::vector<std::vector<uint8_t>> blobs(count);
  std::vector<int> pings(count, 0);
  Transport* t = ActiveTransport();
  for (uint32_t i = 0; i < cxna; ++i) {
    uint8_t x[kXnAddrSize];
    guest::Read(guest::Load32(apxna + i * 4), x, kXnAddrSize);
    const uint64_t peer = PeerOfXnAddr(x);
    std::lock_guard lock(g_mutex);
    if (auto it = g_qos_of_host.find(peer); it != g_qos_of_host.end()) blobs[i] = it->second;
    pings[i] = t ? t->PingMs(peer) : 0;
  }
  uint32_t size = 8 + 24 * count;
  for (auto& b : blobs) size += uint32_t(b.size() + 3) & ~3u;
  const uint32_t q = guest::Alloc(size);
  if (!q) {
    ctx.r3.u64 = 0x8007000E;  // E_OUTOFMEMORY
    return;
  }
  std::memset(guest::Ptr(q), 0, size);
  guest::Store32(q, count);
  guest::Store32(q + 4, 0);
  uint32_t blob_at = q + 8 + 24 * count;
  for (uint32_t i = 0; i < count; ++i) {
    const uint32_t info = q + 8 + 24 * i;
    const bool data = !blobs[i].empty();
    const int rtt = std::clamp(pings[i] > 0 ? pings[i] : 40, 1, 2000);
    *guest::Ptr(info) = uint8_t(0x01 | 0x10 | (data ? 0x04 : 0));  // contacted, complete, data received
    guest::Store16(info + 2, uint16_t(probes ? probes : 4));
    guest::Store16(info + 4, uint16_t(probes ? probes : 4));
    guest::Store16(info + 6, uint16_t(blobs[i].size()));
    guest::Store32(info + 8, data ? blob_at : 0);
    guest::Store16(info + 12, uint16_t(rtt));
    guest::Store16(info + 14, uint16_t(rtt));
    guest::Store32(info + 16, 10'000'000);
    guest::Store32(info + 20, 10'000'000);
    if (data) {
      guest::Write(blob_at, blobs[i].data(), blobs[i].size());
      blob_at += uint32_t(blobs[i].size() + 3) & ~3u;
    }
  }
  if (out) guest::Store32(out, q);
  Trace("XNetQosLookup", cxna, cina, q, 0);
  guest::SetEvent(event);
  ctx.r3.u64 = 0;
}

SPTD_OVERRIDE_EXPORT(__imp__NetDll_XNetQosRelease) {
  if (!On()) return SPTD_FORWARD();
  guest::Free(ctx.r4.u32);
  ctx.r3.u64 = 0;
}
