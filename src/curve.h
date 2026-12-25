#pragma once
#include <algorithm>
#include <cmath>
#include <vector>
namespace mpe {
struct Point { double x, y; };
struct Bend { double fraction; int value; double tension=0; int shape=0; bool retained=false; };
inline int pitchValue(double rows,bool snap=false,double range=48) {
 if(snap)rows=std::round(rows);
 return std::clamp(int(std::lround(8192+rows/range*8192)),0,16383);
}
inline std::vector<Bend> curve(const std::vector<Point>& points, double left, double right, double baseline, double pixelsPerSemitone=12, double range=48,bool snap=false) {
  std::vector<Bend> out;
  if (right <= left || pixelsPerSemitone <= 0 || range <= 0) return out;
  double previousFraction=0; bool havePrevious=false;
  for (auto p : points) {
    double f=std::clamp((p.x-left)/(right-left),0.0,1.0);
    int value=pitchValue((baseline-p.y)/pixelsPerSemitone,snap,range);
    // Treat the stroke as an editable time/value function. Backtracking paints
    // over the traversed interval; vertical movement replaces the same time.
    if(havePrevious) {
      double lo=std::min(previousFraction,f),hi=std::max(previousFraction,f);
      auto first=std::upper_bound(out.begin(),out.end(),lo,[](double t,const Bend& a){return t<a.fraction;});
      auto last=std::lower_bound(out.begin(),out.end(),hi,[](const Bend& a,double t){return a.fraction<t;});
      if(first<last) out.erase(first,last);
    }
    previousFraction=f;havePrevious=true;
    auto at=std::lower_bound(out.begin(),out.end(),f,[](const Bend& a,double t){return a.fraction<t;});
    if(at!=out.end() && at->fraction==f) at->value=value;
    else out.insert(at,{f,value});
  }
  return out;
}
// A smooth gesture is an ease-in/ease-out cubic between the press and release.
// Smooth extends to the note edges. Freehand returns only the painted span.
inline std::vector<Bend> gesture(const std::vector<Point>& points, double left, double right, double baseline, bool smooth, double pixelsPerSemitone=12,bool snap=false) {
  if(points.empty())return {};
  if(!smooth) {
    auto stroke=curve(points,left,right,baseline,pixelsPerSemitone,48,snap);
    // Join sparse pointer samples as drawn. Snapped strokes hold each step.
    if(!snap)for(size_t i=1;i<stroke.size();++i)stroke[i-1].shape=1;
    return stroke;
  }
  auto endpoints=curve({points.front(),points.back()},left,right,baseline,pixelsPerSemitone,48,snap);
  if(endpoints.empty())return {};
  if(endpoints.size()==1)return {{0,endpoints.front().value},{1,endpoints.front().value}};
  if(endpoints.front().value==endpoints.back().value)return {{0,endpoints.front().value},{1,endpoints.back().value}};
  endpoints.front().shape=2; // REAPER slow start/end is the same cubic.
  if(endpoints.front().fraction>0) endpoints.insert(endpoints.begin(),{0,endpoints.front().value});
  if(endpoints.back().fraction<1) endpoints.push_back({1,endpoints.back().value});
  return endpoints;
}
inline double bendTick(double ppq,double start,double end) {
 return std::clamp(std::round(ppq),start,std::max(start,std::ceil(end)-1));
}
// Native MIDI timestamps are integral ticks. Coalesce samples landing on the
// same tick and keep the last event strictly before note-off, so redraws replace
// the complete old curve and never leave a bend at a neighbouring note boundary.
inline std::vector<Bend> ticks(const std::vector<Bend>& bends,double start,double end) {
 std::vector<Bend> out;
 if(end<=start) return out;
 double bestDistance=0;
 for(auto b:bends) {
   double raw=start+b.fraction*(end-start);
   double time=bendTick(raw,start,end);
   double distance=std::abs(raw-time);
   if(!out.empty() && out.back().fraction==time) {
     // Keep an exact control-point sample when oversampling shares its tick.
     // The note endpoint always wins on the final valid MIDI tick.
     if(b.fraction==1 || distance<=bestDistance) {b.fraction=time;out.back()=b;bestDistance=distance;}
   } else {b.fraction=time;out.push_back(b);bestDistance=distance;}
 }
 return out;
}
struct Note { int index, channel, pitch; double start,end; bool selected,muted; };
struct PitchEvent { int index,channel,value,shape; double time,tension; bool muted; };
// REAPER numbers channels from zero. Lower-zone channel 1 carries shared
// pitch, so it must never supply the baseline for a per-note MPE edit.
inline bool isMemberChannel(int channel) {return channel>0 && channel<16;}
inline bool overlaps(const Note& a,const Note& b) { return a.start<b.end && b.start<a.end; }
inline bool independent(int channel,const Note& note,const std::vector<Note>& notes) {
  for(auto n:notes) if(n.index!=note.index && n.channel==channel && overlaps(n,note)) return false;
  return true;
}
// Reuse the note's existing member channel if independent. Otherwise prefer a
// completely unused member channel. Never steal a channel from another voice.
inline int allocate(const Note& note,const std::vector<Note>& notes,const bool used[16]) {
  if(isMemberChannel(note.channel) && independent(note.channel,note,notes)) return note.channel;
  for(int c=1;c<16;++c) if(!used[c]) return c;
  return -1;
}
// REAPER shape 5 moves the time controls as well as the pitch controls.
// Negative tension reaches the target early. Invert the time component
// with the same 256 parameter intervals used by the native MIDI renderer.
inline double bezierPitch(double t,double tension,double in=0.125,double out=0.875) {
 if(t<=0 || t>=1)return std::clamp(t,0.0,1.0);
 double q=std::clamp(tension,-1.0,1.0),scale=1-std::abs(q);
 double x1=0.25*scale+std::max(q,0.0),x2=x1+0.5*scale;
 double y1=in*scale+std::max(-q,0.0),y2=out*scale+std::max(-q,0.0);
 auto cubic=[](double u,double p,double r) {
   double v=1-u;
   return u*(3*v*(p*v+r*u)+u*u);
 };
 double lo=0,hi=1,xlo=0,xhi=1;
 for(int i=0;i<8;++i) {
   double u=(lo+hi)*0.5,x=cubic(u,x1,x2);
   if(x<t){lo=u;xlo=x;}else{hi=u;xhi=x;}
 }
 double y=cubic(lo,y1,y2);
 return y+(cubic(hi,y1,y2)-y)*((t-xlo)/(xhi-xlo));
}
inline double shaped(double t,int shape,double tension=0) {
  t=std::clamp(t,0.0,1.0);
  switch(shape) {
    case 0: return t>=1 ? 1 : 0;
    case 2: return t*t*(3-2*t);
    case 3: return 1-std::pow(1-t,3);
    case 4: return t*t*t;
    case 5: return bezierPitch(t,tension);
    default: return t;
  }
}
inline double segmentPitch(const PitchEvent* before,const PitchEvent& a,const PitchEvent& b,
                           const PitchEvent* after,double time) {
 double duration=b.time-a.time,delta=b.value-a.value;
 if(duration<=0 || delta==0)return a.value;
 double f=(time-a.time)/duration;
 if(a.shape!=5)return a.value+delta*shaped(f,a.shape);
 // A neighbour contributes its slope relative to this segment. REAPER
 // clamps each handle to the pitch range of the segment before tension.
 auto offset=[&](const PitchEvent* other,const PitchEvent& end) {
   double ratio=other && other->time!=end.time ?
     (other->value-end.value)*duration/((other->time-end.time)*delta) : 0;
   return std::clamp((1+ratio)/8,0.0,1.0);
 };
 return a.value+delta*bezierPitch(f,a.tension,offset(before,a),1-offset(after,b));
}
inline double valueAt(const std::vector<PitchEvent>& events,int channel,double time,bool includeMuted=false) {
 const PitchEvent *before=nullptr,*a=nullptr,*b=nullptr;
 for(const auto& e:events) {
   if(e.channel!=channel || (e.muted && !includeMuted))continue;
   if(e.time<=time){before=a;a=&e;}
   else if(!a)return 8192;
   else if(!b)b=&e;
   else return segmentPitch(before,*a,*b,&e,time);
 }
 return b ? segmentPitch(before,*a,*b,nullptr,time) : a ? a->value : 8192;
}
// The renderer pre-filters each channel once when MIDI changes. Each pixel
// lookup is logarithmic instead of scanning the complete take's event stream.
inline double channelValueAt(const std::vector<PitchEvent>& events,double time) {
 auto next=std::upper_bound(events.begin(),events.end(),time,[](double t,const PitchEvent& e){ return t<e.time; });
 if(next==events.begin()) return 8192;
 const auto& previous=*(next-1);
 if(next==events.end()) return previous.value;
 return segmentPitch(next-events.begin()>1 ? &*(next-2) : nullptr,previous,*next,
                     next+1!=events.end() ? &*(next+1) : nullptr,time);
}

// A note's visible endpoint is its last playable tick, before note-off resets
// or an adjacent note's initial expression take effect.
inline double noteValueAt(const std::vector<PitchEvent>& events,const Note& note,double time) {
 return channelValueAt(events,std::clamp(time,note.start,std::max(note.start,note.end-1)));
}

// Pixel sampling can miss both ends of a one-tick jump. Include the
// selected curve's sparse MIDI points in order, even within a single pixel.
template<class X,class PPQ,class Vertex>
void drawPitchLine(const Note& note,const std::vector<PitchEvent>& data,bool selected,
                   double left,double right,X x,PPQ ppq,Vertex vertex) {
 auto next=data.end(),stop=data.end();
 if(selected && !data.empty()) {
   auto at=[&](double t){return std::lower_bound(data.begin(),data.end(),t,
     [](const PitchEvent& e,double pos){return e.time<pos;});};
   next=at(note.start);stop=at(note.end);
   if(stop-next>64)next=stop;
 }
 int samples=std::clamp(int(right-left),2,1600);
 double previous=0;
 for(int i=0;i<=samples;++i) {
   double pos=left+(right-left)*i/samples,time=ppq(pos);
   while(next!=stop && next->time<=time) {
     if(i && next->time>previous && next->time<time)vertex(x(next->time),next->value);
     ++next;
   }
   vertex(pos,noteValueAt(data,note,time));
   previous=time;
 }
}

struct PitchRange {
 double first=0,last=0;
 bool includes(double time) const {return time>=first && time<=last;}
};
// A local edit only replaces its own ticks. A new member channel needs a
// copy of the entire sounding curve, since the original channel stays intact.
inline PitchRange editRange(const Note& note,int target,const std::vector<Bend>& stroke) {
 double last=std::max(note.start,note.end-1);
 if(note.channel!=target || stroke.empty())return {note.start,last};
 auto tick=[&](double f){return std::clamp(std::round(note.start+f*(note.end-note.start)),note.start,last);};
 return {tick(stroke.front().fraction),tick(stroke.back().fraction)};
}

// Preview the original curve outside the stroke using a bounded number of
// samples. Only the final write needs to copy individual source events.
template<class X,class PPQ,class Vertex>
void drawStroke(const Note& note,const std::vector<PitchEvent>& data,const std::vector<Bend>& stroke,
                double width,X x,PPQ ppq,Vertex vertex) {
 auto original=[&](double a,double b) {
   if(a>b)return;
   double left=std::max(0.0,x(a)),right=std::min(width,x(b));
   if(right<left)return;
   int count=std::clamp(int(right-left),1,1600);
   for(int i=0;i<=count;++i) {
     double pos=left+(right-left)*i/count;
     vertex(pos,noteValueAt(data,note,ppq(pos)));
   }
 };
 auto range=editRange(note,note.channel,stroke);
 original(note.start,range.first-1);
 for(size_t i=0;i<stroke.size();++i) {
   auto point=stroke[i];
   vertex(x(note.start+point.fraction*(note.end-note.start)),point.value);
   if(point.shape==2 && i+1<stroke.size()) {
     auto next=stroke[i+1];
     for(int j=1;j<96;++j) {
       double t=j/96.0,f=point.fraction+t*(next.fraction-point.fraction);
       vertex(x(note.start+f*(note.end-note.start)),point.value+shaped(t,2)*(next.value-point.value));
     }
   }
 }
 original(range.last+1,note.end-1);
}

// Approximate a cubic with linear CCs only when it has no native equivalent.
// Relative to its chord a cubic vanishes at both ends. The two quarter-point
// errors bound the whole deviation by 4/3 of their maximum (including S bends).
// Allow another half unit for 14-bit rounding. Emit interior ticks only.
template<class Value,class Emit>
void linearizeCubic(double a,double b,Value value,Emit emit) {
 if(b-a<2)return;
 const double left=value(a),right=value(b);
 auto error=[&](double t) {
   return std::abs(value(a+(b-a)*t)-(left+(right-left)*t));
 };
 if(std::max(error(0.25),error(0.75))<=0.75)return;
 const double mid=a+std::floor((b-a)/2);
 linearizeCubic(a,mid,value,emit);
 emit(mid,value(mid));
 linearizeCubic(mid,b,value,emit);
}

// Keep the MIDI on either side of a local edit. A guard one tick beyond
// each edge prevents a new value from bleeding into a long gap between CCs.
// Retained events stay in the raw stream with their flags and Bezier data.
inline std::vector<Bend> splicePitch(const Note& note,const std::vector<PitchEvent>& data,
                                     const std::vector<Bend>& stroke) {
 if(stroke.empty() || note.end<=note.start)return {};
 if(stroke.front().fraction==0 && stroke.back().fraction==1)return stroke;
 auto patch=ticks(stroke,note.start,note.end);
 const double last=std::max(note.start,note.end-1);
 const double lo=patch.front().fraction,hi=patch.back().fraction;
 std::vector<Bend> result;
 auto append=[&](Bend b) {
   b.fraction=b.fraction==last ? 1 : (b.fraction-note.start)/(note.end-note.start);
   result.push_back(b);
 };
 auto copy=[&](double a,double b) {
   if(a>b)return;
   auto it=std::lower_bound(data.begin(),data.end(),a,[](const PitchEvent& e,double t){return e.time<t;});
   auto guard=[&](double time) {
     int shape=it==data.begin() ? 0 : (it-1)->shape;
     if(shape>=2)shape=1; // A cropped easing curve needs new slopes.
     append({time,int(std::lround(noteValueAt(data,note,time))),0,time==last ? 0 : shape});
   };
   auto easing=[&] {
     return it!=data.begin() && it!=data.end() && (it-1)->shape>=2 && (it-1)->shape<=5;
   };
   auto bridge=[&](double from,double to) {
     linearizeCubic(from,to,[&](double t){return noteValueAt(data,note,t);},
       [&](double t,double v){append({t,int(std::lround(v)),0,1});});
   };
   // Inserting a point inside a native ease rescales the entire segment.
   // Reconstruct just the cut portions, retaining all original CC bytes.
   if(it==data.end() || it->time>a) {
     guard(a);
     if(easing())bridge(a,std::min(it->time,b));
   }
   for(;it!=data.end() && it->time<=b;++it)append({it->time,it->value,it->tension,it->shape,true});
   if(b>a && (it==data.begin() || (it-1)->time!=b)) {
     if(easing() && (it-1)->time>=a && (it-1)->time+1<b) {
       // The retained CC still owns its native shape up to the next tick.
       double from=(it-1)->time+1;
       guard(from);bridge(from,b);
     }
     guard(b);
   }
 };
 copy(note.start,lo-1);
 for(auto b:patch)append(b);
 copy(hi+1,last);
 return result;
}
}
