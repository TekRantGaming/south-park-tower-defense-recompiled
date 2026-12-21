// Test builds only (SPTD_DEV_AIDS): SPTD_DEV_BEHIND=1 keeps the game's windows behind every other window and never
// gives them the focus, so a test (tools\testrun.ps1, tools\coop_test.ps1) never covers the work of the person using
// the PC or takes their keyboard, mouse or controller. tools\snap_window.ps1 still captures a covered window.
#include "test_window.h"

#if SPTD_DEV_AIDS
#include <cstdlib>
#include <cstring>

#include <SDL3/SDL.h>
#include <rex/logging/logger.h>
#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif
#endif

namespace sptd {

#if SPTD_DEV_AIDS
namespace {

void SendToBack(SDL_Window* window) {
#if defined(_WIN32)
  auto hwnd = static_cast<HWND>(
      SDL_GetPointerProperty(SDL_GetWindowProperties(window), SDL_PROP_WINDOW_WIN32_HWND_POINTER, nullptr));
  if (hwnd) SetWindowPos(hwnd, HWND_BOTTOM, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
#else
  (void)window;  // X11 / Wayland: the compositor decides; SDL_WINDOW_ACTIVATE_WHEN_SHOWN=0 keeps the focus
#endif
}

// Runs inside SDL's show call, so the window is at the back before it is first drawn.
bool SDLCALL KeepBehind(void*, SDL_Event* event) {
  if (event->type == SDL_EVENT_WINDOW_SHOWN || event->type == SDL_EVENT_WINDOW_RESTORED)
    if (SDL_Window* window = SDL_GetWindowFromID(event->window.windowID)) SendToBack(window);
  return true;
}

}  // namespace
#endif

void KeepTestWindowsBehind() {
#if SPTD_DEV_AIDS
  const char* on = std::getenv("SPTD_DEV_BEHIND");
  if (!on || std::strcmp(on, "1") != 0) return;
  SDL_SetHint(SDL_HINT_WINDOW_ACTIVATE_WHEN_SHOWN, "0");
  SDL_AddEventWatch(KeepBehind, nullptr);
  REXLOG_INFO("SPTD: test windows kept behind other windows, without the focus");
#endif
}

}  // namespace sptd
