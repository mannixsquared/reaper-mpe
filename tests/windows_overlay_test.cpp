// Exercise the real editor, timer presentation and subclass against an
// isolated native piano roll. The test does not require REAPER or a screen grab.
#include "plugin_win.cpp"
#include <cassert>
#include <iostream>

namespace mpe {
struct OverlayTest {
 static std::vector<DWORD> snapshot(const WindowsOverlay& layer) {
  assert(layer.pixels);
  auto pixels=static_cast<const DWORD*>(layer.pixels);
  return {pixels,pixels+size_t(layer.size.cx)*layer.size.cy};
 }
};
}

static int rulerEvents=0;
static LRESULT CALLBACK nativeRuler(HWND window,UINT msg,WPARAM w,LPARAM l,UINT_PTR,DWORD_PTR) {
 if(msg==WM_RBUTTONDOWN || msg==WM_RBUTTONUP){++rulerEvents;return 0;}
 if(msg==WM_LBUTTONDOWN){SetCapture(window);++rulerEvents;return 0;}
 if(msg==WM_MOUSEMOVE && (w&MK_LBUTTON)){++rulerEvents;return 0;}
 if(msg==WM_LBUTTONUP){++rulerEvents;ReleaseCapture();return 0;}
 return DefSubclassProc(window,msg,w,l);
}
static int transport=0;
static int playState(ReaProject*) {return transport;}
static void refreshToolbar(int,int) {}

int main() {
 assert(Editor::cursorFor(mpe::Motion::Curve)==LoadCursor(nullptr,IDC_SIZEWE));
 mpe::loadThemeCursor=[](void* module,const char* resource,const char* name) -> HCURSOR {
  assert(!module && !resource && !strcmp(name,"env_addpt"));
  return LoadCursor(nullptr,IDC_IBEAM);
 };
 assert(Editor::cursorFor(mpe::Motion::Insert)==LoadCursor(nullptr,IDC_IBEAM));
 mpe::loadThemeCursor=nullptr;
 Gdiplus::GdiplusStartupInput startup;
 assert(Gdiplus::GdiplusStartup(&gdiplusToken,&startup,nullptr)==Gdiplus::Ok);
 HWND piano=CreateWindowExW(0,L"STATIC",L"",WS_POPUP,0,0,800,300,nullptr,nullptr,GetModuleHandleW(nullptr),nullptr);
 assert(piano);
 // Windows can discard invalidations for a hidden window. Exercise the
 // update region used by the fallback on a visible, non-activating host.
 ShowWindow(piano,SW_SHOWNOACTIVATE);
 UpdateWindow(piano);
 assert(IsWindowVisible(piano));
 editor=std::make_unique<Editor>();
 editor->piano=piano;
 editor->view={0,1,67,12,0,0};
 editor->notes.push_back({0,1,60,60,740,false,false});
 editor->events.push_back({0,1,8704,0,60,0,false});
 editor->reindex();
 assert(SetWindowSubclass(piano,nativeRuler,1,0));
 assert(SetWindowSubclass(piano,pianoProc,overlayId,0));
 // A native ruler drag captures the same window used by the overlay.
 // The entire gesture, including release, must reach REAPER.
 editor->view.lanesHeight=80;
 assert(!editor->inGrid({400,61}) && editor->inGrid({400,62}));
 assert(!editor->inGrid({-1,110}) && !editor->inGrid({790,110}));
 assert(editor->inGrid({300,203}) && !editor->inGrid({300,204}));
 auto clickBar=[&](int x){
  SendMessageW(piano,WM_LBUTTONDOWN,MK_LBUTTON,MAKELPARAM(x,12));
  SendMessageW(piano,WM_LBUTTONUP,0,MAKELPARAM(x,12));
  assert(!editor->captured && !editor->pressedTool && GetCapture()!=piano);
 };
 assert(!editor->toolAt({5,12}) && !editor->toolAt({590,12}) && !editor->toolAt({230,29}));
 assert(editor->toolAt({60,12})=='F' && editor->toolAt({550,12})==27);
 clickBar(60);assert(!editor->smooth);
 clickBar(150);assert(editor->smooth);
 clickBar(15);assert(editor->folded && !editor->toolAt({30,12}));
 assert(!rulerEvents);
 SendMessageW(piano,WM_LBUTTONDOWN,MK_LBUTTON,MAKELPARAM(300,12));
 assert(GetCapture()==piano && !editor->captured);
 SendMessageW(piano,WM_MOUSEMOVE,MK_LBUTTON,MAKELPARAM(310,80));
 SendMessageW(piano,WM_LBUTTONUP,0,MAKELPARAM(320,80));
 assert(rulerEvents==3 && GetCapture()!=piano);
 clickBar(15);assert(!editor->folded);
 SendMessageW(piano,WM_LBUTTONDOWN,MK_LBUTTON,MAKELPARAM(640,12));
 SendMessageW(piano,WM_MOUSEMOVE,MK_LBUTTON,MAKELPARAM(310,12));
 SendMessageW(piano,WM_LBUTTONUP,0,MAKELPARAM(60,12));
 assert(rulerEvents==6 && editor->smooth && GetCapture()!=piano);
 SendMessageW(piano,WM_LBUTTONDOWN,MK_LBUTTON,MAKELPARAM(350,240));
 SendMessageW(piano,WM_MOUSEMOVE,MK_LBUTTON,MAKELPARAM(350,252));
 SendMessageW(piano,WM_LBUTTONUP,0,MAKELPARAM(350,252));
 assert(rulerEvents==9 && GetCapture()!=piano && !editor->captured);
 SendMessageW(piano,WM_RBUTTONDOWN,MK_RBUTTON,MAKELPARAM(300,240));
 SendMessageW(piano,WM_RBUTTONUP,0,MAKELPARAM(300,100));
 assert(rulerEvents==11 && !editor->rightPressed);
 RemoveWindowSubclass(piano,nativeRuler,1);
 editor->theme.accent={26,188,152};
 editor->present();
 HWND layer=GetWindow(piano,GW_CHILD);
 assert(layer && !editor->fallback);
 auto styles=GetWindowLongPtrW(layer,GWL_EXSTYLE);
 assert((styles&WS_EX_LAYERED) && (styles&WS_EX_TRANSPARENT) && (styles&WS_EX_NOACTIVATE));
 auto before=mpe::OverlayTest::snapshot(editor->overlay);
 assert(before.size()==800*300);
 assert(before[10*800+10]!=0 && before[240*800+10]==0);
 assert(!before[10*800+590] && !before[29*800+10]);
 assert(before[180*800+10]==0); // no toolbar covering the bottom notes
 editor->selected=0;editor->redraw();editor->present();
 auto normal=mpe::OverlayTest::snapshot(editor->overlay);
 assert(normal[116*800+60]==0xffffffff);
 assert((normal[116*800+57]&0xff)>200);
 assert((normal[116*800+56]>>24)>0 && !(normal[116*800+56]&0xffffff));
 assert(!normal[116*800+55]);
 editor->selectedPoint=0;editor->redraw();editor->present();
 assert(mpe::OverlayTest::snapshot(editor->overlay)[116*800+60]==0xff000000);
 editor->theme.handles=mpe::HandleSizes::scaled(2,0.5);editor->redraw();editor->present();
 assert(mpe::OverlayTest::snapshot(editor->overlay)[116*800+57]==0xff000000);
 editor->theme.handles={};
 editor->selectedPoint=-1;editor->selected=-1;editor->redraw();editor->present();
 assert((before[116*800+100]>>24)>0);  // +3 semitone pitch line
 assert(before[150*800+100]==0);        // native background shows through

 // Simulate successive narrow direct playhead restores and partial paints.
 HDC dc=GetDC(piano);assert(dc);
 for(int x=60;x<700;x+=7) {
  assert(PatBlt(dc,x,0,2,300,WHITENESS));
  RECT strip{x,0,x+2,300};
  assert(InvalidateRect(piano,&strip,FALSE));
  SendMessageW(piano,WM_PAINT,0,0);
  editor->present();
 }
 ReleaseDC(piano,dc);
 assert(!editor->dirty && GetWindow(piano,GW_CHILD)==layer);
 assert(before==mpe::OverlayTest::snapshot(editor->overlay));

 // Resize, switch to passive mode, and remove the last bend.
 assert(SetWindowPos(piano,nullptr,0,0,700,250,SWP_NOMOVE|SWP_NOZORDER|SWP_NOACTIVATE));
 editor->editing=false;editor->redraw();editor->present();
 auto passive=mpe::OverlayTest::snapshot(editor->overlay);
 assert(passive.size()==700*250 && passive[10*700+10]==0);
 assert((passive[116*700+100]>>24)>0 && (passive[116*700+100]>>24)<255);
 editor->events.clear();editor->reindex();editor->redraw();editor->present();
 assert(!GetWindow(piano,GW_CHILD));

 // A host without layered children must get a final clean repaint on stop.
 GetPlayStateEx=playState;
 editor->fallback=true;editor->editing=true;
 for(int state:{1,0,0}) {
  transport=state;editor->lastRepair=GetTickCount()-101;
  assert(ValidateRect(piano,nullptr));
  assert(!GetUpdateRect(piano,nullptr,FALSE));
  bool expect=transport || editor->wasPlaying;
  editor->present();
  assert(editor->wasPlaying==bool(state));
  assert(bool(GetUpdateRect(piano,nullptr,FALSE))==expect);
 }
 RefreshToolbar2=refreshToolbar;
 closeEditor();
 assert(!editor && DestroyWindow(piano));
 Gdiplus::GdiplusShutdown(gdiplusToken);
 std::cout<<"Windows playback overlay, partial paints, resize, preview and stop repaint passed.\n";
}
