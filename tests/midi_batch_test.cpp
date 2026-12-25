#include "midi_batch.h"
#include "handles.h"
#include "vibrato_state.h"
#include "note_pitch.h"
#include <cassert>
#include <iostream>
static std::vector<char> encode(std::vector<mpe::RawEvent> events) {
 std::vector<char> raw;int64_t time=0;
 for(auto e:events) {
   int32_t d=int32_t(e.time-time),n=int32_t(e.message.size());size_t p=raw.size();raw.resize(p+9+n);
   memcpy(raw.data()+p,&d,4);raw[p+4]=e.flags;memcpy(raw.data()+p+5,&n,4);memcpy(raw.data()+p+9,e.message.data(),n);time=e.time;
 }
 return raw;
}
static std::vector<mpe::RawEvent> decode(const std::vector<char>& raw) {
 std::vector<mpe::RawEvent> events;size_t p=0;int64_t time=0;
 while(p<raw.size()) {int32_t d,n;memcpy(&d,raw.data()+p,4);memcpy(&n,raw.data()+p+5,4);time+=d;events.push_back({time,(unsigned char)raw[p+4],std::string(raw.data()+p+9,n)});p+=9+n;}return events;
}
int main() {
 std::vector<mpe::RawEvent> originals{{0,1,{char(0x91),60,100}},{20,0x51,{char(0xe1),1,65}},{20,0,std::string("\xff\x0f" "CCBZ abcde",12)},{30,2,{char(0xb1),74,90}},{40,1,{char(0xe2),2,66}},{100,1,{char(0x81),60,0}},{100,0,""}};
 auto source=encode(originals);std::vector<char> result;
 assert(mpe::validRaw(source,1));
 assert(!mpe::validRaw(std::vector<char>(262144,0),1));
 assert(!mpe::validRaw(source,2));
 assert(mpe::replacePitch(source,1,0,100,false,{{0,8192},{1,8704}},result));
 auto events=decode(result);int bends=0;bool controller=false,otherPitch=false,off=false,terminator=false;
 for(auto e:events) {
   if(e.message.size()==3 && (unsigned char)e.message[0]==0xe1) {++bends;assert(e.flags==0);assert(e.time==0 || e.time==99);}
   if(e.message==originals[3].message) {controller=true;assert(e.flags==2 && e.time==30);}
   if(e.message==originals[4].message) {otherPitch=true;assert(e.flags==1 && e.time==40);}
   if(e.message==originals[5].message) {off=true;assert(e.time==100 && e.flags==1);}
   if(e.message.empty()) {terminator=true;assert(e.time==100);}
   assert(e.message.find("CCBZ")==std::string::npos);
 }
 assert(bends==2 && controller && otherPitch && off && terminator);
 assert((unsigned char)events[1].message[0]==0xe1); // Initial bend precedes note-on.
 // Repeated writes replace the old attachment. The new one must follow
 // its pitch point immediately, even at a tick shared with a note-on.
 auto roundTrip=source;
 for(double q:{-0.375,0.,0.137,1.}) {
   std::vector<mpe::Bend> pair{{0,8192,q,5},{1,8704}};
   assert(mpe::replacePitch(roundTrip,1,0,100,false,pair,result));
   assert(mpe::initializeNotePitch(result,roundTrip));
   auto raw=decode(roundTrip);int attachments=0,pitches=0;
   for(size_t i=0;i<raw.size();++i) {
     if(raw[i].message.size()==3 && (unsigned char)raw[i].message[0]==0xe1)++pitches;
     if(raw[i].message.find("CCBZ ")==std::string::npos)continue;
     ++attachments;
     assert(i && raw[i-1].time==0 && raw[i-1].flags==0x50 && (unsigned char)raw[i-1].message[0]==0xe1);
     assert(raw[i].time==0 && raw[i].flags==0 && raw[i].message.size()==12);
     assert(!memcmp(raw[i].message.data(),"\xff\x0f" "CCBZ \0",8));
     float stored;memcpy(&stored,raw[i].message.data()+8,4);assert(stored==float(q));
   }
   assert(pitches==2 && attachments==1);
   std::vector<mpe::PitchEvent> model;
   mpe::patchPitch(model,{0,1,60,0,100,true,false},1,pair,{0,99});
   assert(model.size()==2 && model.front().tension==float(q));
 }
 // A partial stroke preserves flags, attachments, and even muted pitch
 // events omitted from the audible curve used to construct the preview.
 auto originalWithMute=originals;
 originalWithMute.insert(originalWithMute.begin()+4,{35,2,{char(0xe1),0,71}});
 mpe::Note local{0,1,60,0,100,true,false};
 std::vector<mpe::PitchEvent> audible{{0,1,8321,5,20,0.25,false}};
 auto stroke=mpe::gesture({{80,76},{70,84},{60,92},{50,100}},0,100,100,false);
 auto range=mpe::editRange(local,1,stroke);
 auto joined=mpe::freehandEdit(local,audible,stroke,false);
 assert(range.first==50 && range.last==80);
 assert(mpe::replacePitch(encode(originalWithMute),1,0,100,false,joined,result,{},range));
 auto edited=decode(result);
 for(auto& old:originalWithMute)assert(std::count_if(edited.begin(),edited.end(),[&](auto e){
   return e.time==old.time && e.flags==old.flags && e.message==old.message;
 })==1);
 mpe::patchPitch(audible,local,1,joined,range);
 std::stable_sort(audible.begin(),audible.end(),[](auto a,auto b){return a.time<b.time;});
 assert(mpe::channelValueAt(audible,49)==8321 && mpe::channelValueAt(audible,81)==8321);
 assert(mpe::channelValueAt(audible,50)==8192 && mpe::channelValueAt(audible,80)==8533);
 assert(std::abs(mpe::channelValueAt(audible,65)-8362.5)<0.001);
 assert(std::count_if(audible.begin(),audible.end(),[&](auto e){return range.includes(e.time);})==2);
 // Splitting a native curve would otherwise restart its easing at the cut.
 for(int shape:{2,3,4}) {
   mpe::Note note{0,1,60,0,1920,true,false};
   std::vector<mpe::PitchEvent> before{{0,1,8192,shape,0,0,false},{1,1,9216,0,1919,0,false}};
   auto after=before;
   std::vector<mpe::Bend> paint{{0.25,8200,0,1},{0.75,8100}};
   auto patch=mpe::splicePitch(note,before,paint);
   mpe::patchPitch(after,note,1,patch,mpe::editRange(note,1,paint));
   std::stable_sort(after.begin(),after.end(),[](auto a,auto b){return a.time<b.time;});
   assert(after.front().shape==shape && after.size()<100);
   assert(mpe::channelValueAt(after,480)==8200 && mpe::channelValueAt(after,1440)==8100);
   for(int tick=0;tick<1920;++tick)if(tick<480 || tick>1440)
     assert(std::abs(mpe::channelValueAt(after,tick)-mpe::channelValueAt(before,tick))<=1.5);
 }
 // Re-editing must leave no note-off reset; channel 1 notes and
 // their flags remain byte-for-byte unchanged, even when overlapping.
 auto plain=mpe::RawEvent{50,1,{char(0x90),67,100}};
 source=encode({{0,0,{char(0x91),60,100}},plain,{100,0,{char(0x81),60,0}},{150,0,{char(0x80),67,0}}});
 for(int pass=0;pass<3;++pass) {
   assert(mpe::replacePitch(source,1,0,100,false,{{0,8704},{1,9000}},result));
   int resets=0,plainNotes=0;
   for(auto e:decode(result)) {
     if(e.time==100 && e.message==std::string({char(0xe1),0,64}))++resets;
     if(e.message==plain.message){++plainNotes;assert(e.time==plain.time && e.flags==plain.flags);}
   }
   assert(resets==0 && plainNotes==1);source=result;
 }
 // An adjacent note's initial bend takes precedence over the reset.
 source=encode({{100,0,{char(0xe1),1,70}}});
 assert(mpe::replacePitch(source,1,0,100,false,{{0,8704}},result));
 events=decode(result);assert(events.size()==3 && events.back().message==std::string({char(0xe1),1,70}));
 // A muted curve must not add a note-off reset.
 assert(mpe::replacePitch(encode({}),1,0,100,true,{{0,8704}},result));
 events=decode(result);assert(events.back().time==0 && events.back().flags==2);
 assert(!mpe::replacePitch({'x'},1,0,100,false,{{0,8192}},result));
 // Initialize later notes at note-on, and leave a curve's final pitch held
 // when its note is extended. Existing next-note curves must win.
 source=encode({{0,0,{char(0x91),60,100}},{100,0,{char(0x81),60,0}},{200,0,{char(0x91),64,100}},{300,0,{char(0x81),64,0}}});
 assert(mpe::replacePitch(source,1,0,100,false,{{0,8192},{1,9000}},result));
 source=result;assert(mpe::initializeNotePitch(source,result));
 auto initialized=decode(result);int startResets=0;
 for(auto e:initialized)if(e.message==std::string({char(0xe1),0,64}) && e.time==200)++startResets;
 assert(startResets==1);
 source=result;assert(mpe::initializeNotePitch(source,result) && result==source); // Idempotent.
 // Extend the first note; there is no reset at its former note-off.
 for(auto& e:initialized)if(e.message==std::string({char(0x81),60,0}))e.time=150;
 source=encode(initialized);assert(mpe::initializeNotePitch(source,result));
 for(auto e:decode(result))if(e.message.size()==3 && (unsigned char)e.message[0]==0xe1)assert(e.time!=100 && e.time!=150);
 // Move the second note while leaving its channel events behind, as native
 // note moves do. The tagged reset follows the new note start.
 initialized=decode(result);
 for(auto& e:initialized)if(e.message.size()==3 && ((unsigned char)e.message[0]&15)==1 && e.message[1]==64){if((unsigned char)e.message[0]==0x91)e.time=220;if((unsigned char)e.message[0]==0x81)e.time=320;}
 source=encode(initialized);assert(mpe::initializeNotePitch(source,result));
 bool movedReset=false;for(auto e:decode(result))if(e.message==std::string({char(0xe1),0,64})){assert(e.time!=200);if(e.time==220)movedReset=true;}assert(movedReset);
 // A newly drawn note after the curve also gets initialized.
 initialized=decode(result);initialized.push_back({400,0,{char(0x91),67,100}});initialized.push_back({500,0,{char(0x81),67,0}});
 source=encode(initialized);assert(mpe::initializeNotePitch(source,result));
 bool freshReset=false;for(auto e:decode(result))if(e.time==400 && e.message==std::string({char(0xe1),0,64}))freshReset=true;assert(freshReset);
 // Explicit pitch at onset is preserved; overlapping shared-channel notes
 // do not introduce resets under another sounding voice.
 source=encode({{0,0,mpe::pitchChannelMarker(1)},{0,0,{char(0xe1),1,70}},{0,0,{char(0x91),60,100}},{50,0,{char(0x91),64,100}},{100,0,{char(0x81),60,0}},{150,0,{char(0x81),64,0}}});
 assert(mpe::initializeNotePitch(source,result));
 int pitchCount=0;for(auto e:decode(result))if(e.message.size()==3 && (unsigned char)e.message[0]==0xe1){++pitchCount;assert(e.message==std::string({char(0xe1),1,70}));}assert(pitchCount==1);
 // Unmanaged MIDI remains byte-for-byte untouched.
 source=encode(originals);assert(mpe::initializeNotePitch(source,result) && result==source);
 // Saved vibrato survives a raw MIDI round trip and is invalidated by a
 // pitch edit. Truncated metadata cannot supply a partial baseline.
 mpe::Note note{0,1,60,0,100,true,false};mpe::VibratoState layer;
 layer.channel=1;layer.pitch=60;layer.begin=0;layer.end=100;
 layer.baseline={{0,8192},{1,8704}};layer.applied={{0,8192},{1,8800}};
 source=encode({{0,0,{char(0x91),60,100}},{100,0,{char(0x81),60,0}}});
 assert(mpe::replacePitch(source,1,0,100,false,layer.applied,result,layer.encode()));
 std::vector<mpe::PitchEvent> pitch;
 for(auto b:mpe::ticks(layer.applied,0,100))pitch.push_back({0,1,b.value,0,b.fraction,0,false});
 mpe::VibratoState restored;assert(mpe::readVibratoState(result,note,pitch,restored));
 assert(restored.value(0.5)==8448 && restored.depth==35);
 std::string legacy=std::string("\xff\x0f" "MPEV1 ",8)+"1 60 0 100 35 5.5 0.15 0.35 2 0 8192 1 8704 2 0 8192 1 8800";
 assert(restored.decode(legacy,note) && restored.matches(pitch,note));
 pitch.front().shape=1;assert(!restored.matches(pitch,note));pitch.front().shape=0;
 pitch.front().value++;assert(!mpe::readVibratoState(result,note,pitch,restored));
 assert(!restored.decode(layer.encode().substr(0,20),note));
 source=result;assert(mpe::replacePitch(source,1,0,100,false,{{0,8192},{1,8192}},result));
 for(auto e:decode(result))assert(!mpe::vibratoMetadata(e.message));
 // Bulk transformation remains bounded for a dense existing take.
 std::vector<mpe::RawEvent> dense;
 for(int i=0;i<50000;++i)dense.push_back({i,0,{char(0xe1),char(i&127),char((i>>7)&127)}});
 source=encode(dense);assert(mpe::replacePitch(source,1,0,50000,false,{{0,8192},{1,8704}},result));assert(decode(result).size()==3);
 std::cout<<"Bulk MIDI replacement: unrelated data/flags, note ordering, Bezier cleanup, malformed data and 50,000-event take passed.\n";
}
