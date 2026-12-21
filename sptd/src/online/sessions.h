// XSession and invites for the game's Xbox LIVE mode (sessions.cpp).

#pragma once

#include "transport.h"

namespace sptd::online::sessions {

// The host's XNetQosListen data changed: the advert is sent again.
void QosDataChanged();
// An invite accepted or a Join Game chosen outside the game: the game is told (XN_LIVE_INVITE_ACCEPTED) once it is
// past its title screen, and XInviteGetAcceptedInfo answers with this session.
void InviteAccepted(const Advert& advert);

// The XNKID of the session the game is in (the newest one), 0 when none: XNetInAddrToXnAddr answers it.
uint64_t CurrentKid();

}  // namespace sptd::online::sessions
