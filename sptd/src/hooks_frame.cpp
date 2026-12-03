// Once per game frame: the guest frame rate in the log, the shader warm-up's
// clock and Recomp Achievements. Also the GPU wait that must end at shutdown.
//
// sub_821BFF48 is the game's present routine (it builds the swap and calls
// VdSwap), so it runs once per frame the game shows. The game runs one
// simulation step per frame and paces itself by the console's 60 Hz vblank
// (gpu.vsync is locked on in settings.cpp), so there is no frame rate setting:
// the log's guest FPS should read 60.

#include <chrono>
#include <cstdint>
#include <mutex>

#include <rex/app/app.h>
#include <rex/logging/logger.h>
#include <rex/ppc/hook.h>
#include <rex/ppc/recompiled_code.h>

#include "recomp_achievements.h"
#include "shader_prepare.h"

namespace sptd {
namespace {

using Clock = std::chrono::steady_clock;

void LogGuestFrame() {
  static std::mutex mutex;
  static Clock::time_point window_start = Clock::now();
  static uint64_t frames = 0;
  std::lock_guard lock(mutex);
  ++frames;
  const auto now = Clock::now();
  const double elapsed = std::chrono::duration<double>(now - window_start).count();
  if (elapsed < 5.0) return;
  REXLOG_INFO("SPTD: guest {:.1f} FPS", frames / elapsed);
  window_start = now;
  frames = 0;
}

}  // namespace
}  // namespace sptd

REX_EXTERN(__imp__sub_821BFF48);
REX_HOOK_RAW(sub_821BFF48) {
  sptd::LogGuestFrame();
  sptd::OnGuestFrame();             // shader_prepare.cpp
  sptd::RecompAchievementsFrame();  // recomp_achievements.cpp
  __imp__sub_821BFF48(ctx, base);
}

// Closing the window could leave the game running for ever. sub_821C6E58 (the D3D ring buffer's "make room")
// loops while the GPU's read pointer has not moved far enough, asking sub_821B9270 each time whether to keep
// waiting: 1 while the pointer moved in the last 5 seconds, otherwise it calls the GPU hang handler
// (sub_821C8B30) and starts the 5 seconds again. At shutdown the runtime stops the GPU before the game's main
// thread, so the pointer never moves and the thread never reaches a point where it can be stopped. Once shutdown
// is requested, the answer is 0 (stop waiting): the frame goes on and the thread ends at its next kernel call.
REX_EXTERN(__imp__sub_821B9270);
REX_HOOK_RAW(sub_821B9270) {
  if (rex::app::IsShutdownRequested()) {
    ctx.r3.u64 = 0;
    return;
  }
  __imp__sub_821B9270(ctx, base);
}
