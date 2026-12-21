// Datagrams between peers carry one of two frames: the game's own packets for the virtual network (vnet.cpp) and
// the port's control messages (sessions.cpp). The first byte says which.

#pragma once

#include <cstddef>
#include <cstdint>

#include "transport.h"

namespace sptd::online {

enum class Frame : uint8_t {
  Game = 1,     // [1][sequence be32][run be32][from port be16][to port be16][the game's datagram] (vnet.cpp)
  Control = 2,  // [2][Control type][body], sessions.cpp
};

namespace router {

void Receive(uint64_t from, const uint8_t* data, size_t size);
void PeerLost(uint64_t peer);
void Tick();
void Join(const Advert& advert);
// The transport is up: starts what waits for it (a direct join from the command line).
void Started();

}  // namespace router
}  // namespace sptd::online
