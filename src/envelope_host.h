#pragma once
#include "reaper_api.h"
#include "envelope_mouse.h"
namespace mpe {
// Optional host extension, absent from the generated ReaScript API header.
// Null module/resource requests REAPER's own named default or user override.
// The returned cursor belongs to REAPER (NSCursor on SWELL, HCURSOR on Win32).
using ThemeCursorLoader=HCURSOR (*)(void*,const char*,const char*);
inline ThemeCursorLoader loadThemeCursor=nullptr;
inline HCURSOR themeCursor(Motion motion) {
 return loadThemeCursor ? loadThemeCursor(nullptr,nullptr,cursorName(motion)) : nullptr;
}
inline bool automationMouse() {
 const char* value=GetExtState("REAPER_MPE_Editor","EnvelopeMouse");
 return value && std::string_view(value)=="1";
}
inline void setAutomationMouse(bool on) {
 SetExtState("REAPER_MPE_Editor","EnvelopeMouse",on ? "1" : "0",true);
}
inline Binding hostMouse(Hit hit,bool twice,int flags,bool smooth) {
 return resolveMouse(hit,twice,automationMouse(),flags,smooth,[](const char* context,int mask){
   char action[128]{};
   GetMouseModifier(context,mask,action,sizeof(action));
   return mouseId(action);
 });
}
inline Motion hoverMotion(Hit h,int flags,bool smooth,bool vibrato) {
 // Both vibrato gestures adjust two parameters with a single drag.
 return vibrato ? Motion::Move : hostMouse(h,false,flags,smooth).motion;
}
inline double gridTick(HWND editor,MediaItem_Take* take,double tick) {
 if(MIDIEditor_GetSetting_int(editor,"snap_enabled")!=1)return tick;
 double swing=0,qn=MIDI_GetGrid(take,&swing,nullptr);
 double start=MIDI_GetPPQPos_StartOfMeasure(take,tick);
 double end=MIDI_GetPPQPos_EndOfMeasure(take,tick);
 double step=MIDI_GetPPQPosFromProjQN(take,MIDI_GetProjQNFromPPQPos(take,start)+qn)-start;
 return nearestGrid(tick,start,end,step,swing);
}
}
