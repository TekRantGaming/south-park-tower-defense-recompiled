#pragma once

#include <atomic>
#include <cstdint>
#include <string>

namespace sptd::online {

// SPTD_NET_TRACE=1 in the environment: log the game's network, session and LIVE calls.
bool NetTraceEnabled();
// True for the calls worth a line: all of the first 200 of a kind, then one in 500.
bool NetTraceSample(std::atomic<uint32_t>& count);
// The guest's return addresses from lr and the stack back chain at sp, for a trace line.
std::string GuestChain(uint32_t lr, uint32_t sp);

}  // namespace sptd::online
