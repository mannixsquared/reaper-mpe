#import <Cocoa/Cocoa.h>
#include "reaper_api.h"
#undef min
#undef max
#include "curve.h"
#include "handles.h"
#include "curve_state.h"
#include "vibrato.h"
#include "vibrato_state.h"
#include "midi_batch.h"
#include "note_pitch.h"
#include "pitch_reset_sync.h"
#include "pitch_preview.h"
#include "preview_viewport.h"
#include "preview_action.h"
#include "performance.h"
#include <cstdio>
#include "view_state.h"
#include "keyboard_gate.h"
#include <cstring>
#include <chrono>
#include <iomanip>
#include <array>
#include <dispatch/dispatch.h>
static reaper_plugin_info_t* host;
static mpe::PreviewAction previewAction;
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
 NSTrackingArea* pitchTracking;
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
 double pressTension;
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
 bool smooth, dragging, pendingHandleInsert, used[16];
 NSPoint press;
 NSSize oldSize;
 char hash[128],dragHash[128];
}
- (std::vector<mpe::Bend>)handlesFor:(const mpe::Note&)note;
- (mpe::Note*)selectedNote;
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
 return cmd==command || cmd==midiCommand ? (overlay && overlay->editing ? 1 : 0) : -1;
}
static NSView* asView(HWND handle) {
 id object=(id)handle;
 if([object isKindOfClass:NSWindow.class]) return [(NSWindow*)object contentView];
 return [object isKindOfClass:NSView.class] ? (NSView*)object : nil;
}
@implementation MPEPitchView
- (instancetype)initWithFrame:(NSRect)frame {
 self=[super initWithFrame:frame];
 if(self) {editing=true;previewDirty=true;selected=-1;handleIndex=-1;segmentIndex=-1;cachedHandleNote=-1;vibratoDepth=35;vibratoRate=5.5;vibratoStart=0.15;vibratoRamp=0.35;}
 return self;
}
- (void)dealloc {
 for(auto path:pitchPreview) [path release];
 [super dealloc];
}
- (BOOL)isFlipped { return YES; }
- (BOOL)isOpaque { return NO; }
- (BOOL)acceptsFirstResponder { return editing; }
- (void)resetCursorRects {
 [super resetCursorRects];
 if(!editing)return;
 [self addCursorRect:[self noteArea] cursor:NSCursor.crosshairCursor];
 [self addCursorRect:NSMakeRect(6,2,618,27) cursor:NSCursor.arrowCursor];
}
- (void)updateTrackingAreas {
 [super updateTrackingAreas];
 if(pitchTracking) { [self removeTrackingArea:pitchTracking]; [pitchTracking release]; pitchTracking=nil; }
 if(!editing)return;
 pitchTracking=[[NSTrackingArea alloc] initWithRect:NSZeroRect options:NSTrackingMouseMoved|NSTrackingMouseEnteredAndExited|NSTrackingCursorUpdate|NSTrackingActiveInKeyWindow|NSTrackingInVisibleRect owner:self userInfo:nil];
 [self addTrackingArea:pitchTracking];
}
- (void)updatePitchCursor {
 NSPoint p=[self convertPoint:self.window.mouseLocationOutsideOfEventStream fromView:nil];
 [(NSPointInRect(p,[self noteArea]) ? NSCursor.crosshairCursor : NSCursor.arrowCursor) set];
}
- (void)cursorUpdate:(NSEvent*)event { [self updatePitchCursor]; }
- (void)mouseMoved:(NSEvent*)event { [self updatePitchCursor]; }
- (void)mouseEntered:(NSEvent*)event { [self updatePitchCursor]; }
- (void)mouseExited:(NSEvent*)event { [self.window invalidateCursorRectsForView:self.superview]; }
- (void)startViewportTimer {
 // Common modes include native scrollbar tracking, when REAPER's extension
 // timer can pause. Passive mode also needs to observe those layout changes.
 viewTimer=[[NSTimer timerWithTimeInterval:1.0/60 target:self selector:@selector(syncViewport:) userInfo:nil repeats:YES] retain];
 [[NSRunLoop mainRunLoop] addTimer:viewTimer forMode:NSRunLoopCommonModes];
}
- (void)startInput {
 [self startViewportTimer];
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
 [viewTimer invalidate]; [viewTimer release]; viewTimer=nil;
 if(scrollMonitor) { [NSEvent removeMonitor:scrollMonitor]; [scrollMonitor release]; scrollMonitor=nil; }
 if(pitchTracking) { [self removeTrackingArea:pitchTracking]; [pitchTracking release]; pitchTracking=nil; }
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


- (NSRect)noteArea { return NSMakeRect(0,62,self.bounds.size.width,std::max(0.0,self.bounds.size.height-62-view.lanesHeight-16)); }
- (NSView*)hitTest:(NSPoint)point {
 if(!editing)return nil;
 NSPoint local=[self convertPoint:point fromView:self.superview];
 if(NSPointInRect(local,NSMakeRect(6,2,618,27)) || NSPointInRect(local,[self noteArea])) return self;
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
 return mpe::gesture(timed,note.start,note.end,[self yFor:note.pitch],smooth,view.rowHeight,snapPitch);
}
- (std::vector<mpe::Bend>)handlesFor:(const mpe::Note&)note {
 mpe::PerformanceSpan timing("curve.handles");
 if(handleIndex>=0 && !handleNodes.empty()) return handleNodes;
 if(cachedHandleNote==note.index && cachedHandleHash==hash && cachedHandleSmooth==smooth && !cachedHandles.empty()) return cachedHandles;
 for(const auto& state:curveStates)if(state.matches(note,events)) {
   cachedHandles=state.nodes;cachedHandleNote=note.index;cachedHandleHash=hash;cachedHandleSmooth=smooth;return cachedHandles;
 }
 const auto& data=note.muted ? allEvents[note.channel] : audibleEvents[note.channel];
 if(note.end<=note.start) return {};
 // Bounded sampling keeps handle extraction independent of accumulated MIDI
 // density. Cache this result; never simplify MIDI on every drag/paint frame.
 std::vector<mpe::Bend> samples;
 for(int i=0;i<=512;++i) {
   double f=i/512.0,t=note.start+f*(note.end-note.start);
   samples.push_back({f,int(std::lround(mpe::channelValueAt(data,std::min(t,std::max(note.start,note.end-1)))))});
 }
 cachedHandles=mpe::handles(samples,20,smooth);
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
   dragging=false; pendingHandleInsert=false; handleIndex=-1;segmentIndex=-1; handleNodes.clear(); points.clear();
   geometryKey=key.str(); view=next; oldSize=self.bounds.size; previewDirty=true; [self setNeedsDisplay:YES];
   if(!editing)previewViewport.follow();
   [self.window invalidateCursorRectsForView:self];
 }
 return true;
}
- (bool)refresh {
 mpe::PerformanceSpan timing("model.refresh");
 if(!ValidatePtr2(project,take,"MediaItem_Take*"))return false;
 if(!points.empty() || handleIndex>=0)return true;
 int revision=GetProjectStateChangeCount(project);
 if(modelLoaded && revision==loadedRevision)return true;
 if(editing && ![self refreshLayout]) return false;
 char current[128]{};
 if(!readPitchHash(take,current,sizeof(current))) return false;
 if(strcmp(current,hash)) {
   dragging=false; pendingHandleInsert=false; handleIndex=-1;segmentIndex=-1; handleNodes.clear(); points.clear();
   notes.clear(); events.clear(); std::fill(used,used+16,false);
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
 for(const auto& n:notes) {
   double left=[self xFor:n.start],right=[self xFor:n.end],base=[self yFor:n.pitch];
   if(right<0 || left>self.bounds.size.width || base<62 || base>NSMaxY([self noteArea])) continue;
   bool active=n.index==selected;
   [[NSColor colorWithCalibratedWhite:1 alpha:active ? 0.5 : 0.18] setStroke];
   NSBezierPath* zero=[NSBezierPath bezierPath]; [zero moveToPoint:NSMakePoint(left,base)]; [zero lineToPoint:NSMakePoint(right,base)]; [zero stroke];
   std::vector<mpe::Bend> preview;
   if(active && dragging) preview=handleIndex>=0 ? mpe::handleCurve(handleNodes,smooth) : [self drawnCurve:n];
   NSBezierPath* path=[NSBezierPath bezierPath];
   auto add=[&](double x,double value,bool first) {
     NSPoint p=NSMakePoint(x,base-(value-8192)/8192.0*48*view.rowHeight);
     if(first) [path moveToPoint:p]; else [path lineToPoint:p];
   };
   if(!preview.empty()) {
     bool first=true;
     mpe::drawStroke(n,n.muted ? allEvents[n.channel] : audibleEvents[n.channel],preview,self.bounds.size.width,
       [&](double ppq){return [self xFor:ppq];},
       [&](double x){return view.beats() ? view.left+x/view.zoom : MIDI_GetPPQPosFromProjTime(take,MIDI_GetProjTimeFromPPQPos(take,view.left)+x/view.zoom);},
       [&](double x,double value){add(x,value,first);first=false;});
   } else {
     double visibleLeft=std::max(0.0,left), visibleRight=std::min(self.bounds.size.width,right);
     int samples=std::clamp(int(visibleRight-visibleLeft),2,1600);
     for(int i=0;i<=samples;++i) {
       double x=visibleLeft+(visibleRight-visibleLeft)*i/samples;
       double ppq=view.beats() ? view.left+x/view.zoom : MIDI_GetPPQPosFromProjTime(take,MIDI_GetProjTimeFromPPQPos(take,view.left)+x/view.zoom);
       add(x,mpe::noteValueAt(n.muted ? allEvents[n.channel] : audibleEvents[n.channel],n,ppq),i==0);
     }
   }
   [[NSColor colorWithCalibratedWhite:0 alpha:n.muted ? 0.3 : 1.0] setStroke];
   path.lineWidth=1.5; [path stroke];
   if(active && (!vibratoTool || segmentVibrato) && (!dragging || handleIndex>=0 || vibratoTool)) {
     bool saved=vibratoTool && !vibratoState.anchors.empty() && vibratoState.channel==n.channel &&
                vibratoState.pitch==n.pitch && vibratoState.begin==n.start && vibratoState.end==n.end;
     for(auto node:saved ? vibratoState.anchors : [self handlesFor:n]) {
       double x=[self xFor:n.start+node.fraction*(n.end-n.start)];
       double y=base-(node.value-8192)/8192.0*48*view.rowHeight;
       NSBezierPath* handle=[NSBezierPath bezierPathWithOvalInRect:NSMakeRect(x-4,y-4,8,8)];
       [NSColor.whiteColor setFill];[handle fill];[NSColor.blackColor setStroke];handle.lineWidth=1.5;[handle stroke];
     }
   }
 }
 [NSGraphicsContext restoreGraphicsState];
 [[NSColor colorWithCalibratedWhite:0.08 alpha:0.95] setFill];
 NSRectFillUsingOperation(NSMakeRect(6,2,618,vibratoTool ? 54 : 27),NSCompositingOperationSourceOver);
 auto label=[&](NSString* text,double x,BOOL active,double y=7) {
   [text drawAtPoint:NSMakePoint(x,y) withAttributes:@{NSForegroundColorAttributeName:active ? NSColor.systemOrangeColor : NSColor.whiteColor,NSFontAttributeName:[NSFont systemFontOfSize:12]}];
 };
 label(@"Freehand [F]",14,!smooth && !vibratoTool); label(@"Smooth [S]",112,smooth && !vibratoTool);
 label(@"Flat [0]",208,NO); label(@"Vibrato [V]",274,vibratoTool && !segmentVibrato);
 label(@"Segment [G]",365,vibratoTool && segmentVibrato); label(@"Snap [N]",466,snapPitch); label(@"Off [Esc]",548,NO);
 if(vibratoTool)label([NSString stringWithFormat:@"%@ · %.1f Hz · %.0f cents · Start %.0f%% · Ramp %.0f%% · Shift-drag for timing",
    segmentVibrato ? @"Segment vibrato" : @"Note vibrato",vibratoRate,vibratoDepth,vibratoStart*100,vibratoRamp*100],14,NO,33);

}
- (BOOL)handlePitchKey:(unsigned int)key modifiers:(NSEventModifierFlags)modifiers {
 bool command=modifiers & NSEventModifierFlagCommand;
 if(modifiers & (NSEventModifierFlagOption|NSEventModifierFlagControl)) return NO;
 if(command) {
   if(key!='Z') return NO;
   dragging=false; pendingHandleInsert=false; handleIndex=-1;segmentIndex=-1; handleNodes.clear(); points.clear();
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
 [self setNeedsDisplay:YES]; return YES;
}
- (void)keyDown:(NSEvent*)event {
 NSString* key=event.charactersIgnoringModifiers.uppercaseString;
 unsigned int code=event.keyCode==53 ? 27 : (key.length==1 ? [key characterAtIndex:0] : 0);
 if(![self handlePitchKey:code modifiers:event.modifierFlags]) [self.superview keyDown:event];
}
- (void)scrollWheel:(NSEvent*)event {
 dragging=false; pendingHandleInsert=false; handleIndex=-1;segmentIndex=-1; handleNodes.clear(); points.clear();
 [self.superview scrollWheel:event];
 [self refreshLayout]; [self displayIfNeeded]; requestViewSync();
}
- (void)mouseDown:(NSEvent*)event {
 mpe::PerformanceSpan timing("input.mouseDown");
 [self.window makeFirstResponder:self];
 if(!ValidatePtr2(project,take,"MediaItem_Take*")) {closeOverlay();return;}
 if(GetProjectStateChangeCount(project)!=loadedRevision && ![self refresh]) {closeOverlay();return;}
 NSPoint p=[self convertPoint:event.locationInWindow fromView:nil];
 if(p.y<30) {
   unsigned int key=p.x<108 ? 'F' : p.x<204 ? 'S' : p.x<270 ? '0' : p.x<358 ? 'V' :
                    p.x<459 ? 'G' : p.x<541 ? 'N' : 27;
   [self handlePitchKey:key modifiers:0];return;
 }
 pendingHandleInsert=false;handleIndex=-1;segmentIndex=-1; handleNodes.clear();
 auto current=[self selectedNote];
 if(current && !vibratoTool) {
   auto nodes=[self handlesFor:*current];
   if(event.modifierFlags & NSEventModifierFlagOption) {
     for(size_t i=0;i<nodes.size();++i) {
       double x=[self xFor:current->start+nodes[i].fraction*(current->end-current->start)];
       double y=[self yFor:current->pitch]-(nodes[i].value-8192)/8192.0*48*view.rowHeight;
       if(std::hypot(p.x-x,p.y-y)>7)continue;
       // Keep the two note-boundary anchors; interior deletion is one undoable edit.
       if(i==0 || i+1==nodes.size())return;
       nodes.erase(nodes.begin()+i);handleNodes=nodes;handleIndex=0;
       std::strncpy(dragHash,hash,sizeof(dragHash)-1);
       [self commitCurve:handleNodes];return;
     }
     return;
   }
   bool nearHandle=false;
   for(auto node:nodes) {
     double x=[self xFor:current->start+node.fraction*(current->end-current->start)];
     double y=[self yFor:current->pitch]-(node.value-8192)/8192.0*48*view.rowHeight;
     if(std::hypot(p.x-x,p.y-y)<=7)nearHandle=true;
   }
   double clickPPQ=view.beats() ? view.left+p.x/view.zoom : MIDI_GetPPQPosFromProjTime(take,MIDI_GetProjTimeFromPPQPos(take,view.left)+p.x/view.zoom);
   double curveY=[self yFor:current->pitch]-(mpe::noteValueAt(current->muted ? allEvents[current->channel] : audibleEvents[current->channel],*current,clickPPQ)-8192)/8192.0*48*view.rowHeight;
   bool bendCurve=smooth && std::abs(p.y-curveY)<=7;
   if(bendCurve && !nearHandle && event.clickCount<2 && p.x>[self xFor:current->start] && p.x<[self xFor:current->end]) {
     double f=(clickPPQ-current->start)/(current->end-current->start);
     auto at=std::upper_bound(nodes.begin(),nodes.end(),f,[](double value,auto node){return value<node.fraction;});
     segmentIndex=std::clamp(int(at-nodes.begin())-1,0,int(nodes.size())-2);
     handleNodes=nodes;handleIndex=0;pressTension=nodes[segmentIndex].tension;press=p;dragging=false;points.clear();
     std::strncpy(dragHash,hash,sizeof(dragHash)-1);return;
   }
   if(event.clickCount>=2 && !nearHandle && nodes.size()<64 && p.x>[self xFor:current->start] && p.x<[self xFor:current->end]) {
     double ppq=view.beats() ? view.left+p.x/view.zoom : MIDI_GetPPQPosFromProjTime(take,MIDI_GetProjTimeFromPPQPos(take,view.left)+p.x/view.zoom);
     double fraction=(ppq-current->start)/(current->end-current->start);
     auto at=std::lower_bound(nodes.begin(),nodes.end(),fraction,[](auto n,double f){return n.fraction<f;});
     if((at!=nodes.end() && std::abs(at->fraction-fraction)<0.0001) || (at!=nodes.begin() && std::abs((at-1)->fraction-fraction)<0.0001))return;
     size_t index=size_t(at-nodes.begin());
     int value=mpe::pitchValue(([self yFor:current->pitch]-p.y)/view.rowHeight,snapPitch);
     nodes.insert(at,{fraction,std::clamp(value,0,16383)});
     handleNodes=nodes;handleIndex=int(index);press=p;dragging=false;pendingHandleInsert=event.clickCount>=2;points.clear();
     std::strncpy(dragHash,hash,sizeof(dragHash)-1);[self setNeedsDisplay:YES];return;
   }
   for(size_t i=0;i<nodes.size();++i) {
     double x=[self xFor:current->start+nodes[i].fraction*(current->end-current->start)];
     double y=[self yFor:current->pitch]-(nodes[i].value-8192)/8192.0*48*view.rowHeight;
     if(std::hypot(p.x-x,p.y-y)<=7) {
       handleNodes=nodes;handleIndex=int(i);press=p;dragging=false;points.clear();
       std::strncpy(dragHash,hash,sizeof(dragHash)-1);return;
     }
   }
 }
 if(event.modifierFlags & NSEventModifierFlagOption)return;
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
     [self setNeedsDisplay:YES];return;
   }
   vibratoDepth=std::clamp(pressDepth+(press.y-p.y)/view.rowHeight*100,0.0,200.0);
   vibratoRate=std::clamp(pressRate+(p.x-press.x)/80,2.0,10.0);
   [self setNeedsDisplay:YES];return;
 }
 if(handleIndex>=0) {
   auto n=[self selectedNote];if(!n)return;
   double ppq=view.beats() ? view.left+p.x/view.zoom : MIDI_GetPPQPosFromProjTime(take,MIDI_GetProjTimeFromPPQPos(take,view.left)+p.x/view.zoom);
   int value=mpe::pitchValue(([self yFor:n->pitch]-p.y)/view.rowHeight,snapPitch);
   if(segmentIndex>=0) {
     double delta=handleNodes[segmentIndex+1].value-handleNodes[segmentIndex].value;
     handleNodes[segmentIndex].tension=std::clamp(pressTension+(press.y-p.y)/80*(delta<0 ? -1 : 1),-1.0,1.0);
     [self setNeedsDisplay:YES];return;
   }
   mpe::moveHandle(handleNodes,size_t(handleIndex),(ppq-n->start)/(n->end-n->start),value);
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
 if(!dragging && !pendingHandleInsert && !(vibratoTool && !points.empty())) { points.clear(); handleIndex=-1;segmentIndex=-1; handleNodes.clear(); return; }
 auto n=[self selectedNote];
 if(n) { auto bends=handleIndex>=0 ? handleNodes : [self drawnCurve:*n]; if(!bends.empty()) [self commitCurve:bends]; }
 dragging=false; pendingHandleInsert=false; handleIndex=-1;segmentIndex=-1; handleNodes.clear(); points.clear(); [self setNeedsDisplay:YES];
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
 bool controlled=!vibratoTool && (handleIndex>=0 || (smooth && !points.empty()));
 auto bends=controlled ? mpe::midiHandleCurve(input,smooth,n.start,n.end)
                       : mpe::splicePitch(n,n.muted ? allEvents[n.channel] : audibleEvents[n.channel],input);
 if(target!=n.channel)for(auto& b:bends)b.retained=false;
 int expectedNotes=int(notes.size());
 std::vector<char> backup;
 if(![self readMidi:backup expectedNotes:expectedNotes]) {message("Could not read a complete, valid MIDI snapshot; no edit made.");return;}
 std::vector<mpe::Bend> committedHandles=controlled ? input : mpe::handles(bends,20,smooth);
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
   cachedHandles=std::move(committedHandles);cachedHandleNote=n.index;
   cachedHandleHash=hash;cachedHandleSmooth=smooth;
   dragging=false;pendingHandleInsert=false;handleIndex=-1;segmentIndex=-1;handleNodes.clear();points.clear();
   [self setNeedsDisplay:YES];[self displayIfNeeded];
 } else {
   dragging=false;pendingHandleInsert=false;handleIndex=-1;segmentIndex=-1;points.clear();hash[0]=0;loadedRevision=-1;[self refresh];
 }
 mpe::measure("view.updateArrange",[&]{UpdateArrange();});loadedRevision=GetProjectStateChangeCount(project);
 if(!ok)message(restored ? "The edit was rejected. The validated MIDI snapshot was restored and the note count verified." : "The edit failed and restoration could not be verified. Disable MPE editing and use Undo.");
}
@end
static void refreshToolbars() {
 if(host && RefreshToolbar2) { RefreshToolbar2(0,command); if(midiCommand) RefreshToolbar2(32060,midiCommand); }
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
 overlay->editing=false;
 [overlay stopInput];
 overlay->dragging=false;overlay->pendingHandleInsert=false;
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
 if(cmd!=command && cmd!=midiCommand) return false;
 if(overlay && overlay->editing) { stopEditing(); return true; }
 HWND editor=MIDIEditor_GetActive();
 MediaItem_Take* take=editor ? MIDIEditor_GetTake(editor) : nullptr;
 if(!take) { message("Open the built-in MIDI editor, then enable MPE pitch editing."); return true; }
 if(NSApp && !mpe::applicationGate::install(object_getClass(NSApp),filterApplicationEvent)) {
   message("Could not install native keyboard capture. MPE editing was not enabled."); return true;
 }
 auto parent=pianoView(editor);
 if(!parent) { message("This build needs js_ReaScriptAPI to find the native MIDI piano roll. Install/enable it and restart REAPER."); return true; }
 auto project=EnumProjects(-1,nullptr,0);
 if(overlay && (overlay->take!=take || overlay->editor!=editor || overlay->project!=project))closeOverlay();
 bool ready;
 if(overlay) {
   [overlay stopInput];
   overlay->editing=true;overlay->modelLoaded=false;overlay->hash[0]=0;
   ready=[overlay refresh];
 } else ready=attachOverlay(editor,take,project,parent,true);
 if(!ready){closeOverlay();message("Could not read this MIDI editor's layout. Standard piano-roll mode is required.");return true;}
 [parent.window makeFirstResponder:overlay];
 [overlay startInput];
 [overlay setNeedsDisplay:YES];
 refreshToolbars();
 return true;
}
extern "C" REAPER_PLUGIN_DLL_EXPORT int REAPER_PLUGIN_ENTRYPOINT(REAPER_PLUGIN_HINSTANCE,reaper_plugin_info_t* rec) {
 if(!rec) {
   closeOverlay(); mpe::applicationGate::uninstall(); if(host) { host->Register("-accelerator",&keyboardHook); heldKeys.fill(false); host->Register("-timer",(void*)tick); host->Register("-hookcommand2",(void*)onAction); host->Register("-toggleaction",(void*)toggleState); previewAction.uninstall(host);host->Register("-gaccel",&action); if(midiCommand) host->Register("-custom_action",&midiAction); } host=nullptr; return 0;
 }
 if(rec->caller_version!=REAPER_PLUGIN_VERSION || REAPERAPI_LoadAPI(rec->GetFunc)) return 0;
 host=rec;
 // Preserve the original action ID, so existing shortcuts continue to work.
 command=host->Register("command_id",(void*)"MPE_DRAW_ONE_NOTE"); if(!command) return 0;
 action.accel.cmd=command; action.desc="MPE: Toggle per-note pitch editing";
 host->Register("gaccel",&action); midiCommand=host->Register("custom_action",&midiAction);
 previewAction.install(host);
 keyboardHook={translatePitchKey,true,nullptr}; host->Register("accelerator",&keyboardHook);
 host->Register("hookcommand2",(void*)onAction); host->Register("toggleaction",(void*)toggleState); host->Register("timer",(void*)tick);
 return 1;
}
