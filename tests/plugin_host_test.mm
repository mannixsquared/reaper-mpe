// A small in-memory REAPER host loads the actual dylib and exercises its Cocoa
// overlay and MIDI commit path, without modifying a running REAPER project.
#import <Cocoa/Cocoa.h>
#import <objc/runtime.h>
#include "reaper_plugin.h"
#undef min
#undef max
#include "curve.h"
#include "midi_batch.h"
#include "vibrato_state.h"
#include <thread>
#include <dlfcn.h>
#include <cassert>
#include <cstring>
#include <string>
#include <iostream>
struct HostNote { bool selected,muted; double start,end; int channel,pitch,velocity; };
struct HostCC { bool selected,muted; double time; int type,channel,a,b,shape=0; float tension=0; };
static std::vector<HostNote> notes;
static std::vector<HostCC> ccs,snapshotCCs;
static std::vector<HostNote> snapshotNotes;
static int revision=1,undoBegin=0,undoEnd=0,restoreCount=0,messages=0;
static bool failInsert=false,sortDisabled=false,fullBufferOnce=false;
static int silentFullBufferReads=0;
static int disableCalls=0,sortCalls=0,chunkCalls=0,hashCalls=0,enumCalls=0,bulkCalls=0,singleEventCalls=0;
@interface TestPianoRoll : NSView
@end
static int nativeMoves=0;
@implementation TestPianoRoll
- (void)mouseMoved:(NSEvent*)event { ++nativeMoves; }
@end
static NSView* editor;
static MediaItem_Take* take=(MediaItem_Take*)2;
static ReaProject* project=(ReaProject*)3;
static bool (*hook)(KbdSectionInfo*,int,int,int,int,HWND);
static int (*toggle)(int);
static int registeredCommand=50000;
static constexpr int previewMain=50002,previewMidi=50003;
static std::string previewSetting,mouseSetting;
static bool snapGrid=false;
static int setting(HWND,const char* key){assert(!strcmp(key,"snap_enabled"));return snapGrid;}
static double grid(MediaItem_Take*,double* swing,double*){*swing=0;return 0.25;}
static double measureStart(MediaItem_Take*,double){return 0;}
static double measureEnd(MediaItem_Take*,double){return 1600;}
static double qnToTick(MediaItem_Take*,double qn){return qn*400;}
static double tickToQN(MediaItem_Take*,double t){return t/400;}
static int accentRGB=0x123456,lastConverted=-1;
static float pointScale=1,nonSelectedScale=1;
static bool hasScales=true;
static void* configVar(const char* name,int* size) {
 if(!hasScales)return nullptr;
 *size=sizeof(float);
 if(!strcmp(name,"env_pt_scale"))return &pointScale;
 assert(!strcmp(name,"env_pt_scale2"));return &nonSelectedScale;
}
static int themeColor(const char* name,int flags){
 assert(!flags);
 return !strcmp(name,"col_toolbar_text_on") ? accentRGB : -1;
}
static void rgb(int native,int* r,int* g,int* b){lastConverted=native;*r=(native>>16)&255;*g=(native>>8)&255;*b=native&255;}
static int remap=-1;
static std::string cursorRequested;
static HCURSOR themeCursor(void* module,const char* resource,const char* name) {
 assert(!module && !resource && name);
 cursorRequested=name;
 // The windowless test only compares identity and never sets a system cursor.
 return (HCURSOR)editor;
}
static void mouseAssignment(const char* context,int flags,char* out,int length) {
 std::string c=context;
 int id=1;
 if(c=="MM_CTX_MIDI_CCSEG")id=remap>=0 ? remap : (flags==4 ? 7 : flags==1 ? 2 : 1);
 if(c=="MM_CTX_ENVSEG")id=flags==4 ? 6 : 1;
 if(c=="MM_CTX_MIDI_CCSEG_DBLCLK")id=flags==4 ? 1 : 0;
 if(c=="MM_CTX_MIDI_CCEVT")id=flags==4 ? 3 : flags==1 ? 2 : 1;
 if(c=="MM_CTX_MIDI_CCLANE")id=flags==4 ? 3 : 2;
 snprintf(out,length,id ? "%d m" : "%d",id);
}
static const char* getExtState(const char* section,const char* key) {
 if(!strcmp(key,"EnvelopeMouse"))return mouseSetting.c_str();
 assert(!strcmp(section,"REAPER_MPE_Editor") && !strcmp(key,"ShowPitchPreview"));
 return previewSetting.c_str();
}
static void setExtState(const char* section,const char* key,const char* value,bool persist) {
 assert(persist);getExtState(section,key);if(!strcmp(key,"EnvelopeMouse"))mouseSetting=value;else previewSetting=value;
}
static void (*extensionTimer)();
static accelerator_register_t* accelerator;
static double viewLeft=0,viewZoom=1,viewRowHeight=12;
static int laneHeight=0;
static HWND getEditor() { return (HWND)editor; }
static MediaItem_Take* getTake(HWND) { return take; }
static int enumSel(MediaItem_Take*,int previous) { for(int i=previous+1;i<int(notes.size());++i) if(notes[i].selected) return i; return -1; }
static bool getNote(MediaItem_Take*,int i,bool* s,bool* m,double* a,double* b,int* c,int* p,int* v) { if(i<0 || i>=int(notes.size())) return false; auto n=notes[i]; *s=n.selected; *m=n.muted; *a=n.start; *b=n.end; *c=n.channel; *p=n.pitch; *v=n.velocity; return true; }
static bool count(MediaItem_Take*,int* n,int* c,int* t) {++enumCalls; *n=int(notes.size()); *c=int(ccs.size()); *t=0; return true; }
static bool getCC(MediaItem_Take*,int i,bool* s,bool* m,double* t,int* type,int* ch,int* a,int* b) { if(i<0 || i>=int(ccs.size())) return false; auto c=ccs[i]; *s=c.selected; *m=c.muted; *t=c.time; *type=c.type; *ch=c.channel; *a=c.a; *b=c.b; return true; }
static bool getHash(MediaItem_Take*,bool,char* out,int length) {++hashCalls; snprintf(out,length,"revision%d",revision); return true; }
static bool setNote(MediaItem_Take*,int i,const bool* s,const bool* m,const double* a,const double* b,const int* c,const int* p,const int* v,const bool*) { auto& n=notes.at(i); if(s)n.selected=*s;if(m)n.muted=*m;if(a)n.start=*a;if(b)n.end=*b;if(c)n.channel=*c;if(p)n.pitch=*p;if(v)n.velocity=*v;++revision;return true; }
static bool insertCC(MediaItem_Take*,bool s,bool m,double t,int type,int c,int a,int b) {++singleEventCalls; assert(sortDisabled); if(failInsert) return false; ccs.push_back({s,m,t,type,c,a,b}); ++revision; return true; }
static void disableSort(MediaItem_Take*) { assert(!sortDisabled);sortDisabled=true;++disableCalls; }
static void sort(MediaItem_Take*) { assert(sortDisabled);sortDisabled=false;++sortCalls; std::stable_sort(ccs.begin(),ccs.end(),[](auto a,auto b){return a.time<b.time;}); }
static void begin(ReaProject*) { ++undoBegin; }
static void end(ReaProject*,const char*,int flags) { assert(flags==UNDO_STATE_ITEMS);++undoEnd; }
static int showMessage(const char*,const char*,int) { ++messages; return 0; }
static bool validate(ReaProject*,void* p,const char*) { return p==take; }
static void update() {}
static int changes(ReaProject*) { return revision; }
static int playState(ReaProject*) { return 0; }
static ReaProject* enumProjects(int,char*,int) { return project; }
static MediaItem* getItem(MediaItem_Take*) { return (MediaItem*)4; }
static double takeInfo(MediaItem_Take*,const char*) { return 0; }
static bool chunk(MediaItem*,char* out,int n,bool) {++chunkCalls;snapshotCCs=ccs;snapshotNotes=notes;
 const char* text="<ITEM\nCFGEDITVIEW 0 1 60 12\nCFGEDIT 0 0 0 0 0 0 0 0 1 0 0 0 0 0 0 0 0 0 0\n>\n";
 std::string state=text;
 if(laneHeight)state.insert(6,"VELLANE 128 "+std::to_string(laneHeight)+" 0\n");
 state.replace(state.find("CFGEDITVIEW 0 1"),15,"CFGEDITVIEW "+std::to_string(viewLeft)+" "+std::to_string(viewZoom));
 state.replace(state.find("60 12"),5,"60 "+std::to_string(viewRowHeight));
 snprintf(out,n,"%s",state.c_str()); return true;
}
static bool restoreItem(MediaItem*,const char*,bool) {notes=snapshotNotes;ccs=snapshotCCs;++restoreCount;++revision;return true;}
static MediaItem_Take* activeTake(MediaItem*) {return take;}
static double convert(MediaItem_Take*,double value) { return value; }
static bool deleteCC(MediaItem_Take*,int index) {++singleEventCalls; assert(sortDisabled); ccs.erase(ccs.begin()+index);++revision;return true; }
static bool restoreExpected=false;
static std::vector<mpe::RawEvent> textEvents;
static bool getAll(MediaItem_Take*,char* out,int* size) {
 if(fullBufferOnce) {fullBufferOnce=false;++silentFullBufferReads;memset(out,0,*size);return true;}
 std::vector<mpe::RawEvent> records;
 for(auto n:notes) {
   unsigned char flags=(n.selected ? 1 : 0)|(n.muted ? 2 : 0);
   records.push_back({int64_t(n.start),flags,{char(0x90|n.channel),char(n.pitch),char(n.velocity)}});
   records.push_back({int64_t(n.end),flags,{char(0x80|n.channel),char(n.pitch),char(0)}});
 }
 for(auto c:ccs) {
   records.push_back({int64_t(c.time),static_cast<unsigned char>((c.selected ? 1 : 0)|(c.muted ? 2 : 0)|(c.shape<<4)),{char(c.type|c.channel),char(c.a),char(c.b)}});
   if(c.shape==5)records.push_back({int64_t(c.time),0,std::string("\xff\x0f" "CCBZ \0",8)+std::string((char*)&c.tension,4)});
 }
 records.insert(records.end(),textEvents.begin(),textEvents.end());
 std::stable_sort(records.begin(),records.end(),[](auto a,auto b){return a.time<b.time;});
 std::vector<char> raw;int64_t previous=0;
 for(auto e:records) {
   int32_t delta=int32_t(e.time-previous),length=int32_t(e.message.size());size_t offset=raw.size();raw.resize(offset+9+length);
   memcpy(raw.data()+offset,&delta,4);raw[offset+4]=char(e.flags);memcpy(raw.data()+offset+5,&length,4);memcpy(raw.data()+offset+9,e.message.data(),length);previous=e.time;
 }
 if(*size<int(raw.size())) {*size=int(raw.size());return false;}
 memcpy(out,raw.data(),raw.size());*size=int(raw.size());return true;
}
static bool setAll(MediaItem_Take*,const char* data,int bytes) {++bulkCalls;assert(mpe::validRaw(std::vector<char>(data,data+bytes),int(notes.size())));
 if(failInsert) {failInsert=false;restoreExpected=true;return false;}
 if(restoreExpected) {++restoreCount;restoreExpected=false;}
 std::vector<HostNote> nextNotes;std::vector<HostCC> nextCCs;std::vector<mpe::RawEvent> nextText;
 size_t pos=0;int64_t time=0;
 while(pos<size_t(bytes)) {
   if(size_t(bytes)-pos<9)return false;
   int32_t delta,length;memcpy(&delta,data+pos,4);unsigned char flags=data[pos+4];memcpy(&length,data+pos+5,4);pos+=9;
   if(length<0 || size_t(length)>size_t(bytes)-pos)return false;
   time+=delta;const auto* msg=(const unsigned char*)data+pos;pos+=length;
   if(length<3)continue;
   if(length==12 && !memcmp(msg,"\xff\x0f" "CCBZ \0",8)) {
     assert(!nextCCs.empty() && nextCCs.back().shape==5 && nextCCs.back().time==time);
     memcpy(&nextCCs.back().tension,msg+8,4);continue;
   }
   if(msg[0]==0xff){nextText.push_back({time,flags,std::string((const char*)msg,size_t(length))});continue;}
   int channel=msg[0]&15,type=msg[0]&0xf0;
   if(type==0x90 && msg[2])nextNotes.push_back({bool(flags&1),bool(flags&2),double(time),-1,channel,msg[1],msg[2]});
   else if(type==0x80 || type==0x90) {
     for(auto& n:nextNotes)if(n.end<0 && n.channel==channel && n.pitch==msg[1]) {n.end=double(time);break;}
   } else nextCCs.push_back({bool(flags&1),bool(flags&2),double(time),type,channel,msg[1],msg[2],flags>>4});
 }
 textEvents=std::move(nextText);notes=std::move(nextNotes);ccs=std::move(nextCCs);++revision;return true;
}
static bool shape(MediaItem_Take*,int i,int* s,double* t) { *s=ccs.at(i).shape;*t=ccs.at(i).tension;return true; }
static int undo(ReaProject*) { return 0; }
enum {freeAction=50004,smoothAction,noteAction,segmentAction,snapAction,flatAction};
static int refreshCount=0;
static std::string tip;
static void position(int* x,int* y){*x=45;*y=100;}
static void tooltip(const char* text,int,int,bool){tip=text;}
static void toolbar(int section,int id) {
 if(id>=freeAction && id<flatAction){assert(section==32060);++refreshCount;}
}
static HWND child(HWND,int id) { return id==1001 ? (HWND)editor : nullptr; }
static int registration(const char* name,void* value) {
 if(!strcmp(name,"timer"))extensionTimer=(void(*)())value;
 if(!strcmp(name,"-timer"))extensionTimer=nullptr;
 if(!strcmp(name,"accelerator"))accelerator=(accelerator_register_t*)value;
 if(!strcmp(name,"command_id"))return registeredCommand;
 if(!strcmp(name,"custom_action")) {
   auto action=static_cast<custom_action_register_t*>(value);
   if(!strcmp(action->idStr,"MPE_TOGGLE_PITCH_PREVIEW")){assert(action->uniqueSectionId==0);return previewMain;}
   if(!strcmp(action->idStr,"MPE_TOGGLE_PITCH_PREVIEW_MIDI")){assert(action->uniqueSectionId==32060);return previewMidi;}
   assert(action->uniqueSectionId==32060);
   if(!strcmp(action->idStr,"MPE_DRAW_PITCH_TOGGLE_MIDI"))return registeredCommand+1;
   if(!strcmp(action->idStr,"MPE_PITCH_FREEHAND"))return freeAction;
   if(!strcmp(action->idStr,"MPE_PITCH_SMOOTH"))return smoothAction;
   if(!strcmp(action->idStr,"MPE_PITCH_VIBRATO"))return noteAction;
   if(!strcmp(action->idStr,"MPE_PITCH_SEGMENT"))return segmentAction;
   if(!strcmp(action->idStr,"MPE_PITCH_SNAP"))return snapAction;
   if(!strcmp(action->idStr,"MPE_PITCH_FLAT"))return flatAction;
   assert(false);
 }
 if(!strcmp(name,"hookcommand2"))hook=(decltype(hook))value;
 if(!strcmp(name,"toggleaction"))toggle=(decltype(toggle))value;
 return 1;
}
static void* function(const char* name) {
#define API(n,f) if(!strcmp(name,n))return (void*)f
 API("GetMousePosition",position);API("TrackCtl_SetToolTip",tooltip);
 API("GetThemeColor",themeColor);API("ColorFromNative",rgb);
 API("get_config_var",configVar);
 API("LoadThemeCursor",themeCursor);API("GetMouseModifier",mouseAssignment);API("MIDIEditor_GetSetting_int",setting);API("MIDI_GetGrid",grid);
 API("MIDI_GetPPQPos_StartOfMeasure",measureStart);API("MIDI_GetPPQPos_EndOfMeasure",measureEnd);
 API("MIDI_GetProjQNFromPPQPos",tickToQN);API("MIDI_GetPPQPosFromProjQN",qnToTick);
 API("GetExtState",getExtState);API("SetExtState",setExtState);
 API("MIDIEditor_GetActive",getEditor); API("MIDIEditor_GetTake",getTake); API("MIDI_EnumSelNotes",enumSel);
 API("MIDI_GetNote",getNote);API("MIDI_CountEvts",count);API("MIDI_GetCC",getCC);API("MIDI_GetHash",getHash);
 API("MIDI_SetNote",setNote);API("MIDI_InsertCC",insertCC);API("MIDI_DisableSort",disableSort);API("MIDI_Sort",sort);API("Undo_BeginBlock2",begin);API("Undo_EndBlock2",end);
 API("ShowMessageBox",showMessage);API("ValidatePtr2",validate);API("UpdateArrange",update);API("GetProjectStateChangeCount",changes);API("EnumProjects",enumProjects);
 API("SetItemStateChunk",restoreItem);API("GetActiveTake",activeTake);API("GetItemStateChunk",chunk);API("GetMediaItemTake_Item",getItem);API("GetMediaItemTakeInfo_Value",takeInfo);API("MIDI_GetProjTimeFromPPQPos",convert);API("MIDI_GetPPQPosFromProjTime",convert);
 API("MIDI_DeleteCC",deleteCC);API("MIDI_GetAllEvts",getAll);API("MIDI_SetAllEvts",setAll);API("MIDI_GetCCShape",shape);API("Undo_DoUndo2",undo);API("Undo_DoRedo2",undo);API("RefreshToolbar2",toolbar);API("JS_Window_FindChildByID",child);
 if(!strcmp(name,"GetPlayStateEx"))return (void*)playState;
 std::cerr<<"Unexpected API: "<<name<<"\n"; return nullptr;
#undef API
}
@interface NSView (MPEHostTesting)
- (NSCursor*)pitchCursorAt:(NSPoint)p mask:(int)mask;
- (void)commitCurve:(const std::vector<mpe::Bend>&)curve;
- (bool)refresh;
- (bool)refreshLayout;
- (void)drawPitchPreview;
- (NSRect)noteArea;
- (NSRect)barRect;
- (double)xFor:(double)ppq;
- (double)yFor:(int)pitch;
- (std::vector<mpe::Bend>)handlesFor:(const mpe::Note&)note;
- (std::vector<mpe::Bend>)drawnCurve:(const mpe::Note&)note;
- (BOOL)handlePitchKey:(unsigned int)key modifiers:(NSEventModifierFlags)modifiers;
@end
static void selectNote(NSView* view,int selected) {
 for(int i=0;i<int(notes.size());++i)notes[i].selected=i==selected;
 ++revision; assert([view refresh]);
 Ivar hash=class_getInstanceVariable(view.class,"dragHash");
 getHash(take,false,(char*)view+ivar_getOffset(hash),128);
}
int main(int argc,char** argv) { @autoreleasepool {
 assert(argc==2);
 void* library=dlopen(argv[1],RTLD_NOW|RTLD_LOCAL); if(!library) { std::cerr<<dlerror()<<"\n"; return 1; }
 auto entry=(int(*)(void*,reaper_plugin_info_t*))dlsym(library,"ReaperPluginEntry");assert(entry);
 editor=[[TestPianoRoll alloc] initWithFrame:NSMakeRect(0,0,900,500)];
 notes={{true,false,100,300,0,60,100},{false,false,150,350,0,64,100}};
 // An unrelated controller must survive drawing and rollback unchanged.
 ccs={{false,false,175,0xB0,0,74,75}};
 reaper_plugin_info_t rec{};rec.caller_version=REAPER_PLUGIN_VERSION;rec.Register=registration;rec.GetFunc=function;
 assert(entry(nullptr,&rec)==1 && hook && toggle);
 assert(toggle(registeredCommand)==0);
 auto invoke=[](int id){assert(hook(nullptr,id,0,0,0,nullptr));};
 assert(toggle(freeAction)==0 && toggle(smoothAction)==0 && toggle(flatAction)==-1);
 invoke(flatAction);assert(!bulkCalls && !undoBegin && !toggle(registeredCommand));
 assert(toggle(previewMain)==1 && toggle(previewMidi)==1 && toggle(9999)==-1);
 assert(hook(nullptr,registeredCommand,0,0,0,nullptr));
 assert(editor.subviews.count==1 && toggle(registeredCommand)==1);
 NSView* view=editor.subviews[0];
 assert(toggle(smoothAction)==1 && toggle(freeAction)==0);
 invoke(freeAction);assert(toggle(freeAction)==1 && !toggle(smoothAction));
 invoke(snapAction);assert(toggle(snapAction)==1 && toggle(freeAction)==1);
 invoke(noteAction);assert(toggle(noteAction)==1 && !toggle(freeAction) && !toggle(segmentAction));
 invoke(segmentAction);assert(toggle(segmentAction)==1 && !toggle(noteAction) && toggle(snapAction));
 invoke(snapAction);invoke(smoothAction);
 assert(!toggle(snapAction) && toggle(smoothAction)==1 && !toggle(segmentAction) && !bulkCalls && !undoBegin);
 auto hitAt=[&](NSPoint p){return [view hitTest:[view convertPoint:p toView:editor]];};
 auto outsideGrid=[&](NSPoint p) {
   assert(!hitAt(p) && ![view pitchCursorAt:p mask:0]);
 };
 assert(NSEqualRects([view barRect],NSMakeRect(6,2,584,27)));
 assert(hitAt(NSMakePoint(230,12))==view && hitAt(NSMakePoint(589,28))==view);
 outsideGrid(NSMakePoint(5,12));outsideGrid(NSMakePoint(590,12));outsideGrid(NSMakePoint(60,1));
 outsideGrid(NSMakePoint(230,29));outsideGrid(NSMakePoint(300,61));outsideGrid(NSMakePoint(-20,140));
 outsideGrid(NSMakePoint(895,140));outsideGrid(NSMakePoint(40,490));
 assert(hitAt(NSMakePoint(40,62))==view && hitAt(NSMakePoint(300,450))==view);
 laneHeight=100;
 assert([view refreshLayout]);
 outsideGrid(NSMakePoint(300,390));assert(hitAt(NSMakePoint(300,383))==view);
 auto area=[view noteArea];
 auto tracks=[&](NSRect expected) {
   for(NSTrackingArea* t in view.trackingAreas) {
     assert(!(t.options&NSTrackingInVisibleRect));
     if(NSEqualRects(t.rect,expected))return true;
   }
   return false;
 };
 assert(view.trackingAreas.count==2 && tracks(area) && tracks([view barRect]));
 laneHeight=0;assert([view refreshLayout]);
 assert(tracks([view noteArea]) && tracks([view barRect]));
 for(int width:{480,280,900}) {
   [view setFrameSize:NSMakeSize(width,500)];
   assert([view refreshLayout] && tracks([view barRect]));
   NSRect bar=[view barRect];
   assert(NSMaxX(bar)<=width-16 && hitAt(NSMakePoint(NSMaxX(bar)-1,12))==view);
   outsideGrid(NSMakePoint(NSMaxX(bar),12));
 }
 assert(accelerator && accelerator->translateAccel && accelerator->isLocal);
 MSG key{}; key.hwnd=(HWND)editor; key.message=WM_KEYDOWN; key.wParam='S';
 assert(accelerator->translateAccel(&key,accelerator)==1);
 Ivar smooth=class_getInstanceVariable(view.class,"smooth");
 assert(*(bool*)((char*)view+ivar_getOffset(smooth)));
 // Repeat and release never reach REAPER's native Slice shortcut.
 key.lParam=LPARAM(1)<<30;assert(accelerator->translateAccel(&key,accelerator)==1);key.lParam=0;
 key.message=WM_KEYUP; assert(accelerator->translateAccel(&key,accelerator)==1);
 refreshCount=0;
 key.message=WM_KEYDOWN; key.wParam='F';assert(accelerator->translateAccel(&key,accelerator)==1);
 assert(refreshCount && toggle(freeAction)==1 && !toggle(smoothAction));
 assert(!*(bool*)((char*)view+ivar_getOffset(smooth)));
 // Missing key-up must not stop a later fresh press from switching tools.
 key.wParam='S';assert(accelerator->translateAccel(&key,accelerator)==1);
 assert(*(bool*)((char*)view+ivar_getOffset(smooth)));
 key.wParam='F';assert(accelerator->translateAccel(&key,accelerator)==1);
 assert(!*(bool*)((char*)view+ivar_getOffset(smooth)));
 key.message=WM_KEYUP;assert(accelerator->translateAccel(&key,accelerator)==1);
 key.message=WM_KEYDOWN;key.wParam='A';assert(accelerator->translateAccel(&key,accelerator)==0);
 assert(![view handlePitchKey:'S' modifiers:NSEventModifierFlagCommand]);
 assert(![view handlePitchKey:'S' modifiers:NSEventModifierFlagOption]);
 // Layout updates immediately even when MIDI hash/revision has not changed.
 assert([view xFor:100]==100); viewLeft=25; assert([view refreshLayout]); assert([view xFor:100]==75);
 viewLeft=0;assert([view refreshLayout]);
 // Exercise the actual plugin's gesture mapping at a zoomed row height.
 viewRowHeight=32;assert([view refreshLayout]);
 Ivar pointsIvar=class_getInstanceVariable(view.class,"points");
 auto* drawn=(std::vector<mpe::Point>*)((char*)view+ivar_getOffset(pointsIvar));
 *drawn={{100,[view yFor:60]},{300,[view yFor:63]}};
 auto joined=[view drawnCurve:mpe::Note{0,0,60,100,300,true,false}];
 assert(joined.back().value==8704); // +3 semitones at +/-48
 drawn->clear();viewRowHeight=12;assert([view refreshLayout]);

 Ivar timerIvar=class_getInstanceVariable(view.class,"viewTimer");
 NSTimer* timer=object_getIvar(view,timerIvar);assert(timer && timer.timeInterval<0.017);

 // Exercise native event handling: click the second note, then the first.
 // Convert overlay-local points into the window coordinate system used by events.
 for(auto local:{NSMakePoint(200,104),NSMakePoint(120,152)}) {
   NSPoint location=[view convertPoint:local toView:nil];
   NSEvent* down=[NSEvent mouseEventWithType:NSEventTypeLeftMouseDown location:location modifierFlags:0 timestamp:0 windowNumber:0 context:nil eventNumber:0 clickCount:1 pressure:1];
   [view mouseDown:down];
   NSEvent* up=[NSEvent mouseEventWithType:NSEventTypeLeftMouseUp location:location modifierFlags:0 timestamp:0 windowNumber:0 context:nil eventNumber:0 clickCount:1 pressure:0];
   [view mouseUp:up];
 }
 assert(notes[0].selected && !notes[1].selected);
 selectNote(view,0); [view commitCurve:std::vector<mpe::Bend>{{0,8192},{0.5,8600},{1,9000}}];
 assert(editor.subviews.count==1 && notes[0].channel==1 && ccs.size()==4);
 assert(ccs[0].time==100 && ccs.back().time==299);
 selectNote(view,0); [view commitCurve:std::vector<mpe::Bend>{{0,8192},{1,8192}}];
 assert(notes[0].channel==1 && ccs.size()==3); // replaces, never stacks
 selectNote(view,1); [view commitCurve:std::vector<mpe::Bend>{{0,8192},{1,7800}}];
 assert(notes[1].channel==2 && ccs.size()==5); // isolate overlapping notes
 bool preserved=false;for(auto c:ccs)if(c.type==0xB0&&c.a==74&&c.b==75)preserved=true;assert(preserved);
 int oldCount=int(ccs.size());selectNote(view,0);failInsert=true;
 [view commitCurve:std::vector<mpe::Bend>{{0,0},{1,16383}}]; failInsert=false;
 assert(restoreCount==1 && int(ccs.size())==oldCount && notes[0].channel==1);
 assert(undoBegin==4 && undoEnd==4 && messages==1);
 // A MIDI change between press and release invalidates the gesture.
 selectNote(view,0);++revision;[view commitCurve:std::vector<mpe::Bend>{{0,0},{1,16383}}];
 assert(undoBegin==4 && messages==2);
 // Drag the selected flat curve's middle handle: preserve both endpoints,
 // move timing and pitch, commit normal MIDI, and retain the overlay.
 selectNote(view,0);
 auto sendMouse=[&](NSEventType type,NSPoint local,int clicks=1,NSEventModifierFlags modifiers=0) {
   NSPoint location=[view convertPoint:local toView:nil];
   NSEvent* event=[NSEvent mouseEventWithType:type location:location modifierFlags:modifiers timestamp:0 windowNumber:0 context:nil eventNumber:0 clickCount:clicks pressure:1];
   if(type==NSEventTypeLeftMouseDown)[view mouseDown:event];
   else if(type==NSEventTypeLeftMouseDragged)[view mouseDragged:event];
   else [view mouseUp:event];
 };
 int beforeChunks=chunkCalls,beforeHashes=hashCalls,beforeEnums=enumCalls,beforeBulk=bulkCalls;
 sendMouse(NSEventTypeLeftMouseDown,NSMakePoint([view xFor:200],[view yFor:60]),2);
 assert(chunkCalls==beforeChunks && hashCalls==beforeHashes && enumCalls==beforeEnums);
 fullBufferOnce=true;
 sendMouse(NSEventTypeLeftMouseDragged,NSMakePoint([view xFor:240],[view yFor:63]));
 sendMouse(NSEventTypeLeftMouseUp,NSMakePoint([view xFor:240],[view yFor:63]));
 assert(undoBegin==5 && undoEnd==5 && editor.subviews.count==1);
 assert(chunkCalls==beforeChunks && enumCalls==beforeEnums+1 && bulkCalls==beforeBulk+1 && singleEventCalls==0 && silentFullBufferReads==1);
 bool moved=false,startFlat=false,endFlat=false;
 int rampPoints=0;
 for(auto c:ccs)if(c.type==0xE0 && c.channel==1) {
   ++rampPoints;
   assert(c.shape==(c.time==299 ? 0 : 1));
   int value=c.a+(c.b<<7);
   if(c.time==240 && value==8704)moved=true;
   if(c.time==100 && value==8192)startFlat=true;
   if(c.time==299 && value==8192)endFlat=true;
 }

 assert(moved && startFlat && endFlat && rampPoints==3);
 // A fresh freehand stroke tracks backwards and then vertical movement past
 // the note's right edge, without entering handle dragging.
 selectNote(view,0);
 sendMouse(NSEventTypeLeftMouseDown,NSMakePoint([view xFor:120],[view yFor:60]));
 sendMouse(NSEventTypeLeftMouseDragged,NSMakePoint([view xFor:250],[view yFor:62]));
 sendMouse(NSEventTypeLeftMouseDragged,NSMakePoint([view xFor:180],[view yFor:61]));
 sendMouse(NSEventTypeLeftMouseDragged,NSMakePoint([view xFor:340],[view yFor:62]));
 sendMouse(NSEventTypeLeftMouseDragged,NSMakePoint([view xFor:350],[view yFor:63]));
 sendMouse(NSEventTypeLeftMouseUp,NSMakePoint([view xFor:350],[view yFor:63]));
 bool edgeTracks=false;for(auto c:ccs)if(c.type==0xE0 && c.channel==1 && c.time==299 && c.a+(c.b<<7)==8704)edgeTracks=true;
 assert(edgeTracks && undoBegin==6);
 assert(disableCalls==6 && sortCalls==6 && !sortDisabled);
 // Adding without dragging commits on mouse-up; Alt-click deletion is an
 // immediate undoable curve edit. Boundary anchors cannot be removed.
 mpe::Note editable{0,1,60,100,300,true,false};
 auto beforeAdd=[view handlesFor:editable];int undoBeforeAdd=undoBegin;
 NSPoint addPoint=NSMakePoint([view xFor:210],[view yFor:58]);
 sendMouse(NSEventTypeLeftMouseDown,addPoint,2);
 sendMouse(NSEventTypeLeftMouseUp,addPoint,2);
 auto afterAdd=[view handlesFor:editable];
 assert(afterAdd.size()==beforeAdd.size()+1 && undoBegin==undoBeforeAdd+1);
 sendMouse(NSEventTypeLeftMouseDown,addPoint,1,NSEventModifierFlagOption);
 sendMouse(NSEventTypeLeftMouseUp,addPoint,1,NSEventModifierFlagOption);
 assert([view handlesFor:editable].size()==beforeAdd.size() && undoBegin==undoBeforeAdd+2);
 auto remaining=[view handlesFor:editable];
 NSPoint endpoint=NSMakePoint([view xFor:100],[view yFor:60]-(remaining.front().value-8192)/8192.0*48*12);
 sendMouse(NSEventTypeLeftMouseDown,endpoint,1,NSEventModifierFlagOption);
 sendMouse(NSEventTypeLeftMouseUp,endpoint,1,NSEventModifierFlagOption);
 assert(undoBegin==undoBeforeAdd+2 && [view handlesFor:editable].size()==remaining.size());


 // Smooth mode grabs the existing spline between handles. A click alone
 // changes neither MIDI nor cached controls; dragging preserves both endpoints.
 assert([view handlePitchKey:'S' modifiers:0]);
 selectNote(view,0);
 [view commitCurve:std::vector<mpe::Bend>{{0,8192},{0.5,8448},{1,8704}}];
 auto splineNodes=[view handlesFor:editable];
 assert(splineNodes.size()==2);
 double grabTime=150,grabValue=8192;
 for(auto c:ccs)if(c.channel==1 && c.type==0xe0 && c.time<=grabTime)grabValue=c.a+(c.b<<7);
 NSPoint grab=NSMakePoint([view xFor:grabTime],[view yFor:60]-(grabValue-8192)/8192.0*48*12);
 int beforeGrab=undoBegin,bulkBeforeGrab=bulkCalls;
 sendMouse(NSEventTypeLeftMouseDown,grab);
 sendMouse(NSEventTypeLeftMouseUp,grab);
 assert(undoBegin==beforeGrab && bulkCalls==bulkBeforeGrab && [view handlesFor:editable].size()==2);
 NSPoint bent=NSMakePoint(grab.x,grab.y-12);
 sendMouse(NSEventTypeLeftMouseDown,grab,1,NSEventModifierFlagOption);
 sendMouse(NSEventTypeLeftMouseDragged,bent);
 sendMouse(NSEventTypeLeftMouseUp,bent);
 auto bentNodes=[view handlesFor:editable];
 assert(undoBegin==beforeGrab+1 && bentNodes.size()==2);
 assert(bentNodes.front().value==8192 && bentNodes.back().value==8704);
 assert(bentNodes.front().shape==5 && bentNodes.front().tension<0 && bentNodes.front().tension>-1);
 auto countBends=[](){return std::count_if(ccs.begin(),ccs.end(),[](auto c){return c.type==0xe0 && c.channel==1;});};
 assert(countBends()==2);
 // A model reload restores the exact anchors and tension from saved metadata.
 selectNote(view,0);auto restoredShape=[view handlesFor:editable];
 assert(restoredShape.size()==2 && restoredShape.front().tension==bentNodes.front().tension);
 // Simulate a native Alt-drag changing only tension. Stale metadata must
 // yield to the two real MIDI points. Resume dragging from the native value.
 for(auto& c:ccs)if(c.channel==1 && c.type==0xe0 && c.time==100) {
   assert(c.shape==5 && c.tension==bentNodes.front().tension);
   c.tension=-0.5f;
 }
 selectNote(view,0);auto nativeNodes=[view handlesFor:editable];
 assert(nativeNodes.size()==2 && nativeNodes.front().tension==-0.5);
 grabValue=8192+512*mpe::shaped((grabTime-100)/199,5,-0.5);
 grab.y=[view yFor:60]-(grabValue-8192)/8192.0*48*12;
 NSPoint down=NSMakePoint(grab.x,grab.y+60);
 sendMouse(NSEventTypeLeftMouseDown,grab,1,NSEventModifierFlagOption);sendMouse(NSEventTypeLeftMouseDragged,down);sendMouse(NSEventTypeLeftMouseUp,down);
 auto downNodes=[view handlesFor:editable];assert(downNodes.size()==2 && downNodes.front().tension==0.25);
 assert(countBends()==2);
 assert(downNodes.front().value==8192 && downNodes.back().value==8704);

 // Exercise the host modifier lookup on every press, including remaps.
 auto sendDrag=[&](NSPoint from,NSPoint to,NSEventModifierFlags mask=0,int clicks=1) {
   sendMouse(NSEventTypeLeftMouseDown,from,clicks,mask);
   if(!NSEqualPoints(from,to))sendMouse(NSEventTypeLeftMouseDragged,to,clicks,mask);
   sendMouse(NSEventTypeLeftMouseUp,to,clicks,mask);
 };
 double base=[view yFor:60];
 NSPoint lift=NSMakePoint(200,base-36*mpe::shaped(100.0/199,5,0.25));
 auto cursorAt=[&](NSPoint p,int mask,const char* name) {
   cursorRequested.clear();
   assert([view pitchCursorAt:p mask:mask]==(NSCursor*)editor && cursorRequested==name);
 };
 auto selection=[&]{return *(int*)((char*)view+ivar_getOffset(class_getInstanceVariable(view.class,"selectedPoint")));};
 int beforeSelect=bulkCalls,beforeSelectUndo=undoBegin;
 // AppKit still sends mouseMoved to the first responder after leaving the grid.
 auto hover=[&](int x,int y) {
   NSPoint location=[view convertPoint:NSMakePoint(x,y) toView:nil];
   [view mouseMoved:[NSEvent mouseEventWithType:NSEventTypeMouseMoved location:location modifierFlags:0 timestamp:0 windowNumber:0 context:nil eventNumber:0 clickCount:0 pressure:0]];
 };
 hover(200,465);assert(cursorRequested=="env_pencil" && !nativeMoves);
 hover(200,45);hover(610,12);hover(200,45);assert(nativeMoves==3);
 auto clickBar=[&](int x) {sendDrag(NSMakePoint(x,12),NSMakePoint(x,12));};
 clickBar(15);
 hover(200,12);assert(nativeMoves==4);
 assert([view barRect].size.width==24 && tracks([view barRect]));
 assert(hitAt(NSMakePoint(29,12))==view);
 outsideGrid(NSMakePoint(30,12));outsideGrid(NSMakePoint(230,12));
 clickBar(15);assert(tracks([view barRect]) && hitAt(NSMakePoint(230,12))==view);
 clickBar(60);assert(toggle(freeAction));
 sendDrag(NSMakePoint(150,12),NSMakePoint(150,42));assert(toggle(freeAction));
 clickBar(150);assert(toggle(smoothAction));
 clickBar(310);assert(toggle(noteAction));
 clickBar(400);assert(toggle(segmentAction));
 clickBar(480);assert(toggle(snapAction));
 clickBar(480);clickBar(150);assert(toggle(smoothAction) && !toggle(snapAction));
 cursorAt(NSMakePoint(15,465),0,"env_pencil");
 cursorAt(NSMakePoint(200,465),0,"env_pencil");
 assert(bulkCalls==beforeSelect && undoBegin==beforeSelectUndo);
 sendDrag(NSMakePoint(450,200),NSMakePoint(450,200));
 assert(selection()==-1);
 cursorAt(NSMakePoint(100,base),0,"env_pt_move");assert(selection()==-1);
 auto checkHandle=[&](bool selected,int diameter) {
   NSBitmapImageRep* pixels=[[NSBitmapImageRep alloc] initWithBitmapDataPlanes:nullptr
     pixelsWide:900 pixelsHigh:500 bitsPerSample:8 samplesPerPixel:4 hasAlpha:YES isPlanar:NO
     colorSpaceName:NSDeviceRGBColorSpace bytesPerRow:0 bitsPerPixel:0];
   [NSGraphicsContext saveGraphicsState];
   [NSGraphicsContext setCurrentContext:[NSGraphicsContext graphicsContextWithBitmapImageRep:pixels]];
   [view drawRect:[view noteArea]];
   [NSGraphicsContext restoreGraphicsState];
   NSUInteger centre[4]{},inside[4]{},edge[4]{},outside[4]{};
   [pixels getPixel:centre atX:100 y:499-int(base)];
   [pixels getPixel:inside atX:101-diameter/2 y:499-int(base)];
   [pixels getPixel:edge atX:100-diameter/2 y:499-int(base)];
   [pixels getPixel:outside atX:99-diameter/2 y:499-int(base)];
   assert(centre[3]==255 && centre[0]==centre[1] && centre[1]==centre[2]);
   assert(centre[0]==(selected ? 0 : 255));
   assert(selected ? inside[0]==0 : inside[0]>200);
   assert(edge[3]>160 && edge[0]<25 && edge[1]<25 && edge[2]<25);
   assert(!outside[3]);
   [pixels release];
 };
 checkHandle(false,8);
 pointScale=1.5f;assert([view refresh]);checkHandle(false,11);
 pointScale=2;nonSelectedScale=0.5f;assert([view refresh]);checkHandle(false,8);
 sendDrag(NSMakePoint(100,base),NSMakePoint(100,base));
 checkHandle(true,14);
 pointScale=4;nonSelectedScale=0.25f;assert([view refresh]);checkHandle(true,26);
 cursorAt(NSMakePoint(91,base),0,"env_pt_move");
 sendDrag(NSMakePoint(91,base),NSMakePoint(91,base));
 assert(selection()==0);
 hasScales=false;assert([view refresh]);checkHandle(true,8);
 hasScales=true;pointScale=nonSelectedScale=1;assert([view refresh]);
 assert(selection()==0 && bulkCalls==beforeSelect && undoBegin==beforeSelectUndo);
 cursorAt(NSMakePoint(300,base-36),0,"env_pt_move");
 assert(selection()==0);
 sendDrag(NSMakePoint(300,base-36),NSMakePoint(300,base-36));
 assert(selection()==1 && bulkCalls==beforeSelect && undoBegin==beforeSelectUndo);
 accentRGB=0x204060;
 assert([view refresh] && lastConverted==accentRGB && selection()==1);
 sendDrag(NSMakePoint(450,200),NSMakePoint(450,200));assert(selection()==-1);
 cursorAt(lift,0,"env_seg");
 cursorAt(lift,4,"env_pt_bez");
 cursorAt(lift,1,"env_addpt");
 cursorAt(NSMakePoint(100,base),0,"env_pt_move");
 cursorAt(NSMakePoint(100,base),4,"delete");
 cursorAt(NSMakePoint(140,base+45),0,"env_pencil");
 int writes=bulkCalls;
 sendMouse(NSEventTypeLeftMouseDown,lift);
 cursorAt(NSMakePoint(100,base),4,"env_seg");
 sendMouse(NSEventTypeLeftMouseDragged,NSMakePoint(210,lift.y-36));
 sendMouse(NSEventTypeLeftMouseUp,NSMakePoint(210,lift.y-36));
 selectNote(view,0);
 auto raised=[view handlesFor:editable];
 assert(raised.size()==2 && raised.front().value==8704 && raised.back().value==9216);
 assert(raised[0].tension==0.25 && raised[0].shape==5 && bulkCalls==writes+1);
 lift.y-=36;
 sendDrag(lift,lift,NSEventModifierFlagOption,2);
 selectNote(view,0);
 auto straight=[view handlesFor:editable];
 assert(straight[0].shape==1 && straight[0].tension==0 && straight[0].value==8704 && straight[1].value==9216);
 NSPoint midpoint=NSMakePoint(200,base-54);
 remap=0;
 sendDrag(midpoint,NSMakePoint(200,base-80));
 assert(bulkCalls==writes+2);
 remap=7;
 cursorAt(midpoint,0,"env_pt_bez");
 sendDrag(midpoint,NSMakePoint(200,base-74));
 auto remapped=[view handlesFor:editable];
 assert(remapped[0].shape==5 && remapped[0].tension==-0.25 && remapped[0].value==8704);
 mouseSetting="1";
 NSPoint env=NSMakePoint(200,base-36-36*mpe::shaped(100.0/199,5,-0.25));
 sendDrag(env,NSMakePoint(200,env.y+36));
 auto lowered=[view handlesFor:editable];
 assert(lowered[0].value==8192 && lowered[1].value==8704 && lowered[0].tension==-0.25);
 mouseSetting="";remap=-1;
 NSPoint endPoint=NSMakePoint(300,base-36);
 sendDrag(endPoint,endPoint,0,2);
 auto reset=[view handlesFor:editable];
 assert(reset.back().value==8192 && reset.front().tension==-0.25);
 assert([view handlePitchKey:'0' modifiers:0]);
 snapGrid=true;
 NSPoint add=NSMakePoint(183,base);
 sendDrag(add,add,NSEventModifierFlagShift);
 auto inserted=[view handlesFor:editable];
 assert(inserted.size()==3 && inserted[1].fraction==0.5 && selection()==1);
 sendDrag(NSMakePoint(200,base),NSMakePoint(169,base-12),NSEventModifierFlagShift);
 auto unsnapped=[view handlesFor:editable];
 assert(selection()==1);
 assert(unsnapped[1].fraction==0.345 && unsnapped[1].value==mpe::pitchValue(1));
 sendDrag(NSMakePoint(169,base-12),NSMakePoint(181,base));
 assert([view handlesFor:editable][1].fraction==0.5);
 snapGrid=false;
 for(int x:{150,250})sendDrag(NSMakePoint(x,base),NSMakePoint(x,base),0,2);
 assert([view handlesFor:editable].size()==5);
 writes=bulkCalls;int undos=undoBegin;
 sendDrag(NSMakePoint(120,base+8),NSMakePoint(290,base-4),NSEventModifierFlagOption);
 assert([view handlesFor:editable].size()==2 && bulkCalls==writes+1 && undoBegin==undos+1 && selection()==-1);
 // A click without an actual edit must never rewrite MIDI.
 sendDrag(NSMakePoint(100,base),NSMakePoint(100,base),0,2);
 assert(bulkCalls==writes+1);
 // The replacement toolbar tool applies a deterministic natural vibrato to
 // the selected note in one undo step, preserving every note and its endpoints.
 assert(![view handlePitchKey:'C' modifiers:0]);
 assert([view handlePitchKey:'V' modifiers:0]);
 int beforeVibrato=undoBegin;
 sendMouse(NSEventTypeLeftMouseDown,NSMakePoint([view xFor:150],[view yFor:60]));
 assert(tip.find("Hz")!=std::string::npos && tip.find("Ramp")!=std::string::npos);
 sendMouse(NSEventTypeLeftMouseUp,NSMakePoint([view xFor:150],[view yFor:60]));
 assert(tip.empty());
 assert(undoBegin==beforeVibrato+1 && notes.size()==2 && notes[0].pitch==60);
 // Reapplying the tool reloads its persisted baseline instead of stacking.
 auto firstVibrato=ccs;
 sendMouse(NSEventTypeLeftMouseDown,NSMakePoint([view xFor:150],[view yFor:60]));
 sendMouse(NSEventTypeLeftMouseUp,NSMakePoint([view xFor:150],[view yFor:60]));
 assert(std::count_if(textEvents.begin(),textEvents.end(),[](auto e){return mpe::vibratoMetadata(e.message);})==1 && ccs.size()==firstVibrato.size());
 for(size_t i=0;i<ccs.size();++i)assert(ccs[i].time==firstVibrato[i].time && ccs[i].a==firstVibrato[i].a && ccs[i].b==firstVibrato[i].b);
 // Shift-drag adjusts onset and attack independently of depth/rate.
 NSPoint timingPress=NSMakePoint([view xFor:150],[view yFor:60]);
 NSPoint timingEnd=NSMakePoint(timingPress.x+40,timingPress.y-20);
 sendMouse(NSEventTypeLeftMouseDown,timingPress,1,NSEventModifierFlagShift);
 sendMouse(NSEventTypeLeftMouseDragged,timingEnd,1,NSEventModifierFlagShift);
 sendMouse(NSEventTypeLeftMouseUp,timingEnd,1,NSEventModifierFlagShift);
 mpe::VibratoState stored;assert(stored.decode(std::find_if(textEvents.begin(),textEvents.end(),[](auto e){return mpe::vibratoMetadata(e.message);})->message,editable));
 assert(std::abs(stored.start-0.35)<0.0001 && std::abs(stored.ramp-0.45)<0.0001);
 assert(stored.depth==35 && stored.rate==5.5 && std::count_if(textEvents.begin(),textEvents.end(),[](auto e){return mpe::vibratoMetadata(e.message);})==1);
 auto bendAt=[](int tick) {
   for(auto cc:ccs)if(cc.channel==1 && cc.type==0xe0 && cc.time==tick)return cc.a+(cc.b<<7);
   return -1;
 };

 // A Smooth drag after vibrato must keep the linear wave outside the drag.
 auto editWave=[&] {
   assert([view handlePitchKey:'S' modifiers:0]);
   auto wave=[view handlesFor:editable];
   assert(wave.size()>4);
   size_t i=wave.size()/2;
   auto tick=[&](size_t j){return std::round(100+200*wave[j].fraction);};
   double y=base-(wave[i].value-8192)*48.0*12/8192;
   auto before=ccs;
   sendDrag(NSMakePoint(tick(i),y),NSMakePoint(tick(i),y-12));
   assert(bendAt(tick(i))>wave[i].value+150);
   for(auto c:ccs)if(c.type==0xe0 && c.channel==1 && c.time<299)assert(c.shape==1);
   for(auto c:before)if(c.type==0xe0 && c.channel==1 && (c.time<tick(i-1) || c.time>=tick(i+1)))
     assert(std::any_of(ccs.begin(),ccs.end(),[&](auto d){
       return d.type==c.type && d.channel==c.channel && d.time==c.time && d.a==c.a && d.b==c.b && d.shape==c.shape;
     }));
   assert(std::none_of(textEvents.begin(),textEvents.end(),[](auto e){return mpe::vibratoMetadata(e.message);}));
 };
 editWave();
 selectNote(view,0);
 editWave();
 // Flat also invalidates the saved vibrato layer.
 assert([view handlePitchKey:'V' modifiers:0]);
 sendMouse(NSEventTypeLeftMouseDown,timingPress);
 sendMouse(NSEventTypeLeftMouseUp,timingPress);
 assert(std::any_of(textEvents.begin(),textEvents.end(),[](auto e){return mpe::vibratoMetadata(e.message);}));
 assert([view handlePitchKey:'0' modifiers:0]);assert(std::none_of(textEvents.begin(),textEvents.end(),[](auto e){return mpe::vibratoMetadata(e.message);}));
 // A standard Smooth handle edit writes one native CC span. Check the
 // serialized events and the overlay after reloading the take.
 assert([view handlePitchKey:'S' modifiers:0]);
 sendMouse(NSEventTypeLeftMouseDown,NSMakePoint(300,[view yFor:60]));
 sendMouse(NSEventTypeLeftMouseDragged,NSMakePoint(300,[view yFor:63]));
 sendMouse(NSEventTypeLeftMouseUp,NSMakePoint(300,[view yFor:63]));
 int easePoints=0;
 for(auto c:ccs)if(c.type==0xe0 && c.channel==1) {
   ++easePoints;
   assert((c.time==100 && c.shape==2 && c.a+(c.b<<7)==8192) ||
          (c.time==299 && c.shape==0 && c.a+(c.b<<7)==8704));
 }
 assert(easePoints==2);
 selectNote(view,0);
 assert([view handlesFor:editable].size()==2);
 // Drag onto and beyond the next handle. Releasing must retain both
 // anchors and must not merge their pitches in the raw MIDI write.
 for(auto p:{NSMakePoint(160,[view yFor:61]),NSMakePoint(240,[view yFor:59])}) {
   sendMouse(NSEventTypeLeftMouseDown,p,2);
   sendMouse(NSEventTypeLeftMouseUp,p,2);
 }
 sendMouse(NSEventTypeLeftMouseDown,NSMakePoint(160,[view yFor:61]));
 sendMouse(NSEventTypeLeftMouseDragged,NSMakePoint(240,[view yFor:62]));
 auto during=mpe::ticks([view handlesFor:editable],100,300);
 assert(during.size()==4 && during[1].fraction==239 && during[2].fraction==240);
 sendMouse(NSEventTypeLeftMouseDragged,NSMakePoint(270,[view yFor:63]));
 sendMouse(NSEventTypeLeftMouseUp,NSMakePoint(270,[view yFor:63]));
 selectNote(view,0);
 auto released=mpe::ticks([view handlesFor:editable],100,300);
 assert(countBends()==4 && released.size()==4);
 assert(released[1].fraction==239 && released[1].value==8704);
 assert(released[2].fraction==240 && released[2].value==mpe::pitchValue(-1));
 assert([view handlePitchKey:'0' modifiers:0]);
 assert([view handlePitchKey:'F' modifiers:0]);
 // A sampled Freehand ramp with a single turn uses the same three points
 // in raw MIDI and in the overlay, both immediately and after a reload.
 sendMouse(NSEventTypeLeftMouseDown,NSMakePoint(120,[view yFor:60]));
 for(int i=0;i<=200;++i) {
   double offset=std::min(i,200-i)*0.24;
   sendMouse(NSEventTypeLeftMouseDragged,NSMakePoint(100+i,[view yFor:60]+offset));
 }
 sendMouse(NSEventTypeLeftMouseUp,NSMakePoint(300,[view yFor:60]));
 auto checkFreehand=[&] {
   auto points=mpe::ticks([view handlesFor:editable],100,300);
   assert(countBends()==3 && points.size()==3 && points[1].fraction==200 && points[1].value==7851);
   size_t i=0;
   for(auto cc:ccs)if(cc.channel==1 && cc.type==0xe0) {
     assert(cc.time==points[i].fraction && cc.a+(cc.b<<7)==points[i].value);
     assert(cc.shape==points[i].shape && cc.shape==(i==2 ? 0 : 1));
     ++i;
   }
 };
 checkFreehand();
 selectNote(view,0);
 checkFreehand();
 assert([view handlePitchKey:'0' modifiers:0]);
 // Snap affects the pitch of inserted handles and Freehand samples only.
 assert([view handlePitchKey:'N' modifiers:0]);
 NSPoint middle=NSMakePoint(200,[view yFor:60]-20);
 sendMouse(NSEventTypeLeftMouseDown,middle,2);
 sendMouse(NSEventTypeLeftMouseUp,middle,2);
 assert(bendAt(200)==8533);
 sendMouse(NSEventTypeLeftMouseDown,NSMakePoint(200,[view yFor:62]));
 sendMouse(NSEventTypeLeftMouseDragged,NSMakePoint(200,[view yFor:60]-8));
 sendMouse(NSEventTypeLeftMouseUp,NSMakePoint(200,[view yFor:60]-8));
 assert(bendAt(200)==8363);
 auto outside=ccs;
 sendMouse(NSEventTypeLeftMouseDown,NSMakePoint(175,[view yFor:60]));
 sendMouse(NSEventTypeLeftMouseDragged,NSMakePoint(145,[view yFor:60]+19));
 sendMouse(NSEventTypeLeftMouseUp,NSMakePoint(145,[view yFor:60]+19));
 assert(bendAt(145)==7851 && bendAt(175)==8192);
 for(auto cc:outside)if(cc.channel==1 && (cc.time<145 || cc.time>175))assert(bendAt(cc.time)==cc.a+(cc.b<<7));
 assert([view handlePitchKey:'N' modifiers:0]);
 assert([view handlePitchKey:'0' modifiers:0]);
 // Split a level pitch with one handle. Segment vibrato must remain local
 // and reuse the original anchors and baseline after a complete model reload.
 middle=NSMakePoint(200,[view yFor:60]);
 sendMouse(NSEventTypeLeftMouseDown,middle,2);
 sendMouse(NSEventTypeLeftMouseUp,middle,2);
 assert([view handlesFor:editable].size()==3);
 assert([view handlePitchKey:'G' modifiers:0]);
 auto applySegment=[&](int x) {
   NSPoint p=NSMakePoint(x,[view yFor:60]);
   sendMouse(NSEventTypeLeftMouseDown,p);
   sendMouse(NSEventTypeLeftMouseUp,p);
 };
 applySegment(240);
 bool motion=false;
 for(auto cc:ccs)if(cc.channel==1 && cc.type==0xe0) {
   if(cc.time<200)assert(cc.shape==0 && bendAt(cc.time)==8192);
   else if(cc.time<299){assert(cc.shape==1);motion|=bendAt(cc.time)!=8192;}
   else assert(cc.shape==0 && bendAt(cc.time)==8192);
 }
 assert(motion);
 auto rightHalf=ccs;
 selectNote(view,0);
 applySegment(240);
 assert(rightHalf.size()==ccs.size());
 for(auto cc:rightHalf)if(cc.channel==1)assert(bendAt(cc.time)==cc.a+(cc.b<<7));
 applySegment(150);
 for(auto cc:rightHalf)if(cc.channel==1 && cc.time>=200)assert(bendAt(cc.time)==cc.a+(cc.b<<7));
 assert(bendAt(200)==8192);
 auto saved=std::find_if(textEvents.begin(),textEvents.end(),[](auto e){return mpe::vibratoMetadata(e.message);});
 assert(saved!=textEvents.end() && stored.decode(saved->message,editable));
 assert(stored.anchors.size()==3 && stored.segments.size()==2);
 selectNote(view,0);
 editWave();
 assert([view handlePitchKey:'G' modifiers:0]);
 int beforeFlat=undoBegin;
 invoke(flatAction);assert(undoBegin==beforeFlat+1 && !toggle(segmentAction));
 assert([view handlePitchKey:'F' modifiers:0]);
 // Escape is consumed before native editor shortcuts. Even auto-repeat after
 // leaving edit mode stays swallowed until key-up. Then native keys resume.
 [timer retain];
 key.message=WM_KEYDOWN;key.wParam=27;
 assert(accelerator->translateAccel(&key,accelerator)==1);
 assert(editor.subviews.count==1 && editor.subviews[0]==view && toggle(registeredCommand)==0 && !timer.valid);
 assert(![view acceptsFirstResponder] && [view hitTest:NSMakePoint(120,152)]==nil);
 assert(!view.trackingAreas.count);outsideGrid(NSMakePoint(100,12));
 key.lParam=LPARAM(1)<<30;assert(accelerator->translateAccel(&key,accelerator)==1);key.lParam=0;
 key.message=WM_KEYUP;assert(accelerator->translateAccel(&key,accelerator)==1);
 key.message=WM_KEYDOWN;assert(accelerator->translateAccel(&key,accelerator)==0);
 // Native changes refresh the passive curve. Its paint path uses cached
 // geometry and does not ask the host for another chunk or MIDI scan.
 for(auto& cc:ccs)if(cc.type==0xe0 && cc.channel==1 && cc.time==299)cc.b=68;
 ++revision;assert([view refresh] && [view refreshLayout]);
 NSBitmapImageRep* bitmap=[[NSBitmapImageRep alloc] initWithBitmapDataPlanes:nullptr
    pixelsWide:900 pixelsHigh:500 bitsPerSample:8 samplesPerPixel:4 hasAlpha:YES isPlanar:NO
    colorSpaceName:NSDeviceRGBColorSpace bytesPerRow:0 bitsPerPixel:0];
 [NSGraphicsContext saveGraphicsState];
 [NSGraphicsContext setCurrentContext:[NSGraphicsContext graphicsContextWithBitmapImageRep:bitmap]];
 int previewChunks=chunkCalls,previewEnums=enumCalls,previewWrites=bulkCalls,previewHashes=hashCalls;
 [view drawPitchPreview];
 Ivar paths=class_getInstanceVariable(view.class,"pitchPreview");
 auto cachedPaths=(NSBezierPath**)((char*)view+ivar_getOffset(paths));
 NSInteger vertices=cachedPaths[0].elementCount;
 assert(vertices>2 && cachedPaths[1].elementCount==0);
 [view drawPitchPreview];
 assert(cachedPaths[0].elementCount==vertices);

 // Simulate a native viewport change with no MIDI/project revision or piano
 // roll input event. The passive timer must discover it and rebuild the path.
 NSTimer* previewTimer=object_getIvar(view,timerIvar);
 assert(previewTimer && previewTimer.valid && previewTimer!=timer && previewTimer.timeInterval==timer.timeInterval);
 NSPoint beforeScroll{};
 [cachedPaths[0] elementAtIndex:0 associatedPoints:&beforeScroll];
 viewLeft=25;viewZoom=1.5;viewRowHeight=18;
 [previewTimer fire];
 [view drawPitchPreview];
 NSPoint afterScroll{};
 [cachedPaths[0] elementAtIndex:0 associatedPoints:&afterScroll];
 assert(afterScroll.x==(beforeScroll.x-25)*1.5 && afterScroll.y!=beforeScroll.y);
 assert(chunkCalls==previewChunks+1);
 // Native scrolling can continue between input events. Advance the timer
 // without sleeping so a second throttle cannot skip intermediate frames.
 for(int frame=1;frame<=4;++frame) {
   viewLeft=25+frame;
   [previewTimer fire];
   [view drawPitchPreview];
   NSPoint position{};
   [cachedPaths[0] elementAtIndex:0 associatedPoints:&position];
   assert(position.x==afterScroll.x-frame*viewZoom && position.y==afterScroll.y);
 }
 viewLeft=0;viewZoom=1;viewRowHeight=12;
 [previewTimer fire];
 [view drawPitchPreview];
 NSPoint restoredPosition{};
 [cachedPaths[0] elementAtIndex:0 associatedPoints:&restoredPosition];
 assert(NSEqualPoints(beforeScroll,restoredPosition) && chunkCalls==previewChunks+6);
 assert(enumCalls==previewEnums && bulkCalls==previewWrites && hashCalls==previewHashes);
 // A native bend on the lower-zone manager (MIDI channel 1) must not
 // create a preview path, even alongside visible member-channel curves.
 notes.push_back({false,false,550,750,0,60,100});
 ccs.push_back({false,false,550,0xe0,0,0,96,1});
 ccs.push_back({false,false,700,0xe0,0,0,32});
 ++revision;assert([view refresh]);
 [view drawPitchPreview];
 assert(cachedPaths[0].elementCount==vertices);
 auto mixedCCs=ccs;
 ccs.erase(std::remove_if(ccs.begin(),ccs.end(),[](auto cc){return cc.type==0xe0 && cc.channel!=0;}),ccs.end());
 ++revision;assert([view refresh]);
 int idleChunks=chunkCalls;
 [previewTimer fire];
 assert(chunkCalls==idleChunks && bulkCalls==previewWrites);
 [NSGraphicsContext restoreGraphicsState];[bitmap release];[timer release];
 ccs=mixedCCs;++revision;
 // A native tool button reuses the same view and restores editing input.
 assert(!toggle(freeAction) && !toggle(smoothAction));
 invoke(freeAction);assert(toggle(freeAction)==1);
 assert(editor.subviews.count==1 && editor.subviews[0]==view && toggle(registeredCommand)==1 && [view acceptsFirstResponder]);
 // Moving a note to an MPE member must not bake in the shared bend.
 selectNote(view,2);
 auto neutral=[view handlesFor:mpe::Note{2,0,60,550,750,true,false}];
 assert(neutral.size()==2 && neutral.front().value==8192 && neutral.back().value==8192);
 sendMouse(NSEventTypeLeftMouseDown,NSMakePoint(600,[view yFor:60]));
 sendMouse(NSEventTypeLeftMouseDragged,NSMakePoint(650,[view yFor:63]));
 sendMouse(NSEventTypeLeftMouseUp,NSMakePoint(650,[view yFor:63]));
 assert(notes[2].channel>0 && bulkCalls==previewWrites+1);
 int managerCount=0,memberCount=0;
 for(auto cc:ccs)if(cc.type==0xe0) {
   if(cc.channel==0) {
     ++managerCount;
     assert(cc.a==0 && ((cc.time==550 && cc.b==96 && cc.shape==1) || (cc.time==700 && cc.b==32 && cc.shape==0)));
   }
   if(cc.channel==notes[2].channel) {
     ++memberCount;
     if(cc.time<600 || cc.time>650)assert(cc.a==0 && cc.b==64);
   }
 }
 assert(managerCount==2 && memberCount>=4);
 assert(hook(nullptr,registeredCommand,0,0,0,nullptr));
 assert(![view acceptsFirstResponder] && toggle(registeredCommand)==0);
 // Preview visibility is independent of editing. Disabling it detaches
 // the passive overlay, and the setting survives a plug-in reload.
 int beforeToggle=bulkCalls;
 assert(hook(nullptr,previewMidi,0,0,0,nullptr));
 assert(toggle(previewMain)==0 && toggle(previewMidi)==0 && previewSetting=="0" && editor.subviews.count==0);
 assert(entry(nullptr,nullptr)==0 && entry(nullptr,&rec)==1);
 assert(toggle(previewMain)==0 && toggle(previewMidi)==0);
 assert(hook(nullptr,registeredCommand,0,0,0,nullptr) && editor.subviews.count==1);
 assert(hook(nullptr,previewMain,0,0,0,nullptr) && toggle(previewMidi)==1 && previewSetting=="1");
 assert(hook(nullptr,previewMidi,0,0,0,nullptr) && toggle(registeredCommand)==1);
 assert([editor.subviews[0] acceptsFirstResponder]);
 assert(hook(nullptr,registeredCommand,0,0,0,nullptr) && editor.subviews.count==0);
 assert(toggle(registeredCommand)==0 && bulkCalls==beforeToggle);
 // Native note creation with the overlay off still initializes its channel.
 int undoBeforeNative=undoBegin;
 notes.push_back({false,false,400,500,1,67,100});++revision;
 assert(extensionTimer);extensionTimer();
 bool nativeReset=false;for(auto c:ccs)if(c.type==0xe0 && c.channel==1 && c.time==400 && c.a==0 && c.b==64)nativeReset=true;
 assert(nativeReset && undoBegin==undoBeforeNative);
 // Moving the native note relocates its tagged reset instead of leaving an
 // audible reset behind in another extended note.
 // The bulk MIDI write sorts notes by time, including the later channel 1 fixture.
 auto nativeNote=std::find_if(notes.begin(),notes.end(),[](auto n){return n.start==400 && n.channel==1;});
 assert(nativeNote!=notes.end());nativeNote->start=420;nativeNote->end=520;++revision;
 std::this_thread::sleep_for(std::chrono::milliseconds(110));extensionTimer();
 bool relocated=false;for(auto c:ccs)if(c.type==0xe0 && c.channel==1){assert(c.time!=400);if(c.time==420 && c.a==0 && c.b==64)relocated=true;}
 assert(relocated);
 assert(entry(nullptr,nullptr)==0);[editor release];
 // Objective-C classes stay registered for process lifetime; do not dlclose.
 std::cout<<"Plugin host: persistent overlay, multi-note edits, redraw replacement, channel isolation, rollback, stale-stroke rejection, toggle, shortcut capture, Escape lifecycle and immediate viewport sync passed.\n";
} }
