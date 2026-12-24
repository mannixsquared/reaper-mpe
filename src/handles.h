#pragma once
#include "curve.h"
namespace mpe {
// Reduce MIDI samples to editable anchors, retaining extrema and endpoints.
inline std::vector<Bend> handles(const std::vector<Bend>& samples,double tolerance=20,bool smooth=false) {
 if(samples.size()<2) return samples;
 // Local edits can retain an arbitrarily dense imported curve. Bound the
 // simplifier input without dropping any events from the MIDI write.
 if(samples.size()>4097) {
   std::vector<Bend> reduced;reduced.reserve(4097);
   for(size_t i=0;i<=4096;++i)reduced.push_back(samples[i*(samples.size()-1)/4096]);
   return handles(reduced,tolerance,smooth);
 }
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
 std::vector<Bend> out;for(size_t i=0;i<samples.size();++i)if(keep[i])out.push_back({samples[i].fraction,samples[i].value});
 // A fixed edit budget prevents repeated smooth edits multiplying MIDI
 // samples/handles. The dense MIDI stream is separate from its control polygon.
 if(out.size()>64) {
   std::vector<Bend> bounded;
   for(size_t i=0;i<64;++i) bounded.push_back(out[i*(out.size()-1)/63]);
   return bounded;
 }
 return out;
}
inline void moveHandle(std::vector<Bend>& nodes,size_t index,double fraction,int value) {
 if(index>=nodes.size()) return;
 // Endpoints remain anchored to the note boundaries. Interior handles cannot
 // cross neighbours; pitch stays within the MIDI 14-bit range.
 if(index>0 && index+1<nodes.size()) {
   double lo=nodes[index-1].fraction,hi=nodes[index+1].fraction;
   double gap=std::min(0.0001,(hi-lo)/4);
   nodes[index].fraction=std::clamp(fraction,lo+gap,hi-gap);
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

// Compile each handle span independently. A CC shape belongs to the left
// event. The last event always holds its value until the next note.
inline std::vector<Bend> midiHandleCurve(const std::vector<Bend>& nodes,bool smooth,double start,double end) {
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
   if(delta==0 && tension==0)shape=0;
   else if(!smooth)shape=1;
   else if(delta!=0) {
     if(tension==1)shape=3;
     else if(tension==-1)shape=4;
     else if(tension==0 && slopes[i]==0 && slopes[i+1]==0)shape=2;
     else if(tension==0 && std::abs(width*slopes[i]-delta)<1e-8 && std::abs(width*slopes[i+1]-delta)<1e-8)shape=1;
   }
   out.push_back({fraction(a.fraction),a.value,0,shape<0 ? 1 : shape});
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
}
