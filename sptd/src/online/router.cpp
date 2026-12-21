#include "router.h"

#include "sessions.h"
#include "vnet.h"

namespace sptd::online::router {

void Receive(uint64_t from, const uint8_t* data, size_t size) {
  if (size < 1) return;
  switch (Frame(data[0])) {
    case Frame::Game: vnet::Deliver(from, data + 1, size - 1); break;
    default: break;  // Control frames are for later versions; ignored
  }
}

void PeerLost(uint64_t peer) { vnet::PeerLost(peer); }

void Tick() { vnet::Tick(); }

void Join(const Advert& advert) { sessions::InviteAccepted(advert); }

void Started() {}

}  // namespace sptd::online::router
