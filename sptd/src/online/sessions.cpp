// XSession for the game's Xbox LIVE mode, on the active network.
//
// The game hosts with XSessionCreate (host flag) and XNetQosListen, finds games with XSessionSearchEx (Quick Match,
// Custom Match), learns an invited game with XInviteGetAcceptedInfo and XSessionSearchByID, and joins by
// creating the session from the host's XSESSION_INFO and talking to the host's XNADDR (vnet.cpp). The SDK answers
// every one of those XMsg requests (app 251) with success and nothing written; here a host's session is advertised
// on the network (Steam lobby, or the direct UDP port), and the searches return the sessions the network finds.
//
// Requests this file does not answer go to the SDK as before.

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstring>
#include <map>
#include <mutex>
#include <random>
#include <thread>
#include <vector>

#include <rex/logging/logger.h>
#include <rex/ppc/hook.h>
#include <rex/ppc/recompiled_code.h>

#include "guest.h"
#include "net_trace.h"
#include "online.h"
#include "router.h"
#include "sdk_forward.h"
#include "transport.h"
#include "sessions.h"
#include "vnet.h"

namespace sptd::online::sessions {
namespace {

constexpr uint32_t kAppXgi = 0xFB;
constexpr uint32_t kErrorSuccess = 0, kErrorInsufficientBuffer = 122, kErrorIoPending = 0x3E5,
                   kErrorNotFound = 1168;
constexpr uint32_t kCreateHost = 0x1, kCreatePresence = 0x2, kCreateMatchmaking = 0x8,
                   kCreateJoinInProgressDisabled = 0x400;
constexpr uint32_t kTitleId = 0x58410931;
constexpr uint32_t kSessionInfoSize = 60, kSearchResultSize = 92, kPropertySize = 24, kContextSize = 8;
constexpr int kSearchTimeoutMs = 2500;

struct Session {
  uint32_t flags = 0;
  uint32_t slots_public = 0, slots_private = 0;
  uint32_t state = 0;  // XSESSION_STATE: lobby, registration, in game, reporting, deleted
  uint64_t nonce = 0;
  uint8_t info[kSessionInfoSize] = {};
  std::map<uint64_t, bool> remote;  // remote members, private slot or not
  uint32_t local_members = 0;
  bool Host() const { return flags & kCreateHost; }
  bool Advertised() const {
    return Host() && (flags & (kCreatePresence | kCreateMatchmaking)) &&
           !(state == 2 && (flags & kCreateJoinInProgressDisabled));
  }
};

std::mutex g_mutex;
std::map<uint32_t, Session> g_sessions;            // by the game's session handle
std::map<uint32_t, uint32_t> g_contexts;           // the first player's contexts (XUserSetContext)
std::map<uint32_t, std::vector<uint8_t>> g_props;  // and properties (XUserSetProperty), raw values
std::map<uint64_t, Advert> g_known;                // sessions found on the network, by XNKID
Advert g_invite;                                   // the session of an accepted invite or a Join Game
// An accepted invite stays readable (XInviteGetAcceptedInfo) while the game acts on it: it reads it when the
// notification arrives and again when it joins. It ends when the game deletes a session or hosts one.
bool g_invite_pending = false, g_invite_logged = false, g_game_ready = false;
std::atomic<bool> g_searching{false};
uint64_t g_current_kid = 0;

std::mt19937_64& Rng() {
  static std::mt19937_64 rng{std::random_device{}() ^ uint64_t(std::chrono::steady_clock::now().time_since_epoch().count())};
  return rng;
}

uint64_t Kid(const uint8_t* info) { return guest::Get64(info); }

// --- the advert's details: slots, contexts and properties, big endian ---
// [1 version][4 flags][4 public][4 private][4 filled public][4 filled private][4 state][2 contexts][2 properties]
// contexts: [4 id][4 value]; properties: [4 id][2 size][size bytes].
std::vector<uint8_t> EncodeDetails(const Session& s) {
  std::vector<uint8_t> d(1 + 4 * 6 + 4);
  uint8_t* p = d.data();
  p[0] = 1;
  uint32_t filled_public = s.local_members, filled_private = 0;
  for (auto& [xuid, priv] : s.remote) (priv ? filled_private : filled_public)++;
  guest::Put32(p + 1, s.flags);
  guest::Put32(p + 5, s.slots_public);
  guest::Put32(p + 9, s.slots_private);
  guest::Put32(p + 13, filled_public);
  guest::Put32(p + 17, filled_private);
  guest::Put32(p + 21, s.state);
  guest::Put16(p + 25, uint16_t(g_contexts.size()));
  guest::Put16(p + 27, uint16_t(g_props.size()));
  for (auto& [id, value] : g_contexts) {
    uint8_t c[8];
    guest::Put32(c, id);
    guest::Put32(c + 4, value);
    d.insert(d.end(), c, c + 8);
  }
  for (auto& [id, value] : g_props) {
    uint8_t h[6];
    guest::Put32(h, id);
    guest::Put16(h + 4, uint16_t(std::min<size_t>(value.size(), 512)));
    d.insert(d.end(), h, h + 6);
    d.insert(d.end(), value.begin(), value.begin() + std::min<size_t>(value.size(), 512));
  }
  return d;
}

struct Details {
  uint32_t flags = 0, slots_public = 4, slots_private = 0, filled_public = 1, filled_private = 0, state = 0;
  std::vector<std::pair<uint32_t, uint32_t>> contexts;
  std::vector<std::pair<uint32_t, std::vector<uint8_t>>> props;
};

bool DecodeDetails(const std::vector<uint8_t>& d, Details& out) {
  if (d.size() < 29 || d[0] != 1) return false;
  const uint8_t* p = d.data();
  out.flags = guest::Get32(p + 1);
  out.slots_public = guest::Get32(p + 5);
  out.slots_private = guest::Get32(p + 9);
  out.filled_public = guest::Get32(p + 13);
  out.filled_private = guest::Get32(p + 17);
  out.state = guest::Get32(p + 21);
  const uint16_t nc = guest::Get16(p + 25), np = guest::Get16(p + 27);
  size_t at = 29;
  for (uint16_t i = 0; i < nc; ++i, at += 8) {
    if (at + 8 > d.size()) return false;
    out.contexts.emplace_back(guest::Get32(p + at), guest::Get32(p + at + 4));
  }
  for (uint16_t i = 0; i < np; ++i) {
    if (at + 6 > d.size()) return false;
    const uint32_t id = guest::Get32(p + at);
    const uint16_t n = guest::Get16(p + at + 4);
    at += 6;
    if (at + n > d.size()) return false;
    out.props.emplace_back(id, std::vector<uint8_t>(p + at, p + at + n));
    at += n;
  }
  return true;
}

void Advertise(const Session& s) {
  Transport* t = ActiveTransport();
  if (!t) return;
  Advert a;
  a.host = Self().peer;
  a.host_name = Self().name;
  a.session.assign(s.info, s.info + kSessionInfoSize);
  a.details = EncodeDetails(s);
  a.qos = vnet::QosListenData();
  t->Advertise(a);
}

void Readvertise() {
  Transport* t = ActiveTransport();
  if (!t) return;
  for (auto& [h, s] : g_sessions)
    if (s.Advertised()) return Advertise(s);
  t->Unadvertise();
}

void Remember(const Advert& a) {
  if (a.session.size() != kSessionInfoSize) return;
  g_known[Kid(a.session.data())] = a;
  vnet::RememberHostQos(a.host, a.qos);
}

// --- search results: header (count, pointer), then the results, then each result's contexts and properties ---

struct Laid {
  Advert advert;
  Details details;
};

uint32_t PropertyBytes(const std::vector<uint8_t>& v, uint32_t id) {
  const uint32_t type = id >> 28;
  return (type == 4 || type == 6) ? uint32_t(v.size() + 3) & ~3u : 0;  // strings and binaries keep their bytes
}

uint32_t ResultsSize(const std::vector<Laid>& results) {
  uint32_t size = 8 + kSearchResultSize * uint32_t(results.size());
  for (auto& r : results) {
    size += kContextSize * uint32_t(r.details.contexts.size()) + kPropertySize * uint32_t(r.details.props.size());
    for (auto& [id, v] : r.details.props) size += PropertyBytes(v, id);
  }
  return size;
}

void WriteResults(uint32_t out, const std::vector<Laid>& results) {
  const uint32_t count = uint32_t(results.size());
  guest::Store32(out, count);
  guest::Store32(out + 4, count ? out + 8 : 0);
  uint32_t extra = out + 8 + kSearchResultSize * count;
  for (uint32_t i = 0; i < count; ++i) {
    const Laid& r = results[i];
    const uint32_t at = out + 8 + kSearchResultSize * i;
    guest::Write(at, r.advert.session.data(), kSessionInfoSize);
    const Details& d = r.details;
    guest::Store32(at + 60, d.slots_public > d.filled_public ? d.slots_public - d.filled_public : 0);
    guest::Store32(at + 64, d.slots_private > d.filled_private ? d.slots_private - d.filled_private : 0);
    guest::Store32(at + 68, d.filled_public);
    guest::Store32(at + 72, d.filled_private);
    guest::Store32(at + 76, uint32_t(d.props.size()));
    guest::Store32(at + 80, uint32_t(d.contexts.size()));
    const uint32_t props = extra;
    extra += kPropertySize * uint32_t(d.props.size());
    const uint32_t contexts = extra;
    extra += kContextSize * uint32_t(d.contexts.size());
    guest::Store32(at + 84, d.props.empty() ? 0 : props);
    guest::Store32(at + 88, d.contexts.empty() ? 0 : contexts);
    for (size_t k = 0; k < d.contexts.size(); ++k) {
      guest::Store32(contexts + uint32_t(k) * 8, d.contexts[k].first);
      guest::Store32(contexts + uint32_t(k) * 8 + 4, d.contexts[k].second);
    }
    for (size_t k = 0; k < d.props.size(); ++k) {
      const uint32_t pa = props + uint32_t(k) * kPropertySize;
      const auto& [id, v] = d.props[k];
      const uint32_t type = id >> 28;
      std::memset(guest::Ptr(pa), 0, kPropertySize);
      guest::Store32(pa, id);
      *guest::Ptr(pa + 8) = uint8_t(type);
      if (type == 4 || type == 6) {  // XUSER_DATA string or binary: size, pointer
        guest::Store32(pa + 16, uint32_t(v.size()));
        guest::Store32(pa + 20, extra);
        guest::Write(extra, v.data(), v.size());
        extra += PropertyBytes(v, id);
      } else {
        guest::Write(pa + 16, v.data(), std::min<size_t>(v.size(), 8));
      }
    }
  }
}

std::vector<Laid> Lay(const std::vector<Advert>& adverts, uint32_t max) {
  std::vector<Laid> out;
  for (const Advert& a : adverts) {
    if (out.size() >= max) break;
    Laid l{a, {}};
    if (a.session.size() != kSessionInfoSize || !DecodeDetails(a.details, l.details)) continue;
    if (a.host == Self().peer) continue;
    out.push_back(std::move(l));
  }
  return out;
}

// Answers a search into the game's buffer of `size` bytes (the library passes the size itself): as many results as
// fit (the game sizes it for the most it asked for).
uint32_t AnswerSearch(std::vector<Laid> results, uint32_t size, uint32_t out) {
  if (!out || size < 8) return kErrorInsufficientBuffer;
  while (!results.empty() && ResultsSize(results) > size) results.pop_back();
  WriteResults(out, results);
  return kErrorSuccess;
}

void Log(const char* what, uint32_t a = 0, uint32_t b = 0) {
  REXLOG_INFO("SPTD online: {} ({:08X} {:08X})", what, a, b);
}

}  // namespace

// The games the network finds, less this player's own (a host searching, or a second copy on one Steam account).
static std::vector<Advert> FindOthers(Transport& t) {
  std::vector<Advert> found = t.Find(kSearchTimeoutMs);
  const uint64_t self = Self().peer;
  std::erase_if(found, [self](const Advert& a) { return a.host == self; });
  return found;
}

uint64_t CurrentKid() {
  std::lock_guard lock(g_mutex);
  return g_current_kid;
}

void QosDataChanged() {
  std::lock_guard lock(g_mutex);
  Readvertise();
}

// The game is past its title screen and listens for invites (its first XUserSetContext).
void GameReady() {
  std::lock_guard lock(g_mutex);
  if (g_game_ready) return;
  g_game_ready = true;
  if (g_invite_pending) guest::Notify(0x02000002, 0);  // XN_LIVE_INVITE_ACCEPTED, the first player
}

void InviteAccepted(const Advert& a) {
  std::lock_guard lock(g_mutex);
  Remember(a);
  g_invite = a;
  g_invite_pending = true;
  g_invite_logged = false;
  REXLOG_INFO("SPTD online: joining {}'s game", a.host_name);
  if (g_game_ready) guest::Notify(0x02000002, 0);
}

// Handles an XGI request; false leaves it to the SDK. `result` is the Win32 code the request completes with.
bool Handle(PPCContext& ctx, uint32_t message, uint32_t args, uint32_t overlapped, uint32_t& result) {
  result = kErrorSuccess;
  switch (message) {
    case 0xB0006: {  // XUserSetContext
      if (guest::Load32(args) == 0) {
        std::lock_guard lock(g_mutex);
        g_contexts[guest::Load32(args + 16)] = guest::Load32(args + 20);
      }
      GameReady();
      return false;
    }
    case 0xB0007: {  // XUserSetProperty
      if (guest::Load32(args) == 0) {
        const uint32_t id = guest::Load32(args + 16), size = guest::Load32(args + 20), value = guest::Load32(args + 24);
        std::lock_guard lock(g_mutex);
        if (value && size <= 512) g_props[id].assign(guest::Ptr(value), guest::Ptr(value) + size);
      }
      return false;
    }
    case 0xB0010: {  // XSessionCreate(handle, flags, public, private, user, info*, nonce*)
      const uint32_t handle = guest::Load32(args), flags = guest::Load32(args + 4);
      const uint32_t info = guest::Load32(args + 20), nonce_ptr = guest::Load32(args + 24);
      std::lock_guard lock(g_mutex);
      Session& s = g_sessions[handle];
      s = Session{};
      s.flags = flags;
      if (flags & 1) g_invite_pending = false;  // hosting a game of its own: any invite is over
      s.slots_public = guest::Load32(args + 8);
      s.slots_private = guest::Load32(args + 12);
      if (s.Host()) {
        guest::Put64(s.info, (Rng()() & 0x0FFFFFFFFFFFFFFFull) | 0x8000000000000000ull);  // XNKID, online peer
        vnet::SelfXnAddr(s.info + 8);
        guest::Put64(s.info + 44, Rng()());
        guest::Put64(s.info + 52, Rng()());
        if (info) guest::Write(info, s.info, kSessionInfoSize);
      } else if (info) {
        guest::Read(info, s.info, kSessionInfoSize);
      }
      // The nonce names the session: the same on every player's PC (made from the XNKID the host chose).
      s.nonce = (Kid(s.info) ^ 0x5350544400000000ull) * 0x9E3779B97F4A7C15ull | 1;
      if (nonce_ptr) guest::Store64(nonce_ptr, s.nonce);
      g_current_kid = Kid(s.info);
      Log(s.Host() ? "session created as host" : "session created to join", flags, uint32_t(s.nonce));
      if (s.Advertised()) Advertise(s);
      if (Transport* t = ActiveTransport()) t->SetHost(s.Host() ? 0 : vnet::PeerOfXnAddr(s.info + 8));
      return true;
    }
    case 0xB0011: {  // XSessionDelete
      std::lock_guard lock(g_mutex);
      if (auto it = g_sessions.find(guest::Load32(args)); it != g_sessions.end() && Kid(it->second.info) == g_current_kid) {
        g_current_kid = 0;
        if (Transport* t = ActiveTransport()) t->SetHost(0);
      }
      g_invite_pending = false;
      g_sessions.erase(guest::Load32(args));
      Readvertise();
      Log("session deleted", guest::Load32(args));
      return true;
    }
    case 0xB0012:    // XSessionJoinLocal / JoinRemote(handle, count, xuids*, user indices*, private*)
    case 0xB0013: {  // XSessionLeaveLocal / LeaveRemote(handle, count, xuids*, user indices*)
      const uint32_t handle = guest::Load32(args), count = std::min<uint32_t>(guest::Load32(args + 4), 16);
      const uint32_t xuids = guest::Load32(args + 8), priv = message == 0xB0012 ? guest::Load32(args + 16) : 0;
      std::lock_guard lock(g_mutex);
      auto it = g_sessions.find(handle);
      if (it == g_sessions.end()) return false;
      Session& s = it->second;
      for (uint32_t i = 0; i < count; ++i) {
        if (xuids) {
          const uint64_t xuid = guest::Load64(xuids + i * 8);
          if (message == 0xB0012) s.remote[xuid] = priv && guest::Load32(priv + i * 4);
          else s.remote.erase(xuid);
        } else if (message == 0xB0012) {
          ++s.local_members;
        } else if (s.local_members) {
          --s.local_members;
        }
      }
      Log(message == 0xB0012 ? "session join" : "session leave", count, xuids ? 1 : 0);
      if (s.Host()) Readvertise();
      return true;
    }
    case 0xB0014:    // XSessionStart
    case 0xB0015: {  // XSessionEnd
      std::lock_guard lock(g_mutex);
      auto it = g_sessions.find(guest::Load32(args));
      if (it == g_sessions.end()) return false;
      it->second.state = message == 0xB0014 ? 2 : 0;
      if (it->second.Host()) Readvertise();
      return true;
    }
    case 0xB0018: {  // XSessionModify(handle, flags, public, private)
      std::lock_guard lock(g_mutex);
      auto it = g_sessions.find(guest::Load32(args));
      if (it == g_sessions.end()) return false;
      Session& s = it->second;
      s.flags = (s.flags & kCreateHost) | (guest::Load32(args + 4) & ~kCreateHost);
      s.slots_public = guest::Load32(args + 8);
      s.slots_private = guest::Load32(args + 12);
      if (s.Host()) Readvertise();
      return true;
    }
    case 0xB001C: {  // XSessionSearchEx(proc, user, max results, props/contexts..., size*, results*, users)
      const uint32_t max = std::max<uint32_t>(guest::Load32(args + 8), 1);
      const uint32_t size = guest::Load32(args + 24), out = guest::Load32(args + 28);
      Transport* t = ActiveTransport();
      if (!t) return false;
      if (!overlapped) {  // synchronous: the game waits here
        std::vector<Advert> found = FindOthers(*t);
        std::lock_guard lock(g_mutex);
        for (auto& a : found) Remember(a);
        result = AnswerSearch(Lay(found, max), size, out);
        Log("session search", uint32_t(found.size()), result);
        return true;
      }
      // Overlapped: the search runs on a worker and completes the game's request when the network answers.
      guest::MarkPending(overlapped);
      result = kErrorIoPending;
      if (g_searching.exchange(true)) {
        guest::CompleteLater(overlapped, kErrorSuccess, 0);
        return true;
      }
      std::thread([t, max, size, out, overlapped] {
        std::vector<Advert> found = FindOthers(*t);
        uint32_t r;
        {
          std::lock_guard lock(g_mutex);
          for (auto& a : found) Remember(a);
          r = AnswerSearch(Lay(found, max), size, out);
        }
        Log("session search", uint32_t(found.size()), r);
        g_searching = false;
        guest::CompleteLater(overlapped, r, 0);
      }).detach();
      return true;
    }
    case 0xB001B: {  // XSessionSearchByID(user, count, XNKID*, size*, results*)
      const uint32_t count = guest::Load32(args + 4), ids = guest::Load32(args + 8);
      const uint32_t size = guest::Load32(args + 12), out = guest::Load32(args + 16);
      std::lock_guard lock(g_mutex);
      std::vector<Advert> found;
      for (uint32_t i = 0; i < count && ids; ++i)
        if (auto it = g_known.find(guest::Load64(ids + i * 8)); it != g_known.end()) found.push_back(it->second);
      result = AnswerSearch(Lay(found, count), size, out);
      Log("session search by id", uint32_t(found.size()), result);
      return true;
    }
    case 0xB001D: {  // XSessionGetDetails(handle, size*, details*)
      const uint32_t handle = guest::Load32(args), size = guest::Load32(args + 4), out = guest::Load32(args + 8);
      std::lock_guard lock(g_mutex);
      auto it = g_sessions.find(handle);
      if (it == g_sessions.end()) return false;
      const Session& s = it->second;
      const uint32_t members = s.local_members + uint32_t(s.remote.size());
      if (!out || size < 128) {
        result = kErrorInsufficientBuffer;
        return true;
      }
      const uint32_t returned = std::min(members, (size - 128) / 16);  // the members that fit
      const uint32_t need = 128 + 16 * returned;
      uint32_t filled_public = s.local_members, filled_private = 0;
      for (auto& [xuid, priv] : s.remote) (priv ? filled_private : filled_public)++;
      std::memset(guest::Ptr(out), 0, need);
      guest::Store32(out + 0, 0);
      guest::Store32(out + 4, g_contexts.count(0x800A) ? g_contexts[0x800A] : 0);
      guest::Store32(out + 8, g_contexts.count(0x800B) ? g_contexts[0x800B] : 0);
      guest::Store32(out + 12, s.flags);
      guest::Store32(out + 16, s.slots_public);
      guest::Store32(out + 20, s.slots_private);
      guest::Store32(out + 24, s.slots_public > filled_public ? s.slots_public - filled_public : 0);
      guest::Store32(out + 28, s.slots_private > filled_private ? s.slots_private - filled_private : 0);
      guest::Store32(out + 32, members);
      guest::Store32(out + 36, returned);
      guest::Store32(out + 40, s.state);
      guest::Store64(out + 48, s.nonce);
      guest::Write(out + 56, s.info, kSessionInfoSize);
      guest::Store32(out + 124, returned ? out + 128 : 0);
      uint32_t m = out + 128;
      const uint32_t end = out + need;
      for (uint32_t i = 0; i < s.local_members && m < end; ++i, m += 16) {
        guest::Store64(m, i == 0 ? Self().xuid : 0);
        guest::Store32(m + 8, i);
      }
      for (auto& [xuid, priv] : s.remote) {
        if (m >= end) break;
        guest::Store64(m, xuid);
        guest::Store32(m + 8, 0xFE);  // XUSER_INDEX_NONE: a remote member
        guest::Store32(m + 12, priv ? 1 : 0);
        m += 16;
      }
      return true;
    }
    default:
      return false;
  }
}

}  // namespace sptd::online::sessions

using namespace sptd::online;
namespace guest = sptd::online::guest;

// XMsgStartIORequest(app, message, overlapped, args, args size)
SPTD_OVERRIDE_EXPORT(__imp__XMsgStartIORequest) {
  guest::SetBase(base);
  const uint32_t app = ctx.r3.u32, message = ctx.r4.u32, overlapped = ctx.r5.u32, args = ctx.r6.u32;
  if (NetTraceEnabled())
    REXLOG_INFO("NET XMsgStartIORequest({:02X}, {:05X}, ov {:08X}, args {:08X} size {}) from {}", app, message, overlapped,
                args, ctx.r7.u32, GuestChain(uint32_t(ctx.lr), ctx.r1.u32));
  uint32_t result = 0;
  if (app != sessions::kAppXgi || !args || Active() == Network::Off || !sessions::Handle(ctx, message, args, overlapped, result))
    return SPTD_FORWARD();
  if (result == sessions::kErrorIoPending) {  // completed later by a worker
    ctx.r3.u64 = result;
    return;
  }
  if (overlapped) {
    guest::CompleteOverlapped(&ctx, overlapped, result, result ? (0x80070000u | result) : 0, 0);
    ctx.r3.u64 = sessions::kErrorIoPending;
  } else {
    // Without an overlapped the caller reads GetLastError() for the answer (XSessionJoinRemote and the like).
    guest::SetLastError(ctx.r13.u32, result);
    ctx.r3.u64 = result;
  }
}

// XInviteGetAcceptedInfo(user, XINVITE_INFO*), the game's library copy: answered for an invite this port accepted.
// The Xbox 360 XINVITE_INFO (84 bytes): invitee XUID 8, inviter XUID 8, title id 4, host XSESSION_INFO 60, from a game
// invite 4.
REX_EXTERN(__imp__sub_82406EE8);
REX_HOOK_RAW(sub_82406EE8) {
  const uint32_t out = ctx.r4.u32;
  {
    std::lock_guard lock(sessions::g_mutex);
    if (Active() != Network::Off && sessions::g_invite_pending && out && sessions::g_invite.session.size() == 60) {
      const Advert& a = sessions::g_invite;
      std::memset(guest::Ptr(out), 0, 84);
      guest::Store64(out, Self().xuid);
      guest::Store64(out + 8, XuidForPeer(a.host));
      guest::Store32(out + 16, sessions::kTitleId);
      guest::Write(out + 20, a.session.data(), 60);
      guest::Store32(out + 80, 1);
      if (!sessions::g_invite_logged) REXLOG_INFO("SPTD online: the game took the invite to {}'s game", a.host_name);
      if (NetTraceEnabled()) REXLOG_INFO("NET invite info at {:08X} from {}", out, GuestChain(uint32_t(ctx.lr), ctx.r1.u32));
      sessions::g_invite_logged = true;
      ctx.r3.u64 = 0;
      return;
    }
  }
  __imp__sub_82406EE8(ctx, base);
}

// XMsgInProcessCall(app, message, arg1, arg2): XUserMuteListQuery (XLiveBase 0x5800E, arg2 the BOOL answer), which
// the SDK leaves unwritten: nobody is muted.
SPTD_OVERRIDE_EXPORT(__imp__XMsgInProcessCall) {
  guest::SetBase(base);
  const uint32_t app = ctx.r3.u32, message = ctx.r4.u32, arg2 = ctx.r6.u32;
  if (app == 0xFC && message == 0x5800E && Active() != Network::Off) {
    if (arg2) guest::Store32(arg2, 0);
    ctx.r3.u64 = 0;
    return;
  }
  SPTD_FORWARD();
}

// The game's friends screen (its invite option): on Steam, the overlay's invite dialog for the hosted lobby.
SPTD_OVERRIDE_EXPORT(__imp__XamShowFriendsUI) {
  if (Transport* t = ActiveTransport(); t && Active() == Network::Steam) {
    t->ShowInviteUi();
    ctx.r3.u64 = 0;
    return;
  }
  SPTD_FORWARD();
}
