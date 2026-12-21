// Calling the SDK's own implementation of a kernel export the port replaces.
//
// The recompiled code calls kernel exports as `__imp__<Name>(ctx, base)`. The SDK defines them in rexkernel
// (rexkernel.dll / librexkernel.so); a definition in this program takes precedence at link time (an import library
// member is only used for a symbol nothing else defines, and on ELF the executable's symbol interposes). The port's
// definition handles what it needs and passes everything else to the SDK's, found by name at run time.

#pragma once

#include <rex/ppc/context.h>
#include <rex/ppc/recompiled_code.h>
#include <rex/types.h>

namespace sptd::online {

// The SDK's definition of an export, such as "__imp__XMsgStartIORequest"; never null (a missing one is logged as an
// error and replaced by a call that fails with E_FAIL).
::PPCFunc* SdkExport(const char* name);

}  // namespace sptd::online

// Declares the SDK's definition of `name` as a function pointer `name##_sdk` looked up once, and defines the port's
// replacement body. Inside it `ctx` and `base` are the guest call's; `return SPTD_FORWARD();` runs the SDK's.
#define SPTD_OVERRIDE_EXPORT(name)                                                                    \
  static ::PPCFunc* name##_sdk() {                                                                    \
    static ::PPCFunc* const f = ::sptd::online::SdkExport(#name);                                     \
    return f;                                                                                         \
  }                                                                                                   \
  static void name##_body(PPCContext& ctx, ::rex::u8* base, ::PPCFunc* sdk);                          \
  extern "C" REX_FUNC(name) { name##_body(ctx, base, name##_sdk()); }                                 \
  static void name##_body([[maybe_unused]] PPCContext& ctx, [[maybe_unused]] ::rex::u8* base,         \
                          [[maybe_unused]] ::PPCFunc* sdk)

// Inside an SPTD_OVERRIDE_EXPORT body: run the SDK's implementation with the guest's registers.
#define SPTD_FORWARD() sdk(ctx, base)
