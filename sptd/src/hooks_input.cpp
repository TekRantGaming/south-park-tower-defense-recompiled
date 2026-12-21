// Controller options from the launcher (TRG Launcher 3.0), applied to what the
// game reads from the pad.
//
// In default.xex 0.0.1.2:
//   sub_82448838  XInputGetState: a branch to XamInputGetState(user r3, flags r4, XINPUT_STATE* r5),
//                 the game's only pad read
//   sub_82448840  XInputSetState(user r3, XINPUT_VIBRATION* r4), calls XamInputSetState
//   sub_82448908, sub_82448928  XInputGetKeystroke(Ex), call XamInputGetKeystrokeEx; the menus are
//                 driven by these keystrokes (any user), gameplay by the pad state
//
// After the game's own read, the state is changed here:
//   sptd.remap_<button>     the button (or trigger) a physical button acts as (the menus' keystrokes too)
//   sptd.deadzone           percent of each stick's travel that is ignored
//   sptd.invert_x / _y      the right stick turned round
//   sptd.stick_sensitivity  right stick speed in percent
//   sptd.vibration          rumble strength in percent (the game's own values are put back after the call)
// With every option at its default the state is left exactly as the game read it.
//
// XINPUT_STATE (big endian): +0 packet number, +4 buttons, +6 left trigger,
// +7 right trigger, +8/+10 left stick x/y, +12/+14 right stick x/y.
//
// Every Xam input call goes through one lock: the runtime's input system is not
// safe to call from two threads at once.

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <mutex>
#include <string>
#include <vector>

#include <rex/logging/logger.h>
#include <rex/ppc/hook.h>
#include <rex/ppc/recompiled_code.h>

#include "launcher_link.h"
#include "online_notice.h"
#include "settings.h"
#include "shader_prepare.h"

namespace sptd {
namespace {

// Recursive: a hooked input function may call another hooked one on the same thread.
std::recursive_mutex g_xam_input;

uint16_t Load16(const uint8_t* base, uint32_t a) { return uint16_t(base[a] << 8 | base[a + 1]); }
void Store16(uint8_t* base, uint32_t a, uint16_t v) {
  base[a] = uint8_t(v >> 8);
  base[a + 1] = uint8_t(v);
}
void Store32(uint8_t* base, uint32_t a, uint32_t v) {
  for (int i = 0; i < 4; ++i) base[a + i] = uint8_t(v >> (24 - 8 * i));
}

struct Button {
  const char* name;
  uint16_t mask;  // 0 for the triggers
  int trigger;    // -1, or 0 left / 1 right
};
const Button kButtons[] = {
    {"a", 0x1000, -1},     {"b", 0x2000, -1},    {"x", 0x4000, -1},  {"y", 0x8000, -1},
    {"lb", 0x0100, -1},    {"rb", 0x0200, -1},   {"lt", 0, 0},       {"rt", 0, 1},
    {"start", 0x0010, -1}, {"back", 0x0020, -1}, {"ls", 0x0040, -1}, {"rs", 0x0080, -1},
};

std::string Remap(int i) {
  auto& s = Settings();
  switch (i) {
    case 0: return s.remap_a.Get();
    case 1: return s.remap_b.Get();
    case 2: return s.remap_x.Get();
    case 3: return s.remap_y.Get();
    case 4: return s.remap_lb.Get();
    case 5: return s.remap_rb.Get();
    case 6: return s.remap_lt.Get();
    case 7: return s.remap_rt.Get();
    case 8: return s.remap_start.Get();
    case 9: return s.remap_back.Get();
    case 10: return s.remap_ls.Get();
    default: return s.remap_rs.Get();
  }
}

void ApplyRemap(uint8_t* base, uint32_t state) {
  std::string to[12];
  bool identity = true;
  for (int i = 0; i < 12; ++i) {
    to[i] = Remap(i);
    identity = identity && to[i] == kButtons[i].name;
  }
  if (identity) return;
  const uint16_t in_buttons = Load16(base, state + 4);
  const uint8_t in_trig[2] = {base[state + 6], base[state + 7]};
  uint16_t out_buttons = in_buttons & 0x000F;  // the D pad is not remapped
  uint8_t out_trig[2] = {0, 0};
  for (int i = 0; i < 12; ++i) {
    const Button& src = kButtons[i];
    const uint8_t amount = src.trigger >= 0 ? in_trig[src.trigger] : ((in_buttons & src.mask) ? 255 : 0);
    if (!amount) continue;
    for (const Button& dst : kButtons) {
      if (to[i] != dst.name) continue;
      if (dst.trigger >= 0) {
        out_trig[dst.trigger] = std::max(out_trig[dst.trigger], amount);
      } else if (amount > 30) {  // XINPUT_GAMEPAD_TRIGGER_THRESHOLD
        out_buttons |= dst.mask;
      }
    }
  }
  Store16(base, state + 4, out_buttons);
  base[state + 6] = out_trig[0];
  base[state + 7] = out_trig[1];
}

// The same remapping for the menus, which read keystrokes: the keystroke's virtual key (VK_PAD_*, +0) of a
// remapped button becomes the key of the button it acts as. In kButtons order.
const uint16_t kButtonVk[12] = {0x5800, 0x5801, 0x5802, 0x5803, 0x5805, 0x5804,
                                0x5806, 0x5807, 0x5814, 0x5815, 0x5816, 0x5817};

void RemapKeystroke(uint8_t* base, uint32_t keystroke) {
  if (!keystroke) return;
  const uint16_t vk = Load16(base, keystroke);
  for (int i = 0; i < 12; ++i) {
    if (kButtonVk[i] != vk) continue;
    const std::string to = Remap(i);
    if (to == kButtons[i].name) return;
    for (int j = 0; j < 12; ++j)
      if (to == kButtons[j].name) Store16(base, keystroke, kButtonVk[j]);
    return;
  }
}

void ApplyDeadzone(uint8_t* base, uint32_t x_addr, int percent) {
  if (percent <= 0) return;
  const float x = int16_t(Load16(base, x_addr)), y = int16_t(Load16(base, x_addr + 2));
  const float mag = std::sqrt(x * x + y * y) / 32767.0f, dz = std::min(percent, 90) / 100.0f;
  float scale = 0.0f;
  if (mag > dz) scale = std::min(1.0f, (mag - dz) / (1.0f - dz)) / mag;
  Store16(base, x_addr, uint16_t(int16_t(std::clamp(x * scale, -32768.0f, 32767.0f))));
  Store16(base, x_addr + 2, uint16_t(int16_t(std::clamp(y * scale, -32768.0f, 32767.0f))));
}

void ApplyCameraStick(uint8_t* base, uint32_t state) {
  const int sens = Settings().stick_sensitivity.Get();
  const bool ix = Settings().invert_x.Get(), iy = Settings().invert_y.Get();
  if (sens == 100 && !ix && !iy) return;
  for (int axis = 0; axis < 2; ++axis) {
    const uint32_t a = state + 12 + axis * 2;
    float v = int16_t(Load16(base, a)) * (sens / 100.0f);
    if ((axis == 0 && ix) || (axis == 1 && iy)) v = -v;
    Store16(base, a, uint16_t(int16_t(std::clamp(v, -32767.0f, 32767.0f))));
  }
}

// Test aid: SPTD_DEV_INPUT="10:start;13:a;18:dpad_down" holds each button for
// 150 ms at that many seconds after the game first reads the pad, as a
// connected pad, so a test run reaches menus without the player's keyboard or
// controller. Ignored unless the variable is set.
struct DevPress {
  double at;
  uint16_t mask;
};
const std::vector<DevPress>& DevScript() {
  static const std::vector<DevPress> script = [] {
    static const struct {
      const char* name;
      uint16_t mask;
    } kNames[] = {{"dpad_up", 0x0001}, {"dpad_down", 0x0002}, {"dpad_left", 0x0004}, {"dpad_right", 0x0008},
                  {"start", 0x0010},   {"back", 0x0020},      {"ls", 0x0040},        {"rs", 0x0080},
                  {"lb", 0x0100},      {"rb", 0x0200},        {"a", 0x1000},         {"b", 0x2000},
                  {"x", 0x4000},       {"y", 0x8000}};
    std::vector<DevPress> out;
    const char* env = nullptr;
#if SPTD_DEV_AIDS  // test builds only (RelWithDebInfo)
    env = std::getenv("SPTD_DEV_INPUT");
#endif
    if (!env) env = WarmupScript();  // building shaders: the warm-up's presses (shader_prepare.cpp)
    if (!env) return out;
    const std::string s(env);
    for (size_t pos = 0; pos < s.size();) {
      size_t end = s.find(';', pos);
      if (end == std::string::npos) end = s.size();
      const std::string item = s.substr(pos, end - pos);
      pos = end + 1;
      const size_t colon = item.find(':');
      if (colon == std::string::npos) continue;
      for (const auto& n : kNames)
        if (item.substr(colon + 1) == n.name) out.push_back({std::atof(item.substr(0, colon).c_str()), n.mask});
    }
    return out;
  }();
  return script;
}

// Keystrokes for the scripted presses: the menus read keystrokes, not the pad
// state. Each change of the scripted buttons queues a key down or key up.
std::deque<std::pair<uint16_t, uint16_t>> g_dev_keys;  // virtual key, flags (1 down, 2 up)

void QueueDevKeys(uint16_t before, uint16_t after) {
  static const std::pair<uint16_t, uint16_t> kVk[] = {
      {0x0001, 0x5810}, {0x0002, 0x5811}, {0x0004, 0x5812}, {0x0008, 0x5813}, {0x0010, 0x5814},
      {0x0020, 0x5815}, {0x0040, 0x5816}, {0x0080, 0x5817}, {0x0100, 0x5805}, {0x0200, 0x5804},
      {0x1000, 0x5800}, {0x2000, 0x5801}, {0x4000, 0x5802}, {0x8000, 0x5803}};
  for (const auto& [mask, vk] : kVk) {
    if ((after & mask) && !(before & mask)) g_dev_keys.push_back({vk, 1});
    if (!(after & mask) && (before & mask)) g_dev_keys.push_back({vk, 2});
  }
}

uint16_t DevButtons() {
  const auto& script = DevScript();
  if (script.empty()) return 0;
  using Clock = std::chrono::steady_clock;
  static const Clock::time_point start = Clock::now();
  const double t = std::chrono::duration<double>(Clock::now() - start).count();
  uint16_t mask = 0;
  for (const auto& p : script)
    if (t >= p.at && t < p.at + 0.15) mask |= p.mask;
  static uint16_t last = 0;
  if (mask != last) {
    REXLOG_INFO("SPTD: scripted input {:04X} at {:.2f}s", mask, t);
    QueueDevKeys(last, mask);
  }
  last = mask;
  return mask;
}

// After XamInputGetKeystrokeEx found nothing: the next scripted keystroke, as
// player 1's. X_INPUT_KEYSTROKE (big endian): +0 virtual key, +2 unicode,
// +4 flags, +6 user index, +7 HID code. Returns false when there is none.
bool NextDevKeystroke(uint8_t* base, uint32_t keystroke) {
  if (DevScript().empty() || !keystroke) return false;
  DevButtons();  // the clock moves on even while the game reads only keystrokes
  if (g_dev_keys.empty()) return false;
  const auto [vk, flags] = g_dev_keys.front();
  g_dev_keys.pop_front();
  std::memset(base + keystroke, 0, 8);
  Store16(base, keystroke, vk);
  Store16(base, keystroke + 4, flags);
#if SPTD_DEV_AIDS
  // Test aid: SPTD_DEV_REMAP=1 passes the scripted keys through the remapping, as a real pad's are (never the
  // shader warm-up's, which must not depend on the player's settings).
  if (const char* r = std::getenv("SPTD_DEV_REMAP"); r && *r == '1') RemapKeystroke(base, keystroke);
#endif
  return true;
}

// An online notice on screen (online_notice.h) has the pad: its buttons close the notice, and the game sees a pad
// at rest. XINPUT_STATE (big endian): +0 packet, +4 buttons, +6 triggers, +8 sticks.
void NoticeTakesPad(uint8_t* base, uint32_t state) {
  if (!OnlineNoticeSwallowsPad()) return;
  OnlineNoticePad(Load16(base, state + 4));
  std::memset(base + state + 4, 0, 12);
}

// The same for a keystroke the game read: it closes the notice instead, and the game is told there was none.
void NoticeTakesKeystroke(PPCContext& ctx, uint8_t* base, uint32_t keystroke) {
  if (ctx.r3.u32 != 0 || !keystroke || !OnlineNoticeSwallowsPad()) return;
  OnlineNoticeKey(Load16(base, keystroke), (Load16(base, keystroke + 4) & 1) != 0);
  std::memset(base + keystroke, 0, 8);
  ctx.r3.u64 = 0x10D2;  // ERROR_EMPTY
}

}  // namespace
}  // namespace sptd

REX_EXTERN(__imp__sub_82448838);
REX_HOOK_RAW(sub_82448838) {
  const uint32_t state = ctx.r5.u32;
  const uint32_t user = ctx.r3.u32;
  {
    std::lock_guard lock(sptd::g_xam_input);
    __imp__sub_82448838(ctx, base);
  }
  if (!sptd::DevScript().empty() && state && user == 0) {
    // Act as a connected pad even without one, with the scripted presses.
    if (ctx.r3.u32 != 0) {
      std::memset(base + state, 0, 16);
      ctx.r3.u64 = 0;
    }
    std::lock_guard lock(sptd::g_xam_input);  // the keystroke queue
    static uint32_t packet = 0;
    sptd::Store32(base, state, ++packet);
    sptd::Store16(base, state + 4, sptd::Load16(base, state + 4) | sptd::DevButtons());
    sptd::NoticeTakesPad(base, state);
    return;
  }
  const bool connected = ctx.r3.u32 == 0 && state;
  sptd::ReturnToLauncherTick(user, connected, connected ? sptd::Load16(base, state + 4) : 0);
  if (!connected) return;
  sptd::ApplyRemap(base, state);
  sptd::ApplyDeadzone(base, state + 8, sptd::Settings().deadzone.Get());
  sptd::ApplyDeadzone(base, state + 12, sptd::Settings().deadzone.Get());
  sptd::ApplyCameraStick(base, state);
  sptd::NoticeTakesPad(base, state);
}

REX_EXTERN(__imp__sub_82448840);
REX_HOOK_RAW(sub_82448840) {
  const uint32_t vib = ctx.r4.u32;
  const int percent = std::clamp(sptd::Settings().vibration.Get(), 0, 100);
  std::lock_guard lock(sptd::g_xam_input);
  if (!vib || percent == 100) {
    __imp__sub_82448840(ctx, base);
    return;
  }
  const uint16_t left = sptd::Load16(base, vib), right = sptd::Load16(base, vib + 2);
  sptd::Store16(base, vib, uint16_t(left * percent / 100));
  sptd::Store16(base, vib + 2, uint16_t(right * percent / 100));
  __imp__sub_82448840(ctx, base);
  sptd::Store16(base, vib, left);  // the game's own values back
  sptd::Store16(base, vib + 2, right);
}

// XInputGetKeystroke(DWORD* user r3, flags r4, keystroke r5): *user 255 for any.
REX_EXTERN(__imp__sub_82448908);
REX_HOOK_RAW(sub_82448908) {
  const uint32_t user_ptr = ctx.r3.u32, keystroke = ctx.r5.u32;
  std::lock_guard lock(sptd::g_xam_input);
  __imp__sub_82448908(ctx, base);
  if (ctx.r3.u32 == 0) {
    sptd::RemapKeystroke(base, keystroke);
  } else if (sptd::NextDevKeystroke(base, keystroke)) {
    if (user_ptr) sptd::Store32(base, user_ptr, 0);
    ctx.r3.u64 = 0;
  }
  sptd::NoticeTakesKeystroke(ctx, base, keystroke);
}

// XInputGetKeystroke(user r3, reserved r4, keystroke r5).
REX_EXTERN(__imp__sub_82448928);
REX_HOOK_RAW(sub_82448928) {
  const uint32_t keystroke = ctx.r5.u32;
  std::lock_guard lock(sptd::g_xam_input);
  __imp__sub_82448928(ctx, base);
  if (ctx.r3.u32 == 0)
    sptd::RemapKeystroke(base, keystroke);
  else if (sptd::NextDevKeystroke(base, keystroke))
    ctx.r3.u64 = 0;
  sptd::NoticeTakesKeystroke(ctx, base, keystroke);
}
