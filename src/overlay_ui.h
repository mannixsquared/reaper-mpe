#pragma once
#include "reaper_api.h"
#include "handles.h"
#include <algorithm>
#include <cstring>

namespace mpe {
// The keyboard is a sibling of child 1001. Only the grid and the visible
// pitch controls over the ruler belong to the editing overlay.
struct NoteArea {
 static constexpr int top=62,scrollbar=16;
 int right,bottom;
 NoteArea(int width,int height,int lanes)
   : right(std::max(0,width-scrollbar)),bottom(std::max(top,height-scrollbar-lanes)) {}
 bool contains(double x,double y)const {return x>=0 && x<right && y>=top && y<bottom;}
};

// Use the very same rectangles for drawing, mouse dispatch and cursor
// tracking. Keep a single row even in narrow docked editors.
struct PitchBar {
 static constexpr int x=6,y=2,height=27,fold=1;
 struct Button {int key,width;const char* label;};
 Button buttons[8]={{fold,24,""},{'F',94,"Freehand [F]"},{'S',86,"Smooth [S]"},
   {'0',60,"Flat [0]"},{'V',83,"Vibrato [V]"},{'G',94,"Segment [G]"},
   {'N',72,"Snap [N]"},{27,71,"Off [Esc]"}};
 int count=8,width=0;
 PitchBar(int right,bool folded) {
   int available=right-x;
   if(available<buttons[0].width)count=0;
   else if(folded || available<24+7*21)count=1;
   else if(available<584) {
     static constexpr const char* names[]={"Freehand","Smooth","Flat","Vibrato","Segment","Snap","Off"};
     static constexpr int widths[]={72,60,40,58,68,48,36};
     static constexpr const char* shortcuts[]={"F","S","0","V","G","N","Esc"};
     for(int i=1;i<count;i++) {
       bool compact=available<406;
       buttons[i].label=compact ? shortcuts[i-1] : names[i-1];
       buttons[i].width=compact ? std::min(36,(available-24)/7) : widths[i-1];
     }
   }
   for(int i=0;i<count;i++)width+=buttons[i].width;
 }
 int keyAt(double px,double py)const {
   if(px<x || px>=x+width || py<y || py>=y+height)return 0;
   int edge=x;
   for(int i=0;i<count;i++)if(px<(edge+=buttons[i].width))return buttons[i].key;
   return 0;
 }
 static bool active(int key,bool smooth,bool vibrato,bool segment,bool snap) {
   if(key=='N')return snap;
   return key==(vibrato ? (segment ? 'G' : 'V') : (smooth ? 'S' : 'F'));
 }
};

struct ThemeRGB {
 int r,g,b;
 bool operator==(const ThemeRGB& c)const {return r==c.r && g==c.g && b==c.b;}
};
struct OverlayTheme {
 ThemeRGB accent{60,190,160},text{225,225,225},background{40,40,40};
 HandleSizes handles{};
 static double pointScale(const char* key) {
   int bytes=0;
   const void* value=get_config_var ? get_config_var(key,&bytes) : nullptr;
   if(!value)return 1;
   double scale=1;
   if(bytes==sizeof(float)) {
     float raw;
     std::memcpy(&raw,value,sizeof raw);
     scale=raw;
   } else if(bytes==sizeof(double))std::memcpy(&scale,value,sizeof scale);
   return std::isfinite(scale) && scale>=0 && scale<=10 ? scale : 1;
 }
 static ThemeRGB get(const char* key,ThemeRGB fallback) {
   if(!GetThemeColor || !ColorFromNative)return fallback;
   int color=GetThemeColor(key,0);
   if(color==-1)return fallback;
   ThemeRGB rgb{};
   ColorFromNative(color,&rgb.r,&rgb.g,&rgb.b);
   return rgb;
 }
 bool refresh() {
   OverlayTheme next;
   next.accent=get("col_toolbar_text_on",get("genlist_hilite",next.accent));
   next.text=get("col_toolbar_text",next.text);
   next.background=get("col_main_bg2",next.background);
   next.handles=HandleSizes::scaled(pointScale("env_pt_scale"),pointScale("env_pt_scale2"));
   if(accent==next.accent && text==next.text && background==next.background &&
      handles.normal==next.handles.normal && handles.selected==next.handles.selected)return false;
   *this=next;
   return true;
 }
};
}
