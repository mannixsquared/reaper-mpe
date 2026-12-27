#pragma once
#include "curve.h"
#include <optional>
namespace mpe {
// Fit the samples in their original time coordinates. The caller decides
// whether it is safe to impose a hard limit on the resulting points.
inline std::vector<Bend> reduceSamples(const std::vector<Bend>& samples,double tolerance,bool smooth) {
 if(samples.size()<2) return samples;
 std::vector<bool> keep(samples.size(),false);keep.front()=keep.back()=true;
 std::vector<std::pair<size_t,size_t>> stack{{0,samples.size()-1}};
 while(!stack.empty()) {
   auto [a,b]=stack.back();stack.pop_back();
   double linearError=0,smoothError=0;size_t linearIndex=a,smoothIndex=a;
   for(size_t i=a+1;i<b;++i) {
     double width=samples[b].fraction-samples[a].fraction;
     if(width<=0) continue;
     double t=(samples[i].fraction-samples[a].fraction)/width;
     double delta=samples[b].value-samples[a].value;
     double l=std::abs(samples[i].value-(samples[a].value+delta*t));
     double c=std::abs(samples[i].value-(samples[a].value+delta*t*t*(3-2*t)));
     if(l>linearError) {linearError=l;linearIndex=i;}
     if(c>smoothError) {smoothError=c;smoothIndex=i;}
   }
   double error=linearError;size_t index=linearIndex;
   if(smooth && smoothError<linearError) {error=smoothError;index=smoothIndex;}
   if(error<=tolerance) index=a;
   if(index!=a) { keep[index]=true;stack.push_back({a,index});stack.push_back({index,b}); }
 }
 // Keep the outgoing CC shape and tension. A value-only Bend defaults to Square.
 std::vector<Bend> out;for(size_t i=0;i<samples.size();++i)if(keep[i])out.push_back(samples[i]);
 return out;
}
// Reduce MIDI samples to editable anchors, retaining extrema and endpoints.
inline std::vector<Bend> handles(const std::vector<Bend>& samples,double tolerance=20,bool smooth=false) {
 // Local edits can retain an arbitrarily dense imported curve. Bound the
 // simplifier input without dropping any events from the MIDI write.
 if(samples.size()>4097) {
   std::vector<Bend> reduced;reduced.reserve(4097);
   for(size_t i=0;i<=4096;++i)reduced.push_back(samples[i*(samples.size()-1)/4096]);
   return handles(reduced,tolerance,smooth);
 }
 auto out=reduceSamples(samples,tolerance,smooth);
 // A fixed edit budget prevents repeated smooth edits multiplying MIDI
 // samples/handles. The dense MIDI stream is separate from its control polygon.
 if(out.size()>64) {
   std::vector<Bend> bounded;
   for(size_t i=0;i<64;++i) bounded.push_back(out[i*(out.size()-1)/63]);
   return bounded;
 }
 return out;
}
// Fit only the newly painted span, once on release. Work in MIDI ticks so
// the line REAPER interpolates passes through the same points as the editor.
inline std::vector<Bend> freehandEdit(const Note& note,const std::vector<PitchEvent>& data,
                                      const std::vector<Bend>& stroke,bool snap) {
 auto samples=ticks(stroke,note.start,note.end);
 if(samples.empty())return {};
 auto join=[&](std::vector<Bend> patch) {
   for(size_t i=0;i<patch.size();++i) {
     auto& b=patch[i];
     b.fraction=b.fraction==note.end-1 ? 1 : (b.fraction-note.start)/(note.end-note.start);
     b.shape=!snap && i+1<patch.size() ? 1 : 0;
   }
   return splicePitch(note,data,patch);
 };
 if(snap) {
   // Keep the first tick of every new pitch and the end of the painted span.
   std::vector<Bend> steps{samples.front()};
   for(size_t i=1;i<samples.size();++i)
     if(samples[i].value!=samples[i-1].value || i+1==samples.size())steps.push_back(samples[i]);
   return join(std::move(steps));
 }
 // Prefer a close fit. For busy strokes allow up to the usual handle
 // tolerance, but never discard musical detail just to fit the display cap.
 auto patch=reduceSamples(samples,4,false);
 size_t count=patch.size();
 auto result=join(std::move(patch));
 // If the untouched material alone fills the budget, keep the close fit.
 if(result.size()>64 && result.size()-count<=62) {
   auto simpler=reduceSamples(samples,20,false);
   if(result.size()-count+simpler.size()<=64)return join(std::move(simpler));
 }
 return result;
}
// A native edit can invalidate saved controls. Keep the actual points of
// a sparse CC envelope, including collinear or level interior handles.
inline std::vector<Bend> pitchHandles(const std::vector<PitchEvent>& data,const Note& note,bool smooth) {
 if(note.end<=note.start)return {};
 auto at=[&](double time){return std::lower_bound(data.begin(),data.end(),time,
   [](const PitchEvent& e,double t){return e.time<t;});};
 auto first=at(note.start),stop=at(note.end);
 if(stop-first>=2 &&
    ((first->time==note.start && (stop-1)->time==note.end-1) ||
     std::any_of(first,stop-1,[](const PitchEvent& e){return e.shape==5;}))) {
   std::vector<Bend> anchors;
   // For a dense wave, simplify real CCs so handles land on the same MIDI
   // ticks and carry the same shapes before and after reloading the take.
   auto count=std::min<size_t>(stop-first,4097);
   for(size_t i=0;i<count;++i) {
     auto it=first+i*(stop-first-1)/(count-1);
     if(it!=first && it->time==(it-1)->time)break;
     double f=it->time==note.end-1 ? 1 : (it->time-note.start)/(note.end-note.start);
     anchors.push_back({f,it->value,it->shape==5 ? it->tension : 0,it->shape});
   }
   if(anchors.size()==count) {
     // Keep the editor's note-edge handles even for an inset native span.
     if(anchors.front().fraction>0)anchors.insert(anchors.begin(),{0,int(std::lround(noteValueAt(data,note,note.start)))});
     if(anchors.back().fraction<1)anchors.push_back({1,int(std::lround(noteValueAt(data,note,note.end)))});
     if(anchors.size()<=64)return anchors;
     return handles(anchors,20,smooth);
   }
 }
 std::vector<Bend> samples;
 for(int i=0;i<=512;++i) {
   double f=i/512.0,t=note.start+f*(note.end-note.start);
   auto next=std::upper_bound(first,stop,t,[](double t,const PitchEvent& e){return t<e.time;});
   int shape=next!=first && next!=stop && (next-1)->shape!=0 ? 1 : 0;
   samples.push_back({f,int(std::lround(noteValueAt(data,note,t))),0,shape});
 }
 return handles(samples,20,smooth);
}

// Old custom tension was positive for an early bend. Native tension has
// the opposite sign. Convert only when the user starts reshaping a segment.
inline double initialTension(const Bend& a,const Bend& b) {
 if(a.value==b.value || a.shape==5)return a.tension;
 return -a.tension;
}
inline void reshapeSegment(Bend& a,const Bend& b,double initial,double upPixels) {
 // Equal pitches cannot form an arch with native CC tension.
 a.shape=a.value==b.value ? 0 : 5;
 double direction=b.value>a.value ? -1 : 1;
 a.tension=std::clamp(initial+direction*upPixels/80.0,-1.0,1.0);
 // A drag back to neutral can leave a subpixel floating-point remainder.
 // Store the same precision as REAPER's CCBZ attachment.
 if(a.shape==5)a.tension=std::abs(a.tension)<1e-12 ? 0 : float(a.tension);
}
struct HandleSizes {
 // Scale the CC-sized fill. The outline adds 1 px per side at every scale.
 static constexpr double fillDiameter=6;
 static constexpr double defaultDiameter=fillDiameter+2;
 double selected=defaultDiameter,normal=defaultDiameter;
 static HandleSizes scaled(double scale,double unselected) {
   auto diameter=[](double s){return s>0 ? fillDiameter*s+2 : 0;};
   return {diameter(scale),diameter(scale*unselected)};
 }
 double grabRadius(bool chosen)const {
   return std::max(7.0,(chosen ? selected : normal)*0.5+2);
 }
 // Align the outer edge to the pixel grid for crisp small circles.
 static double origin(double centre,double diameter){return std::round(centre-diameter*0.5);}
};
// Closely spaced handles can share a hit area. Pick the one under the
// pointer rather than the first one in time.
template<class X,class Y>
int nearestHandle(const std::vector<Bend>& nodes,double x,double y,X xFor,Y yFor,
                  HandleSizes sizes={},int selected=-1) {
 int nearest=-1;
 double best=0;
 for(size_t i=0;i<nodes.size();++i) {
   double distance=std::hypot(x-xFor(nodes[i].fraction),y-yFor(nodes[i].value));
   if(distance<=sizes.grabRadius(int(i)==selected) && (nearest<0 || distance<=best)){nearest=int(i);best=distance;}
 }
 return nearest;
}
// Apply the MIDI writer's rounding before enforcing separation. In particular
// the right endpoint at fraction 1 occupies the last tick *before* note-off.
inline std::optional<double> betweenHandles(const Note& note,const Bend& left,const Bend& right,double ppq) {
 double length=note.end-note.start;
 auto tick=[&](const Bend& b){return bendTick(note.start+b.fraction*length,note.start,note.end);};
 double first=tick(left)+1,last=tick(right)-1;
 if(first>last)return std::nullopt;
 return (std::clamp(std::round(ppq),first,last)-note.start)/length;
}
inline int insertHandle(std::vector<Bend>& nodes,const Note& note,double ppq,int value) {
 if(nodes.size()>=64 || ppq<=note.start || ppq>=note.end)return -1;
 double f=(ppq-note.start)/(note.end-note.start);
 auto at=std::lower_bound(nodes.begin(),nodes.end(),f,[](const Bend& b,double t){return b.fraction<t;});
 if(at==nodes.begin() || at==nodes.end() || at->fraction==f)return -1;
 auto position=betweenHandles(note,*(at-1),*at,ppq);
 if(!position)return -1;
 int index=int(at-nodes.begin());
 nodes.insert(at,{*position,std::clamp(value,0,16383)});
 return index;
}
inline void moveHandle(std::vector<Bend>& nodes,const Note& note,size_t index,double ppq,int value) {
 if(index>=nodes.size()) return;
 // Endpoints remain anchored to the note boundaries. Interior handles cannot
 // cross neighbours; pitch stays within the MIDI 14-bit range.
 if(index>0 && index+1<nodes.size()) {
   auto position=betweenHandles(note,nodes[index-1],nodes[index+1],ppq);
   if(position)nodes[index].fraction=*position;
 }
 nodes[index].value=std::clamp(value,0,16383);
}
inline std::vector<double> handleSlopes(const std::vector<Bend>& nodes) {
 std::vector<double> slopes(nodes.size(),0);
 for(size_t i=1;i+1<nodes.size();++i) {
   double h0=nodes[i].fraction-nodes[i-1].fraction,h1=nodes[i+1].fraction-nodes[i].fraction;
   if(h0<=0 || h1<=0) continue;
   double a=(nodes[i].value-nodes[i-1].value)/h0,b=(nodes[i+1].value-nodes[i].value)/h1;
   if(a*b>0) { double w1=2*h1+h0,w2=h1+2*h0;slopes[i]=(w1+w2)/(w1/a+w2/b); }
 }
 return slopes;
}
inline double handlePitch(const std::vector<Bend>& nodes,const std::vector<double>& slopes,size_t i,bool smooth,double t) {
 double h=nodes[i+1].fraction-nodes[i].fraction,t2=t*t,t3=t2*t;
 if(smooth && nodes[i].shape==5)
   return nodes[i].value+(nodes[i+1].value-nodes[i].value)*bezierPitch(t,nodes[i].tension);
 double value=smooth ? (2*t3-3*t2+1)*nodes[i].value+(t3-2*t2+t)*h*slopes[i]+(-2*t3+3*t2)*nodes[i+1].value+(t3-t2)*h*slopes[i+1] : nodes[i].value+(nodes[i+1].value-nodes[i].value)*t;
 if(smooth) {
   double tension=std::clamp(nodes[i].tension,-1.0,1.0),delta=nodes[i+1].value-nodes[i].value;
   if(delta==0) value+=tension*512*4*t*(1-t);
   else {
     double bent=tension>0 ? 1-std::pow(1-t,3) : t*t*t;
     value+=(nodes[i].value+delta*bent-value)*std::abs(tension);
   }
 }
 return value;
}
// Dense samples are for the drag preview and validation of older saved edits.
inline std::vector<Bend> handleCurve(const std::vector<Bend>& nodes,bool smooth) {
 if(nodes.size()<2) return nodes;
 auto slopes=handleSlopes(nodes);
 std::vector<Bend> out;
 for(size_t i=0;i+1<nodes.size();++i) {
   double h=nodes[i+1].fraction-nodes[i].fraction;
   if(h<=0) continue;
   int steps=std::max(2,int(std::ceil(h*512)));
   for(int j=0;j<steps;++j) {
     double t=double(j)/steps,value=handlePitch(nodes,slopes,i,smooth,t);
     out.push_back({nodes[i].fraction+h*t,std::clamp(int(std::lround(value)),0,16383)});
   }
 }
 out.push_back({nodes.back().fraction,nodes.back().value});return out;
}

// Use the previous sampled representation only to recognise older projects.
enum class CurveFormat { Native, LegacySampled };
inline std::vector<Bend> midiHandleCurve(const std::vector<Bend>& nodes,bool smooth,double start,double end,
                                        CurveFormat format=CurveFormat::Native) {
 auto timed=ticks(nodes,start,end);
 if(timed.empty())return {};
 // Preserve the exact spline tangents unless controls share a MIDI tick.
 const auto& controls=timed.size()==nodes.size() ? nodes : timed;
 auto slopes=handleSlopes(controls);
 std::vector<Bend> out;
 auto fraction=[&](double tick){return (tick-start)/(end-start);};
 for(size_t i=0;i+1<timed.size();++i) {
   auto a=timed[i],b=timed[i+1];
   double tension=smooth ? a.tension : 0,delta=b.value-a.value;
   double width=controls[i+1].fraction-controls[i].fraction;
   int shape=-1;
   if(smooth && a.shape==5)shape=5;
   else if(delta==0 && tension==0)shape=0;
   else if(!smooth)shape=1;
   else if(format==CurveFormat::Native && (a.shape==3 || a.shape==4))shape=a.shape;
   else if(delta!=0) {
     if(tension==1)shape=3;
     else if(tension==-1)shape=4;
     else if(tension==0 && slopes[i]==0 && slopes[i+1]==0)shape=2;
     else if(tension==0 && std::abs(width*slopes[i]-delta)<1e-8 && std::abs(width*slopes[i+1]-delta)<1e-8)shape=1;
   }
   if(shape<0 && format==CurveFormat::Native) {
     if(delta!=0) {
       // REAPER computes the tangents from the adjacent CCs. Use neutral
       // tension at an ordinary join and convert older custom tension.
       shape=5;
       tension=-tension;
     } else {
       // A native CC can't bow between equal pitches. Give the peak an
       // editable handle in both views instead of embedding hidden points.
       int peak=std::clamp(int(std::lround(a.value+tension*512)),0,16383);
       double mid=a.fraction+std::floor((b.fraction-a.fraction)/2);
       if(peak!=a.value && mid>a.fraction && out.size()+timed.size()-i<64) {
         out.push_back({fraction(a.fraction),a.value,0,2});
         out.push_back({fraction(mid),peak,0,2});
         continue;
       }
       shape=0;
     }
   }
   out.push_back({fraction(a.fraction),a.value,shape==5 ? float(tension) : 0,shape<0 ? 1 : shape});
   if(shape>=0)continue;
   auto pitch=[&](double tick) {
     double t=(tick-a.fraction)/(b.fraction-a.fraction);
     return std::clamp(handlePitch(controls,slopes,i,true,t),0.0,16383.0);
   };
   linearizeCubic(a.fraction,b.fraction,pitch,[&](double tick,double value) {
     out.push_back({fraction(tick),int(std::lround(value)),0,1});
   });
 }
 out.push_back({1,timed.back().value});
 return out;
}

// When both anchors already exist only the left CC owns the new shape.
// Do not regenerate other segments, including any synthetic edge handles.
inline std::vector<Bend> handleEdit(const std::vector<Bend>& nodes,bool smooth,const Note& note,
                                    const std::vector<PitchEvent>& data,int segment,int target,PitchRange& range,bool preserve=false,
                                    int movedPoint=-1) {
 auto at=[&](double t){return std::lower_bound(data.begin(),data.end(),t,
   [](const PitchEvent& e,double pos){return e.time<pos;});};
 // Vibrato can have many more CCs than visible handles. Replace only the
 // spans touching the moved point. The right neighbour owns the next span.
 if(preserve && target==note.channel && movedPoint>=0 && movedPoint<int(nodes.size()) &&
    at(note.end)-at(note.start)>int(nodes.size())) {
   int left=std::max(0,movedPoint-1),right=std::min(int(nodes.size())-1,movedPoint+1);
   auto tick=[&](int i){return bendTick(note.start+nodes[i].fraction*(note.end-note.start),note.start,note.end);};
   auto matches=[&](int i){
     auto it=at(tick(i));
     return it!=data.end() && it->time==tick(i) && it->value==nodes[i].value;
   };
   if((left==movedPoint || matches(left)) && (right==movedPoint || matches(right))) {
     std::vector<Bend> patch(nodes.begin()+left,nodes.begin()+right+1);
     patch.back().retained=right!=movedPoint;
     range={tick(left),tick(right)-(patch.back().retained ? 1 : 0)};
     return patch;
   }
 }
 if((smooth || preserve) && target==note.channel && segment>=0 && size_t(segment+1)<nodes.size() &&
    (nodes[segment].shape==5 || (preserve && nodes[segment].shape==1))) {
   auto pair=ticks({nodes[segment],nodes[segment+1]},note.start,note.end);
   if(pair.size()==2) {
     auto it=at(pair.front().fraction);
     // If older MIDI has extra samples elsewhere on this note, rebuild it
     // from its saved handles on the first edit, even for a tension drag.
     if(at(note.end)-at(note.start)<=int(nodes.size()) &&
        data.end()-it>=2 && it->time==pair[0].fraction && it->value==pair[0].value &&
        (it+1)->time==pair[1].fraction && (it+1)->value==pair[1].value) {
       range={it->time,it->time};
       Bend right=nodes[segment+1];
       right.retained=true;
       return {nodes[segment],right};
     }
   }
 }
 // Native point edits keep the other CC shapes, including custom tensions.
 // A bowed level span needs a new peak because CC endpoints are equal.
 if(preserve) {
   if(segment<0 || size_t(segment+1)>=nodes.size() || nodes[segment].shape!=0 || nodes[segment].tension==0)return nodes;
   auto result=nodes;
   auto pair=midiHandleCurve({nodes[segment],nodes[segment+1]},true,note.start,note.end);
   if(pair.size()==3 && nodes.size()<64) {
     result[segment]=pair.front();
     result.insert(result.begin()+segment+1,pair[1]);
   }
   return result;
 }
 return midiHandleCurve(nodes,smooth,note.start,note.end);
}

// A tension-only edit carries a retained right endpoint and leaves the
// other anchors alone. Full edits share their tick-aligned points with MIDI.
inline const std::vector<Bend>& committedHandles(const std::vector<Bend>& input,const std::vector<Bend>& bends) {
 return bends.size()<2 || bends.back().retained || bends.front().fraction>0 ? input : bends;
}

// Use the same tick positions and neighbouring CCs while dragging as after
// release. Only the display receives samples, never the MIDI stream.
inline std::vector<Bend> previewHandles(const std::vector<Bend>& nodes,bool smooth,
                                       const Note& note,const std::vector<PitchEvent>& data,int segment=-1,bool preserve=false,
                                       int movedPoint=-1) {
 if(!smooth && !preserve)return handleCurve(nodes,false);
 PitchRange range{note.start,note.end-1};
 auto curve=handleEdit(nodes,true,note,data,segment,note.channel,range,preserve,movedPoint);
 auto timed=ticks(curve,note.start,note.end);
 if(timed.empty())return {};
 auto at=[&](double time){return std::lower_bound(data.begin(),data.end(),time,
   [](const PitchEvent& e,double t){return e.time<t;});};
 auto first=at(timed.front().fraction),stop=at(timed.back().fraction+1);
 std::vector<PitchEvent> events;
 if(first!=data.begin())events.push_back(*(first-1));
 for(auto b:timed)events.push_back({-1,note.channel,b.value,b.shape,b.fraction,b.tension,note.muted});
 if(stop!=data.end())events.push_back(*stop);
 std::vector<Bend> out;
 for(size_t i=0;i+1<timed.size();++i) {
   double span=timed[i+1].fraction-timed[i].fraction;
   int steps=timed[i].shape>=2 ? std::max(2,int(std::ceil(512*span/(note.end-note.start)))) : 1;
   for(int j=0;j<steps;++j) {
     double time=timed[i].fraction+span*j/steps;
     out.push_back({(time-note.start)/(note.end-note.start),int(std::lround(channelValueAt(events,time)))});
   }
 }
 out.push_back({curve.back().fraction,timed.back().value});
 return out;
}
}
