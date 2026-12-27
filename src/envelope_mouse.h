#pragma once
#include "handles.h"
#include <string_view>
#include <charconv>

namespace mpe {
enum class Target { Lane, Point, Segment };
enum class Motion {
 None, Draw, Move, Horizontal, Vertical, Axis, Insert, Erase, ResetPoint,
 Lift, Curve, Straighten, Copy
};
// REAPER's cursor names are independent of the modifier that selected the
// gesture. Use distinct names even where the stock images are identical.
inline const char* cursorName(Motion motion) {
 switch(motion) {
  case Motion::Move:case Motion::Axis:return "env_pt_move";
  case Motion::Horizontal:return "env_pt_leftright";
  case Motion::Vertical:return "env_pt_updown";
  case Motion::Lift:return "env_seg";
  case Motion::Curve:return "env_pt_bez";
  case Motion::Insert:return "env_addpt";
  case Motion::Draw:return "env_pencil";
  case Motion::Erase:return "delete";
  case Motion::Copy:return "arrange_dd_copy";
  default:return "arrow";
 }
}
struct Hit {
 Target target=Target::Lane;
 int index=-1;
};
struct Binding {
 Motion motion=Motion::None;
 bool bypass=false,fine=false,paint=false;
};

inline const char* mouseContext(Target t,bool twice,bool automation) {
 if(t==Target::Lane)return twice ? "MM_CTX_MIDI_CCLANE_DBLCLK" : "MM_CTX_MIDI_CCLANE";
 if(t==Target::Point) {
   if(automation)return twice ? "MM_CTX_ENVPT_DBLCLK" : "MM_CTX_ENVPT";
   return twice ? "MM_CTX_MIDI_CCEVT_DBLCLK" : "MM_CTX_MIDI_CCEVT";
 }
 if(automation)return twice ? "MM_CTX_ENVSEG_DBLCLK" : "MM_CTX_ENVSEG";
 return twice ? "MM_CTX_MIDI_CCSEG_DBLCLK" : "MM_CTX_MIDI_CCSEG";
}

// GetMouseModifier returns context-local numbers. Only interpret mouse actions,
// never command IDs or named actions. IDs verified against REAPER 7.86.
inline int mouseId(std::string_view s) {
 if(s.empty())return -1;
 int id=-1;
 auto end=s.data()+s.size();
 auto parsed=std::from_chars(s.data(),end,id);
 if(parsed.ec!=std::errc{} || (parsed.ptr!=end && std::string_view(parsed.ptr,end-parsed.ptr)!=" m"))return -1;
 return id;
}
inline Binding binding(Target t,bool twice,bool automation,int id) {
 using M=Motion;
 if(id<=0)return {};
 if(twice) {
   if(t==Target::Point)return {id==1 ? M::ResetPoint : M::None};
   if(t==Target::Segment && id==1)return {M::Straighten};
   if(t==Target::Segment)--id;
   return {id==1 || id==2 ? M::Insert : M::None,id==2};
 }
 if(t==Target::Lane) {
   if(id==3)return {M::Erase};
   if(id==17 || id==18)return {M::Insert,id==18};
   if(id==1 || id==2 || id==6 || id==8)return {M::Draw,id==6 || id==8,false,id==1 || id==6};
   return {};
 }
 if(t==Target::Segment) {
   if(id==1 || id==(automation ? 7 : 6))return {M::Lift};
   if(id==2 || id==3)return {M::Insert,id==3};
   if(id==(automation ? 6 : 7))return {M::Curve};
   if(automation && id==5)return {M::Lift,false,true};
   if(!automation && (id==4 || id==5))return {M::Draw,id==5};
   return {};
 }
 if(id==1 || id==2)return {M::Move,id==2};
 if(id==(automation ? 4 : 3))return {M::Erase};
 if(id==(automation ? 14 : 26))return {M::ResetPoint};
 if(automation && id==5)return {M::Vertical,false,true};
 if(!automation && (id==18 || id==20 || id==21 || id==22))return {M::Draw,id==20 || id==22};
 switch(automation ? id-2 : id) {
  case 4:case 5:return {M::Axis,id==(automation ? 7 : 5)};
  case 6:case 7:return {M::Copy,id==(automation ? 9 : 7)};
  case 8:case 9:return {M::Horizontal,id==(automation ? 11 : 9)};
  case 10:return {M::Vertical};
  default:return {};
 }
}

template<class Read>
Binding resolveMouse(Hit h,bool twice,bool automation,int flags,bool smooth,Read read) {
 // Keep unmodified Freehand painting available even over a flat note.
 int id=read(mouseContext(h.target,twice,automation),flags);
 if(!smooth && !twice && !flags && h.target==Target::Segment && id==1)return {Motion::Draw};
 // Stock segment double-click is unassigned. Use the lane's Insert binding.
 if(twice && h.target==Target::Segment && id==0)
   return binding(Target::Lane,true,false,read(mouseContext(Target::Lane,true,false),flags));
 return binding(h.target,twice,automation,id);
}

inline double nearestGrid(double tick,double start,double end,double step,double swing) {
 if(!(step>0 && end>start) || !std::isfinite(step) || !std::isfinite(swing))return tick;
 double best=std::abs(tick-start)<std::abs(tick-end) ? start : end;
 double pair=std::floor((tick-start)/(2*step));
 double left=start+pair*2*step;
 for(double line:{left,left+step*(1+std::clamp(swing,-1.0,1.0)*0.5),left+2*step})
   if(line>=start && line<=end && std::abs(line-tick)<std::abs(best-tick))best=line;
 return best;
}
struct Geometry {
 Note note;
 double base,row;
 HandleSizes sizes{};
 int selectedPoint=-1;
 double y(int value)const{return base-(value-8192)/8192.0*48*row;}
 double time(double f)const{return note.start+f*(note.end-note.start);}
 template<class X>
 Hit hit(const std::vector<Bend>& nodes,const std::vector<PitchEvent>& events,Point p,double tick,X x)const {
   if(nodes.size()<2)return {};
   int h=nearestHandle(nodes,p.x,p.y,[&](double f){return x(time(f));},[&](int v){return y(v);},sizes,selectedPoint);
   if(h>=0)return {Target::Point,h};
   if(tick<=note.start || tick>=note.end || std::abs(p.y-y(int(std::lround(noteValueAt(events,note,tick)))))>7)return {};
   auto at=std::upper_bound(nodes.begin(),nodes.end(),tick,[&](double t,Bend b){return t<time(b.fraction);});
   return {Target::Segment,std::clamp(int(at-nodes.begin())-1,0,int(nodes.size())-2)};
 }
};
inline bool touches(Point a,Point b,Point p,double radius) {
 double dx=b.x-a.x,dy=b.y-a.y,len=dx*dx+dy*dy;
 double f=len ? std::clamp(((p.x-a.x)*dx+(p.y-a.y)*dy)/len,0.0,1.0) : 0;
 return std::hypot(a.x+f*dx-p.x,a.y+f*dy-p.y)<=radius;
}

// A mouse press freezes the assignment and the source points for the gesture.
// Preview uses the working copy. Only release can write MIDI.
struct EnvelopeDrag {
 Binding action;
 Point origin{},last{};
 std::vector<Bend> original;
 int index=-1,axis=0,copyIndex=-1;
 bool changed=false;
 // Handle selection is local to the overlay. Passive cursor hits never set it.
 int selectedPoint()const {
   switch(action.motion) {
     case Motion::Copy:return copyIndex>=0 ? copyIndex : index;
     case Motion::Move:case Motion::Axis:case Motion::Vertical:case Motion::Horizontal:
     case Motion::Insert:case Motion::ResetPoint:return index;
     default:return -1;
   }
 }
 Motion cursorMotion()const {
   if(action.motion==Motion::Axis && axis)return axis==1 ? Motion::Horizontal : Motion::Vertical;
   return action.motion;
 }
 bool keepShape()const {return action.motion!=Motion::None;}
 int movedPoint()const {
   return action.motion==Motion::Insert || action.motion==Motion::Copy ? -1 : selectedPoint();
 }
 // A new slope on a previously flat pair needs the tool's interpolation.
 // Preserve explicit native joins, including Linear after a tension reset.
 void joins(std::vector<Bend>& nodes,bool smooth)const {
   if(!changed || action.motion==Motion::Curve || action.motion==Motion::Straighten)return;
   for(size_t i=0;i+1<nodes.size();++i) {
     auto& a=nodes[i];const auto& b=nodes[i+1];
     if(a.shape || a.value==b.value)continue;
     auto it=std::lower_bound(original.begin(),original.end(),a.fraction,
       [](Bend old,double f){return old.fraction<f;});
     if(it!=original.end() && it+1!=original.end() && it->fraction==a.fraction &&
        (it+1)->fraction==b.fraction && it->value!=(it+1)->value)continue;
     a.shape=smooth ? 2 : 1;
   }
 }
 int segment()const {
   return action.motion==Motion::Curve || action.motion==Motion::Straighten ? index : -1;
 }
 template<class Snap>
 bool begin(Binding b,Hit h,Point p,double tick,const Geometry& g,std::vector<Bend>& nodes,bool pitchSnap,Snap snap) {
   *this={};
   if(nodes.size()<2 || b.motion==Motion::None || b.motion==Motion::Draw)return false;
   if(b.motion!=Motion::Insert && b.motion!=Motion::Erase &&
      (h.index<0 || h.index>=int(nodes.size()) || (h.target==Target::Segment && h.index+1>=int(nodes.size()))))return false;
   action=b;origin=last=p;original=nodes;index=h.index;
   if(b.motion==Motion::Insert) {
     if(tick<=g.note.start || tick>=g.note.end)return false;
     double dest=b.bypass ? tick : snap(tick);
     index=insertHandle(nodes,g.note,dest,pitchValue((g.base-p.y)/g.row,pitchSnap));
     if(index<0)return false;
     nodes[index].shape=nodes[index-1].shape;
     nodes[index].tension=nodes[index-1].tension;
     changed=true;
   } else if(b.motion==Motion::Erase) {
     if(index>0 && index+1<int(nodes.size())){nodes.erase(nodes.begin()+index);changed=true;}
   } else if(b.motion==Motion::ResetPoint) {
     changed=nodes[index].value!=8192;
     nodes[index].value=8192;
   } else if(b.motion==Motion::Straighten) {
     auto& a=nodes[index];changed=a.shape!=1 || a.tension!=0;
     a.shape=1;a.tension=0;
   }
   return true;
 }
 template<class X,class Tick,class Snap>
 void move(Point p,const Geometry& g,std::vector<Bend>& nodes,bool pitchSnap,X x,Tick tick,Snap snap) {
   using M=Motion;
   double dx=p.x-origin.x,dy=(origin.y-p.y)*(action.fine ? 0.1 : 1.0);
   if(action.motion==M::Erase) {
     for(int i=int(nodes.size())-2;i>0;--i) {
       Point a{x(g.time(nodes[i].fraction)),g.y(nodes[i].value)};
       if(touches(last,p,a,g.sizes.grabRadius(false))){nodes.erase(nodes.begin()+i);changed=true;}
     }
     last=p;return;
   }
   if(action.motion==M::ResetPoint || action.motion==M::Straighten)return;
   if(action.motion==M::Lift) {
     int a=original[index].value,b=original[index+1].value;
     double rows=dy/g.row;
     int delta=int(std::lround((pitchSnap ? std::round(rows) : rows)*8192/48));
     delta=std::clamp(delta,-std::min(a,b),16383-std::max(a,b));
     nodes=original;
     nodes[index].value=a+delta;nodes[index+1].value=b+delta;
     changed=delta!=0;return;
   }
   if(action.motion==M::Curve) {
     auto a=original[index],b=original[index+1];
     nodes[index]=a;
     if(dy!=0)reshapeSegment(nodes[index],b,initialTension(a,b),dy);
     changed=nodes[index].shape!=a.shape || nodes[index].tension!=a.tension;return;
   }
   if(action.motion==M::Insert) {
     nodes[index-1].shape=original[index-1].shape;
     nodes[index].shape=original[index-1].shape;
     moveHandle(nodes,g.note,index,action.bypass ? tick(p.x) : snap(tick(p.x)),pitchValue((g.base-p.y)/g.row,pitchSnap));
     return;
   }
   if(!axis)axis=std::abs(dx)>std::abs(dy) ? 1 : 2;
   bool vertical=action.motion==M::Vertical || (action.motion==M::Axis && axis==2);
   bool horizontal=action.motion==M::Horizontal || (action.motion==M::Axis && axis==1);
   auto a=original[index];
   double dest=g.time(a.fraction);
   if(!vertical && dx!=0) {
     dest=tick(x(dest)+dx);
     if(!action.bypass)dest=snap(dest);
   }
   int value=horizontal || dy==0 ? a.value : pitchValue((a.value-8192)*48.0/8192+dy/g.row,pitchSnap);
   if(action.motion==M::Copy) {
     nodes=original;
     int i=insertHandle(nodes,g.note,dest,value);
     copyIndex=i;changed=i>=0;
     if(changed){nodes[i].shape=a.shape;nodes[i].tension=a.tension;}
     return;
   }
   nodes=original;
   moveHandle(nodes,g.note,index,dest,value);
   changed=nodes[index].value!=a.value || std::abs(nodes[index].fraction-a.fraction)>1e-10;
 }
};
}
