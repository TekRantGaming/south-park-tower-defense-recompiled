// The network under the online layer: datagrams between peers named by a 64 bit id (the SteamID on Steam, a random
// id on direct UDP). Both transports run their own thread; Send is safe from any thread, and everything received is
// passed to the router (router.cpp) on the transport's thread.

#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "online.h"

namespace sptd::online {

enum class PeerState { Unknown, Connecting, Connected, Lost };

// What a host offers, as a match list or an invite shows it: the session (XSESSION_INFO, 60 bytes as the game
// wrote it), its slots and the properties and contexts the game set, encoded by sessions.cpp.
struct Advert {
  uint64_t host = 0;   // the host's peer id
  uint64_t where = 0;  // Steam: the lobby id; direct: 0
  std::string host_name;
  std::vector<uint8_t> session;  // XSESSION_INFO, 60 bytes
  std::vector<uint8_t> details;  // slots, game type and mode, properties and contexts (sessions.cpp)
  std::vector<uint8_t> qos;      // the host's XNetQosListen data
};

class Transport {
 public:
  virtual ~Transport() = default;
  virtual Network Kind() const = 0;

  // Sends one datagram to a peer (reliable: delivered once and in order, for the port's own messages).
  virtual bool Send(uint64_t peer, const uint8_t* data, size_t size, bool reliable) = 0;
  // Opens the way to a peer the game wants to talk to; Send works before it completes and is queued.
  virtual void Connect(uint64_t peer) = 0;
  virtual void Disconnect(uint64_t peer) = 0;
  virtual PeerState State(uint64_t peer) const = 0;
  virtual int PingMs(uint64_t peer) const = 0;

  // Hosting: shows the session to others (Steam: a lobby and rich presence; direct: answers on this PC's port).
  virtual void Advertise(const Advert& advert) = 0;
  virtual void Unadvertise() = 0;
  // Match lists: the open sessions of this game the network can find, waiting at most `timeout_ms`.
  virtual std::vector<Advert> Find(int timeout_ms) = 0;
  // The session of a host the player chose outside the game (a Steam invite, Join Game, a direct address).
  virtual bool Query(uint64_t host, Advert& out, int timeout_ms) = 0;
  // Called on the game's frame: e.g. opens the Steam overlay's invite dialog for the game's friends screen.
  virtual void ShowInviteUi() {}
  // The host of the session this player joined (0: none, or hosting). Direct: the other players are reached through
  // it. Set by sessions.cpp when the game creates and deletes the session it joins.
  virtual void SetHost(uint64_t) {}

  virtual void Shutdown() = 0;
};

using ReceiveFn = std::function<void(uint64_t from, const uint8_t* data, size_t size)>;
using PeerLostFn = std::function<void(uint64_t peer)>;
// An invite or join chosen outside the game: the router turns it into the game's "invite accepted".
using JoinFn = std::function<void(const Advert& advert)>;

struct TransportSinks {
  ReceiveFn receive;
  PeerLostFn lost;
  JoinFn join;
  std::function<void()> tick;  // every turn of the transport's thread (at least every 20 ms)
};

// The transports; nullptr when unavailable (Steam not running, no steam_api, the port taken).
std::unique_ptr<Transport> StartSteam(const TransportSinks& sinks, Identity& self, std::string& why);
std::unique_ptr<Transport> StartDirect(const TransportSinks& sinks, Identity& self, std::string& why);

// Adverts on the wire (both transports): host, where, name, session, details, QoS.
std::vector<uint8_t> EncodeAdvert(const Advert& advert);
bool DecodeAdvert(const uint8_t* data, size_t size, Advert& out);
// Games are only seen and joined by the same port build: "sptd-<version>-net<wire version>".
std::string Fingerprint();
// A name the game can draw: printable ASCII, at most 15 characters, never empty ("Player 1A2B" from `id` when
// nothing is left).
std::string CleanName(const std::string& name, uint64_t id = 0);

// The active transport (null when offline). Owned by online.cpp.
Transport* ActiveTransport();

}  // namespace sptd::online
