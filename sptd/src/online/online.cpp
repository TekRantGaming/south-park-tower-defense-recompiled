#include "online.h"

#include <algorithm>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include <rex/logging/logger.h>

#include "../settings.h"
#include "router.h"
#include "transport.h"

namespace sptd::online {
namespace {

std::mutex g_mutex;
std::unique_ptr<Transport> g_transport;
Network g_network = Network::Off;
Identity g_self;

Network Wanted() {
  const std::string mode = Settings().online.Get();
  if (mode == "off") return Network::Off;
  if (mode == "direct") return Network::Direct;
  return Network::Steam;  // "steam" and "auto" try Steam first
}

}  // namespace

const char* NetworkName(Network network) {
  switch (network) {
    case Network::Steam: return "Steam";
    case Network::Direct: return "direct UDP";
    default: return "off";
  }
}

void Start() {
  std::lock_guard lock(g_mutex);
  if (g_transport) return;
  const Network wanted = Wanted();
  if (wanted == Network::Off) {
    REXLOG_INFO("SPTD online: off (setting online=off); the Xbox LIVE menu stays offline");
    return;
  }
  TransportSinks sinks{&router::Receive, &router::PeerLost, &router::Join};
  std::string why;
  if (wanted == Network::Steam) {
    g_transport = StartSteam(sinks, g_self, why);
    if (g_transport) {
      g_network = Network::Steam;
    } else if (Settings().online.Get() == "steam") {
      REXLOG_WARN("SPTD online: Steam is not available ({}); online=steam, so the Xbox LIVE menu stays offline", why);
      return;
    } else {
      REXLOG_INFO("SPTD online: Steam is not available ({}); using direct UDP", why);
    }
  }
  if (!g_transport) {
    g_transport = StartDirect(sinks, g_self, why);
    if (!g_transport) {
      REXLOG_WARN("SPTD online: direct UDP could not start ({}); the Xbox LIVE menu stays offline", why);
      return;
    }
    g_network = Network::Direct;
  }
  g_self.xuid = XuidForPeer(g_self.peer);
  if (g_self.name.size() > 15) g_self.name.resize(15);
  REXLOG_INFO("SPTD online: {} as \"{}\" (XUID {:016X})", NetworkName(g_network), g_self.name, g_self.xuid);
  router::Started();
}

void Stop() {
  std::unique_ptr<Transport> transport;
  {
    std::lock_guard lock(g_mutex);
    transport = std::move(g_transport);
    g_network = Network::Off;
  }
  if (transport) transport->Shutdown();
}

Network Active() { return g_network; }
const Identity& Self() { return g_self; }
Transport* ActiveTransport() { return g_transport.get(); }

std::vector<uint8_t> EncodeAdvert(const Advert& a) {
  std::vector<uint8_t> out(16);
  for (int i = 0; i < 8; ++i) out[i] = uint8_t(a.host >> (56 - 8 * i)), out[8 + i] = uint8_t(a.where >> (56 - 8 * i));
  const std::string name = a.host_name.substr(0, 15);
  out.push_back(uint8_t(name.size()));
  out.insert(out.end(), name.begin(), name.end());
  for (const auto* part : {&a.session, &a.details, &a.qos}) {
    const size_t n = std::min<size_t>(part->size(), 0xFFFF);
    out.push_back(uint8_t(n >> 8));
    out.push_back(uint8_t(n));
    out.insert(out.end(), part->begin(), part->begin() + n);
  }
  return out;
}

bool DecodeAdvert(const uint8_t* p, size_t size, Advert& a) {
  if (size < 17) return false;
  a = Advert{};
  for (int i = 0; i < 8; ++i) a.host = a.host << 8 | p[i], a.where = a.where << 8 | p[8 + i];
  size_t at = 16;
  const size_t name = p[at++];
  if (at + name > size) return false;
  a.host_name.assign(reinterpret_cast<const char*>(p + at), name);
  at += name;
  for (auto* part : {&a.session, &a.details, &a.qos}) {
    if (at + 2 > size) return false;
    const size_t n = size_t(p[at]) << 8 | p[at + 1];
    at += 2;
    if (at + n > size) return false;
    part->assign(p + at, p + at + n);
    at += n;
  }
  return a.session.size() == 60;
}

std::string Fingerprint() { return std::string("sptd-") + SPTD_VERSION + "-net1"; }

std::string CleanName(const std::string& name) {
  std::string out;
  for (char c : name)
    if (c >= 0x20 && c < 0x7F && out.size() < 15) out += c;
  while (!out.empty() && out.back() == ' ') out.pop_back();
  return out.empty() ? "Player" : out;
}

uint64_t XuidForPeer(uint64_t peer) { return kOnlineXuidPrefix | (peer & 0x0000FFFFFFFFFFFFull); }

}  // namespace sptd::online
