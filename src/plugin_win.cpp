// Windows overlay for the native REAPER piano roll. The parent is subclassed
// rather than replaced; REAPER still owns note editing, scrolling and painting.
#define REAPERAPI_WANT_GetPlayStateEx
#include "reaper_api.h"
#include <commctrl.h>
#include <windowsx.h>
#include <objidl.h>
#include "windows_overlay.h"
#include <cwchar>
#include "curve.h"
#include "handles.h"
#include "envelope_host.h"
#include "overlay_ui.h"
#include "curve_state.h"
#include "vibrato.h"
#include "vibrato_state.h"
#include "view_state.h"
#include "midi_batch.h"
#include "note_pitch.h"
#include "pitch_reset_sync.h"
#include "pitch_preview.h"
#include "preview_viewport.h"
#include "preview_action.h"
#include "pitch_actions.h"
#include <array>
#include <string>
#include <vector>
#include <memory>
#include <cstdio>
#include <cmath>
#include <cstring>
static reaper_plugin_info_t* host;
static HHOOK keyboardHook;
static ULONG_PTR gdiplusToken;
static mpe::PreviewAction previewAction;
static mpe::PitchActions pitchActions;
static int command,midiCommand;
static gaccel_register_t action{};
static custom_action_register_t midiAction{32060,"MPE_DRAW_PITCH_TOGGLE_MIDI","MPE: Toggle per-note pitch editing",nullptr};
static constexpr UINT_PTR overlayId=0x4d5045;
static void closeEditor();
static void stopEditing();
static void message(const char* text) {ShowMessageBox(text,"MPE pitch editor",0);}
static int mouseMask() {
 return (GetKeyState(VK_SHIFT)<0 ? 1 : 0) | (GetKeyState(VK_CONTROL)<0 ? 2 : 0) |
        (GetKeyState(VK_MENU)<0 ? 4 : 0) | (GetKeyState(VK_LWIN)<0 || GetKeyState(VK_RWIN)<0 ? 8 : 0);
}
struct Editor {
 HWND window=nullptr,piano=nullptr;
 MediaItem_Take* take=nullptr;ReaProject* project=nullptr;
 mpe::ViewState view;
 std::vector<mpe::Note> notes;
 std::vector<mpe::PitchEvent> events;
 std::array<std::vector<mpe::PitchEvent>,16> channels,allChannels;
 std::vector<char> chunk,rawBuffer;
 std::vector<mpe::Point> points;
 std::vector<mpe::Bend> nodes,cachedNodes;
 std::string nodeHash;
 char hash[128]{},dragHash[128]{};
 bool used[16]{},smooth=true,vibrato=false,dragging=false,drawOverride=false;
 mpe::EnvelopeDrag gesture;
 int selectedPoint=-1;
 mpe::VibratoTip vibratoTip;
 mpe::OverlayTheme theme;
 bool captured=false,rightPressed=false,folded=false;
 int pressedTool=0;
 int segment=-1;std::vector<mpe::CurveState> curveStates;
 bool editing=true,hasPitch=false,previewDirty=true,modelLoaded=false;
 mpe::PreviewViewport previewViewport;
 mpe::WindowsOverlay overlay;
 bool dirty=true,fallback=false,wasPlaying=false;
 DWORD lastRepair=0;
 std::unique_ptr<Gdiplus::GraphicsPath> previewPaths[2];
 int selected=-1,handle=-1,cachedNote=-1,revision=-1;bool cachedSmooth=false;
 double depth=35,rate=5.5,pressDepth=35,pressRate=5.5;
 double start=0.15,ramp=0.35,pressStart=0.15,pressRamp=0.35;bool timingDrag=false;
 bool snapPitch=false,segmentVibrato=false;
 mpe::VibratoState vibratoState;
 POINT press{};
 double x(double ppq) const {return view.beats() ? (ppq-view.left)*view.zoom : (MIDI_GetProjTimeFromPPQPos(take,ppq)-MIDI_GetProjTimeFromPPQPos(take,view.left))*view.zoom;}
 double ppq(double x) const {return view.beats() ? view.left+x/view.zoom : MIDI_GetPPQPosFromProjTime(take,MIDI_GetProjTimeFromPPQPos(take,view.left)+x/view.zoom);}
 double y(int pitch) const {return 62+(view.topPitch-pitch+0.5)*view.rowHeight;}
 mpe::NoteArea noteArea()const {
  RECT r{};GetClientRect(piano,&r);return {int(r.right),int(r.bottom),view.lanesHeight};
 }
 bool inGrid(POINT p)const {return noteArea().contains(p.x,p.y);}
 int toolAt(POINT p)const {
  if(!editing || p.y<mpe::PitchBar::y || p.y>=mpe::PitchBar::y+mpe::PitchBar::height)return 0;
  return mpe::PitchBar(noteArea().right,folded).keyAt(p.x,p.y);
 }
 const std::vector<mpe::PitchEvent>& data(const mpe::Note& n)const {return n.muted ? allChannels[n.channel] : channels[n.channel];}
 mpe::Note* active() {for(auto& n:notes)if(n.index==selected)return &n;return nullptr;}
 void redraw() {
  dirty=true;
  if(fallback)InvalidateRect(piano,nullptr,FALSE);
 }
 void reindex() {
  for(auto& c:channels)c.clear();for(auto& c:allChannels)c.clear();
  hasPitch=std::any_of(events.begin(),events.end(),[](auto e){return e.value!=8192;});
  previewDirty=true;
  for(auto e:events){allChannels[e.channel].push_back(e);if(!e.muted)channels[e.channel].push_back(e);}
 }
 bool layout() {
  if(!points.empty() || handle>=0)return true;
  if(!ValidatePtr2(project,take,"MediaItem_Take*"))return false;
  if(chunk.empty())chunk.resize(16*1024*1024);
  if(!GetItemStateChunk(GetMediaItemTake_Item(take),chunk.data(),int(chunk.size()),false))return false;
  mpe::ViewState next;
  if(!mpe::parseView(chunk.data(),int(GetMediaItemTakeInfo_Value(take,"IP_TAKENUMBER")),next))return false;
  bool changed=next.left!=view.left || next.zoom!=view.zoom || next.topPitch!=view.topPitch || next.rowHeight!=view.rowHeight || next.timebase!=view.timebase || next.lanesHeight!=view.lanesHeight;
  view=next;
  if(changed) {
   if(!editing)previewViewport.follow();
   previewDirty=true;redraw();
  }
  return true;
 }
 void syncViewport() {
  if(!layout() && !editing && view.zoom>0){view.zoom=0;redraw();}
 }
 bool refresh() {
  if(editing && theme.refresh())redraw();
  if(!points.empty() || handle>=0)return true;
  if(!ValidatePtr2(project,take,"MediaItem_Take*"))return false;
  int state=GetProjectStateChangeCount(project);
  if(modelLoaded && state==revision)return true;
  if(editing && !layout())return false;
  char current[128]{};if(!MIDI_GetHash(take,false,current,sizeof(current)))return false;
  if(strcmp(current,hash)) {
   notes.clear();events.clear();std::fill(used,used+16,false);selected=-1;selectedPoint=-1;
   int count=0,cc=0,text=0;MIDI_CountEvts(take,&count,&cc,&text);
   for(int i=0;i<count;++i) {
    mpe::Note n{};n.index=i;int velocity;
    if(MIDI_GetNote(take,i,&n.selected,&n.muted,&n.start,&n.end,&n.channel,&n.pitch,&velocity)) {notes.push_back(n);used[n.channel]=true;if(n.selected && selected<0)selected=i;}
   }
   for(int i=0;i<cc;++i) {
    bool s,m;double time;int type,ch,a,b;
    if(!MIDI_GetCC(take,i,&s,&m,&time,&type,&ch,&a,&b))continue;
    used[ch]=true;
    if(type==0xe0 && mpe::isMemberChannel(ch)){int shape=0;double tension=0;MIDI_GetCCShape(take,i,&shape,&tension);events.push_back({i,ch,a+(b<<7),shape,time,tension,m});}
   }
   std::stable_sort(events.begin(),events.end(),[](auto a,auto b){return a.time<b.time;});reindex();
   if(editing) {
    std::vector<char> raw;
    curveStates.clear();
    vibratoState=mpe::VibratoState{};
    if(readRaw(raw,int(notes.size()))) {
     curveStates=mpe::readCurveStates(raw);
     if(auto note=active())mpe::readVibratoState(raw,*note,events,vibratoState);
    }
   }
   strcpy_s(hash,current);redraw();
  }
  if(!editing && state!=revision){
   previewViewport.request();
   if(!view.beats()){previewDirty=true;redraw();}
  }
  revision=state;modelLoaded=true;return true;
 }
 std::vector<mpe::Bend> controls(const mpe::Note& n) {
  if(handle>=0 && !nodes.empty())return nodes;
  if(cachedNote==n.index && nodeHash==hash && cachedSmooth==smooth && !cachedNodes.empty())return cachedNodes;
  for(const auto& state:curveStates)if(state.matches(n,events)){cachedNodes=state.nodes;cachedNote=n.index;nodeHash=hash;cachedSmooth=smooth;return cachedNodes;}
  cachedNodes=mpe::pitchHandles(data(n),n,smooth);cachedNote=n.index;nodeHash=hash;cachedSmooth=smooth;return cachedNodes;
 }
 std::vector<mpe::Bend> drawn(const mpe::Note& n) {
  if(vibrato)return mpe::vibratoCurve(vibratoState,n,{depth,rate,start,ramp},
    [&](double t){return MIDI_GetProjTimeFromPPQPos(take,t);},[&](double t){return MIDI_GetPPQPosFromProjTime(take,t);});
  std::vector<mpe::Point> timed;for(auto p:points)timed.push_back({ppq(p.x),p.y});
  return mpe::gesture(timed,n.start,n.end,y(n.pitch),smooth && !drawOverride,view.rowHeight,snapPitch);
 }
 bool readRaw(std::vector<char>& output,int expected) {
  if(rawBuffer.empty())rawBuffer.resize(256*1024);
  for(int i=0;i<8;++i) {
   int capacity=int(rawBuffer.size()),bytes=capacity;bool ok=MIDI_GetAllEvts(take,rawBuffer.data(),&bytes);
   if(ok && bytes>0 && bytes<capacity){output.assign(rawBuffer.begin(),rawBuffer.begin()+bytes);return mpe::validRaw(output,expected);}
   size_t needed=bytes>capacity ? size_t(bytes)+1 : rawBuffer.size()*2;if(needed>32*1024*1024)return false;rawBuffer.resize(needed);
  }
  return false;
 }
 void commit(const std::vector<mpe::Bend>& input) {
  char current[128]{};
  if(!ValidatePtr2(project,take,"MediaItem_Take*") || !MIDI_GetHash(take,false,current,sizeof(current)) || strcmp(current,dragHash)){message("MIDI changed during drawing; edit discarded.");cancel();refresh();return;}
  auto ptr=active();if(!ptr || input.empty() || ptr->end<=ptr->start)return;auto n=*ptr;
  int target=mpe::allocate(n,notes,used);if(target<0){message("No unused MPE member channel is available.");return;}
  auto range=mpe::editRange(n,target,input);
  bool controlled=!vibrato && (handle>=0 || (smooth && !drawOverride && !points.empty()));
  bool freehand=!vibrato && !controlled && !points.empty();
  const auto& original=data(n);
  auto bends=controlled ? mpe::handleEdit(input,smooth,n,original,segment,target,range,gesture.keepShape(),gesture.movedPoint())
                        : freehand ? mpe::freehandEdit(n,original,input,snapPitch)
                                   : mpe::splicePitch(n,original,input);
  if(target!=n.channel)for(auto& b:bends)b.retained=false;
  int expected=int(notes.size());std::vector<char> backup;
  if(!readRaw(backup,expected)){message("Could not obtain a complete MIDI snapshot; no edit made.");return;}
  // Read freehand and vibrato handles from the tick-aligned MIDI, just as on reload.
  std::vector<mpe::Bend> finalNodes;
  if(controlled)finalNodes=mpe::committedHandles(input,bends);
  else if(!freehand && !vibrato)finalNodes=mpe::handles(bends,20,smooth);
  Undo_BeginBlock2(project);MIDI_DisableSort(take);bool ok=true;std::vector<char> source=backup,output;
  if(target!=n.channel){bool noSort=true;ok=MIDI_SetNote(take,n.index,nullptr,nullptr,nullptr,nullptr,&target,nullptr,nullptr,&noSort);if(ok)ok=readRaw(source,expected);}
  mpe::CurveState shapedState;shapedState.channel=target;shapedState.pitch=n.pitch;shapedState.start=n.start;shapedState.end=n.end;shapedState.smooth=smooth;shapedState.nodes=finalNodes;
  std::string metadata;
  if(controlled)metadata=shapedState.encode();
  if(vibrato){vibratoState.save(n,target,{depth,rate,start,ramp},bends);metadata=vibratoState.encode();}
  else vibratoState=mpe::VibratoState{};
  if(ok)ok=mpe::replacePitch(source,target,n.start,n.end,n.muted,bends,output,metadata,range) && mpe::validRaw(output,expected);
 std::vector<mpe::PitchInitialization> removedResets,addedResets;
 if(ok){std::vector<char> initialized;ok=mpe::initializeNotePitch(output,initialized,&removedResets,&addedResets);if(ok)output=std::move(initialized);}

  if(ok)ok=MIDI_SetAllEvts(take,output.data(),int(output.size()));MIDI_Sort(take);
  int count=0,cc=0,text=0;if(ok)ok=MIDI_CountEvts(take,&count,&cc,&text) && count==expected;
  bool restored=false;if(!ok){restored=MIDI_SetAllEvts(take,backup.data(),int(backup.size()));MIDI_CountEvts(take,&count,&cc,&text);restored=restored && count==expected;}
  Undo_EndBlock2(project,ok ? "MPE: edit note pitch curve" : "MPE: rejected edit",UNDO_STATE_ITEMS);
  if(ok) {
   for(auto& note:notes)if(note.index==n.index)note.channel=target;used[target]=true;
   curveStates.erase(std::remove_if(curveStates.begin(),curveStates.end(),[&](auto state){return state.channel==target && state.start==n.start;}),curveStates.end());
   if(controlled)curveStates.push_back(shapedState);
   mpe::patchPitch(events,n,target,bends,range);
   mpe::patchPitchInitializations(events,removedResets,addedResets);
   std::stable_sort(events.begin(),events.end(),[](auto a,auto b){return a.time<b.time;});reindex();
   selectedPoint=handle>=0 ? gesture.selectedPoint() : -1;
   MIDI_GetHash(take,false,hash,sizeof(hash));cachedNodes=std::move(finalNodes);cachedNote=n.index;nodeHash=hash;cachedSmooth=smooth;
  }
  cancel();UpdateArrange();revision=GetProjectStateChangeCount(project);redraw();
  if(!ok){revision=-1;hash[0]=0;refresh();message(restored ? "Edit rejected; validated MIDI snapshot restored." : "Restoration could not be verified. Disable MPE editing and use Undo.");}
 }
 void cancel() {vibratoTip.hide();points.clear();nodes.clear();handle=-1;segment=-1;dragging=false;gesture={};drawOverride=false;}
 void paintPreview(Gdiplus::Graphics& graphics) {
  if(!hasPitch || view.zoom<=0 || !gdiplusToken)return;
  RECT area{};GetClientRect(piano,&area);
  const auto grid=noteArea();const int limit=grid.bottom;
  if(previewDirty) {
   for(auto& path:previewPaths)path=std::make_unique<Gdiplus::GraphicsPath>();
   Gdiplus::PointF previous[2];
   const double origin=view.beats() ? 0 : MIDI_GetProjTimeFromPPQPos(take,view.left);
   mpe::buildPitchPreview(notes,[&](const mpe::Note& n)->const auto& {return data(n);},
     [&](double ppq){return x(ppq);},
     [&](double x){return view.beats() ? view.left+x/view.zoom : MIDI_GetPPQPosFromProjTime(take,origin+x/view.zoom);},
     [&](int pitch){return y(pitch);},view.rowHeight,area.right,limit,
     [&](double x,double y,bool muted,bool first){
       Gdiplus::PointF point{float(x),float(y)};
       if(first)previewPaths[muted]->StartFigure();
       else previewPaths[muted]->AddLine(previous[muted],point);
       previous[muted]=point;
     });
   previewDirty=false;
  }
  graphics.SetClip(Gdiplus::Rect(0,grid.top,grid.right,limit-grid.top),Gdiplus::CombineModeIntersect);
  graphics.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
  Gdiplus::Pen normal(Gdiplus::Color(87,0,0,0)),muted(Gdiplus::Color(46,0,0,0));
  graphics.DrawPath(&normal,previewPaths[0].get());
  graphics.DrawPath(&muted,previewPaths[1].get());
 }
 void paint(Gdiplus::Graphics& graphics,const RECT& area) {
  if(!editing){paintPreview(graphics);return;}
  auto saved=graphics.Save();
  const auto grid=noteArea();
  graphics.SetClip(Gdiplus::Rect(0,grid.top,grid.right,grid.bottom-grid.top),Gdiplus::CombineModeIntersect);
  auto color=[](mpe::ThemeRGB c){return Gdiplus::Color(255,c.r,c.g,c.b);};
  Gdiplus::SolidBrush accent(color(theme.accent));
  graphics.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
  Gdiplus::Pen pen(Gdiplus::Color(255,0,0,0),1.5f);
  Gdiplus::SolidBrush black(Gdiplus::Color(255,0,0,0)),white(Gdiplus::Color(255,255,255,255));
  std::vector<Gdiplus::PointF> line;
  for(const auto& n:notes) {
   double left=x(n.start),right=x(n.end),base=y(n.pitch);
   if(right<0 || left>area.right || base<grid.top || base>grid.bottom)continue;
   std::vector<mpe::Bend> preview;
   if(n.index==selected && dragging)preview=handle>=0 ? mpe::previewHandles(nodes,smooth,n,data(n),segment,gesture.keepShape(),gesture.movedPoint()) : drawn(n);
   line.clear();
   auto vertex=[&](double xx,double value){line.emplace_back(float(xx),float(base-(value-8192)/8192.0*48*view.rowHeight));};
   auto xFor=[&](double t){return x(t);};
   auto ppqFor=[&](double pos){return ppq(pos);};
   if(!preview.empty())mpe::drawStroke(n,data(n),preview,area.right,xFor,ppqFor,vertex);
   else mpe::drawPitchLine(n,data(n),n.index==selected,std::max(0.0,left),std::min(double(area.right),right),xFor,ppqFor,vertex);
   if(line.size()>1)graphics.DrawLines(&pen,line.data(),int(line.size()));
   if(n.index==selected && (!vibrato || segmentVibrato) && (!dragging || handle>=0 || vibrato)) {
    bool anchored=vibrato && !vibratoState.anchors.empty() && vibratoState.channel==n.channel &&
                  vibratoState.pitch==n.pitch && vibratoState.begin==n.start && vibratoState.end==n.end;
    Gdiplus::RectF selectedDisk{};
    int index=0;
    for(auto b:anchored ? vibratoState.anchors : controls(n)) {
     float xx=float(x(n.start+b.fraction*(n.end-n.start))),yy=float(base-(b.value-8192)/8192.0*48*view.rowHeight);
     bool chosen=!vibrato && index==(handle>=0 ? gesture.selectedPoint() : selectedPoint);
     ++index;
     float size=float(chosen ? theme.handles.selected : theme.handles.normal);
     if(size<=0)continue;
     // GDI+ places the pixel centre at the integer coordinate.
     float left=float(mpe::HandleSizes::origin(xx,size))-.5f,top=float(mpe::HandleSizes::origin(yy,size))-.5f;
     if(chosen){selectedDisk=Gdiplus::RectF(left,top,size,size);continue;}
     graphics.FillEllipse(&black,left,top,size,size);
     if(size>2)graphics.FillEllipse(&white,left+1,top+1,size-2,size-2);
    }
    if(selectedDisk.Width>0)graphics.FillEllipse(&black,selectedDisk);
   }
  }
  graphics.Restore(saved);
  mpe::PitchBar bar(grid.right,folded);
  if(!bar.count)return;
  Gdiplus::SolidBrush background(color(theme.background)),normal(color(theme.text));
  graphics.FillRectangle(&background,bar.x,bar.y,bar.width,bar.height);
  Gdiplus::Font font(L"Segoe UI",12.f,Gdiplus::FontStyleRegular,Gdiplus::UnitPixel);
  Gdiplus::Font compactFont(L"Segoe UI",10.f,Gdiplus::FontStyleRegular,Gdiplus::UnitPixel);
  Gdiplus::StringFormat format(Gdiplus::StringFormat::GenericTypographic());
  format.SetAlignment(Gdiplus::StringAlignmentCenter);
  format.SetLineAlignment(Gdiplus::StringAlignmentCenter);
  format.SetFormatFlags(Gdiplus::StringFormatFlagsNoWrap);
  graphics.SetTextRenderingHint(Gdiplus::TextRenderingHintAntiAliasGridFit);
  int left=bar.x;
  for(int i=0;i<bar.count;i++) {
   auto button=bar.buttons[i];
   bool on=bar.active(button.key,smooth,vibrato,segmentVibrato,snapPitch);
   std::wstring label=i ? std::wstring(button.label,button.label+std::strlen(button.label)) : (folded ? L"\u25B6" : L"\u25C0");
   Gdiplus::RectF box(float(left),float(bar.y),float(button.width),float(bar.height));
   graphics.DrawString(label.c_str(),-1,button.width<26 ? &compactFont : &font,box,&format,on ? &accent : &normal);
   if(on)graphics.FillRectangle(&accent,left+5,bar.y+bar.height-2,button.width-10,2);
   left+=button.width;
  }
 }
 void present() {
  if(fallback) {
   // Some host manifests disallow layered child windows. In that case
   // refresh during transport and once on stop to repair direct DC writes.
   DWORD now=GetTickCount();
   if(now-lastRepair<100)return;
   lastRepair=now;
   bool playing=(GetPlayStateEx(project)&1)!=0;
   if((playing || wasPlaying) && (editing || hasPitch))redraw();
   wasPlaying=playing;
   return;
  }
  if(!dirty)return;
  dirty=false;
  RECT area{};GetClientRect(piano,&area);
  if(!editing && (!hasPitch || view.zoom<=0)){overlay.reset();return;}
  if(!overlay.present(piano,area.right,area.bottom,[&](Gdiplus::Graphics& graphics){paint(graphics,area);})) {
   overlay.reset();
   fallback=true;
   redraw();
  }
 }
 mpe::Hit targetAt(POINT p) {
  auto n=active();
  if(!n || vibrato || view.zoom<=0 || !inGrid(p))return {};
  mpe::Geometry geo{*n,y(n->pitch),view.rowHeight,theme.handles,selectedPoint};
  return geo.hit(controls(*n),data(*n),{double(p.x),double(p.y)},ppq(p.x),[&](double t){return x(t);});
 }
 static HCURSOR cursorFor(mpe::Motion motion) {
  if(auto native=mpe::themeCursor(motion))return native;
  using M=mpe::Motion;
  LPCTSTR id=IDC_ARROW;
  switch(motion) {
   case M::Lift:case M::Vertical:id=IDC_SIZENS;break;
   case M::Curve:case M::Horizontal:id=IDC_SIZEWE;break;
   case M::Move:case M::Axis:case M::Copy:id=IDC_SIZEALL;break;
   case M::Erase:id=IDC_NO;break;
   case M::Draw:case M::Insert:id=IDC_CROSS;break;
   default:break;
  }
  return LoadCursor(nullptr,id);
 }
 void cursor(POINT p) {
  if(handle>=0){SetCursor(cursorFor(gesture.cursorMotion()));return;}
  if(!points.empty()){SetCursor(cursorFor(vibrato ? mpe::Motion::Move : mpe::Motion::Draw));return;}
  if(toolAt(p)){SetCursor(LoadCursor(nullptr,IDC_ARROW));return;}
  if(!inGrid(p))return;
  auto h=targetAt(p);
  SetCursor(cursorFor(mpe::hoverMotion(h,mouseMask(),smooth,vibrato)));
 }
 void refreshCursor() {
  POINT p{};
  if(!editing || (GetCapture() && !captured) || !GetCursorPos(&p) || WindowFromPoint(p)!=piano)return;
  ScreenToClient(piano,&p);
  cursor(p);
 }
 // REAPER uses this same HWND for its own ruler and lane drags.
 void capture() {SetCapture(piano);captured=GetCapture()==piano;if(captured)cursor(press);}
 void release() {
  pressedTool=0;
  if(!captured)return;
  captured=false;
  if(GetCapture()==piano)ReleaseCapture();
 }
 bool beginEnvelope(mpe::Binding b,mpe::Hit h,POINT p) {
  auto n=active();if(!n)return false;
  auto controlsNow=controls(*n);
  mpe::Geometry geo{*n,y(n->pitch),view.rowHeight,theme.handles,selectedPoint};
  if(!gesture.begin(b,h,{double(p.x),double(p.y)},ppq(p.x),geo,controlsNow,snapPitch,
     [&](double t){return mpe::gridTick(window,take,t);}))return false;
  gesture.joins(controlsNow,smooth);
  nodes=std::move(controlsNow);handle=std::max(0,gesture.index);segment=gesture.segment();
  press=p;strcpy_s(dragHash,hash);redraw();return true;
 }
 bool down(POINT p,int mask,bool twice) {
  if(int tool=toolAt(p)) {
   SetFocus(piano);
   press=p;capture();
   if(captured)pressedTool=tool;
   return true;
  }
  if(!inGrid(p))return false;
  SetFocus(piano);
  if(GetProjectStateChangeCount(project)!=revision && !refresh())return true;
  cancel();auto n=active();auto h=targetAt(p);
  if(selectedPoint>=0){selectedPoint=-1;redraw();}
  if(n && !vibrato) {
   auto b=mpe::hostMouse(h,twice,mask,smooth);
   if(b.motion==mpe::Motion::None)return true;
   if(b.motion!=mpe::Motion::Draw) {
    if(beginEnvelope(b,h,p))capture();
    return true;
   }
   drawOverride=h.target!=mpe::Target::Lane || b.paint;
   if(drawOverride && h.target!=mpe::Target::Lane) {
    press=p;points={{double(p.x),double(p.y)}};strcpy_s(dragHash,hash);capture();return true;
   }
  } else if(mask&4)return true;
  int hit=-1;double distance=1e9;
  if(n && p.x>=x(n->start) && p.x<=x(n->end)){double yy=y(n->pitch)-(mpe::noteValueAt(data(*n),*n,ppq(p.x))-8192)/8192.0*48*view.rowHeight;if(std::abs(p.y-yy)<5)hit=n->index;}
  if(hit<0)for(auto note:notes){double d=std::abs(p.y-y(note.pitch));if(p.x>=x(note.start) && p.x<=x(note.end) && d<=std::max(4.0,view.rowHeight/2) && d<distance){hit=note.index;distance=d;}}
  if(hit<0)return true;
  selected=hit;for(auto& note:notes){bool sel=note.index==hit;if(note.selected!=sel)MIDI_SetNote(take,note.index,&sel,nullptr,nullptr,nullptr,nullptr,nullptr,nullptr,nullptr);note.selected=sel;}
  MIDI_GetHash(take,false,hash,sizeof(hash));revision=GetProjectStateChangeCount(project);strcpy_s(dragHash,hash);
  if(vibrato) {
   auto note=active();std::vector<char> raw;if(!readRaw(raw,int(notes.size())))return true;
   auto params=mpe::beginVibrato(vibratoState,raw,*note,data(*note),controls(*note),segmentVibrato,ppq(p.x),{depth,rate,start,ramp},
     [&](double t){return MIDI_GetProjTimeFromPPQPos(take,t);},[&](double t){return MIDI_GetPPQPosFromProjTime(take,t);});
   depth=params.depth;rate=params.rate;start=params.start;ramp=params.ramp;
   vibratoTip.show(rate,depth,start,ramp);
   timingDrag=(GetKeyState(VK_SHIFT)&0x8000)!=0;pressStart=start;pressRamp=ramp;
  }
  press=p;pressDepth=depth;pressRate=rate;points={{double(p.x),double(p.y)}};capture();redraw();return true;
 }
 void move(POINT p) {
  if(points.empty() && handle<0)return;
  if(!dragging && std::hypot(double(p.x-press.x),double(p.y-press.y))<3)return;
  dragging=true;auto n=active();if(!n)return;
  if(vibrato && timingDrag){start=std::clamp(pressStart+(p.x-press.x)/std::max(1.0,x(n->start+vibratoState.right()*(n->end-n->start))-x(n->start+vibratoState.left()*(n->end-n->start))),0.0,1.0);ramp=std::clamp(pressRamp+(press.y-p.y)/200.0,0.0,1.0);}
  else if(vibrato){depth=std::clamp(pressDepth+(press.y-p.y)/view.rowHeight*100,0.0,200.0);rate=std::clamp(pressRate+(p.x-press.x)/80.0,2.0,10.0);}
  else if(handle>=0) {
   mpe::Geometry geo{*n,y(n->pitch),view.rowHeight,theme.handles,selectedPoint};
   gesture.move({double(p.x),double(p.y)},geo,nodes,snapPitch,[&](double t){return x(t);},
     [&](double xx){return ppq(xx);},[&](double t){return mpe::gridTick(window,take,t);});
   gesture.joins(nodes,smooth);cursor(p);
  }
  else {double xx=std::clamp(double(p.x),x(n->start),x(n->end));if(!points.empty() && xx==points.back().x)points.back()={xx,double(p.y)};else points.push_back({xx,double(p.y)});if(points.size()>4096){std::vector<mpe::Point> compact;for(size_t i=0;i+1<points.size();i+=2)compact.push_back(points[i]);compact.push_back(points.back());points.swap(compact);}}
  if(vibrato)vibratoTip.show(rate,depth,start,ramp);
  redraw();
 }
 void up(POINT p) {
  if(pressedTool) {
   int key=pressedTool;
   release();
   if(key!=toolAt(p))return;
   if(key==mpe::PitchBar::fold){folded=!folded;redraw();}
   else if(key==VK_ESCAPE)stopEditing();
   else if(key!='0' || refresh())useTool(key);
   return;
  }
  vibratoTip.hide();
  auto n=active();bool write=handle>=0 ? gesture.changed : (dragging || (vibrato && !points.empty()));
  if(!write && handle>=0)selectedPoint=gesture.selectedPoint();
  if(n && write){auto bends=handle>=0 ? nodes : drawn(*n);commit(bends);}
  cancel();release();refreshCursor();redraw();
 }
 void flat(){if(active()){strcpy_s(dragHash,hash);commit({{0,8192},{1,8192}});}}
 bool key(UINT key) {
  if(GetKeyState(VK_MENU)<0)return false;
  if(GetKeyState(VK_CONTROL)<0){if(key!='Z')return false;cancel();release();if(GetKeyState(VK_SHIFT)<0)Undo_DoRedo2(project);else Undo_DoUndo2(project);refresh();return true;}
  if(key==VK_ESCAPE){stopEditing();return true;}
  return useTool(key);
 }
 bool useTool(UINT key) {
  if((!points.empty() || handle>=0) && (key=='V' || key=='G' || key=='F' || key=='S' || key=='0'))return true;
  if(key=='F'){smooth=false;vibrato=false;}else if(key=='S'){smooth=true;vibrato=false;}else if(key=='V' || key=='G'){vibrato=true;segmentVibrato=key=='G';}
  else if(key=='N')snapPitch=!snapPitch;
  else if(key=='0'){vibrato=false;flat();}else return false;
  if(vibrato || key=='0')selectedPoint=-1;
  pitchActions.refresh();refreshCursor();redraw();return true;
 }
};
static std::unique_ptr<Editor> editor;
static std::array<bool,256> held{};
static LRESULT CALLBACK keyboard(int code,WPARAM removed,LPARAM param) {
 if(code>=0 && removed==PM_REMOVE) {
  auto msg=reinterpret_cast<MSG*>(param);UINT key=UINT(msg->wParam);
  // Modifier changes do not generate WM_SETCURSOR for a stationary mouse.
  if(editor && editor->editing && !editor->captured &&
     (msg->message==WM_KEYDOWN || msg->message==WM_KEYUP || msg->message==WM_SYSKEYDOWN || msg->message==WM_SYSKEYUP) &&
     (key==VK_SHIFT || key==VK_CONTROL || key==VK_MENU || key==VK_LWIN || key==VK_RWIN))
    editor->refreshCursor();
  if((msg->message==WM_KEYDOWN || msg->message==WM_KEYUP) && key<held.size()) {
   bool up=msg->message==WM_KEYUP,repeat=(msg->lParam&(LPARAM(1)<<30))!=0;
   if(held[key] && (up || repeat)){if(up)held[key]=false;msg->message=WM_NULL;}
   else if(!up && editor) {
    held[key]=false;HWND focus=GetFocus();char name[64]{};GetClassNameA(focus,name,sizeof(name));
    bool inEditor=focus==editor->window || IsChild(editor->window,focus);
    if(inEditor && !editor->editing)editor->previewViewport.request();
    if(inEditor && editor->editing && _stricmp(name,"Edit")!=0 && editor->key(key)){held[key]=true;msg->message=WM_NULL;}
   }
  }
 }
 return CallNextHookEx(keyboardHook,code,removed,param);
}
static void envelopeMenu(HWND piano,POINT p) {
 if(editor->captured || !editor->refresh())return;
 auto h=editor->targetAt(p);
 auto prior=editor.get();std::string hash=editor->hash;int note=editor->selected;
 HMENU menu=CreatePopupMenu();if(!menu)return;
 if(h.target==mpe::Target::Point) {
  AppendMenuW(menu,MF_STRING,1,L"Reset point to note pitch");
  if(h.index>0 && h.index+1<int(editor->controls(*editor->active()).size()))AppendMenuW(menu,MF_STRING,2,L"Delete point");
 } else if(h.target==mpe::Target::Segment) {
  AppendMenuW(menu,MF_STRING,3,L"Insert point");AppendMenuW(menu,MF_STRING,4,L"Reset segment to linear");
 }
 if(GetMenuItemCount(menu))AppendMenuW(menu,MF_SEPARATOR,0,nullptr);
 bool env=mpe::automationMouse();
 AppendMenuW(menu,MF_STRING|(env ? 0 : MF_CHECKED),5,L"Use MIDI CC mouse modifiers");
 AppendMenuW(menu,MF_STRING|(env ? MF_CHECKED : 0),6,L"Use envelope mouse modifiers");
 POINT screen=p;ClientToScreen(piano,&screen);
 int tag=TrackPopupMenu(menu,TPM_RETURNCMD|TPM_NONOTIFY|TPM_RIGHTBUTTON,screen.x,screen.y,0,piano,nullptr);
 DestroyMenu(menu);
 if(tag==5 || tag==6){mpe::setAutomationMouse(tag==6);return;}
 if(tag<1 || tag>4 || editor.get()!=prior || !editor->editing || editor->selected!=note || hash!=editor->hash)return;
 using M=mpe::Motion;
 if(editor->beginEnvelope({tag==1 ? M::ResetPoint : tag==2 ? M::Erase : tag==3 ? M::Insert : M::Straighten},h,p))editor->up(p);
}
static LRESULT CALLBACK pianoProc(HWND window,UINT msg,WPARAM w,LPARAM l,UINT_PTR,DWORD_PTR) {
 if(!editor || editor->piano!=window)return DefSubclassProc(window,msg,w,l);
 if(msg==WM_TIMER && w==overlayId) {
  const bool tracking=(GetAsyncKeyState(VK_LBUTTON)&0x8000)!=0 && GetAncestor(window,GA_ROOT)==GetForegroundWindow();
  if(editor->editing || (editor->hasPitch && editor->previewViewport.due(tracking))) {
   editor->syncViewport();
  }
  if(editor && editor->piano==window)editor->present();
  return 0;
 }
 if(msg==WM_MOUSEWHEEL || msg==WM_MOUSEHWHEEL || msg==WM_HSCROLL || msg==WM_VSCROLL) {
  if(editor->editing){editor->cancel();editor->release();}
  LRESULT result=DefSubclassProc(window,msg,w,l);
  if(editor && editor->piano==window && (editor->editing || editor->hasPitch)) {
   if(!editor->editing)editor->previewViewport.follow();
   editor->syncViewport();
   if(editor->editing)editor->redraw();
  }
  return result;
 }
 if(msg==WM_SIZE){editor->previewDirty=true;editor->redraw();}
 if(!editor->editing && msg!=WM_PAINT && msg!=WM_NCDESTROY) {
  switch(msg) {
   case WM_SIZE:
   case WM_LBUTTONDOWN:case WM_LBUTTONUP:case WM_RBUTTONUP:
     editor->previewViewport.request();break;
   case WM_MOUSEMOVE:
     if(w&MK_LBUTTON)editor->previewViewport.request();break;
  }
  return DefSubclassProc(window,msg,w,l);
 }
 switch(msg) {
  case WM_PAINT:{
   if(!editor->fallback)return DefSubclassProc(window,msg,w,l);
   HRGN update=CreateRectRgn(0,0,0,0);
   const bool paint=update && GetUpdateRgn(window,update,FALSE)>NULLREGION;
   LRESULT result=DefSubclassProc(window,msg,w,l);
   if(editor && editor->piano==window && editor->fallback && paint) {
    HDC dc=GetDC(window);
    if(dc) {
     RECT area{};GetClientRect(window,&area);
     {
      Gdiplus::Graphics graphics(dc);
      graphics.SetClip(update);
      editor->paint(graphics,area);
     }
     ReleaseDC(window,dc);
    }
   }
   if(update)DeleteObject(update);
   return result;
  }
  case WM_SETCURSOR:if(LOWORD(l)==HTCLIENT) {
   if(editor->captured){editor->cursor(editor->press);return TRUE;}
   if(GetCapture())break;
   POINT p{};GetCursorPos(&p);ScreenToClient(window,&p);
   if(editor->inGrid(p) || editor->toolAt(p)){editor->cursor(p);return TRUE;}
  }break;
  case WM_RBUTTONDOWN:case WM_RBUTTONDBLCLK:case WM_RBUTTONUP: {
   POINT p{GET_X_LPARAM(l),GET_Y_LPARAM(l)};
   if(msg!=WM_RBUTTONUP)editor->rightPressed=editor->inGrid(p);
   if(!editor->rightPressed)break;
   if(msg==WM_RBUTTONUP) {
    editor->rightPressed=false;
    if(editor->inGrid(p))
     envelopeMenu(window,p);
   }
   return 0;
  }
  case WM_LBUTTONDOWN:case WM_LBUTTONDBLCLK:{
   POINT p{GET_X_LPARAM(l),GET_Y_LPARAM(l)};
   if(editor->down(p,mouseMask(),msg==WM_LBUTTONDBLCLK))return 0;break;
  }
  case WM_MOUSEMOVE:
   if(editor->pressedTool || (!GetCapture() && editor->toolAt({GET_X_LPARAM(l),GET_Y_LPARAM(l)}))) {
    SetCursor(LoadCursor(nullptr,IDC_ARROW));return 0;
   }
   if(editor->captured){editor->move({GET_X_LPARAM(l),GET_Y_LPARAM(l)});return 0;}
   break;
  case WM_LBUTTONUP:if(editor->captured){editor->up({GET_X_LPARAM(l),GET_Y_LPARAM(l)});return 0;}break;
  case WM_CAPTURECHANGED:
   if(editor->captured){editor->captured=false;editor->pressedTool=0;editor->cancel();editor->redraw();}
   break;
  case WM_NCDESTROY:closeEditor();break;
 }
 return DefSubclassProc(window,msg,w,l);
}
static void closeEditor() {
 if(!editor)return;HWND piano=editor->piano;KillTimer(piano,overlayId);RemoveWindowSubclass(piano,pianoProc,overlayId);
 editor->vibratoTip.hide();editor->release();editor.reset();InvalidateRect(piano,nullptr,FALSE);
 RefreshToolbar2(0,command);RefreshToolbar2(32060,midiCommand);pitchActions.refresh();
}
static void refreshToolbars() {
 RefreshToolbar2(0,command);RefreshToolbar2(32060,midiCommand);pitchActions.refresh();
}
static void stopEditing() {
 if(!editor || !editor->editing)return;
 if(!previewAction.enabled){closeEditor();return;}
 editor->editing=false;editor->selectedPoint=-1;editor->rightPressed=false;
 editor->cancel();
 editor->release();
 editor->previewViewport.request();
 editor->redraw();
 refreshToolbars();
}
static int toggleState(int id) {
 if(previewAction.matches(id))return previewAction.enabled;
 if(id==command || id==midiCommand)return editor && editor->editing;
 return pitchActions.state(id,editor && editor->editing,editor && editor->smooth,editor && editor->vibrato,
                           editor && editor->segmentVibrato,editor && editor->snapPitch);
}
static bool attachEditor(HWND window,HWND piano,MediaItem_Take* take,ReaProject* project,bool editing) {
 auto next=std::make_unique<Editor>();
 next->window=window;next->piano=piano;next->take=take;next->project=project;next->editing=editing;
 if(!next->refresh() || !SetWindowSubclass(piano,pianoProc,overlayId,0))return false;
 editor=std::move(next);
 SetTimer(piano,overlayId,16,nullptr);
 return true;
}
static bool onAction(KbdSectionInfo*,int id,int,int,int,HWND) {
 if(previewAction.matches(id)) {
  previewAction.toggle();
  if(!previewAction.enabled && editor && !editor->editing)closeEditor();
  return true;
 }
 int tool=pitchActions.key(id);
 if(!tool && id!=command && id!=midiCommand)return false;
 if(!tool && editor && editor->editing){stopEditing();return true;}
 HWND window=MIDIEditor_GetActive();auto take=window ? MIDIEditor_GetTake(window) : nullptr;HWND piano=window ? GetDlgItem(window,1001) : nullptr;
 auto project=EnumProjects(-1,nullptr,0);
 if(editor && (editor->window!=window || editor->take!=take || editor->project!=project))closeEditor();
 if(tool && editor && editor->editing) {
  if(!editor->refresh()){closeEditor();return true;}
  SetFocus(piano);editor->useTool(tool);return true;
 }
 if(tool=='0')return true;
 if(!take || !piano){message("Open the built-in MIDI piano roll before enabling MPE editing.");return true;}
 bool ready;
 if(editor){
  editor->editing=true;editor->modelLoaded=false;editor->hash[0]=0;
  ready=editor->refresh();
 }else ready=attachEditor(window,piano,take,project,true);
 if(!ready){closeEditor();message("Could not attach to the native MIDI piano roll. Use standard piano-roll mode.");return true;}
 if(tool) {
  SetFocus(piano);
  if(tool!='N' || !editor->snapPitch)editor->useTool(tool);
 }
 editor->redraw();refreshToolbars();return true;
}
static void tick() {
 static mpe::PitchResetSync sync;
 sync.poll(host,(GetAsyncKeyState(VK_LBUTTON)&0x8000)!=0 || (editor && (!editor->points.empty() || editor->handle>=0)));
 static DWORD last=0;DWORD now=GetTickCount();
 if(now-last<100)return;
 last=now;
 auto project=EnumProjects(-1,nullptr,0);
 auto window=MIDIEditor_GetActive();
 auto take=window ? MIDIEditor_GetTake(window) : nullptr;
 bool valid=take && IsWindowVisible(window) && ValidatePtr2(project,take,"MediaItem_Take*");
 if(editor && (!valid || editor->window!=window || editor->take!=take || editor->project!=project))closeEditor();
 if(!valid)return;
 if(!editor){
  if(!previewAction.enabled)return;
  auto piano=GetDlgItem(window,1001);
  if(!piano || !attachEditor(window,piano,take,project,false))return;
 }
 if(!editor->refresh())closeEditor();
}
extern "C" REAPER_PLUGIN_DLL_EXPORT int REAPER_PLUGIN_ENTRYPOINT(REAPER_PLUGIN_HINSTANCE,reaper_plugin_info_t* rec) {
 if(!rec){if(host)host->Register("-timer",reinterpret_cast<void*>(tick));closeEditor();if(gdiplusToken){Gdiplus::GdiplusShutdown(gdiplusToken);gdiplusToken=0;}if(keyboardHook)UnhookWindowsHookEx(keyboardHook);keyboardHook=nullptr;if(host){host->Register("-hookcommand2",reinterpret_cast<void*>(onAction));host->Register("-toggleaction",reinterpret_cast<void*>(toggleState));pitchActions.uninstall(host);previewAction.uninstall(host);host->Register("-gaccel",&action);host->Register("-custom_action",&midiAction);}mpe::loadThemeCursor=nullptr;host=nullptr;return 0;}
 if(rec->caller_version!=REAPER_PLUGIN_VERSION || REAPERAPI_LoadAPI(rec->GetFunc))return 0;host=rec;
 Gdiplus::GdiplusStartupInput graphicsInput;
 if(Gdiplus::GdiplusStartup(&gdiplusToken,&graphicsInput,nullptr)!=Gdiplus::Ok){host=nullptr;return 0;}
 keyboardHook=SetWindowsHookEx(WH_GETMESSAGE,keyboard,nullptr,GetCurrentThreadId());if(!keyboardHook){if(gdiplusToken)Gdiplus::GdiplusShutdown(gdiplusToken);gdiplusToken=0;host=nullptr;return 0;}
 command=host->Register("command_id",const_cast<char*>("MPE_DRAW_ONE_NOTE"));action.accel.cmd=static_cast<WORD>(command);action.desc="MPE: Toggle per-note pitch editing";
 host->Register("gaccel",&action);midiCommand=host->Register("custom_action",&midiAction);
 mpe::loadThemeCursor=reinterpret_cast<mpe::ThemeCursorLoader>(host->GetFunc("LoadThemeCursor"));
 previewAction.install(host);pitchActions.install(host);
 host->Register("hookcommand2",reinterpret_cast<void*>(onAction));host->Register("toggleaction",reinterpret_cast<void*>(toggleState));host->Register("timer",reinterpret_cast<void*>(tick));return 1;
}
