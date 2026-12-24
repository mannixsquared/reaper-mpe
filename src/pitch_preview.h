#pragma once
#include "curve.h"

namespace mpe {
// Build display geometry only when the take or viewport changes. Neutral
// notes need no path, and a long visible note has a fixed sampling budget.
template<class Channel, class X, class PPQ, class Y, class Vertex>
void buildPitchPreview(const std::vector<Note>& notes, Channel channel, X xFor,
                       PPQ ppqFor, Y yFor, double rowHeight, double width,
                       double bottom, Vertex vertex) {
 for(const auto& note:notes) {
   if(!isMemberChannel(note.channel))continue;
   const auto& bends=channel(note);
   if(bends.empty() || note.end<=note.start)continue;
   const double base=yFor(note.pitch);
   if(base<62 || base>bottom)continue;
   const double left=std::max(0.0,xFor(note.start)),right=std::min(width,xFor(note.end));
   if(right<=left)continue;
   const double start=ppqFor(left),end=ppqFor(right);
   const auto first=std::lower_bound(bends.begin(),bends.end(),start,[](auto bend,double ppq){return bend.time<ppq;});
   const auto last=std::upper_bound(first,bends.end(),std::min(end,std::max(note.start,note.end-1)),[](double ppq,auto bend){return ppq<bend.time;});
   if(noteValueAt(bends,note,start)==8192 && noteValueAt(bends,note,end)==8192 &&
      std::none_of(first,last,[](auto bend){return bend.value!=8192;}))continue;
   int samples=std::clamp(int(std::ceil((right-left)/2)),2,256);
   for(int i=0;i<=samples;++i) {
     const double x=left+(right-left)*i/samples;
     const double value=noteValueAt(bends,note,ppqFor(x));
     vertex(x,base-(value-8192)/8192.0*48*rowHeight,note.muted,i==0);
   }
 }
}
}
