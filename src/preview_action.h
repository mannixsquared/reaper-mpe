#pragma once
#include "reaper_api.h"
#include <cstring>

namespace mpe {
// Both action lists control one user preference, independent of edit mode.
class PreviewAction {
 static constexpr const char* title="MPE: Toggle faint pitch curves when not editing";
 static constexpr const char* section="REAPER_MPE_Editor";
 static constexpr const char* key="ShowPitchPreview";
 custom_action_register_t mainAction{0,"MPE_TOGGLE_PITCH_PREVIEW",title,nullptr};
 custom_action_register_t midiAction{32060,"MPE_TOGGLE_PITCH_PREVIEW_MIDI",title,nullptr};
 int mainId=0,midiId=0;
public:
 bool enabled=true;
 void install(reaper_plugin_info_t* host) {
   const char* saved=GetExtState(section,key);
   enabled=!saved || std::strcmp(saved,"0")!=0;
   mainId=host->Register("custom_action",&mainAction);
   midiId=host->Register("custom_action",&midiAction);
 }
 void uninstall(reaper_plugin_info_t* host) {
   if(mainId)host->Register("-custom_action",&mainAction);
   if(midiId)host->Register("-custom_action",&midiAction);
   mainId=midiId=0;
 }
 bool matches(int id) const {return id>0 && (id==mainId || id==midiId);}
 void toggle() {
   enabled=!enabled;
   SetExtState(section,key,enabled ? "1" : "0",true);
   if(mainId)RefreshToolbar2(mainAction.uniqueSectionId,mainId);
   if(midiId)RefreshToolbar2(midiAction.uniqueSectionId,midiId);
 }
};
}
