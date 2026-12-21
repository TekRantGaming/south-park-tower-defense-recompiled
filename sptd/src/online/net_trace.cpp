// SPTD_NET_TRACE=1: logs every network, session and Xbox LIVE call the game makes, with its arguments and result,
// for reverse engineering the online mode (NOTES.md, Online co-op). Each of these exports is otherwise passed to the
// SDK unchanged; online/*.cpp replace the ones the port answers itself (those log their own lines).

#include <atomic>
#include <cstdint>
#include <cstdio>
#include <string>
#include <cstdlib>
#include <cstring>

#include <rex/logging/logger.h>

#include "guest.h"
#include "net_trace.h"
#include "sdk_forward.h"

namespace sptd::online {

bool NetTraceEnabled() {
  static const bool on = [] {
    const char* v = std::getenv("SPTD_NET_TRACE");
    return v && *v == '1';
  }();
  return on;
}

bool NetTraceSample(std::atomic<uint32_t>& count) {
  const uint32_t n = count.fetch_add(1, std::memory_order_relaxed);
  return n < 200 || n % 500 == 0;  // every call at first, then a sample of hot ones (select, recvfrom)
}

std::string GuestChain(uint32_t lr, uint32_t sp) {
  char hex[12];
  std::snprintf(hex, sizeof(hex), "%08X", lr);
  std::string chain = hex;
  for (int i = 0; i < 10; ++i) {
    const uint32_t prev = guest::Load32(sp);
    if (prev <= sp || prev - sp > 0x10000) break;
    std::snprintf(hex, sizeof(hex), " %08X", guest::Load32(prev - 8));
    chain += hex;
    sp = prev;
  }
  return chain;
}

}  // namespace sptd::online

namespace {

using sptd::online::NetTraceEnabled;
using sptd::online::NetTraceSample;

}  // namespace

// Pass-through with a trace line: r3..r(3+n-1) before, r3 after.
#define SPTD_TRACE_EXPORT(name, n)                                                                             \
  SPTD_OVERRIDE_EXPORT(__imp__##name) {                                                                        \
    if (!NetTraceEnabled()) return SPTD_FORWARD();                                                             \
    static std::atomic<uint32_t> calls;                                                                        \
    const uint64_t a[8] = {ctx.r3.u64, ctx.r4.u64, ctx.r5.u64, ctx.r6.u64,                                     \
                           ctx.r7.u64, ctx.r8.u64, ctx.r9.u64, ctx.r10.u64};                                   \
    const uint32_t lr = uint32_t(ctx.lr);                                                                      \
    SPTD_FORWARD();                                                                                            \
    if (!NetTraceSample(calls)) return;                                                                        \
    REXLOG_INFO("NET {}({:08X} {:08X} {:08X} {:08X} {:08X} {:08X}){} = {:08X} from {:08X}", #name,             \
                uint32_t(a[0]), n > 1 ? uint32_t(a[1]) : 0u, n > 2 ? uint32_t(a[2]) : 0u,                      \
                n > 3 ? uint32_t(a[3]) : 0u, n > 4 ? uint32_t(a[4]) : 0u, n > 5 ? uint32_t(a[5]) : 0u,          \
                n > 6 ? " +" : "", ctx.r3.u32, lr);                                                            \
  }

// Sockets and XNet (the first argument of every NetDll_ export is the caller, 1 for a title).
SPTD_TRACE_EXPORT(NetDll_WSAStartup, 3)
SPTD_TRACE_EXPORT(NetDll_WSACleanup, 1)
SPTD_TRACE_EXPORT(NetDll_XNetStartup, 2)
SPTD_TRACE_EXPORT(NetDll_XNetCleanup, 2)
SPTD_TRACE_EXPORT(NetDll_XNetGetOpt, 4)
SPTD_TRACE_EXPORT(NetDll_XNetRandom, 3)

// Xbox LIVE and sessions.
SPTD_TRACE_EXPORT(XMsgCancelIORequest, 2)
SPTD_TRACE_EXPORT(XamSessionCreateHandle, 1)
SPTD_TRACE_EXPORT(XamSessionRefObjByHandle, 2)
SPTD_TRACE_EXPORT(XamUserAreUsersFriends, 5)
SPTD_TRACE_EXPORT(XamNotifyCreateListener, 2)
SPTD_TRACE_EXPORT(XamShowSigninUI, 2)
SPTD_TRACE_EXPORT(XamShowGamerCardUIForXUID, 3)
SPTD_TRACE_EXPORT(XamShowMarketplaceUI, 4)
SPTD_TRACE_EXPORT(XamVoiceCreate, 3)
SPTD_TRACE_EXPORT(XamVoiceHeadsetPresent, 1)

// Notifications: only the ones delivered.
SPTD_OVERRIDE_EXPORT(__imp__XNotifyGetNext) {
  if (!NetTraceEnabled()) return SPTD_FORWARD();
  const uint32_t handle = ctx.r3.u32, match = ctx.r4.u32, id_ptr = ctx.r5.u32, param_ptr = ctx.r6.u32;
  SPTD_FORWARD();
  if (!ctx.r3.u32) return;
  auto load = [base](uint32_t a) {
    const uint8_t* p = base + a;
    return a ? uint32_t(p[0]) << 24 | uint32_t(p[1]) << 16 | uint32_t(p[2]) << 8 | p[3] : 0u;
  };
  REXLOG_INFO("NET XNotifyGetNext({:08X}, match {:08X}) -> id {:08X} param {:08X}", handle, match, load(id_ptr),
              load(param_ptr));
}

// Test builds: the game's own connection layer, while SPTD_NET_TRACE is set (where a connection is dropped, and why).
#if SPTD_DEV_AIDS
#include <cstdio>
#include <string>
#include <rex/ppc/hook.h>
#include <rex/ppc/recompiled_code.h>

namespace {
uint32_t L32(rex::u8* base, uint32_t a) {
  const uint8_t* p = base + a;
  return uint32_t(p[0]) << 24 | uint32_t(p[1]) << 16 | uint32_t(p[2]) << 8 | p[3];
}
std::string Chain(rex::u8* base, uint32_t lr, uint32_t sp) {
  char hex[12];
  std::snprintf(hex, sizeof(hex), "%08X", lr);
  std::string chain = hex;
  for (int i = 0; i < 10; ++i) {
    const uint32_t prev = L32(base, sp);
    if (prev <= sp || prev - sp > 0x10000) break;
    std::snprintf(hex, sizeof(hex), " %08X", L32(base, prev - 8));
    chain += hex;
    sp = prev;
  }
  return chain;
}
}  // namespace

// Closes a connection on request (r4 names it).
REX_EXTERN(__imp__sub_82499E60);
REX_HOOK_RAW(sub_82499E60) {
  if (sptd::online::NetTraceEnabled())
    REXLOG_INFO("NET game close request {:08X} from {}", ctx.r4.u32, Chain(base, uint32_t(ctx.lr), ctx.r1.u32));
  __imp__sub_82499E60(ctx, base);
}

// The connection state machine (r4 a connection?): logs flag changes.
REX_EXTERN(__imp__sub_8249C4A0);
REX_HOOK_RAW(sub_8249C4A0) {
  const bool trace = sptd::online::NetTraceEnabled();
  const uint32_t r3 = ctx.r3.u32, r4 = ctx.r4.u32, r5 = ctx.r5.u32, lr = uint32_t(ctx.lr), sp = ctx.r1.u32;
  const bool pointer = r4 >= 0x10000;  // r4 is not always a connection (1 seen: reading +288 crashed the trace)
  const uint32_t before = trace && pointer ? L32(base, r4 + 288) : 0;
  __imp__sub_8249C4A0(ctx, base);
  if (trace && pointer) {
    const uint32_t after = L32(base, r4 + 288);
    if ((after ^ before) & 0x800000)
      REXLOG_INFO("NET game 8249C4A0({:08X}, {:08X}, {:08X}) flags {:08X} -> {:08X} from {}", r3, r4, r5, before, after,
                  Chain(base, lr, sp));
  }
}

// A player's hello message reaches the session layer (r4: +16 connection, +20 data, +24 size; must be 169).
REX_EXTERN(__imp__sub_8248E540);
REX_HOOK_RAW(sub_8248E540) {
  if (sptd::online::NetTraceEnabled()) {
    const uint32_t m = ctx.r4.u32, data = L32(base, m + 20), size = L32(base, m + 24);
    std::string hex;
    char b[4];
    for (uint32_t i = 0; data && i < size && i < 96; ++i) {
      std::snprintf(b, sizeof(b), "%02X", base[data + i]);
      hex += b;
    }
    REXLOG_INFO("NET game hello: conn {:08X} size {} flags740 {:08X} state20 {} data {}", L32(base, m + 16), size,
                L32(base, ctx.r3.u32 + 740), L32(base, ctx.r3.u32 + 20), hex);
  }
  __imp__sub_8248E540(ctx, base);
}


// The packet handler: r4 is the received packet's record (+28 data, +32 size, +36 state bits).
REX_EXTERN(__imp__sub_824A5680);
REX_HOOK_RAW(sub_824A5680) {
  const uint32_t rec = ctx.r4.u32;
  const bool trace = sptd::online::NetTraceEnabled();
  uint32_t data = 0, size = 0, state = 0, conn = 0;
  if (trace && rec) {
    conn = L32(base, rec + 12);
    data = L32(base, rec + 28);
    size = L32(base, rec + 32);
    state = L32(base, rec + 36);
  }
  __imp__sub_824A5680(ctx, base);
  if (trace)
    REXLOG_INFO("NET game packet: conn {:08X} data {:08X} size {} state {:08X} first {:08X} {:08X} = {:08X}", conn,
                data, size, state, data ? L32(base, data) : 0, data ? L32(base, data + 4) : 0, ctx.r3.u32);
}

// Drops a connection: r4 the connection, r5 the reason.
REX_EXTERN(__imp__sub_824A26A8);
REX_HOOK_RAW(sub_824A26A8) {
  if (sptd::online::NetTraceEnabled())
    REXLOG_INFO("NET game drops connection {:08X} reason {:08X} (flags {:08X}, owner {:08X}) from {:08X}", ctx.r4.u32,
                ctx.r5.u32, L32(base, ctx.r4.u32 + 288), L32(base, ctx.r4.u32 + 232), uint32_t(ctx.lr));
  __imp__sub_824A26A8(ctx, base);
}
#endif

// Test builds with SPTD_NET_TRACE: where a near-null guest read or write first faults (the crash report shows only
// where the exception is raised again).
#if SPTD_DEV_AIDS && defined(_WIN32)
#include <filesystem>
#include <windows.h>
#include "guest.h"
namespace {
LONG CALLBACK FirstFaultLogger(EXCEPTION_POINTERS* info) {
  const EXCEPTION_RECORD* r = info->ExceptionRecord;
  if (r->ExceptionCode != EXCEPTION_ACCESS_VIOLATION || r->NumberParameters < 2) return EXCEPTION_CONTINUE_SEARCH;
  const uintptr_t membase = reinterpret_cast<uintptr_t>(sptd::online::guest::Ptr(0));
  const uintptr_t at = r->ExceptionInformation[1];
  if (!membase || at < membase || at >= membase + 0x10000) return EXCEPTION_CONTINUE_SEARCH;
  static std::atomic<int> logged{0};
  if (logged.fetch_add(1) < 4) {
    HMODULE module = nullptr;
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                       reinterpret_cast<LPCWSTR>(r->ExceptionAddress), &module);
    wchar_t name[MAX_PATH] = L"?";
    if (module) GetModuleFileNameW(module, name, MAX_PATH);
    REXLOG_WARN("NET first fault: guest {:08X} at {} +{:X}", uint32_t(at - membase),
                std::filesystem::path(name).filename().string(),
                reinterpret_cast<uintptr_t>(r->ExceptionAddress) - reinterpret_cast<uintptr_t>(module));
  }
  return EXCEPTION_CONTINUE_SEARCH;
}
struct FirstFaultInstaller {
  FirstFaultInstaller() {
    if (sptd::online::NetTraceEnabled()) AddVectoredExceptionHandler(1, FirstFaultLogger);
  }
} g_first_fault_installer;
}  // namespace
#endif
