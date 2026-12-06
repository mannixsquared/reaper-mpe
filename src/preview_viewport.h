#pragma once
#include <chrono>

namespace mpe {
// REAPER can change the viewport without a project revision or a notification
// to the piano roll. Poll more slowly when no native gesture is in progress.
class PreviewViewport {
 using Clock=std::chrono::steady_clock;
 Clock::time_point lastRead=Clock::time_point::min();
 bool requested=true;
public:
 void request() {requested=true;}
 bool due(bool tracking) {
   const auto now=Clock::now();
   const auto interval=std::chrono::milliseconds(requested || tracking ? 32 : 150);
   if(lastRead!=Clock::time_point::min() && now-lastRead<interval)return false;
   lastRead=now;
   requested=false;
   return true;
 }
};
}
