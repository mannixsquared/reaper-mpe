#pragma once
#include "reaper_api.h"
#include <cstdio>

namespace mpe {
// Tool buttons are ordinary MIDI editor actions. Do not edit the user's
// toolbar configuration at plugin load or undo their customisations on exit.
class PitchActions {
 struct Action {
   int key;
   custom_action_register_t command;
   int id=0;
 };
 Action actions[6]={
   {'F',{32060,"MPE_PITCH_FREEHAND","MPE: Select Freehand",nullptr}},
   {'S',{32060,"MPE_PITCH_SMOOTH","MPE: Select Smooth",nullptr}},
   {'V',{32060,"MPE_PITCH_VIBRATO","MPE: Select note vibrato",nullptr}},
   {'G',{32060,"MPE_PITCH_SEGMENT","MPE: Select segment vibrato",nullptr}},
   {'N',{32060,"MPE_PITCH_SNAP","MPE: Toggle pitch snap to semitones",nullptr}},
   {'0',{32060,"MPE_PITCH_FLAT","MPE: Reset selected note to flat pitch",nullptr}}
 };
public:
 void install(reaper_plugin_info_t* host) {
   for(auto& a:actions)a.id=host->Register("custom_action",&a.command);
 }
 void uninstall(reaper_plugin_info_t* host) {
   for(auto& a:actions) {
     if(a.id)host->Register("-custom_action",&a.command);
     a.id=0;
   }
 }
 int key(int id)const {
   if(id>0)for(auto& a:actions)if(a.id==id)return a.key;
   return 0;
 }
 int state(int id,bool editing,bool smooth,bool vibrato,bool segment,bool snap)const {
   int k=key(id);
   if(!k || k=='0')return -1;
   if(!editing)return 0;
   if(k=='N')return snap;
   return k==(vibrato ? (segment ? 'G' : 'V') : (smooth ? 'S' : 'F'));
 }
 void refresh()const {
   for(auto& a:actions)if(a.id && a.key!='0')RefreshToolbar2(32060,a.id);
 }
};

class VibratoTip {
 bool visible=false;
public:
 void show(double rate,double depth,double start,double ramp) {
   char text[128];
   std::snprintf(text,sizeof(text),"%.1f Hz   %.0f cents\nStart %.0f%%   Ramp %.0f%%",rate,depth,start*100,ramp*100);
   int x,y;
   GetMousePosition(&x,&y);
   TrackCtl_SetToolTip(text,x+16,y+16,true);
   visible=true;
 }
 void hide() {
   if(visible)TrackCtl_SetToolTip("",0,0,false);
   visible=false;
 }
};
}
