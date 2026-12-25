#pragma once
#include "handles.h"
#include "midi_batch.h"
#include <sstream>
#include <iomanip>
namespace mpe {
struct CurveState {
 int channel=-1,pitch=-1;double start=0,end=0;bool smooth=true;
 std::vector<Bend> nodes;
 std::string encode() const {
  std::ostringstream s;s<<std::setprecision(17)<<channel<<' '<<pitch<<' '<<start<<' '<<end<<' '<<smooth<<' '<<nodes.size();
  for(auto b:nodes)s<<' '<<b.fraction<<' '<<b.value<<' '<<b.tension<<' '<<b.shape;
  return std::string("\xff\x0f" "MPEH2 ",8)+s.str();
 }
 bool decode(const std::string& message) {
  if(message.size()<8 || (unsigned char)message[0]!=0xff || (unsigned char)message[1]!=0x0f)return false;
  bool legacy=message.compare(2,6,"MPEH1 ")==0;
  if(!legacy && message.compare(2,6,"MPEH2 ")!=0)return false;
  std::istringstream s(message.substr(8));size_t count;
  if(!(s>>channel>>pitch>>start>>end>>smooth>>count) || channel<1 || channel>15 || pitch<0 || pitch>127 || !std::isfinite(start) || !std::isfinite(end) || end<=start || count<2 || count>64)return false;
  nodes.clear();double previous=-1;
  for(size_t i=0;i<count;++i) {
    Bend b;
    if(!(s>>b.fraction>>b.value>>b.tension) || !std::isfinite(b.fraction) || b.fraction<=previous ||
       b.fraction<0 || b.fraction>1 || b.value<0 || b.value>16383 || !std::isfinite(b.tension) || std::abs(b.tension)>1)return false;
    if(!legacy && (!(s>>b.shape) || b.shape<0 || b.shape>5))return false;
    nodes.push_back(b);previous=b.fraction;
  }
  return nodes.front().fraction==0 && nodes.back().fraction==1;
 }
 bool matches(const Note& note,const std::vector<PitchEvent>& events) const {
  if(channel!=note.channel || pitch!=note.pitch || start!=note.start || end!=note.end)return false;
  auto agrees=[&](const std::vector<Bend>& bends) {
   auto expected=ticks(bends,start,end);size_t i=0;
   for(auto e:events)if(e.channel==channel && e.time>=start && e.time<end) {
    if(i>=expected.size() || e.time!=expected[i].fraction || e.value!=expected[i].value ||
       e.muted!=note.muted || e.shape!=expected[i].shape ||
       (e.shape==5 && float(e.tension)!=float(expected[i].tension)))return false;
    ++i;
   }
   return i==expected.size();
  };
  // Current records keep the actual CC points. Earlier builds saved
  // the input handles and emitted extra linear or dense square samples.
  if(agrees(nodes) || agrees(midiHandleCurve(nodes,smooth,start,end)))return true;
  if(agrees(midiHandleCurve(nodes,smooth,start,end,CurveFormat::LegacySampled)))return true;
  if(std::any_of(nodes.begin(),nodes.end(),[](auto b){return b.shape==5;}))return false;
  return agrees(handleCurve(nodes,smooth));
 }
};
inline std::vector<CurveState> readCurveStates(const std::vector<char>& raw) {
 std::vector<CurveState> states;size_t pos=0;
 while(pos<raw.size()){
  if(raw.size()-pos<9)return {};int32_t length;memcpy(&length,raw.data()+pos+5,4);pos+=9;
  if(length<0 || size_t(length)>raw.size()-pos)return {};
  CurveState state;if(state.decode(std::string(raw.data()+pos,size_t(length))))states.push_back(std::move(state));pos+=size_t(length);
 }return states;
}
}
