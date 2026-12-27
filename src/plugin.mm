#import <Cocoa/Cocoa.h>
#include "reaper_api.h"
#undef min
#undef max
#include "curve.h"
#include "handles.h"
#include "envelope_host.h"
#include "overlay_ui.h"
#include "curve_state.h"
#include "vibrato.h"
#include "vibrato_state.h"
#include "midi_batch.h"
#include "note_pitch.h"
#include "pitch_reset_sync.h"
#include "pitch_preview.h"
#include "preview_viewport.h"
#include "preview_action.h"
#include "pitch_actions.h"
#include "performance.h"
#include <cstdio>
#include "view_state.h"
#include "keyboard_gate.h"
#include <cstring>
#include <chrono>
#include <iomanip>
#include <array>
#include <dispatch/dispatch.h>
static int mouseMask(NSEventModifierFlags flags) {
 return ((flags&NSEventModifierFlagShift) ? 1 : 0) | ((flags&NSEventModifierFlagCommand) ? 2 : 0) |
        ((flags&NSEventModifierFlagOption) ? 4 : 0) | ((flags&NSEventModifierFlagControl) ? 8 : 0);
}
static reaper_plugin_info_t* host;
static mpe::PreviewAction previewAction;
static mpe::PitchActions pitchActions;
static int command, midiCommand;
static gaccel_register_t action{};
static custom_action_register_t midiAction{32060,"MPE_DRAW_PITCH_TOGGLE_MIDI","MPE: Toggle per-note pitch editing",nullptr};
static HWND (*findChild)(HWND,int);
static void closeOverlay();
static void stopEditing();
static void requestViewSync();
static bool syncQueued=false;
static mpe::KeyboardCapture nativeKeys;
static bool filterApplicationEvent(NSEvent* event);
static accelerator_register_t keyboardHook{};
static std::array<bool,256> heldKeys{};
static HWND keyTarget=nullptr;
static NSWindow* pitchKeyWindow=nil;
static void message(const char* text) { ShowMessageBox(text,"MPE pitch editor",0); }
static bool readPitchHash(MediaItem_Take* take,char* output,int size) {return mpe::measure("midi.hash",[&]{return MIDI_GetHash(take,false,output,size);});}
@interface MPEPitchView : NSView {
@public
 HWND editor;
 MediaItem_Take* take;
 ReaProject* project;
 std::vector<mpe::Note> notes;
 std::vector<mpe::PitchEvent> events;
 std::array<std::vector<mpe::PitchEvent>,16> audibleEvents,allEvents;
 NSTrackingArea *pitchTracking,*barTracking;
 bool folded;
 int pressedTool;
 NSTimer* viewTimer;
 bool editing,hasPitch,previewDirty;
 mpe::PreviewViewport previewViewport;
 NSBezierPath* pitchPreview[2];
 id scrollMonitor;
 std::vector<mpe::Point> points;
 mpe::ViewState view;
 std::string geometryKey;
 std::vector<char> chunkBuffer,midiReadBuffer;
 int loadedRevision;
 bool modelLoaded;
 int selected, handleIndex, segmentIndex;
 mpe::EnvelopeDrag gesture;
 int selectedPoint;
 mpe::VibratoTip vibratoTip;
 mpe::OverlayTheme theme;
 bool drawOverride;
 NSInteger menuChoice;
 std::vector<mpe::CurveState> curveStates;
 bool vibratoTool;
 double vibratoDepth,vibratoRate,pressDepth,pressRate;
 double vibratoStart,vibratoRamp,pressStart,pressRamp;
 bool timingDrag;
 bool snapPitch,segmentVibrato;
 mpe::VibratoState vibratoState;
 std::vector<mpe::Bend> handleNodes,cachedHandles;
 int cachedHandleNote;
 bool cachedHandleSmooth;
 std::string cachedHandleHash;
 bool smooth, dragging, used[16];
 NSPoint press;
 NSSize oldSize;
 char hash[128],dragHash[128];
}
- (std::vector<mpe::Bend>)handlesFor:(const mpe::Note&)note;
- (mpe::Note*)selectedNote;
- (NSRect)noteArea;
- (mpe::PitchBar)pitchBar;
- (NSRect)barRect;
- (void)reindexEvents;
- (bool)readMidi:(std::vector<char>&)output expectedNotes:(int)expected;
- (bool)refresh;
- (bool)refreshLayout;
- (void)startInput;
- (void)stopInput;
- (BOOL)handlePitchKey:(unsigned int)key modifiers:(NSEventModifierFlags)modifiers;
- (double)xFor:(double)ppq;
- (double)yFor:(int)pitch;
- (std::vector<mpe::Bend>)drawnCurve:(const mpe::Note&)note;
- (void)commitCurve:(const std::vector<mpe::Bend>&)bends;
@end
static MPEPitchView* overlay;
static int toggleState(int cmd) {
 if(previewAction.matches(cmd))return previewAction.enabled;
 if(cmd==command || cmd==midiCommand)return overlay && overlay->editing;
 return pitchActions.state(cmd,overlay && overlay->editing,overlay && overlay->smooth,overlay && overlay->vibratoTool,
                           overlay && overlay->segmentVibrato,overlay && overlay->snapPitch);
}
static NSView* asView(HWND handle) {
 id object=(id)handle;
 if([object isKindOfClass:NSWindow.class]) return [(NSWindow*)object contentView];
 return [object isKindOfClass:NSView.class] ? (NSView*)object : nil;
}
@implementation MPEPitchView
- (instancetype)initWithFrame:(NSRect)frame {
 self=[super initWithFrame:frame];
 if(self) {selectedPoint=-1;smooth=true;editing=true;previewDirty=true;selected=-1;handleIndex=-1;segmentIndex=-1;cachedHandleNote=-1;vibratoDepth=35;vibratoRate=5.5;vibratoStart=0.15;vibratoRamp=0.35;}
 return self;
}
- (void)dealloc {
 for(auto path:pitchPreview) [path release];
 [super dealloc];
}
- (BOOL)isFlipped { return YES; }
- (BOOL)isOpaque { return NO; }
- (BOOL)acceptsFirstResponder { return editing; }
- (mpe::PitchBar)pitchBar {
 return mpe::PitchBar(int(NSMaxX([self noteArea])),folded);
}
- (NSRect)barRect {
 auto bar=[self pitchBar];
 return NSMakeRect(bar.x,bar.y,bar.width,bar.height);
}
- (void)syncTrackingArea {
 auto track=[&](NSTrackingArea*& tracking,NSRect area) {
   if(tracking && editing && NSEqualRects(tracking.rect,area))return;
   if(tracking){[self removeTrackingArea:tracking];[tracking release];tracking=nil;}
   if(!editing || NSIsEmptyRect(area))return;
   tracking=[[NSTrackingArea alloc] initWithRect:area options:NSTrackingMouseMoved|NSTrackingMouseEnteredAndExited|NSTrackingCursorUpdate|NSTrackingActiveInKeyWindow owner:self userInfo:nil];
   [self addTrackingArea:tracking];
 };
 track(pitchTracking,[self noteArea]);
 track(barTracking,[self barRect]);
}
- (void)updateTrackingAreas {
 [super updateTrackingAreas];[self syncTrackingArea];
}
- (double)tickAt:(double)x {
 return view.beats() ? view.left+x/view.zoom : MIDI_GetPPQPosFromProjTime(take,MIDI_GetProjTimeFromPPQPos(take,view.left)+x/view.zoom);
}
- (mpe::Hit)targetAt:(NSPoint)p {
 auto n=[self selectedNote];
 if(!n || vibratoTool || view.zoom<=0 || !NSPointInRect(p,[self noteArea]))return {};
 mpe::Geometry geo{*n,[self yFor:n->pitch],view.rowHeight,theme.handles,selectedPoint};
 return geo.hit([self handlesFor:*n],n->muted ? allEvents[n->channel] : audibleEvents[n->channel],
                {p.x,p.y},[self tickAt:p.x],[&](double t){return [self xFor:t];});
}
- (NSCursor*)pitchCursorAt:(NSPoint)p mask:(int)mask {
 if(!editing)return nil;
 using M=mpe::Motion;
 M motion;
 if(handleIndex>=0)motion=gesture.cursorMotion();
 else if(!points.empty())motion=vibratoTool ? M::Move : M::Draw;
 else {
   if(NSPointInRect(p,[self barRect]))return NSCursor.arrowCursor;
   if(!NSPointInRect(p,[self noteArea]))return nil;
   motion=mpe::hoverMotion([self targetAt:p],mask,smooth,vibratoTool);
 }
 if(auto native=mpe::themeCursor(motion))return (NSCursor*)native;
 switch(motion) {
   case M::Lift:case M::Vertical:return NSCursor.resizeUpDownCursor;
   case M::Curve:case M::Horizontal:return NSCursor.resizeLeftRightCursor;
   case M::Move:case M::Axis:return NSCursor.openHandCursor;
   case M::Erase:return NSCursor.disappearingItemCursor;
   case M::Copy:return NSCursor.dragCopyCursor;
   case M::Draw:case M::Insert:return NSCursor.crosshairCursor;
   default:return NSCursor.arrowCursor;
 }
}
- (void)updatePitchCursor {
 if(!editing || !self.window.isKeyWindow)return;
 NSPoint p=[self convertPoint:self.window.mouseLocationOutsideOfEventStream fromView:nil];
 // A nil cursor leaves the exposed ruler and other SWELL controls alone.
 [[self pitchCursorAt:p mask:mouseMask(NSEvent.modifierFlags)] set];
}
- (void)flagsChanged:(NSEvent*)event { [super flagsChanged:event];[self updatePitchCursor]; }
- (void)cursorUpdate:(NSEvent*)event { [self updatePitchCursor]; }
- (void)mouseMoved:(NSEvent*)event {
 // AppKit can send moves to the first responder even after the pointer has
 // left both tracking areas. SWELL needs the move to run WM_SETCURSOR.
 NSPoint p=[self convertPoint:event.locationInWindow fromView:nil];
 NSCursor* cursor=[self pitchCursorAt:p mask:mouseMask(event.modifierFlags)];
 if(!cursor)[self.superview mouseMoved:event];
 else if(self.window.isKeyWindow)[cursor set];
}
- (void)mouseEntered:(NSEvent*)event { [self updatePitchCursor]; }
- (void)startViewportTimer {
 // Common modes include native scrollbar tracking, when REAPER's extension
 // timer can pause. Passive mode also needs to observe those layout changes.
 viewTimer=[[NSTimer timerWithTimeInterval:1.0/60 target:self selector:@selector(syncViewport:) userInfo:nil repeats:YES] retain];
 [[NSRunLoop mainRunLoop] addTimer:viewTimer forMode:NSRunLoopCommonModes];
}
- (void)startInput {
 [self syncTrackingArea];[self startViewportTimer];
 scrollMonitor=[[NSEvent addLocalMonitorForEventsMatchingMask:NSEventMaskScrollWheel handler:^NSEvent*(NSEvent* event) {
   if(overlay && event.window==overlay.window) requestViewSync();
   return event; // Observe only; native scroll delivery remains intact.
 }] retain];
 [self.window invalidateCursorRectsForView:self];
}
- (void)watchPreviewViewport {
 previewViewport.request();
 [self startViewportTimer];
 const auto eventMask=NSEventMaskScrollWheel|NSEventMaskKeyDown|NSEventMaskLeftMouseDown|
                   NSEventMaskLeftMouseDragged|NSEventMaskLeftMouseUp|NSEventMaskRightMouseUp;
 scrollMonitor=[[NSEvent addLocalMonitorForEventsMatchingMask:eventMask handler:^NSEvent*(NSEvent* event) {
   if(overlay && !overlay->editing && overlay->hasPitch && (event.window ?: NSApp.keyWindow)==overlay.window) {
     if(event.type==NSEventTypeScrollWheel)overlay->previewViewport.follow();
     else overlay->previewViewport.request();
     requestViewSync();
   }
   return event;
 }] retain];
}
- (void)setFrameSize:(NSSize)size {
 [super setFrameSize:size];
 if(!editing){previewViewport.request();previewDirty=true;[self setNeedsDisplay:YES];}
}
- (void)stopInput {
 vibratoTip.hide();
 [viewTimer invalidate]; [viewTimer release]; viewTimer=nil;
 if(scrollMonitor) { [NSEvent removeMonitor:scrollMonitor]; [scrollMonitor release]; scrollMonitor=nil; }
 pressedTool=0;
 if(pitchTracking) { [self removeTrackingArea:pitchTracking]; [pitchTracking release]; pitchTracking=nil; }
 if(barTracking) { [self removeTrackingArea:barTracking]; [barTracking release]; barTracking=nil; }
 [self discardCursorRects];
}
- (void)syncViewport:(NSTimer*)timer {
 if(overlay!=self || !self.superview || (self.window && !self.window.isVisible))return;
 if(!editing && (!hasPitch || !previewViewport.due(self.window.isKeyWindow && NSEvent.pressedMouseButtons!=0)))return;
 if(!ValidatePtr2(project,take,"MediaItem_Take*") || EnumProjects(-1,nullptr,0)!=project)return;
 if(![self refreshLayout] && !editing && view.zoom>0) {
   view.zoom=0;geometryKey.clear();
   [self setNeedsDisplay:YES];
 }
 [self displayIfNeeded];
}


- (NSRect)noteArea {
 mpe::NoteArea area(int(self.bounds.size.width),int(self.bounds.size.height),view.lanesHeight);
 return NSMakeRect(0,area.top,area.right,area.bottom-area.top);
}
- (NSView*)hitTest:(NSPoint)point {
 if(!editing)return nil;
 NSPoint local=[self convertPoint:point fromView:self.superview];
 if(NSPointInRect(local,[self noteArea]) || NSPointInRect(local,[self barRect]))return self;
 return nil;
}
- (double)xFor:(double)ppq {
 double x=view.beats() ? (ppq-view.left)*view.zoom : (MIDI_GetProjTimeFromPPQPos(take,ppq)-MIDI_GetProjTimeFromPPQPos(take,view.left))*view.zoom;
 return x;
}
- (double)yFor:(int)pitch { return 62+(view.topPitch-pitch+0.5)*view.rowHeight; }
- (std::vector<mpe::Bend>)drawnCurve:(const mpe::Note&)note {
 if(vibratoTool)return mpe::vibratoCurve(vibratoState,note,{vibratoDepth,vibratoRate,vibratoStart,vibratoRamp},
   [&](double t){return MIDI_GetProjTimeFromPPQPos(take,t);},[&](double t){return MIDI_GetPPQPosFromProjTime(take,t);});
 std::vector<mpe::Point> timed;
 for(auto p:points) {
   double ppq=view.beats() ? view.left+p.x/view.zoom : MIDI_GetPPQPosFromProjTime(take,MIDI_GetProjTimeFromPPQPos(take,view.left)+p.x/view.zoom);
   timed.push_back({ppq,p.y});
 }
 return mpe::gesture(timed,note.start,note.end,[self yFor:note.pitch],smooth && !drawOverride,view.rowHeight,snapPitch);
}
- (std::vector<mpe::Bend>)handlesFor:(const mpe::Note&)note {
 mpe::PerformanceSpan timing("curve.handles");
 if(handleIndex>=0 && !handleNodes.empty()) return handleNodes;
 if(cachedHandleNote==note.index && cachedHandleHash==hash && cachedHandleSmooth==smooth && !cachedHandles.empty()) return cachedHandles;
 for(const auto& state:curveStates)if(state.matches(note,events)) {
   cachedHandles=state.nodes;cachedHandleNote=note.index;cachedHandleHash=hash;cachedHandleSmooth=smooth;return cachedHandles;
 }
 const auto& data=note.muted ? allEvents[note.channel] : audibleEvents[note.channel];
 cachedHandles=mpe::pitchHandles(data,note,smooth);
 cachedHandleNote=note.index;cachedHandleHash=hash;cachedHandleSmooth=smooth;
 return cachedHandles;
}
- (mpe::Note*)selectedNote { for(auto& n:notes) if(n.index==selected) return &n; return nullptr; }
- (bool)refreshLayout {
 mpe::PerformanceSpan timing("layout.read");
 if(!points.empty() || handleIndex>=0) return true;
 if(!ValidatePtr2(project,take,"MediaItem_Take*")) return false;
 // A bounded chunk buffer prevents truncated or unbounded reads on large items.
 if(chunkBuffer.empty()) chunkBuffer.resize(16*1024*1024,0);
 if(!GetItemStateChunk(GetMediaItemTake_Item(take),chunkBuffer.data(),int(chunkBuffer.size()),false)) return false;
 mpe::ViewState next;
 if(!mpe::parseView(chunkBuffer.data(),int(GetMediaItemTakeInfo_Value(take,"IP_TAKENUMBER")),next)) return false;
 std::ostringstream key; key<<std::setprecision(17)<<next.left<<' '<<next.zoom<<' '<<next.topPitch<<' '<<next.rowHeight<<' '<<next.timebase<<' '<<next.lanesHeight;
 if(geometryKey!=key.str() || !NSEqualSizes(oldSize,self.bounds.size)) {
   vibratoTip.hide();dragging=false; gesture={};drawOverride=false; handleIndex=-1;segmentIndex=-1; handleNodes.clear(); points.clear();
   geometryKey=key.str(); view=next; oldSize=self.bounds.size; previewDirty=true; [self syncTrackingArea];[self setNeedsDisplay:YES];
   if(!editing)previewViewport.follow();
   [self.window invalidateCursorRectsForView:self];
 }
 return true;
}
- (bool)refresh {
 mpe::PerformanceSpan timing("model.refresh");
 if(editing && theme.refresh())[self setNeedsDisplay:YES];
 if(!ValidatePtr2(project,take,"MediaItem_Take*"))return false;
 if(!points.empty() || handleIndex>=0)return true;
 int revision=GetProjectStateChangeCount(project);
 if(modelLoaded && revision==loadedRevision)return true;
 if(editing && ![self refreshLayout]) return false;
 char current[128]{};
 if(!readPitchHash(take,current,sizeof(current))) return false;
 if(strcmp(current,hash)) {
   vibratoTip.hide();dragging=false; gesture={};drawOverride=false; handleIndex=-1;segmentIndex=-1; handleNodes.clear(); points.clear();
   selectedPoint=-1;notes.clear(); events.clear(); std::fill(used,used+16,false);
   int count=0,ccCount=0,textCount=0;
   MIDI_CountEvts(take,&count,&ccCount,&textCount);
   int firstSelected=-1;
   for(int i=0;i<count;++i) {
     mpe::Note n{}; int velocity; n.index=i;
     if(MIDI_GetNote(take,i,&n.selected,&n.muted,&n.start,&n.end,&n.channel,&n.pitch,&velocity)) {
       notes.push_back(n); used[n.channel]=true;
       if(n.selected && firstSelected<0) firstSelected=i;
     }
   }
   selected=firstSelected;
   for(int i=0;i<ccCount;++i) {
     bool sel,muted; double time; int type,ch,a,b;
     if(!MIDI_GetCC(take,i,&sel,&muted,&time,&type,&ch,&a,&b)) continue;
     used[ch]=true;
     if(type==0xE0 && mpe::isMemberChannel(ch)) {
       int shape=0; double tension=0; MIDI_GetCCShape(take,i,&shape,&tension);
       events.push_back({i,ch,a+(b<<7),shape,time,tension,muted});
     }
   }
   std::stable_sort(events.begin(),events.end(),[](const auto& a,const auto& b){ return a.time<b.time; });
   [self reindexEvents];
   if(editing) {
     std::vector<char> raw;
     curveStates.clear();
     vibratoState=mpe::VibratoState{};
     if([self readMidi:raw expectedNotes:int(notes.size())]) {
       curveStates=mpe::readCurveStates(raw);
       if(auto note=[self selectedNote])mpe::readVibratoState(raw,*note,events,vibratoState);
     }
   }
   std::strncpy(hash,current,sizeof(hash)-1); [self setNeedsDisplay:YES];
 }
 if(!editing && revision!=loadedRevision) {
   previewViewport.request();
   if(!view.beats()){previewDirty=true;[self setNeedsDisplay:YES];}
 }
 loadedRevision=revision;modelLoaded=true;
 return true;
}
- (void)reindexEvents {
 for(auto& channel:audibleEvents)channel.clear();
 for(auto& channel:allEvents)channel.clear();
 hasPitch=std::any_of(events.begin(),events.end(),[](auto e){return e.value!=8192;});
 previewDirty=true;
 for(auto event:events) {allEvents[event.channel].push_back(event);if(!event.muted)audibleEvents[event.channel].push_back(event);}
}
- (bool)readMidi:(std::vector<char>&)output expectedNotes:(int)expected {
 mpe::PerformanceSpan timing("midi.readRaw");
 if(midiReadBuffer.empty())midiReadBuffer.resize(256*1024);
 for(int attempt=0;attempt<8;++attempt) {
   int capacity=int(midiReadBuffer.size()),bytes=capacity;
   bool ok=MIDI_GetAllEvts(take,midiReadBuffer.data(),&bytes);
   // Native REAPER can return true with size UNCHANGED and no data when the
   // supplied buffer is too small. Equality means grow, never accept/restore.
   if(ok && bytes>0 && bytes<capacity) {
     output.assign(midiReadBuffer.begin(),midiReadBuffer.begin()+bytes);
     return mpe::validRaw(output,expected);
   }
   size_t needed=bytes>capacity ? size_t(bytes)+1 : midiReadBuffer.size()*2;
   if(needed>32*1024*1024)return false;
   midiReadBuffer.resize(needed);
 }
 return false;
}
- (void)drawPitchPreview {
 if(!hasPitch || view.zoom<=0)return;
 if(previewDirty) {
   for(auto& path:pitchPreview) {
     if(!path){path=[[NSBezierPath alloc] init];path.lineWidth=1;}
     [path removeAllPoints];
   }
   auto channel=[&](const mpe::Note& n) -> const std::vector<mpe::PitchEvent>& {
     return n.muted ? allEvents[n.channel] : audibleEvents[n.channel];
   };
   auto x=[&](double ppq){return [self xFor:ppq];};
   const double origin=view.beats() ? 0 : MIDI_GetProjTimeFromPPQPos(take,view.left);
   auto ppq=[&](double x){return view.beats() ? view.left+x/view.zoom : MIDI_GetPPQPosFromProjTime(take,origin+x/view.zoom);};
   auto y=[&](int pitch){return [self yFor:pitch];};
   auto vertex=[&](double x,double y,bool muted,bool first){
     if(first) [pitchPreview[muted] moveToPoint:NSMakePoint(x,y)];
     else [pitchPreview[muted] lineToPoint:NSMakePoint(x,y)];
   };
   mpe::buildPitchPreview(notes,channel,x,ppq,y,view.rowHeight,self.bounds.size.width,NSMaxY([self noteArea]),vertex);
   previewDirty=false;
 }
 [NSGraphicsContext saveGraphicsState];
 NSRectClip([self noteArea]);
 [[NSColor colorWithCalibratedWhite:0 alpha:0.34] setStroke];[pitchPreview[0] stroke];
 [[NSColor colorWithCalibratedWhite:0 alpha:0.18] setStroke];[pitchPreview[1] stroke];
 [NSGraphicsContext restoreGraphicsState];
}
- (void)drawRect:(NSRect)dirty {
 mpe::PerformanceSpan timing("view.paint");
 if(!editing){[self drawPitchPreview];return;}
 // Viewport timers/scroll callbacks maintain geometry. Painting and mouse
 // gestures use memory only: never serialize the take in this path.
 [NSGraphicsContext saveGraphicsState]; NSRectClip([self noteArea]);
 auto color=[](mpe::ThemeRGB c){return [NSColor colorWithSRGBRed:c.r/255.0 green:c.g/255.0 blue:c.b/255.0 alpha:1];};
 NSColor* accent=color(theme.accent);
 for(const auto& n:notes) {
   double left=[self xFor:n.start],right=[self xFor:n.end],base=[self yFor:n.pitch];
   if(right<0 || left>self.bounds.size.width || base<62 || base>NSMaxY([self noteArea])) continue;
   bool active=n.index==selected;
   NSBezierPath* zero=[NSBezierPath bezierPath]; [zero moveToPoint:NSMakePoint(left,base)]; [zero lineToPoint:NSMakePoint(right,base)];
   std::vector<mpe::Bend> preview;
   if(active && dragging) preview=handleIndex>=0 ? mpe::previewHandles(handleNodes,smooth,n,n.muted ? allEvents[n.channel] : audibleEvents[n.channel],segmentIndex,gesture.keepShape(),gesture.movedPoint()) : [self drawnCurve:n];
   NSBezierPath* path=[NSBezierPath bezierPath];
   bool first=true;
   auto vertex=[&](double x,double value) {
     NSPoint p=NSMakePoint(x,base-(value-8192)/8192.0*48*view.rowHeight);
     if(first) [path moveToPoint:p]; else [path lineToPoint:p];
     first=false;
   };
   const auto& data=n.muted ? allEvents[n.channel] : audibleEvents[n.channel];
   auto xFor=[&](double ppq){return [self xFor:ppq];};
   auto ppqFor=[&](double x){return view.beats() ? view.left+x/view.zoom : MIDI_GetPPQPosFromProjTime(take,MIDI_GetProjTimeFromPPQPos(take,view.left)+x/view.zoom);};
   if(!preview.empty())mpe::drawStroke(n,data,preview,self.bounds.size.width,xFor,ppqFor,vertex);
   else mpe::drawPitchLine(n,data,active,std::max(0.0,left),std::min(self.bounds.size.width,right),xFor,ppqFor,vertex);
   [[NSColor colorWithCalibratedWhite:1 alpha:active ? 0.5 : 0.18] setStroke];[zero stroke];
   [[NSColor colorWithCalibratedWhite:0 alpha:n.muted ? 0.3 : 1.0] setStroke];
   path.lineWidth=1.5; [path stroke];
   if(active && (!vibratoTool || segmentVibrato) && (!dragging || handleIndex>=0 || vibratoTool)) {
     NSRect selectedDisk=NSZeroRect;
     bool saved=vibratoTool && !vibratoState.anchors.empty() && vibratoState.channel==n.channel &&
                vibratoState.pitch==n.pitch && vibratoState.begin==n.start && vibratoState.end==n.end;
     int index=0;
     for(auto node:saved ? vibratoState.anchors : [self handlesFor:n]) {
       double x=[self xFor:n.start+node.fraction*(n.end-n.start)];
       double y=base-(node.value-8192)/8192.0*48*view.rowHeight;
       bool chosen=!vibratoTool && index==(handleIndex>=0 ? gesture.selectedPoint() : selectedPoint);
       ++index;
       double size=chosen ? theme.handles.selected : theme.handles.normal;
       if(size<=0)continue;
       NSRect disk=NSMakeRect(mpe::HandleSizes::origin(x,size),mpe::HandleSizes::origin(y,size),size,size);
       if(chosen){selectedDisk=disk;continue;}
       [NSColor.blackColor setFill];[[NSBezierPath bezierPathWithOvalInRect:disk] fill];
       if(size>2) {
         [NSColor.whiteColor setFill];[[NSBezierPath bezierPathWithOvalInRect:NSInsetRect(disk,1,1)] fill];
       }
     }
     if(!NSIsEmptyRect(selectedDisk)) {
       [NSColor.blackColor setFill];[[NSBezierPath bezierPathWithOvalInRect:selectedDisk] fill];
     }
   }
 }
 [NSGraphicsContext restoreGraphicsState];
 auto bar=[self pitchBar];
 if(!bar.count || !NSIntersectsRect(dirty,[self barRect]))return;
 [color(theme.background) setFill];NSRectFill([self barRect]);
 NSColor* normal=color(theme.text);
 int left=bar.x;
 for(int i=0;i<bar.count;i++) {
   auto button=bar.buttons[i];
   bool on=bar.active(button.key,smooth,vibratoTool,segmentVibrato,snapPitch);
   NSString* label=i ? [NSString stringWithUTF8String:button.label] : (folded ? @"▶" : @"◀");
   NSDictionary* attrs=@{NSForegroundColorAttributeName:on ? accent : normal,
      NSFontAttributeName:[NSFont systemFontOfSize:button.width<26 ? 10 : 12]};
   NSSize size=[label sizeWithAttributes:attrs];
   [label drawAtPoint:NSMakePoint(left+floor((button.width-size.width)/2),bar.y+floor((bar.height-size.height)/2)) withAttributes:attrs];
   if(on){[accent setFill];NSRectFill(NSMakeRect(left+5,bar.y+bar.height-2,button.width-10,2));}
   left+=button.width;
 }
}
- (BOOL)handlePitchKey:(unsigned int)key modifiers:(NSEventModifierFlags)modifiers {
 bool command=modifiers & NSEventModifierFlagCommand;
 if(modifiers & (NSEventModifierFlagOption|NSEventModifierFlagControl)) return NO;
 if(command) {
   if(key!='Z') return NO;
   vibratoTip.hide();dragging=false; gesture={};drawOverride=false; handleIndex=-1;segmentIndex=-1; handleNodes.clear(); points.clear();
   if(modifiers & NSEventModifierFlagShift) Undo_DoRedo2(project); else Undo_DoUndo2(project);
   [self refresh]; return YES;
 }
 if(key==27) { stopEditing(); return YES; }
 if((!points.empty() || handleIndex>=0) && (key=='V' || key=='G' || key=='F' || key=='S' || key=='0'))return YES;
 if(key=='F') {smooth=false;vibratoTool=false;}
 else if(key=='S') {smooth=true;vibratoTool=false;}
 else if(key=='V' || key=='G') {vibratoTool=true;segmentVibrato=key=='G';}
 else if(key=='N') snapPitch=!snapPitch;
 else if(key=='0') {vibratoTool=false; if([self selectedNote]) { readPitchHash(take,dragHash,sizeof(dragHash)); [self commitCurve:std::vector<mpe::Bend>{{0,8192},{1,8192}}]; } }
 else return NO;
 if(vibratoTool || key=='0')selectedPoint=-1;
 pitchActions.refresh();
 [self updatePitchCursor];[self setNeedsDisplay:YES]; return YES;
}
- (void)keyDown:(NSEvent*)event {
 NSString* key=event.charactersIgnoringModifiers.uppercaseString;
 unsigned int code=event.keyCode==53 ? 27 : (key.length==1 ? [key characterAtIndex:0] : 0);
 if(![self handlePitchKey:code modifiers:event.modifierFlags]) [self.superview keyDown:event];
}
- (void)scrollWheel:(NSEvent*)event {
 pressedTool=0;vibratoTip.hide();
 dragging=false; gesture={};drawOverride=false; handleIndex=-1;segmentIndex=-1; handleNodes.clear(); points.clear();
 [self.superview scrollWheel:event];
 [self refreshLayout]; [self displayIfNeeded]; requestViewSync();
}
- (void)beginEnvelope:(mpe::Binding)b target:(mpe::Hit)h at:(NSPoint)p {
 auto n=[self selectedNote];if(!n)return;
 auto nodes=[self handlesFor:*n];
 mpe::Geometry geo{*n,[self yFor:n->pitch],view.rowHeight,theme.handles,selectedPoint};
 if(!gesture.begin(b,h,{p.x,p.y},[self tickAt:p.x],geo,nodes,snapPitch,
     [&](double t){return mpe::gridTick(editor,take,t);}))return;
 gesture.joins(nodes,smooth);
 handleNodes=std::move(nodes);handleIndex=std::max(0,gesture.index);segmentIndex=gesture.segment();
 press=p;dragging=false;points.clear();
 std::strncpy(dragHash,hash,sizeof(dragHash)-1);
 [self setNeedsDisplay:YES];
}
- (void)rightMouseUp:(NSEvent*)event {}
- (void)pickEnvelopeCommand:(NSMenuItem*)item { menuChoice=item.tag; }
- (void)rightMouseDown:(NSEvent*)event {
 if(!editing || handleIndex>=0 || !points.empty() || ![self refresh])return;
 NSPoint p=[self convertPoint:event.locationInWindow fromView:nil];
 if(!NSPointInRect(p,[self noteArea]))return;
 auto h=[self targetAt:p];std::string prior=hash;int note=selected;
 NSMenu* menu=[[[NSMenu alloc] initWithTitle:@"Pitch curve"] autorelease];
 menu.autoenablesItems=NO;
 auto add=[&](NSString* name,int tag,bool checked=false){
   NSMenuItem* item=[menu addItemWithTitle:name action:@selector(pickEnvelopeCommand:) keyEquivalent:@""];
   item.target=self;item.tag=tag;if(checked)item.state=NSControlStateValueOn;
 };
 if(h.target==mpe::Target::Point) {
   add(@"Reset point to note pitch",1);
   auto n=[self selectedNote];
   if(n && h.index>0 && h.index+1<int([self handlesFor:*n].size()))add(@"Delete point",2);
 } else if(h.target==mpe::Target::Segment) {
   add(@"Insert point",3);add(@"Reset segment to linear",4);
 }
 if(menu.numberOfItems)[menu addItem:NSMenuItem.separatorItem];
 bool env=mpe::automationMouse();
 add(@"Use MIDI CC mouse modifiers",5,!env);add(@"Use envelope mouse modifiers",6,env);
 menuChoice=0;[self retain];
 [menu popUpMenuPositioningItem:nil atLocation:p inView:self];
 NSInteger tag=menuChoice;
 [self autorelease];
 if(tag==5 || tag==6){mpe::setAutomationMouse(tag==6);[self updatePitchCursor];return;}
 if(tag<1 || tag>4 || overlay!=self || !editing || selected!=note || prior!=hash)return;
 using M=mpe::Motion;
 [self beginEnvelope:mpe::Binding{tag==1 ? M::ResetPoint : tag==2 ? M::Erase : tag==3 ? M::Insert : M::Straighten} target:h at:p];
 [self mouseUp:event];
}
- (void)mouseDown:(NSEvent*)event {
 mpe::PerformanceSpan timing("input.mouseDown");
 [self.window makeFirstResponder:self];
 if(!ValidatePtr2(project,take,"MediaItem_Take*")) {closeOverlay();return;}
 if(GetProjectStateChangeCount(project)!=loadedRevision && ![self refresh]) {closeOverlay();return;}
 NSPoint p=[self convertPoint:event.locationInWindow fromView:nil];
 pressedTool=[self pitchBar].keyAt(p.x,p.y);
 if(pressedTool || !NSPointInRect(p,[self noteArea]))return;
 gesture={};drawOverride=false;handleIndex=-1;segmentIndex=-1; handleNodes.clear();
 auto current=[self selectedNote];
 auto h=[self targetAt:p];
 if(selectedPoint>=0){selectedPoint=-1;[self setNeedsDisplay:YES];}
 if(current && !vibratoTool) {
   auto b=mpe::hostMouse(h,event.clickCount>=2,mouseMask(event.modifierFlags),smooth);
   if(b.motion==mpe::Motion::None)return;
   if(b.motion!=mpe::Motion::Draw) {
     [self beginEnvelope:b target:h at:p];[self updatePitchCursor];
     return;
   }
   drawOverride=h.target!=mpe::Target::Lane || b.paint;
   if(drawOverride && h.target!=mpe::Target::Lane) {
     press=p;points={{p.x,p.y}};dragging=false;
     std::strncpy(dragHash,hash,sizeof(dragHash)-1);return;
   }
 } else if(event.modifierFlags & NSEventModifierFlagOption)return;
 int hit=-1; double distance=1e9;
 // Prefer the selected note when its curve crosses another note row.
 auto active=[self selectedNote];
 if(active && p.x>=[self xFor:active->start] && p.x<=[self xFor:active->end]) {
   double ppq=view.beats() ? view.left+p.x/view.zoom : MIDI_GetPPQPosFromProjTime(take,MIDI_GetProjTimeFromPPQPos(take,view.left)+p.x/view.zoom);
   double y=[self yFor:active->pitch]-(mpe::noteValueAt(active->muted ? allEvents[active->channel] : audibleEvents[active->channel],*active,ppq)-8192)/8192.0*48*view.rowHeight;
   if(std::abs(p.y-y)<5) hit=active->index;
 }
 if(hit<0) for(auto n:notes) {
   double d=std::abs(p.y-[self yFor:n.pitch]);
   if(p.x>=[self xFor:n.start] && p.x<=[self xFor:n.end] && d<=std::max(4.0,view.rowHeight/2) && d<distance) { hit=n.index; distance=d; }
 }
 if(hit<0) return;
 selected=hit;
 for(auto& n:notes) { bool sel=n.index==hit; if(n.selected!=sel) MIDI_SetNote(take,n.index,&sel,nullptr,nullptr,nullptr,nullptr,nullptr,nullptr,nullptr); n.selected=sel; }
 readPitchHash(take,hash,sizeof(hash)); loadedRevision=GetProjectStateChangeCount(project); std::strncpy(dragHash,hash,sizeof(dragHash)-1);
 if(vibratoTool) {
   auto note=[self selectedNote];std::vector<char> raw;
   if(![self readMidi:raw expectedNotes:int(notes.size())])return;
   double click=view.beats() ? view.left+p.x/view.zoom : MIDI_GetPPQPosFromProjTime(take,MIDI_GetProjTimeFromPPQPos(take,view.left)+p.x/view.zoom);
   auto controls=mpe::beginVibrato(vibratoState,raw,*note,note->muted ? allEvents[note->channel] : audibleEvents[note->channel],
     [self handlesFor:*note],segmentVibrato,click,{vibratoDepth,vibratoRate,vibratoStart,vibratoRamp},
     [&](double t){return MIDI_GetProjTimeFromPPQPos(take,t);},[&](double t){return MIDI_GetPPQPosFromProjTime(take,t);});
   vibratoDepth=controls.depth;vibratoRate=controls.rate;vibratoStart=controls.start;vibratoRamp=controls.ramp;
   vibratoTip.show(vibratoRate,vibratoDepth,vibratoStart,vibratoRamp);
   timingDrag=bool(event.modifierFlags & NSEventModifierFlagShift);pressStart=vibratoStart;pressRamp=vibratoRamp;
 }
 press=p;pressDepth=vibratoDepth;pressRate=vibratoRate;points={{p.x,p.y}};dragging=false; [self setNeedsDisplay:YES];
}
- (void)mouseDragged:(NSEvent*)event {
 if(points.empty() && handleIndex<0) return;
 NSPoint p=[self convertPoint:event.locationInWindow fromView:nil];
 if(std::hypot(p.x-press.x,p.y-press.y)<3 && !dragging) return;
 dragging=true;
 if(vibratoTool) {
   if(timingDrag) {
     auto note=[self selectedNote];if(!note)return;
     double length=note->end-note->start;
     double width=std::max(1.0,[self xFor:note->start+vibratoState.right()*length]-[self xFor:note->start+vibratoState.left()*length]);
     vibratoStart=std::clamp(pressStart+(p.x-press.x)/width,0.0,1.0);
     vibratoRamp=std::clamp(pressRamp+(press.y-p.y)/200,0.0,1.0);
   } else {
     vibratoDepth=std::clamp(pressDepth+(press.y-p.y)/view.rowHeight*100,0.0,200.0);
     vibratoRate=std::clamp(pressRate+(p.x-press.x)/80,2.0,10.0);
   }
   vibratoTip.show(vibratoRate,vibratoDepth,vibratoStart,vibratoRamp);
   [self setNeedsDisplay:YES];return;
 }
 if(handleIndex>=0) {
   auto n=[self selectedNote];if(!n)return;
   mpe::Geometry geo{*n,[self yFor:n->pitch],view.rowHeight,theme.handles,selectedPoint};
   gesture.move({p.x,p.y},geo,handleNodes,snapPitch,[&](double t){return [self xFor:t];},
     [&](double x){return [self tickAt:x];},[&](double t){return mpe::gridTick(editor,take,t);});
   gesture.joins(handleNodes,smooth);[self updatePitchCursor];
   [self setNeedsDisplay:YES];return;
 }
 // Keep vertical/backward movement and clamp x to the note boundary. Beyond
 // the right edge, the endpoint continues following the mouse's pitch.
 auto n=[self selectedNote];if(!n)return;
 double x=std::clamp(p.x,[self xFor:n->start],[self xFor:n->end]);
 if(!points.empty() && x==points.back().x) points.back()={x,p.y};
 else points.push_back({x,p.y});
 if(points.size()>4096) {
   std::vector<mpe::Point> compact;
   for(size_t i=0;i+1<points.size();i+=2)compact.push_back(points[i]);
   compact.push_back(points.back());points.swap(compact);
 }
 [self setNeedsDisplay:YES];
}
- (void)mouseUp:(NSEvent*)event {
 mpe::PerformanceSpan timing("input.mouseUp");
 if(pressedTool) {
   int key=pressedTool;pressedTool=0;
   NSPoint p=[self convertPoint:event.locationInWindow fromView:nil];
   if(!editing || [self pitchBar].keyAt(p.x,p.y)!=key)return;
   if(key==mpe::PitchBar::fold) {
     NSRect before=[self barRect];
     folded=!folded;[self syncTrackingArea];
     [self setNeedsDisplayInRect:NSUnionRect(before,[self barRect])];
   } else if(key!='0' || [self refresh]) [self handlePitchKey:key modifiers:0];
   return;
 }
 vibratoTip.hide();
 bool write=handleIndex>=0 ? gesture.changed : (dragging || (vibratoTool && !points.empty()));
 auto n=[self selectedNote];
 if(!write && handleIndex>=0)selectedPoint=gesture.selectedPoint();
 if(write && n) { auto bends=handleIndex>=0 ? handleNodes : [self drawnCurve:*n]; if(!bends.empty()) [self commitCurve:bends]; }
 dragging=false;gesture={};drawOverride=false;handleIndex=-1;segmentIndex=-1;handleNodes.clear();points.clear();[self updatePitchCursor];[self setNeedsDisplay:YES];
}
- (void)commitCurve:(const std::vector<mpe::Bend>&)input {
 if(input.empty())return;
 mpe::PerformanceSpan timing("midi.commit");
 char current[128]{};
 if(!ValidatePtr2(project,take,"MediaItem_Take*") || !readPitchHash(take,current,sizeof(current)) || strcmp(current,dragHash)) { message("MIDI changed during the stroke. The stroke was discarded."); [self refresh]; return; }
 auto ptr=[self selectedNote]; if(!ptr || ptr->end<=ptr->start) return;
 auto n=*ptr;
 int target=mpe::allocate(n,notes,used);
 if(target<0) { message("No unused MPE member channel is available for this overlapping note."); return; }
 auto range=mpe::editRange(n,target,input);
 bool controlled=!vibratoTool && (handleIndex>=0 || (smooth && !drawOverride && !points.empty()));
 bool freehand=!vibratoTool && !controlled && !points.empty();
 const auto& original=n.muted ? allEvents[n.channel] : audibleEvents[n.channel];
 auto bends=controlled ? mpe::handleEdit(input,smooth,n,original,segmentIndex,target,range,gesture.keepShape(),gesture.movedPoint())
                       : freehand ? mpe::freehandEdit(n,original,input,snapPitch)
                                  : mpe::splicePitch(n,original,input);
 if(target!=n.channel)for(auto& b:bends)b.retained=false;
 int expectedNotes=int(notes.size());
 std::vector<char> backup;
 if(![self readMidi:backup expectedNotes:expectedNotes]) {message("Could not read a complete, valid MIDI snapshot; no edit made.");return;}
 // Read freehand and vibrato handles from the tick-aligned MIDI, just as on reload.
 std::vector<mpe::Bend> committedHandles;
 if(controlled)committedHandles=mpe::committedHandles(input,bends);
 else if(!freehand && !vibratoTool)committedHandles=mpe::handles(bends,20,smooth);
 mpe::measure("midi.undoBegin",[&]{Undo_BeginBlock2(project);});MIDI_DisableSort(take);
 bool ok=true;std::vector<char> source=backup,output;
 if(target!=n.channel) {
   bool noSort=true;
   ok=MIDI_SetNote(take,n.index,nullptr,nullptr,nullptr,nullptr,&target,nullptr,nullptr,&noSort);
   if(ok)ok=[self readMidi:source expectedNotes:expectedNotes];
 }
 mpe::CurveState shapedState;shapedState.channel=target;shapedState.pitch=n.pitch;shapedState.start=n.start;shapedState.end=n.end;shapedState.smooth=smooth;shapedState.nodes=committedHandles;
 std::string metadata;
 if(controlled)metadata=shapedState.encode();
 if(vibratoTool){vibratoState.save(n,target,{vibratoDepth,vibratoRate,vibratoStart,vibratoRamp},bends);metadata=vibratoState.encode();}
 else vibratoState=mpe::VibratoState{};
 if(ok)ok=mpe::replacePitch(source,target,n.start,n.end,n.muted,bends,output,metadata,range) && mpe::validRaw(output,expectedNotes);
 std::vector<mpe::PitchInitialization> removedResets,addedResets;
 if(ok){std::vector<char> initialized;ok=mpe::initializeNotePitch(output,initialized,&removedResets,&addedResets);if(ok)output=std::move(initialized);}

 if(ok)ok=mpe::measure("midi.writeRaw",[&]{return MIDI_SetAllEvts(take,output.data(),int(output.size()));});
 mpe::measure("midi.sort",[&]{MIDI_Sort(take);});
 int count=0,cc=0,text=0;
 if(ok)ok=MIDI_CountEvts(take,&count,&cc,&text) && count==expectedNotes;
 bool restored=false;
 if(!ok) {
   // Only a fully parsed, note-count-validated buffer may ever be restored.
   restored=MIDI_SetAllEvts(take,backup.data(),int(backup.size()));
   MIDI_CountEvts(take,&count,&cc,&text);restored=restored && count==expectedNotes;
 }
 mpe::measure("midi.undoFinalize",[&]{Undo_EndBlock2(project,ok ? "MPE: edit note pitch curve" : "MPE: rejected edit",UNDO_STATE_ITEMS);});
 if(ok) {
   // Patch the in-memory model rather than enumerating the full take on release.
   for(auto& note:notes)if(note.index==n.index)note.channel=target;
   curveStates.erase(std::remove_if(curveStates.begin(),curveStates.end(),[&](auto state){return state.channel==target && state.start==n.start;}),curveStates.end());
   if(controlled)curveStates.push_back(shapedState);
   used[target]=true;
   mpe::patchPitch(events,n,target,bends,range);
   mpe::patchPitchInitializations(events,removedResets,addedResets);
   std::stable_sort(events.begin(),events.end(),[](auto a,auto b){return a.time<b.time;});
   [self reindexEvents];
   readPitchHash(take,hash,sizeof(hash));loadedRevision=GetProjectStateChangeCount(project);
   selectedPoint=handleIndex>=0 ? gesture.selectedPoint() : -1;
   cachedHandles=std::move(committedHandles);cachedHandleNote=n.index;
   cachedHandleHash=hash;cachedHandleSmooth=smooth;
   dragging=false;gesture={};drawOverride=false;handleIndex=-1;segmentIndex=-1;handleNodes.clear();points.clear();
   [self setNeedsDisplay:YES];[self displayIfNeeded];
 } else {
   dragging=false;gesture={};drawOverride=false;handleIndex=-1;segmentIndex=-1;points.clear();hash[0]=0;loadedRevision=-1;[self refresh];
 }
 mpe::measure("view.updateArrange",[&]{UpdateArrange();});loadedRevision=GetProjectStateChangeCount(project);
 if(!ok)message(restored ? "The edit was rejected. The validated MIDI snapshot was restored and the note count verified." : "The edit failed and restoration could not be verified. Disable MPE editing and use Undo.");
}
@end
static void refreshToolbars() {
 if(host && RefreshToolbar2) { RefreshToolbar2(0,command); if(midiCommand) RefreshToolbar2(32060,midiCommand);pitchActions.refresh(); }
}
static void closeOverlay() {
 if(!overlay)return;
 MPEPitchView* old=overlay;overlay=nil;
 NSWindow* window=old.window;NSView* parent=old.superview;
 [old stopInput];[old removeFromSuperview];
 if(old->editing){[window makeFirstResponder:parent];[window invalidateCursorRectsForView:parent];}
 [old release];
 refreshToolbars();
}
static void stopEditing() {
 if(!overlay || !overlay->editing)return;
 if(!previewAction.enabled){closeOverlay();return;}
 overlay->editing=false;overlay->selectedPoint=-1;
 [overlay stopInput];
 overlay->dragging=false;overlay->gesture={};overlay->drawOverride=false;
 overlay->handleIndex=-1;overlay->segmentIndex=-1;
 overlay->handleNodes.clear();overlay->points.clear();
 [overlay.window makeFirstResponder:overlay.superview];
 [overlay.window invalidateCursorRectsForView:overlay.superview];
 [overlay watchPreviewViewport];
 [overlay setNeedsDisplay:YES];
 refreshToolbars();
}
static NSView* pianoView(HWND editor) {
 if(!findChild)findChild=(HWND(*)(HWND,int))host->GetFunc("JS_Window_FindChildByID");
 return findChild ? asView(findChild(editor,1001)) : nil;
}
static bool attachOverlay(HWND editor,MediaItem_Take* take,ReaProject* project,NSView* parent,bool editing) {
 overlay=[[MPEPitchView alloc] initWithFrame:parent.bounds];
 overlay->editor=editor;overlay->take=take;overlay->project=project;overlay->editing=editing;
 overlay.autoresizingMask=NSViewWidthSizable|NSViewHeightSizable;
 if(![overlay refresh]){closeOverlay();return false;}
 [parent addSubview:overlay positioned:NSWindowAbove relativeTo:nil];
 if(!editing)[overlay watchPreviewViewport];
 return true;
}
static void tick() {
 static mpe::PitchResetSync resetSync;
 resetSync.poll(host,NSEvent.pressedMouseButtons!=0 || (overlay && (!overlay->points.empty() || overlay->handleIndex>=0)));
 static auto last=std::chrono::steady_clock::time_point{};auto now=std::chrono::steady_clock::now();
 if(now-last<std::chrono::milliseconds(100))return;
 last=now;
 auto project=EnumProjects(-1,nullptr,0);
 auto editor=MIDIEditor_GetActive();
 auto take=editor ? MIDIEditor_GetTake(editor) : nullptr;
 bool valid=take && ValidatePtr2(project,take,"MediaItem_Take*");
 if(overlay && (!valid || project!=overlay->project || editor!=overlay->editor || take!=overlay->take || !overlay.window.isVisible))closeOverlay();
 if(!valid)return;
 if(!overlay) {
   if(!previewAction.enabled)return;
   auto parent=pianoView(editor);
   if(!parent.window.isVisible || !attachOverlay(editor,take,project,parent,false))return;
 }
 if(![overlay refresh])closeOverlay();
}
static void requestViewSync() {
 if(syncQueued) return;
 syncQueued=true;
 dispatch_async(dispatch_get_main_queue(),^{
   syncQueued=false;
   // Runs after native scroll dispatch and coalesces trackpad bursts.
   if(overlay)[overlay syncViewport:nil];
 });
}
static bool nativePitchAction(unsigned int key,NSEventModifierFlags modifiers) {
 return overlay && overlay->editing && [overlay handlePitchKey:key modifiers:modifiers];
}
static bool filterApplicationEvent(NSEvent* event) {
 NSWindow* window=event.window ?: NSApp.keyWindow;
 bool editing=overlay && overlay->editing && window && window==overlay.window && !NSApp.modalWindow && !window.attachedSheet;
 NSResponder* responder=window.firstResponder;
 bool text=[responder isKindOfClass:NSTextView.class] || [responder isKindOfClass:NSTextField.class];
 return nativeKeys.consume(event,editing,text,nativePitchAction);
}
static int translatePitchKey(MSG* msg,accelerator_register_t*) {
 if(!msg || (msg->message!=WM_KEYDOWN && msg->message!=WM_KEYUP)) return 0;
 unsigned int key=(unsigned int)msg->wParam;
 if(key>='a' && key<='z') key-=('a'-'A');
 if(key>=heldKeys.size()) return 0;
 NSView* target=asView(msg->hwnd);
 NSWindow* window=target.window;
 bool sameTarget=msg->hwnd==keyTarget || (window && window==pitchKeyWindow);
 // Keep consuming release and auto-repeat even after Escape removes the view.
 NSEvent* nativeEvent=NSApp.currentEvent;
 bool repeat=nativeEvent.type==NSEventTypeKeyDown ? nativeEvent.isARepeat : ((msg->lParam & (LPARAM(1)<<30))!=0);
 if(heldKeys[key] && sameTarget) {
   if(msg->message==WM_KEYUP) { heldKeys[key]=false; return 1; }
   if(repeat) return 1;
   // Some REAPER accelerator paths do not deliver key-up. A fresh press
   // must still work, or S/F/Escape would be swallowed on the next use.
   heldKeys[key]=false;
 }
 if(msg->message==WM_KEYUP || !overlay || !overlay->editing) return 0;
 bool editingWindow=msg->hwnd==overlay->editor || (window && window==overlay.window);
 if(!editingWindow) return 0;
 NSResponder* responder=overlay.window.firstResponder;
 if([responder isKindOfClass:NSTextView.class] || [responder isKindOfClass:NSTextField.class]) return 0;
 NSEventModifierFlags modifiers=NSApp.currentEvent.modifierFlags;
 // Save the target before the handler can remove the overlay on Escape.
 HWND before=msg->hwnd; NSWindow* beforeWindow=window;
 if(![overlay handlePitchKey:key modifiers:modifiers]) return 0;
 heldKeys[key]=true; keyTarget=before; pitchKeyWindow=beforeWindow;
 return 1; // Suppress native shortcut/action processing (including note slicing).
}
static bool onAction(KbdSectionInfo*,int cmd,int,int,int,HWND) {
 if(previewAction.matches(cmd)) {
   previewAction.toggle();
   if(!previewAction.enabled && overlay && !overlay->editing)closeOverlay();
   return true;
 }
 int tool=pitchActions.key(cmd);
 if(!tool && cmd!=command && cmd!=midiCommand)return false;
 if(!tool && overlay && overlay->editing) { stopEditing(); return true; }
 HWND editor=MIDIEditor_GetActive();
 MediaItem_Take* take=editor ? MIDIEditor_GetTake(editor) : nullptr;
 auto project=EnumProjects(-1,nullptr,0);
 if(overlay && (overlay->take!=take || overlay->editor!=editor || overlay->project!=project))closeOverlay();
 if(tool && overlay && overlay->editing) {
   if(![overlay refresh]){closeOverlay();return true;}
   [overlay.window makeFirstResponder:overlay];
   [overlay handlePitchKey:tool modifiers:0];
   return true;
 }
 if(tool=='0')return true;
 if(!take) { message("Open the built-in MIDI editor, then enable MPE pitch editing."); return true; }
 if(NSApp && !mpe::applicationGate::install(object_getClass(NSApp),filterApplicationEvent)) {
   message("Could not install native keyboard capture. MPE editing was not enabled."); return true;
 }
 auto parent=pianoView(editor);
 if(!parent) { message("This build needs js_ReaScriptAPI to find the native MIDI piano roll. Install/enable it and restart REAPER."); return true; }
 bool ready;
 if(overlay) {
   [overlay stopInput];
   overlay->editing=true;overlay->modelLoaded=false;overlay->hash[0]=0;
   ready=[overlay refresh];
 } else ready=attachOverlay(editor,take,project,parent,true);
 if(!ready){closeOverlay();message("Could not read this MIDI editor's layout. Standard piano-roll mode is required.");return true;}
 [parent.window makeFirstResponder:overlay];
 [overlay startInput];
 if(tool && !(tool=='N' && overlay->snapPitch))[overlay handlePitchKey:tool modifiers:0];
 [overlay updatePitchCursor];
 [overlay setNeedsDisplay:YES];
 refreshToolbars();
 return true;
}
extern "C" REAPER_PLUGIN_DLL_EXPORT int REAPER_PLUGIN_ENTRYPOINT(REAPER_PLUGIN_HINSTANCE,reaper_plugin_info_t* rec) {
 if(!rec) {
   closeOverlay(); mpe::applicationGate::uninstall(); if(host) { host->Register("-accelerator",&keyboardHook); heldKeys.fill(false); host->Register("-timer",(void*)tick); host->Register("-hookcommand2",(void*)onAction); host->Register("-toggleaction",(void*)toggleState); pitchActions.uninstall(host);previewAction.uninstall(host);host->Register("-gaccel",&action); if(midiCommand) host->Register("-custom_action",&midiAction); } mpe::loadThemeCursor=nullptr;host=nullptr; return 0;
 }
 if(rec->caller_version!=REAPER_PLUGIN_VERSION || REAPERAPI_LoadAPI(rec->GetFunc)) return 0;
 host=rec;
 // Preserve the original action ID, so existing shortcuts continue to work.
 command=host->Register("command_id",(void*)"MPE_DRAW_ONE_NOTE"); if(!command) return 0;
 action.accel.cmd=command; action.desc="MPE: Toggle per-note pitch editing";
 host->Register("gaccel",&action); midiCommand=host->Register("custom_action",&midiAction);
 mpe::loadThemeCursor=reinterpret_cast<mpe::ThemeCursorLoader>(host->GetFunc("LoadThemeCursor"));
 previewAction.install(host);pitchActions.install(host);
 keyboardHook={translatePitchKey,true,nullptr}; host->Register("accelerator",&keyboardHook);
 host->Register("hookcommand2",(void*)onAction); host->Register("toggleaction",(void*)toggleState); host->Register("timer",(void*)tick);
 return 1;
}
