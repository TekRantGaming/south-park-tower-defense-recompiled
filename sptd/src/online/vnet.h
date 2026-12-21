// The virtual network the game's online mode runs on (vnet.cpp).

#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

namespace sptd::online::vnet {

// XNADDR: ina +0, inaOnline +4, wPortOnline +8, abEnet +10 (6), abOnline +16 (20); 36 bytes.
inline constexpr uint32_t kXnAddrSize = 36;

// This player's XNADDR, as XNetGetTitleXnAddr gives it to the game.
void SelfXnAddr(uint8_t out[kXnAddrSize]);
// The peer an XNADDR made by SelfXnAddr names (on any player's PC); 0 for another kind.
uint64_t PeerOfXnAddr(const uint8_t xnaddr[kXnAddrSize]);
// The virtual IPv4 address (host order) the game uses for a peer, made on first use.
uint32_t AddressOf(uint64_t peer);
uint64_t PeerOfAddress(uint32_t address);

// A game datagram from a peer (Frame::Game, already stripped of the frame byte).
void Deliver(uint64_t from, const uint8_t* data, size_t size);
// Often, from the transport's thread: lets go of datagrams that waited too long for a lost one (vnet.cpp, ordering).
void Tick();
void PeerLost(uint64_t peer);

// The data the host gave XNetQosListen (the game's description of its session), for adverts.
std::vector<uint8_t> QosListenData();
// The QoS data a host advertised, answered to XNetQosLookup for that host.
void RememberHostQos(uint64_t host, const std::vector<uint8_t>& qos);

}  // namespace sptd::online::vnet
