// Online co-op: the game's own Xbox LIVE mode (up to 4 players), carried over Steam (the Spacewar app, 480) or a
// direct UDP connection. NOTES.md "Online co-op" describes the layers; each file says which part it answers:
//
//   live_signin.cpp   the LIVE sign in, XUID, gamertag and privileges the game checks before its online menu
//   vnet.cpp          XNet addresses, keys and connections, QoS, and the game's UDP/VDP sockets, on a virtual network
//   sessions.cpp      XSession (create, join, search, details...) and XInviteGetAcceptedInfo, on XMsg app 251/252
//   notify.cpp        notifications the port adds to the game's listeners (invite accepted, LIVE connected)
//   transport_*.cpp   the networks that carry it: Steam (ISteamNetworkingMessages) and direct UDP

#pragma once

#include <cstdint>
#include <functional>
#include <string>

namespace sptd::online {

enum class Network { Off, Steam, Direct };

// Who this player is to the others. The peer id is the SteamID on Steam and a random id kept in the user folder
// (online-id.txt) for direct games; the XUID is an online one (0x0009...) made from it, unique per player.
struct Identity {
  uint64_t peer = 0;
  uint64_t xuid = 0;
  std::string name;  // at most 15 characters, as XUSER_SIGNIN_INFO and XamUserGetName hold
};

// Picks the network (the "online" setting; auto is Steam when Steam runs, else direct) and starts it. Called once
// from OnInit, after the settings are read; the game's online menu works without it (as offline).
void Start();
void Stop();

Network Active();
const char* NetworkName(Network network);
const Identity& Self();

// The XUID for a peer id on the active network (the same rule every player applies).
uint64_t XuidForPeer(uint64_t peer);

// Tells the player something the game's own screens cannot (a direct address that never answered, a host with
// another version): main.cpp shows it as a prompt in the game's window. Any thread; logged as well.
using NoticeFn = std::function<void(const std::string& heading, const std::string& body)>;
void SetNoticeHandler(NoticeFn fn);
void Notice(const std::string& heading, const std::string& body);
// Takes the notice showing away (it no longer applies). A new Notice also replaces the one showing.
void ClearNotice();

// Online XUIDs start with 0x0009 (chapter 14 of the playbook: the game checks).
inline constexpr uint64_t kOnlineXuidPrefix = 0x0009000000000000ull;

}  // namespace sptd::online
