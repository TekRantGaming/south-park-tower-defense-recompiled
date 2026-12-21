#include "guest.h"

#include <atomic>

#include <rex/app/app.h>
#include <rex/kernel/heap.h>
#include <rex/kernel/object/event_object.h>
#include <rex/kernel/object/notification_broadcaster.h>
#include <rex/kernel/object/object_table.h>
#include <rex/kernel/title_runtime.h>
#include <rex/logging/logger.h>
#include <rex/ppc/context.h>

#include "sdk_forward.h"

namespace sptd::online::guest {
namespace {

std::atomic<rex::u8*> g_base{nullptr};

}  // namespace

rex::u8* Base() { return g_base.load(std::memory_order_acquire); }

void SetBase(rex::u8* base) {
  rex::u8* none = nullptr;
  g_base.compare_exchange_strong(none, base, std::memory_order_acq_rel);
}

std::string String(uint32_t address, size_t max) {
  std::string out;
  if (!address) return out;
  for (size_t i = 0; i < max; ++i) {
    const char c = char(*Ptr(uint32_t(address + i)));
    if (!c) break;
    out += c;
  }
  return out;
}

void SetEvent(uint32_t handle) {
  if (!handle) return;
  auto* runtime = REX_RUNTIME();
  if (!runtime) return;
  std::atomic_thread_fence(std::memory_order_seq_cst);  // what was written for the game is visible before the wake
  if (auto event = runtime->GetObjectTable().Get<rex::kernel::IGuestEvent>(handle)) event->Set();
}

void ResetEvent(uint32_t handle) {
  if (!handle) return;
  if (auto* runtime = REX_RUNTIME())
    if (auto event = runtime->GetObjectTable().Get<rex::kernel::IGuestEvent>(handle)) event->Reset();
}

uint32_t Alloc(uint32_t size) {
  auto* runtime = REX_RUNTIME();
  return runtime ? runtime->GetGuestHeap().SystemHeapAlloc(size) : 0;
}

void Free(uint32_t address) {
  if (auto* runtime = REX_RUNTIME(); runtime && address) runtime->GetGuestHeap().SystemHeapFree(address);
}

void Notify(uint32_t id, uint32_t param) {
  if (auto* runtime = REX_RUNTIME()) {
    runtime->GetNotificationBroadcaster().BroadcastNotification(id, param);
    REXLOG_INFO("SPTD online: notification {:08X} ({:08X}) sent to the game", id, param);
  }
}

void MarkPending(uint32_t overlapped) {
  if (!overlapped) return;
  Store32(overlapped + 0x04, 0);
  Store32(overlapped + 0x18, 0);
  Store32(overlapped + 0x00, 0x3E5);  // ERROR_IO_PENDING
}

void CompleteLater(uint32_t overlapped, uint32_t result, uint32_t length) {
  if (!overlapped || rex::app::IsShutdownRequested()) return;  // closing: the title's memory is about to go
  Store32(overlapped + 0x04, length);
  Store32(overlapped + 0x18, result ? (0x80070000u | (result & 0xFFFF)) : 0);
  std::atomic_thread_fence(std::memory_order_seq_cst);
  Store32(overlapped + 0x00, result);
  if (Load32(overlapped + 0x10)) REXLOG_WARN("SPTD online: an overlapped request with a completion routine (not run)");
  SetEvent(Load32(overlapped + 0x0C));
}

void CompleteOverlapped(void* ctx_ptr, uint32_t overlapped, uint32_t result, uint32_t extended_error,
                        uint32_t length) {
  if (!overlapped) return;
  static ::PPCFunc* const complete = SdkExport("__imp__XMsgCompleteIORequest");
  PPCContext ctx = *static_cast<PPCContext*>(ctx_ptr);  // a copy: the caller's registers stay as they are
  ctx.r3.u64 = overlapped;
  ctx.r4.u64 = result;
  ctx.r5.u64 = extended_error;
  ctx.r6.u64 = length;
  complete(ctx, Base());
}

void SetLastError(uint32_t pcr, uint32_t error) {
  if (!pcr) return;
  const uint32_t thread = Load32(pcr + 0x100);
  if (thread) Store32(thread + 0x160, error);
}

}  // namespace sptd::online::guest
