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

static int transport=0;
static int playState(ReaProject*) {return transport;}
static void refreshToolbar(int,int) {}

int main() {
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
 assert(SetWindowSubclass(piano,pianoProc,overlayId,0));
 editor->present();
 HWND layer=GetWindow(piano,GW_CHILD);
 assert(layer && !editor->fallback);
 auto styles=GetWindowLongPtrW(layer,GWL_EXSTYLE);
 assert((styles&WS_EX_LAYERED) && (styles&WS_EX_TRANSPARENT) && (styles&WS_EX_NOACTIVATE));
 auto before=mpe::OverlayTest::snapshot(editor->overlay);
 assert(before.size()==800*300);
 assert((before[10*800+10]>>24)==255); // toolbar
 assert((before[116*800+100]>>24)>0);  // +3 semitone pitch line
 assert(before[200*800+100]==0);        // native background shows through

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
