// The Xbox LIVE sign in the game checks before its online menu ("You must sign in with your Xbox LIVE Gold
// Membership with online permissions to play online").
//
// The SDK signs the profile in locally (state 1) with an offline XUID. As in the playbook's chapter 14 ("Faking an
// Xbox LIVE sign in, layer by layer"), each layer the game reads is answered at its export: the sign in state (2, LIVE),
// the sign in info (LIVE enabled flag, state 2, the online XUID and the player's name), the XUID itself, the name and
// the privileges. Only the first player, only when the SDK reports that profile signed in, and only while a network is
// up (online.cpp): with online=off, or Steam and direct both unavailable, the game sees what it saw before.

#include <atomic>
#include <cstdint>
#include <cstring>

#include <rex/logging/logger.h>

#include "guest.h"
#include "online.h"
#include "sdk_forward.h"

namespace {

using namespace sptd::online;

constexpr uint32_t kOnlineUser = 0;  // the first player plays online; local players 2-4 stay local profiles
constexpr uint32_t kSignedInLocally = 1, kSignedInToLive = 2;
constexpr uint32_t kInfoFlagLiveEnabled = 0x1;

bool Answer(uint32_t user) { return user == kOnlineUser && Active() != Network::Off; }

void Once(std::atomic<bool>& done, const char* what) {
  if (!done.exchange(true)) REXLOG_INFO("SPTD online: answering the game's {} as signed in to LIVE", what);
}

// The name as the game draws it: printable ASCII (its fonts have nothing else), at most 15 characters.
void StoreName(uint32_t address, uint32_t size) {
  if (!address || !size) return;
  const std::string& name = Self().name;
  uint32_t n = 0;
  for (; n + 1 < size && n < name.size(); ++n) *guest::Ptr(address + n) = uint8_t(name[n]);
  *guest::Ptr(address + n) = 0;
}

}  // namespace

SPTD_OVERRIDE_EXPORT(__imp__XamUserGetSigninState) {
  guest::SetBase(base);
  const uint32_t user = ctx.r3.u32;
  SPTD_FORWARD();
  if (ctx.r3.u32 == kSignedInLocally && Answer(user)) {
    static std::atomic<bool> once;
    Once(once, "sign in state");
    ctx.r3.u64 = kSignedInToLive;
  }
}

// XamUserGetSigninInfo(user, flags, XUSER_SIGNIN_INFO*): xuid +0, flags +8, state +0x0C, guest number +0x10,
// sponsor +0x14, name +0x18 (16 bytes). Flags 1 asks for the offline XUID only, 2 for the online XUID only.
SPTD_OVERRIDE_EXPORT(__imp__XamUserGetSigninInfo) {
  guest::SetBase(base);
  const uint32_t user = ctx.r3.u32, flags = ctx.r4.u32, info = ctx.r5.u32;
  SPTD_FORWARD();
  if (ctx.r3.u32 != 0 || !info || !Answer(user)) return;
  if (guest::Load32(info + 0x0C) != kSignedInLocally) return;
  static std::atomic<bool> once;
  Once(once, "sign in info");
  if (flags != 1) guest::Store64(info, Self().xuid);
  guest::Store32(info + 0x08, guest::Load32(info + 0x08) | kInfoFlagLiveEnabled);
  guest::Store32(info + 0x0C, kSignedInToLive);
  StoreName(info + 0x18, 16);
}

// XamUserGetXUID(user, type mask, XUID*): mask 1 offline, 2 online.
SPTD_OVERRIDE_EXPORT(__imp__XamUserGetXUID) {
  guest::SetBase(base);
  const uint32_t user = ctx.r3.u32, type = ctx.r4.u32, out = ctx.r5.u32;
  SPTD_FORWARD();
  if (ctx.r3.u32 != 0 || !out || !Answer(user) || type == 1) return;
  static std::atomic<bool> once;
  Once(once, "XUID");
  guest::Store64(out, Self().xuid);
}

SPTD_OVERRIDE_EXPORT(__imp__XamUserGetName) {
  guest::SetBase(base);
  const uint32_t user = ctx.r3.u32, buffer = ctx.r4.u32, size = ctx.r5.u32;
  SPTD_FORWARD();
  if (ctx.r3.u32 != 0 || !Answer(user)) return;
  static std::atomic<bool> once;
  Once(once, "gamertag");
  StoreName(buffer, size);
}

// XamUserCheckPrivilege(user, privilege, BOOL*): multiplayer (254), communications (252, 251), content (253)...
SPTD_OVERRIDE_EXPORT(__imp__XamUserCheckPrivilege) {
  guest::SetBase(base);
  const uint32_t user = ctx.r3.u32, privilege = ctx.r4.u32, out = ctx.r5.u32;
  SPTD_FORWARD();
  if (!out || !Answer(user)) return;
  static std::atomic<bool> once;
  Once(once, "privileges");
  guest::Store32(out, 1);
  ctx.r3.u64 = 0;
  (void)privilege;
}
