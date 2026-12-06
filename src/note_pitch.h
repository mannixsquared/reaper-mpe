#pragma once
#include "midi_batch.h"
#include <array>
#include <map>
#include <set>
#include <tuple>
namespace mpe {
struct PitchInitialization {
 int channel;double time;bool muted;
};
inline std::string pitchChannelMarker(int channel) {
 return std::string("\xff\x0f" "MPEC1 ",8)+std::to_string(channel);
}
inline std::string pitchStartMarker(int channel) {
 return std::string("\xff\x0f" "MPER1 ",8)+std::to_string(channel);
}
inline int markerChannel(const std::string& message,const char* prefix) {
 if(message.size()<9 || (unsigned char)message[0]!=0xff || (unsigned char)message[1]!=0x0f || message.compare(2,6,prefix)!=0)return -1;
 std::string value=message.substr(8);for(int ch=1;ch<16;++ch)if(value==std::to_string(ch))return ch;
 return -1;
}
// Reconcile only tagged note-start resets on channels edited by this plugin.
// Existing initial bends win. Never reset under an overlapping same-channel
// voice. Tagged resets can safely move/disappear when native notes are moved.
inline bool initializeNotePitch(const std::vector<char>& source,std::vector<char>& result,
 std::vector<PitchInitialization>* removed=nullptr,std::vector<PitchInitialization>* added=nullptr) {
 std::vector<RawEvent> events;size_t pos=0;int64_t time=0;std::array<bool,16> managed{};
 using Key=std::tuple<int64_t,int,bool>;std::set<Key> resets;
 while(pos<source.size()) {
  if(source.size()-pos<9)return false;int32_t delta,length;memcpy(&delta,source.data()+pos,4);memcpy(&length,source.data()+pos+5,4);unsigned char flags=source[pos+4];pos+=9;
  if(length<0 || size_t(length)>source.size()-pos)return false;
  time+=delta;std::string message(source.data()+pos,size_t(length));pos+=size_t(length);
  int ch=markerChannel(message,"MPEC1 ");if(ch>0)managed[ch]=true;
  ch=markerChannel(message,"MPER1 ");if(ch>0)resets.insert({time,ch,bool(flags&2)});
  events.push_back({time,flags,std::move(message)});
 }
 if(std::none_of(managed.begin(),managed.end(),[](bool value){return value;})){result=source;return true;}
 std::vector<RawEvent> kept;kept.reserve(events.size());std::set<Key> removedKeys;
 for(auto e:events) {
  if(markerChannel(e.message,"MPER1 ")>0)continue;
  if(e.message.size()==3 && ((unsigned char)e.message[0]&0xf0)==0xe0 && e.message[1]==0 && e.message[2]==64) {
   Key key{e.time,(unsigned char)e.message[0]&15,bool(e.flags&2)};
   if(resets.count(key) && !removedKeys.count(key)) {
    removedKeys.insert(key);if(removed)removed->push_back({std::get<1>(key),double(e.time),bool(e.flags&2)});continue;
   }
  }
  kept.push_back(std::move(e));
 }
 std::stable_sort(kept.begin(),kept.end(),[](auto& a,auto& b){return a.time<b.time;});
 std::set<Key> initial;for(const auto& e:kept)if(e.message.size()==3 && ((unsigned char)e.message[0]&0xf0)==0xe0)initial.insert({e.time,(unsigned char)e.message[0]&15,bool(e.flags&2)});
 // Track active voices independently of stream ordering at shared ticks.
 struct Voice {int ch,pitch;bool muted;int64_t start,end;};std::vector<Voice> voices;
 std::map<std::tuple<int,int,bool>,std::vector<size_t>> active;
 for(const auto& e:kept) {
  if(e.message.size()!=3)continue;int status=(unsigned char)e.message[0],ch=status&15,type=status&0xf0,pitch=(unsigned char)e.message[1];bool muted=e.flags&2;
  auto key=std::make_tuple(ch,pitch,muted);
  if(type==0x90 && e.message[2]!=0){active[key].push_back(voices.size());voices.push_back({ch,pitch,muted,e.time,std::numeric_limits<int64_t>::max()});}
  else if(type==0x80 || type==0x90){auto& list=active[key];if(!list.empty()){voices[list.front()].end=e.time;list.erase(list.begin());}}
 }
 std::array<std::array<int64_t,2>,16> lastEnd{};
 for(auto& channel:lastEnd)channel.fill(std::numeric_limits<int64_t>::min());
 for(const auto& v:voices) {
  bool overlap=lastEnd[v.ch][v.muted]>v.start;
  lastEnd[v.ch][v.muted]=std::max(lastEnd[v.ch][v.muted],v.end);
  Key key{v.start,v.ch,v.muted};
  if(!managed[v.ch] || overlap || initial.count(key) || v.end<=v.start)continue;
  initial.insert(key);
  unsigned char flags=v.muted ? 2 : 0;
  kept.push_back({v.start,flags,{char(0xe0|v.ch),0,64},true});
  kept.push_back({v.start,flags,pitchStartMarker(v.ch),true});
  if(added)added->push_back({v.ch,double(v.start),v.muted});
 }
 std::stable_sort(kept.begin(),kept.end(),[](auto& a,auto& b){return a.time!=b.time ? a.time<b.time : a.added && !b.added;});
 result.clear();int64_t previous=0;
 for(const auto& e:kept){int64_t gap=e.time-previous;if(gap<std::numeric_limits<int32_t>::min() || gap>std::numeric_limits<int32_t>::max())return false;int32_t delta=int32_t(gap),length=int32_t(e.message.size());size_t offset=result.size();result.resize(offset+9+length);memcpy(result.data()+offset,&delta,4);result[offset+4]=char(e.flags);memcpy(result.data()+offset+5,&length,4);memcpy(result.data()+offset+9,e.message.data(),length);previous=e.time;}
 return true;
}
inline void patchPitchInitializations(std::vector<PitchEvent>& events,const std::vector<PitchInitialization>& removed,const std::vector<PitchInitialization>& added) {
 for(auto reset:removed)events.erase(std::remove_if(events.begin(),events.end(),[&](auto e){return e.channel==reset.channel && e.time==reset.time && e.muted==reset.muted && e.value==8192;}),events.end());
 for(auto reset:added)if(std::none_of(events.begin(),events.end(),[&](auto e){return e.channel==reset.channel && e.time==reset.time && e.muted==reset.muted;}))events.push_back({-1,reset.channel,8192,0,reset.time,0,reset.muted});
}

}
