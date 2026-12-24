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
static int command,midiCommand;
static gaccel_register_t action{};
static custom_action_register_t midiAction{32060,"MPE_DRAW_PITCH_TOGGLE_MIDI","MPE: Toggle per-note pitch editing",nullptr};
static constexpr UINT_PTR overlayId=0x4d5045;
static void closeEditor();
static void stopEditing();
static void message(const char* text) {ShowMessageBox(text,"MPE pitch editor",0);}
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
 bool used[16]{},smooth=false,vibrato=false,dragging=false,pending=false;
 int segment=-1;double pressTension=0;std::vector<mpe::CurveState> curveStates;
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
 int bottom() const {RECT r{};GetClientRect(piano,&r);return std::max(62,int(r.bottom)-view.lanesHeight-16);}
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
  if(!points.empty() || handle>=0)return true;
  if(!ValidatePtr2(project,take,"MediaItem_Take*"))return false;
  int state=GetProjectStateChangeCount(project);
  if(modelLoaded && state==revision)return true;
  if(editing && !layout())return false;
  char current[128]{};if(!MIDI_GetHash(take,false,current,sizeof(current)))return false;
  if(strcmp(current,hash)) {
   notes.clear();events.clear();std::fill(used,used+16,false);selected=-1;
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
  std::vector<mpe::Bend> samples;
  for(int i=0;i<=512;++i){double f=i/512.0,t=std::min(n.start+f*(n.end-n.start),std::max(n.start,n.end-1));samples.push_back({f,int(std::lround(mpe::channelValueAt(data(n),t)))});}
  cachedNodes=mpe::handles(samples,20,smooth);cachedNote=n.index;nodeHash=hash;cachedSmooth=smooth;return cachedNodes;
 }
 std::vector<mpe::Bend> drawn(const mpe::Note& n) {
  if(vibrato)return mpe::vibratoCurve(vibratoState,n,{depth,rate,start,ramp},
    [&](double t){return MIDI_GetProjTimeFromPPQPos(take,t);},[&](double t){return MIDI_GetPPQPosFromProjTime(take,t);});
  std::vector<mpe::Point> timed;for(auto p:points)timed.push_back({ppq(p.x),p.y});
  return mpe::gesture(timed,n.start,n.end,y(n.pitch),smooth,view.rowHeight,snapPitch);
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
  bool controlled=!vibrato && (handle>=0 || (smooth && !points.empty()));
  auto bends=controlled ? mpe::midiHandleCurve(input,smooth,n.start,n.end)
                        : mpe::splicePitch(n,data(n),input);
  if(target!=n.channel)for(auto& b:bends)b.retained=false;
  int expected=int(notes.size());std::vector<char> backup;
  if(!readRaw(backup,expected)){message("Could not obtain a complete MIDI snapshot; no edit made.");return;}
  auto finalNodes=controlled ? input : mpe::handles(bends,20,smooth);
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
   MIDI_GetHash(take,false,hash,sizeof(hash));cachedNodes=std::move(finalNodes);cachedNote=n.index;nodeHash=hash;cachedSmooth=smooth;
  }
  cancel();UpdateArrange();revision=GetProjectStateChangeCount(project);redraw();
  if(!ok){revision=-1;hash[0]=0;refresh();message(restored ? "Edit rejected; validated MIDI snapshot restored." : "Restoration could not be verified. Disable MPE editing and use Undo.");}
 }
 void cancel() {points.clear();nodes.clear();handle=-1;segment=-1;dragging=false;pending=false;}
 void paintPreview(Gdiplus::Graphics& graphics) {
  if(!hasPitch || view.zoom<=0 || !gdiplusToken)return;
  RECT area{};GetClientRect(piano,&area);
  const int limit=bottom();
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
  graphics.SetClip(Gdiplus::Rect(0,62,area.right,std::max(0,limit-62)),Gdiplus::CombineModeIntersect);
  graphics.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
  Gdiplus::Pen normal(Gdiplus::Color(87,0,0,0)),muted(Gdiplus::Color(46,0,0,0));
  graphics.DrawPath(&normal,previewPaths[0].get());
  graphics.DrawPath(&muted,previewPaths[1].get());
 }
 void paint(Gdiplus::Graphics& graphics,const RECT& area) {
  if(!editing){paintPreview(graphics);return;}
  auto saved=graphics.Save();
  graphics.SetClip(Gdiplus::Rect(0,62,int(area.right),bottom()-62),Gdiplus::CombineModeIntersect);
  graphics.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
  Gdiplus::Pen pen(Gdiplus::Color(255,0,0,0),1.5f);
  Gdiplus::SolidBrush white(Gdiplus::Color(255,255,255,255));
  std::vector<Gdiplus::PointF> line;
  for(const auto& n:notes) {
   double left=x(n.start),right=x(n.end),base=y(n.pitch);
   if(right<0 || left>area.right || base<62 || base>bottom())continue;
   std::vector<mpe::Bend> preview;
   if(n.index==selected && dragging)preview=handle>=0 ? mpe::handleCurve(nodes,smooth) : drawn(n);
   line.clear();
   auto vertex=[&](double xx,double value){line.emplace_back(float(xx),float(base-(value-8192)/8192.0*48*view.rowHeight));};
   if(!preview.empty())mpe::drawStroke(n,data(n),preview,area.right,
     [&](double t){return x(t);},[&](double pos){return ppq(pos);},vertex);
   else {
    double lo=std::max(0.0,left),hi=std::min(double(area.right),right);
    int samples=std::clamp(int(hi-lo),2,1600);
    for(int i=0;i<=samples;++i){double xx=lo+(hi-lo)*i/samples;vertex(xx,mpe::noteValueAt(data(n),n,ppq(xx)));}
   }
   if(line.size()>1)graphics.DrawLines(&pen,line.data(),int(line.size()));
   if(n.index==selected && (!vibrato || segmentVibrato) && (!dragging || handle>=0 || vibrato)) {
    bool anchored=vibrato && !vibratoState.anchors.empty() && vibratoState.channel==n.channel &&
                  vibratoState.pitch==n.pitch && vibratoState.begin==n.start && vibratoState.end==n.end;
    for(auto b:anchored ? vibratoState.anchors : controls(n)) {
     float xx=float(x(n.start+b.fraction*(n.end-n.start))),yy=float(base-(b.value-8192)/8192.0*48*view.rowHeight);
     graphics.FillEllipse(&white,xx-4,yy-4,8.f,8.f);
     graphics.DrawEllipse(&pen,xx-4,yy-4,8.f,8.f);
    }
   }
  }
  graphics.Restore(saved);
  Gdiplus::SolidBrush background(Gdiplus::Color(255,20,20,20)),accent(Gdiplus::Color(255,255,165,0));
  graphics.FillRectangle(&background,6,2,618,vibrato ? 54 : 27);
  Gdiplus::Font font(L"Segoe UI",12.f,Gdiplus::FontStyleRegular,Gdiplus::UnitPixel);
  graphics.SetTextRenderingHint(Gdiplus::TextRenderingHintAntiAliasGridFit);
  auto label=[&](const wchar_t* text,int xx,bool active,int yy=7){
   graphics.DrawString(text,-1,&font,Gdiplus::PointF(float(xx),float(yy)),active ? &accent : &white);
  };
  label(L"Freehand [F]",14,!smooth && !vibrato);label(L"Smooth [S]",112,smooth && !vibrato);label(L"Flat [0]",208,false);
  label(L"Vibrato [V]",274,vibrato && !segmentVibrato);label(L"Segment [G]",365,vibrato && segmentVibrato);
  label(L"Snap [N]",466,snapPitch);label(L"Off [Esc]",548,false);
  if(vibrato){
   wchar_t text[160];
   std::swprintf(text,160,L"%ls vibrato / %.1f Hz / %.0f cents / Start %.0f%% / Ramp %.0f%% / Shift-drag for timing",segmentVibrato ? L"Segment" : L"Note",rate,depth,start*100,ramp*100);
   label(text,14,false,33);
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
 bool down(POINT p,bool alt,bool twice) {
  SetFocus(piano);
  if(p.y<30 && p.x>=6 && p.x<624) {
   UINT tool=p.x<108 ? 'F' : p.x<204 ? 'S' : p.x<270 ? '0' : p.x<358 ? 'V' :
             p.x<459 ? 'G' : p.x<541 ? 'N' : VK_ESCAPE;
   return key(tool);
  }
  if(p.y<62 || p.y>=bottom())return false;
  if(GetProjectStateChangeCount(project)!=revision && !refresh())return true;
  cancel();auto n=active();
  if(n && !vibrato) {
   auto controlsNow=controls(*n);int nearby=-1;
   for(size_t i=0;i<controlsNow.size();++i){auto b=controlsNow[i];if(std::hypot(p.x-x(n->start+b.fraction*(n->end-n->start)),p.y-y(n->pitch)+(b.value-8192)/8192.0*48*view.rowHeight)<=7){nearby=int(i);break;}}
   if(alt) {
    if(nearby>0 && nearby+1<int(controlsNow.size())){controlsNow.erase(controlsNow.begin()+nearby);nodes=controlsNow;handle=0;strcpy_s(dragHash,hash);commit(nodes);}return true;
   }
   if(nearby>=0){nodes=controlsNow;handle=nearby;press=p;strcpy_s(dragHash,hash);SetCapture(piano);return true;}
   double curveY=y(n->pitch)-(mpe::noteValueAt(data(*n),*n,ppq(p.x))-8192)/8192.0*48*view.rowHeight;
   if(!twice && smooth && std::abs(p.y-curveY)<=7 && p.x>x(n->start) && p.x<x(n->end)) {
    double f=(ppq(p.x)-n->start)/(n->end-n->start);auto at=std::upper_bound(controlsNow.begin(),controlsNow.end(),f,[](double value,auto b){return value<b.fraction;});
    segment=std::clamp(int(at-controlsNow.begin())-1,0,int(controlsNow.size())-2);nodes=controlsNow;handle=0;pressTension=nodes[segment].tension;press=p;strcpy_s(dragHash,hash);SetCapture(piano);return true;
   }
   if(twice && controlsNow.size()<64 && p.x>x(n->start) && p.x<x(n->end)) {
    double f=(ppq(p.x)-n->start)/(n->end-n->start);auto at=std::lower_bound(controlsNow.begin(),controlsNow.end(),f,[](auto b,double t){return b.fraction<t;});
    if((at!=controlsNow.end() && std::abs(at->fraction-f)<0.0001) || (at!=controlsNow.begin() && std::abs((at-1)->fraction-f)<0.0001))return true;
    int i=int(at-controlsNow.begin()),value=std::clamp(mpe::pitchValue((y(n->pitch)-p.y)/view.rowHeight,snapPitch),0,16383);controlsNow.insert(at,{f,value});nodes=controlsNow;handle=i;press=p;pending=twice;strcpy_s(dragHash,hash);SetCapture(piano);redraw();return true;
   }
  }
  if(alt)return true;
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
   timingDrag=(GetKeyState(VK_SHIFT)&0x8000)!=0;pressStart=start;pressRamp=ramp;
  }
  press=p;pressDepth=depth;pressRate=rate;points={{double(p.x),double(p.y)}};SetCapture(piano);redraw();return true;
 }
 void move(POINT p) {
  if(points.empty() && handle<0)return;
  if(!dragging && std::hypot(double(p.x-press.x),double(p.y-press.y))<3)return;
  dragging=true;auto n=active();if(!n)return;
  if(vibrato && timingDrag){start=std::clamp(pressStart+(p.x-press.x)/std::max(1.0,x(n->start+vibratoState.right()*(n->end-n->start))-x(n->start+vibratoState.left()*(n->end-n->start))),0.0,1.0);ramp=std::clamp(pressRamp+(press.y-p.y)/200.0,0.0,1.0);}
  else if(vibrato){depth=std::clamp(pressDepth+(press.y-p.y)/view.rowHeight*100,0.0,200.0);rate=std::clamp(pressRate+(p.x-press.x)/80.0,2.0,10.0);}
  else if(handle>=0){int value=mpe::pitchValue((y(n->pitch)-p.y)/view.rowHeight,snapPitch);if(segment>=0){double delta=nodes[segment+1].value-nodes[segment].value;nodes[segment].tension=std::clamp(pressTension+(press.y-p.y)/80.0*(delta<0 ? -1 : 1),-1.0,1.0);}else mpe::moveHandle(nodes,handle,(ppq(p.x)-n->start)/(n->end-n->start),value);}
  else {double xx=std::clamp(double(p.x),x(n->start),x(n->end));if(!points.empty() && xx==points.back().x)points.back()={xx,double(p.y)};else points.push_back({xx,double(p.y)});if(points.size()>4096){std::vector<mpe::Point> compact;for(size_t i=0;i+1<points.size();i+=2)compact.push_back(points[i]);compact.push_back(points.back());points.swap(compact);}}
  redraw();
 }
 void up() {auto n=active();if(n && (dragging || pending || (vibrato && !points.empty()))){auto bends=handle>=0 ? nodes : drawn(*n);commit(bends);}cancel();if(GetCapture()==piano)ReleaseCapture();redraw();}
 void flat(){if(active()){strcpy_s(dragHash,hash);commit({{0,8192},{1,8192}});}}
 bool key(UINT key) {
  if(GetKeyState(VK_MENU)<0)return false;
  if(GetKeyState(VK_CONTROL)<0){if(key!='Z')return false;cancel();if(GetKeyState(VK_SHIFT)<0)Undo_DoRedo2(project);else Undo_DoUndo2(project);refresh();return true;}
  if(key==VK_ESCAPE){stopEditing();return true;}
  if((!points.empty() || handle>=0) && (key=='V' || key=='G' || key=='F' || key=='S' || key=='0'))return true;
  if(key=='F'){smooth=false;vibrato=false;}else if(key=='S'){smooth=true;vibrato=false;}else if(key=='V' || key=='G'){vibrato=true;segmentVibrato=key=='G';}
  else if(key=='N')snapPitch=!snapPitch;
  else if(key=='0'){vibrato=false;flat();}else return false;redraw();return true;
 }
};
static std::unique_ptr<Editor> editor;
static std::array<bool,256> held{};
static LRESULT CALLBACK keyboard(int code,WPARAM removed,LPARAM param) {
 if(code>=0 && removed==PM_REMOVE) {
  auto msg=reinterpret_cast<MSG*>(param);UINT key=UINT(msg->wParam);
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
  if(editor->editing)editor->cancel();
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
  case WM_SETCURSOR:if(LOWORD(l)==HTCLIENT){POINT p{};GetCursorPos(&p);ScreenToClient(window,&p);if(p.y>=62 && p.y<editor->bottom()){SetCursor(LoadCursor(nullptr,IDC_CROSS));return TRUE;}}break;
  case WM_LBUTTONDOWN:case WM_LBUTTONDBLCLK:{POINT p{GET_X_LPARAM(l),GET_Y_LPARAM(l)};if(editor->down(p,GetKeyState(VK_MENU)<0,msg==WM_LBUTTONDBLCLK))return 0;break;}
  case WM_MOUSEMOVE:if(GetCapture()==window){editor->move({GET_X_LPARAM(l),GET_Y_LPARAM(l)});return 0;}break;
  case WM_LBUTTONUP:if(GetCapture()==window){editor->up();return 0;}break;
  case WM_CAPTURECHANGED:editor->cancel();editor->redraw();break;
  case WM_NCDESTROY:closeEditor();break;
 }
 return DefSubclassProc(window,msg,w,l);
}
static void closeEditor() {
 if(!editor)return;HWND piano=editor->piano;KillTimer(piano,overlayId);RemoveWindowSubclass(piano,pianoProc,overlayId);
 if(GetCapture()==piano)ReleaseCapture();editor.reset();InvalidateRect(piano,nullptr,FALSE);
 RefreshToolbar2(0,command);RefreshToolbar2(32060,midiCommand);
}
static void refreshToolbars() {
 RefreshToolbar2(0,command);RefreshToolbar2(32060,midiCommand);
}
static void stopEditing() {
 if(!editor || !editor->editing)return;
 if(!previewAction.enabled){closeEditor();return;}
 editor->editing=false;
 editor->cancel();
 if(GetCapture()==editor->piano)ReleaseCapture();
 editor->previewViewport.request();
 editor->redraw();
 refreshToolbars();
}
static int toggleState(int id) {
 if(previewAction.matches(id))return previewAction.enabled;
 return id==command || id==midiCommand ? (editor && editor->editing ? 1 : 0) : -1;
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
 if(id!=command && id!=midiCommand)return false;
 if(editor && editor->editing){stopEditing();return true;}
 HWND window=MIDIEditor_GetActive();auto take=window ? MIDIEditor_GetTake(window) : nullptr;HWND piano=window ? GetDlgItem(window,1001) : nullptr;
 if(!take || !piano){message("Open the built-in MIDI piano roll before enabling MPE editing.");return true;}
 auto project=EnumProjects(-1,nullptr,0);
 if(editor && (editor->window!=window || editor->take!=take || editor->project!=project))closeEditor();
 bool ready;
 if(editor){
  editor->editing=true;editor->modelLoaded=false;editor->hash[0]=0;
  ready=editor->refresh();
 }else ready=attachEditor(window,piano,take,project,true);
 if(!ready){closeEditor();message("Could not attach to the native MIDI piano roll. Use standard piano-roll mode.");return true;}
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
 if(!rec){if(host)host->Register("-timer",reinterpret_cast<void*>(tick));closeEditor();if(gdiplusToken){Gdiplus::GdiplusShutdown(gdiplusToken);gdiplusToken=0;}if(keyboardHook)UnhookWindowsHookEx(keyboardHook);keyboardHook=nullptr;if(host){host->Register("-hookcommand2",reinterpret_cast<void*>(onAction));host->Register("-toggleaction",reinterpret_cast<void*>(toggleState));previewAction.uninstall(host);host->Register("-gaccel",&action);host->Register("-custom_action",&midiAction);}host=nullptr;return 0;}
 if(rec->caller_version!=REAPER_PLUGIN_VERSION || REAPERAPI_LoadAPI(rec->GetFunc))return 0;host=rec;
 Gdiplus::GdiplusStartupInput graphicsInput;
 if(Gdiplus::GdiplusStartup(&gdiplusToken,&graphicsInput,nullptr)!=Gdiplus::Ok){host=nullptr;return 0;}
 keyboardHook=SetWindowsHookEx(WH_GETMESSAGE,keyboard,nullptr,GetCurrentThreadId());if(!keyboardHook){if(gdiplusToken)Gdiplus::GdiplusShutdown(gdiplusToken);gdiplusToken=0;host=nullptr;return 0;}
 command=host->Register("command_id",const_cast<char*>("MPE_DRAW_ONE_NOTE"));action.accel.cmd=static_cast<WORD>(command);action.desc="MPE: Toggle per-note pitch editing";
 host->Register("gaccel",&action);midiCommand=host->Register("custom_action",&midiAction);
 previewAction.install(host);
 host->Register("hookcommand2",reinterpret_cast<void*>(onAction));host->Register("toggleaction",reinterpret_cast<void*>(toggleState));host->Register("timer",reinterpret_cast<void*>(tick));return 1;
}
