#pragma once
#include "midi_batch.h"
#include "vibrato.h"
#include <sstream>
#include <iomanip>
namespace mpe {
// V1 stored square samples with one set of whole-note controls.
inline bool vibratoMetadata(const std::string& message) {
 return message.size()>=8 && (unsigned char)message[0]==0xff && (unsigned char)message[1]==0x0f &&
        (message.compare(2,6,"MPEV1 ")==0 || message.compare(2,6,"MPEV2 ")==0);
}
struct VibratoSettings {
 double depth=35,rate=5.5,start=0.15,ramp=0.35;
 bool read(std::istream& s) {
  return (s>>depth>>rate>>start>>ramp) && depth>=0 && depth<=200 && rate>=2 && rate<=10 &&
         start>=0 && start<=1 && ramp>=0 && ramp<=1;
 }
 void write(std::ostream& s) const {s<<depth<<' '<<rate<<' '<<start<<' '<<ramp<<' ';}
};
struct VibratoState : VibratoSettings {
 int channel=-1,pitch=-1;double begin=0,end=0;
 std::vector<Bend> baseline,applied,anchors;
 std::vector<VibratoSettings> segments;
 int selected=-1;
 double left() const {return selected<0 ? 0 : anchors[selected].fraction;}
 double right() const {return selected<0 ? 1 : anchors[selected+1].fraction;}
 void select(bool segment,double fraction) {
  selected=-1;
  if(!segment || anchors.size()<2)return;
  auto it=std::upper_bound(anchors.begin(),anchors.end(),fraction,[](double f,auto b){return f<b.fraction;});
  selected=std::clamp(int(it-anchors.begin())-1,0,int(anchors.size())-2);
 }
 VibratoSettings settings() const {return selected<0 ? static_cast<const VibratoSettings&>(*this) : segments[selected];}
 void save(const Note& note,int target,VibratoSettings controls,const std::vector<Bend>& bends) {
  channel=target;pitch=note.pitch;begin=note.start;end=note.end;applied=bends;
  if(selected<0) {
   static_cast<VibratoSettings&>(*this)=controls;
   segments.assign(anchors.empty() ? 0 : anchors.size()-1,controls);
  } else segments[selected]=controls;
 }
 std::string encode() const {
  std::ostringstream s;s<<std::setprecision(17)<<channel<<' '<<pitch<<' '<<begin<<' '<<end<<' ';
  write(s);
  s<<baseline.size();for(auto b:baseline)s<<' '<<b.fraction<<' '<<b.value;
  s<<' '<<applied.size();for(auto b:applied)s<<' '<<b.fraction<<' '<<b.value<<' '<<b.shape;
  s<<' '<<anchors.size();for(auto b:anchors)s<<' '<<b.fraction<<' '<<b.value;
  for(auto controls:segments){s<<' ';controls.write(s);}
  return std::string("\xff\x0f" "MPEV2 ",8)+s.str();
 }
 bool decode(const std::string& message,const Note& note) {
  if(!vibratoMetadata(message))return false;
  bool legacy=message[6]=='1';
  std::istringstream s(message.substr(8));size_t size;
  if(!(s>>channel>>pitch>>begin>>end) || channel!=note.channel || pitch!=note.pitch || begin!=note.start || end!=note.end)return false;
  if(!read(s) || !(s>>size) || size>4097 || size<2)return false;
  auto readPoints=[&](std::vector<Bend>& out,size_t count,bool shapes=false){
   out.clear();double previous=-1;
   for(size_t i=0;i<count;++i) {
    Bend b;
    if(!(s>>b.fraction>>b.value) || !std::isfinite(b.fraction) || b.fraction<0 || b.fraction>1 ||
       b.fraction<=previous || b.value<0 || b.value>16383)return false;
    if(shapes && (!(s>>b.shape) || b.shape<0 || b.shape>5))return false;
    out.push_back(b);previous=b.fraction;
   }
   return out.front().fraction==0 && out.back().fraction==1;
  };
  if(!readPoints(baseline,size) || !(s>>size) || size<2 || size>262144 || !readPoints(applied,size,!legacy))return false;
  anchors.clear();segments.clear();selected=-1;
  if(legacy)return true;
  if(!(s>>size) || size==1 || size>64)return false;
  if(size) {
   if(!readPoints(anchors,size))return false;
   segments.resize(size-1);
   for(auto& controls:segments)if(!controls.read(s))return false;
  }
  return true;
 }
 bool matches(const std::vector<PitchEvent>& events,const Note& note) const {
  auto expected=ticks(applied,note.start,note.end);size_t i=0;
  for(auto e:events)if(e.channel==note.channel && e.time>=note.start && e.time<note.end && (note.muted || !e.muted)) {
   if(i>=expected.size() || e.time!=expected[i].fraction || e.value!=expected[i].value || e.muted!=note.muted || e.shape!=expected[i].shape)return false;
   ++i;
  }
  return i==expected.size();
 }
 double value(double fraction) const {
  if(baseline.empty())return 8192;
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

// The stored baseline uses elapsed seconds, while handles live in PPQ.
template<class Seconds,class PPQ>
VibratoSettings beginVibrato(VibratoState& state,const std::vector<char>& raw,const Note& note,
 const std::vector<PitchEvent>& data,const std::vector<Bend>& controls,bool segment,double click,
 VibratoSettings defaults,Seconds seconds,PPQ ppq) {
 if(!readVibratoState(raw,note,data,state)) {
  state=VibratoState{};
  static_cast<VibratoSettings&>(state)=defaults;
  double a=seconds(note.start),b=seconds(note.end);
  for(int i=0;i<=4096;++i) {
   double f=i/4096.0;
   state.baseline.push_back({f,int(std::lround(noteValueAt(data,note,ppq(a+f*(b-a)))))});
  }
 }
 if(state.anchors.empty()) {
  state.anchors=controls;
  if(controls.size()>1)state.segments.assign(controls.size()-1,state);
 }
 state.select(segment,(click-note.start)/(note.end-note.start));
 return state.settings();
}

template<class Seconds,class PPQ>
std::vector<Bend> vibratoCurve(const VibratoState& state,const Note& note,
 VibratoSettings settings,Seconds seconds,PPQ ppq) {
 const double length=note.end-note.start;
 const double first=note.start+std::round(state.left()*length);
 // Leave the next segment's first tick and outgoing CC shape intact.
 const double stop=note.start+std::round(state.right()*length);
 if(stop<=first || length<=0)return {};
 const double a=seconds(first),b=seconds(stop),origin=seconds(note.start),duration=seconds(note.end)-origin;
 if(duration<=0)return {};
 auto wave=vibrato(b-a,settings.depth,settings.rate,settings.start,settings.ramp);
 if(wave.empty())return {};
 for(auto& sample:wave) {
  double time=a+sample.fraction*(b-a);
  double base=state.value((time-origin)/duration);
  sample.value=std::clamp(int(std::lround(base+sample.value-8192)),0,16383);
  sample.fraction=std::clamp((ppq(time)-note.start)/length,0.0,1.0);
  sample.shape=1; // REAPER linear, with no extra MIDI samples.
 }
 wave.front().fraction=(first-note.start)/length;
 wave.back().fraction=stop==note.end ? 1 : (stop-note.start)/length;
 wave.back().shape=0; // Hold the last value until the next note.
 if(stop<note.end) {
  // The right anchor belongs to the following segment.
  while(!wave.empty() && std::round(wave.back().fraction*length)>=stop-note.start-1)wave.pop_back();
  wave.push_back({(stop-1-note.start)/length,int(std::lround(state.value((seconds(stop-1)-origin)/duration))),0,1});
 }
 return wave;
}
}
