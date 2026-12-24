#pragma once
#include <chrono>

namespace mpe {
// The host timer already limits polling to one check per frame. Throttle only
// idle checks, since native scrolling can continue between input events.
class PreviewViewport {
 using Clock=std::chrono::steady_clock;
 static constexpr auto idleInterval=std::chrono::milliseconds(150);
 Clock::time_point nextPoll=Clock::time_point::min();
 Clock::time_point activeUntil=Clock::time_point::min();
public:
 void request() {nextPoll=Clock::time_point::min();}
 void follow(Clock::time_point now=Clock::now()) {activeUntil=now+idleInterval;}
 bool due(bool tracking,Clock::time_point now=Clock::now()) {
   if(!tracking && now>=activeUntil && now<nextPoll)return false;
   nextPoll=now+idleInterval;
   return true;
 }
};
}
