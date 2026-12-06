#pragma once
#include "note_pitch.h"
#include <chrono>
namespace mpe {
// Native note drawing occurs with the overlay off. Keep newly drawn/moved
// notes initialized too, without creating a separate undo step for housekeeping.
class PitchResetSync {
 MediaItem_Take* previousTake=nullptr;ReaProject* previousProject=nullptr;int revision=-1;
 std::chrono::steady_clock::time_point last{};
 std::vector<char> buffer;
public:
 void poll(reaper_plugin_info_t* host,bool busy) {
  if(busy)return;
  auto now=std::chrono::steady_clock::now();if(now-last<std::chrono::milliseconds(100))return;last=now;
  auto project=EnumProjects(-1,nullptr,0);auto editor=MIDIEditor_GetActive();auto take=editor ? MIDIEditor_GetTake(editor) : nullptr;
  if(!take || !ValidatePtr2(project,take,"MediaItem_Take*"))return;
  auto playing=(int(*)(ReaProject*))host->GetFunc("GetPlayStateEx");if(playing && playing(project))return;
  int current=GetProjectStateChangeCount(project);
  if(take==previousTake && project==previousProject && current==revision)return;
  previousTake=take;previousProject=project;revision=current;
  int notes=0,cc=0,text=0;if(!MIDI_CountEvts(take,&notes,&cc,&text))return;
  if(buffer.empty())buffer.resize(256*1024);
  std::vector<char> source;
  for(;;){int capacity=int(buffer.size()),bytes=capacity;bool ok=MIDI_GetAllEvts(take,buffer.data(),&bytes);
   if(ok && bytes>0 && bytes<capacity){source.assign(buffer.begin(),buffer.begin()+bytes);break;}
   size_t needed=bytes>capacity ? size_t(bytes)+1 : buffer.size()*2;if(needed>32*1024*1024)return;buffer.resize(needed);
  }
  if(!validRaw(source,notes))return;
  std::vector<char> output;if(!initializeNotePitch(source,output) || source==output || !validRaw(output,notes))return;
  MIDI_DisableSort(take);bool ok=MIDI_SetAllEvts(take,output.data(),int(output.size()));MIDI_Sort(take);
  int after=0;if(ok)ok=MIDI_CountEvts(take,&after,&cc,&text) && after==notes;
  if(!ok)MIDI_SetAllEvts(take,source.data(),int(source.size()));
  UpdateArrange();revision=GetProjectStateChangeCount(project);
 }
};
}
