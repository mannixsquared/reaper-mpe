#pragma once
#include "curve.h"
#include <cstdint>
#include <cstring>
#include <limits>
#include <string>
namespace mpe {
struct RawEvent { int64_t time; unsigned char flags; std::string message; bool added=false; };
// Validate the complete native binary stream before it can be a write/rollback
// source. In particular a full untouched zero buffer is not a MIDI backup.
inline bool validRaw(const std::vector<char>& source,int expectedNotes=-1) {
 if(source.empty())return false;
 size_t pos=0;int noteOns=0;
 while(pos<source.size()) {
   if(source.size()-pos<9)return false;
   int32_t length;std::memcpy(&length,source.data()+pos+5,4);pos+=9;
   if(length<0 || size_t(length)>source.size()-pos)return false;
   if(length>=3 && ((unsigned char)source[pos]&0xf0)==0x90 && (unsigned char)source[pos+2]>0)++noteOns;
   pos+=size_t(length);
 }
 return expectedNotes<0 || noteOns==expectedNotes;
}
// Use the same tick decisions for the raw write and the in-memory overlay.
inline void patchPitch(std::vector<PitchEvent>& events,const Note& note,int target,const std::vector<Bend>& bends,PitchRange range) {
 auto timed=ticks(bends,note.start,note.end);
 events.erase(std::remove_if(events.begin(),events.end(),[&](const PitchEvent& e){
   return e.channel==target && range.includes(e.time);
 }),events.end());
 for(auto b:timed)if(!b.retained)events.push_back({-1,target,b.value,b.shape,b.fraction,b.shape==5 ? float(b.tension) : 0,note.muted});
}
// One pass over the raw event stream replaces a curve. Preserve unrelated
// event bytes/flags and remove a Bezier attachment only with its deleted bend.
inline bool replacePitch(const std::vector<char>& source,int channel,double start,double end,bool muted,const std::vector<Bend>& bends,std::vector<char>& result,const std::string& metadata={},PitchRange range={0,-1}) {
 std::vector<RawEvent> events;size_t pos=0;int64_t time=0;bool removed=false,managed=false;
 if(range.last<range.first)range={start,end-1};
 auto timed=ticks(bends,start,end);
 const std::string channelMarker=std::string("\xff\x0f" "MPEC1 ",8)+std::to_string(channel);
 const std::string resetMarker=std::string("\xff\x0f" "MPER1 ",8)+std::to_string(channel);
 while(pos<source.size()) {
   if(source.size()-pos<9)return false;
   int32_t delta,length;std::memcpy(&delta,source.data()+pos,4);unsigned char flags=source[pos+4];std::memcpy(&length,source.data()+pos+5,4);pos+=9;
   if(length<0 || size_t(length)>source.size()-pos)return false;
   time+=delta;std::string message(source.data()+pos,size_t(length));pos+=size_t(length);
   if(message==channelMarker)managed=true;
   if(message==resetMarker && time>=start && time<end)continue;
   bool attachment=message.size()>=7 && (unsigned char)message[0]==0xff && (unsigned char)message[1]==0x0f && message.compare(2,5,"CCBZ ")==0;
   if(attachment && removed)continue;
   bool ownMetadata=message.size()>=8 && (unsigned char)message[0]==0xff && (unsigned char)message[1]==0x0f && (message.compare(2,6,"MPEV1 ")==0 || message.compare(2,6,"MPEV2 ")==0 || message.compare(2,6,"MPEH1 ")==0 || message.compare(2,6,"MPEH2 ")==0);
   // The metadata payload starts with the destination member channel.
   if(ownMetadata && time==int64_t(start)) {
     auto prefix=std::to_string(channel)+" ";
     if(message.compare(8,prefix.size(),prefix)==0)continue;
   }
   bool pitch=message.size()==3 && ((unsigned char)message[0]&0xf0)==0xe0 && ((unsigned char)message[0]&15)==channel;
   removed=pitch && range.includes(time);
   if(!removed)events.push_back({time,flags,std::move(message),false});
 }
 if(!managed)events.push_back({int64_t(start),0,channelMarker,true});
 if(!metadata.empty())events.push_back({int64_t(start),0,metadata,true});
 for(auto bend:timed) {
   if(bend.retained)continue;
   std::string msg{char(0xe0|channel),char(bend.value&127),char((bend.value>>7)&127)};
   events.push_back({int64_t(bend.fraction),static_cast<unsigned char>((muted ? 2 : 0) | (bend.shape<<4)),std::move(msg),true});
   if(bend.shape==5) {
     // REAPER associates CCBZ with the immediately preceding CC. Even a
     // zero-tension Bezier is distinct from a linear CC.
     if(!std::isfinite(bend.tension) || std::abs(bend.tension)>1)return false;
     float tension=float(bend.tension);
     std::string attachment("\xff\x0f" "CCBZ \0",8);
     attachment.append(reinterpret_cast<const char*>(&tension),sizeof(tension));
     events.push_back({int64_t(bend.fraction),0,std::move(attachment),true});
   }
 }
 std::stable_sort(events.begin(),events.end(),[](const RawEvent& a,const RawEvent& b){return a.time!=b.time ? a.time<b.time : a.added && !b.added;});
 result.clear();result.reserve(source.size()+bends.size()*12);int64_t previous=0;
 for(const auto& e:events) {
   int64_t gap=e.time-previous;
   if(gap<std::numeric_limits<int32_t>::min() || gap>std::numeric_limits<int32_t>::max())return false;
   int32_t delta=int32_t(gap),length=int32_t(e.message.size());
   size_t offset=result.size();result.resize(offset+9+e.message.size());
   std::memcpy(result.data()+offset,&delta,4);result[offset+4]=char(e.flags);std::memcpy(result.data()+offset+5,&length,4);
   std::memcpy(result.data()+offset+9,e.message.data(),e.message.size());previous=e.time;
 }
 return true;
}
}
