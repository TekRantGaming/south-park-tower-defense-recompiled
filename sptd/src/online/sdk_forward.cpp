#include "sdk_forward.h"

#include <rex/logging/logger.h>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include <dlfcn.h>
#endif

namespace sptd::online {
namespace {

// Stands in for an export the SDK lacks: the call fails (E_FAIL) instead of ending the game.
void MissingExport([[maybe_unused]] PPCContext& ctx, [[maybe_unused]] rex::u8* base) { ctx.r3.u64 = 0x80004005u; }

}  // namespace

::PPCFunc* SdkExport(const char* name) {
  void* f = nullptr;
#if defined(_WIN32)
  // The SDK's kernel exports live in rexkernel.dll (Release), rexkernelrd.dll (RelWithDebInfo) or rexkerneld.dll
  // (Debug), whichever this build linked; it is loaded before any guest code runs.
  for (const wchar_t* module : {L"rexkernel.dll", L"rexkernelrd.dll", L"rexkerneld.dll"}) {
    if (HMODULE kernel = GetModuleHandleW(module)) f = reinterpret_cast<void*>(GetProcAddress(kernel, name));
    if (f) break;
  }
#else
  // The next definition after this program's own: librexkernel.so's.
  f = dlsym(RTLD_NEXT, name);
#endif
  if (!f) {
    REXLOG_ERROR("SPTD: the SDK has no {} to forward to; the call fails instead", name);
    return &MissingExport;
  }
  return reinterpret_cast<::PPCFunc*>(f);
}

}  // namespace sptd::online
