// Guest memory and kernel helpers for the online layer: big endian loads and stores, guest events, the guest heap
// and notifications, usable from the game's threads and from the port's network threads.

#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>

#include <rex/types.h>

namespace sptd::online::guest {

// The base of guest memory; set by the first hook that sees a guest call (it never changes).
rex::u8* Base();
void SetBase(rex::u8* base);

inline uint8_t* Ptr(uint32_t address) { return Base() + address; }

inline uint16_t Load16(uint32_t a) {
  const uint8_t* p = Ptr(a);
  return uint16_t(p[0] << 8 | p[1]);
}
inline uint32_t Load32(uint32_t a) {
  const uint8_t* p = Ptr(a);
  return uint32_t(p[0]) << 24 | uint32_t(p[1]) << 16 | uint32_t(p[2]) << 8 | p[3];
}
inline uint64_t Load64(uint32_t a) { return uint64_t(Load32(a)) << 32 | Load32(a + 4); }
inline void Store16(uint32_t a, uint16_t v) {
  uint8_t* p = Ptr(a);
  p[0] = uint8_t(v >> 8);
  p[1] = uint8_t(v);
}
inline void Store32(uint32_t a, uint32_t v) {
  uint8_t* p = Ptr(a);
  p[0] = uint8_t(v >> 24);
  p[1] = uint8_t(v >> 16);
  p[2] = uint8_t(v >> 8);
  p[3] = uint8_t(v);
}
inline void Store64(uint32_t a, uint64_t v) {
  Store32(a, uint32_t(v >> 32));
  Store32(a + 4, uint32_t(v));
}
inline void Read(uint32_t a, void* out, size_t n) { std::memcpy(out, Ptr(a), n); }
inline void Write(uint32_t a, const void* in, size_t n) { std::memcpy(Ptr(a), in, n); }

// Big endian into a host byte buffer (wire formats).
inline void Put16(uint8_t* p, uint16_t v) {
  p[0] = uint8_t(v >> 8);
  p[1] = uint8_t(v);
}
inline void Put32(uint8_t* p, uint32_t v) {
  p[0] = uint8_t(v >> 24);
  p[1] = uint8_t(v >> 16);
  p[2] = uint8_t(v >> 8);
  p[3] = uint8_t(v);
}
inline void Put64(uint8_t* p, uint64_t v) {
  Put32(p, uint32_t(v >> 32));
  Put32(p + 4, uint32_t(v));
}
inline uint16_t Get16(const uint8_t* p) { return uint16_t(p[0] << 8 | p[1]); }
inline uint32_t Get32(const uint8_t* p) {
  return uint32_t(p[0]) << 24 | uint32_t(p[1]) << 16 | uint32_t(p[2]) << 8 | p[3];
}
inline uint64_t Get64(const uint8_t* p) { return uint64_t(Get32(p)) << 32 | Get32(p + 4); }

// A C string of at most `max` bytes at a guest address.
std::string String(uint32_t address, size_t max);

// Sets a guest event (a handle the game passed in an overlapped block or to XNetQosLookup); from any thread.
void SetEvent(uint32_t handle);
void ResetEvent(uint32_t handle);

// The guest system heap, as the SDK allocates what a title later frees with an X..Release call.
uint32_t Alloc(uint32_t size);
void Free(uint32_t address);

// Delivers a notification (XN_*) to every listener of the game whose area includes it.
void Notify(uint32_t id, uint32_t param);

// Marks an XOVERLAPPED as pending, and completes it later from any thread: result, extended error and length
// stored, then its event set (for requests answered on a worker thread, such as a session search).
void MarkPending(uint32_t overlapped);
void CompleteLater(uint32_t overlapped, uint32_t result, uint32_t length);

// Completes an overlapped request (XOVERLAPPED) the way the SDK's XMsgCompleteIORequest does: result, extended
// error and length stored, then the event set. Call it only on a guest thread (inside a hook).
void CompleteOverlapped(void* ctx, uint32_t overlapped, uint32_t result, uint32_t extended_error, uint32_t length);

// Sets the calling guest thread's last Win32 error (what GetLastError() reads: KTHREAD +0x160); pcr is the guest r13.
void SetLastError(uint32_t pcr, uint32_t error);

}  // namespace sptd::online::guest
