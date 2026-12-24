#include "vibrato.h"
#include "vibrato_state.h"
#include <cassert>
#include <iostream>
int main() {
 auto v=mpe::vibrato(3,35,5.5);
 assert(v.size()>400 && v.size()<=4097);
 assert(v.front().value==8192 && v.back().value==8192);
 int crossings=0,last=0;double previous=-1;
 for(auto b:v) {
   assert(b.fraction>previous);previous=b.fraction;
   assert(std::abs(b.value-8192)<=60);
   int sign=b.value>8192 ? 1 : b.value<8192 ? -1 : 0;
   if(sign && last && sign!=last)++crossings;
   if(sign)last=sign;
 }
 assert(crossings>20 && crossings<40);
 for(auto b:mpe::vibrato(2,0,5))assert(b.value==8192);
 assert(mpe::vibrato(0).empty());assert(mpe::vibrato(-1).empty());
 assert(mpe::vibrato(1e6).size()==4097);
 auto same=mpe::vibrato(3,35,5.5);for(size_t i=0;i<v.size();++i)assert(same[i].value==v[i].value);
 auto delayed=mpe::vibrato(2,100,6,0.5,0.25);
 bool afterStart=false;for(auto b:delayed){if(b.fraction<=0.5)assert(b.value==8192);else if(b.value!=8192)afterStart=true;}assert(afterStart);
 for(auto b:mpe::vibrato(2,100,6,1,0))assert(b.value==8192);
 auto instant=mpe::vibrato(2,100,6,0,0);assert(instant.front().value==8192 && instant.back().value==8192);
 auto slow=mpe::vibrato(2,100,6,0,1);
 assert(std::abs(slow[10].value-8192)<std::abs(instant[10].value-8192));
 // The second segment spans two seconds after a tempo change. Its
 // oscillator and onset use local seconds, its baseline uses note time.
 mpe::VibratoState state;
 state.anchors={{0,8192},{0.5,8192},{1,8192}};
 state.baseline={{0,8192},{1,8792}};
 state.segments.resize(2);
 state.select(true,0.6);
 auto seconds=[](double t){return t<=960 ? t/960 : 1+(t-960)/480;};
 auto ppq=[](double t){return t<=1 ? t*960 : 960+(t-1)*480;};
 mpe::Note note{0,1,60,0,1920,true,false};
 auto region=mpe::vibratoCurve(state,note,{35,5.5,0,0},seconds,ppq);
 assert(region.size()==mpe::vibrato(2).size());
 assert(region.front().fraction==0.5 && region.front().value==8392);
 assert(region.back().fraction==1 && region.back().value==8792 && region.back().shape==0);
 for(size_t i=0;i+1<region.size();++i)assert(region[i].shape==1);
 state.select(true,0.2);
 auto first=mpe::vibratoCurve(state,note,{},seconds,ppq);
 assert(first.front().fraction==0 && first.back().fraction<0.5);
 assert(mpe::ticks(first,0,1920).back().fraction==959);
 std::cout<<"Vibrato: natural envelope, depth, rate, determinism and sample budget passed.\n";
}
