#pragma once
#include "midi_batch.h"
#include <sstream>
#include <iomanip>
namespace mpe {
// Non-playing sequencer metadata travels with the MIDI take and its undo state.
inline bool vibratoMetadata(const std::string& message) {
 return message.size()>=8 && (unsigned char)message[0]==0xff && (unsigned char)message[1]==0x0f && message.compare(2,6,"MPEV1 ")==0;
}
struct VibratoState {
 double depth=35,rate=5.5,start=0.15,ramp=0.35;
 int channel=-1,pitch=-1;double begin=0,end=0;
 std::vector<Bend> baseline,applied;
 std::string encode() const {
  std::ostringstream s;s<<std::setprecision(17)<<channel<<' '<<pitch<<' '<<begin<<' '<<end<<' '<<depth<<' '<<rate<<' '<<start<<' '<<ramp<<' '<<baseline.size();
  for(auto b:baseline)s<<' '<<b.fraction<<' '<<b.value;
  s<<' '<<applied.size();for(auto b:applied)s<<' '<<b.fraction<<' '<<b.value;
  return std::string("\xff\x0f" "MPEV1 ",8)+s.str();
 }
 bool decode(const std::string& message,const Note& note) {
  if(!vibratoMetadata(message))return false;
  std::istringstream s(message.substr(8));size_t size;
  if(!(s>>channel>>pitch>>begin>>end>>depth>>rate>>start>>ramp>>size) || size>4097 || size<2)return false;
  if(channel!=note.channel || pitch!=note.pitch || begin!=note.start || end!=note.end)return false;
  if(!std::isfinite(depth)||!std::isfinite(rate)||!std::isfinite(start)||!std::isfinite(ramp)||depth<0||depth>200||rate<2||rate>10||start<0||start>1||ramp<0||ramp>1)return false;
  auto read=[&](std::vector<Bend>& out,size_t count){out.clear();double previous=-1;for(size_t i=0;i<count;++i){Bend b;if(!(s>>b.fraction>>b.value)||!std::isfinite(b.fraction)||b.fraction<0||b.fraction>1||b.fraction<=previous||b.value<0||b.value>16383)return false;out.push_back(b);previous=b.fraction;}return out.front().fraction==0 && out.back().fraction==1;};
  if(!read(baseline,size) || !(s>>size) || size<2 || size>4097)return false;
  return read(applied,size);
 }
 bool matches(const std::vector<PitchEvent>& events,const Note& note) const {
  auto expected=ticks(applied,note.start,note.end);size_t i=0;
  for(auto e:events)if(e.channel==note.channel && e.time>=note.start && e.time<note.end) {
   if(i>=expected.size() || e.time!=expected[i].fraction || e.value!=expected[i].value || e.muted!=note.muted || e.shape!=0)return false;
   ++i;
  }
  return i==expected.size();
 }
 double value(double fraction) const {
  auto it=std::lower_bound(baseline.begin(),baseline.end(),fraction,[](auto b,double f){return b.fraction<f;});
  if(it==baseline.begin())return it->value;if(it==baseline.end())return baseline.back().value;
  auto a=*(it-1);return a.value+(it->value-a.value)*(fraction-a.fraction)/(it->fraction-a.fraction);
 }
};
inline bool readVibratoState(const std::vector<char>& raw,const Note& note,const std::vector<PitchEvent>& events,VibratoState& state) {
 size_t pos=0;while(pos<raw.size()) {
  if(raw.size()-pos<9)return false;int32_t length;memcpy(&length,raw.data()+pos+5,4);pos+=9;
  if(length<0 || size_t(length)>raw.size()-pos)return false;
  std::string message(raw.data()+pos,size_t(length));pos+=size_t(length);
  VibratoState found;if(found.decode(message,note) && found.matches(events,note)){state=std::move(found);return true;}
 }return false;
}
}
