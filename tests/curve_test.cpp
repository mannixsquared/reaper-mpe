#include "curve.h"
#include "handles.h"
#include "pitch_preview.h"
#include "preview_viewport.h"
#include "curve_state.h"
#include "view_state.h"
#include <cassert>
#include <iostream>
int main() {
 auto c=mpe::curve({{10,100},{60,76},{110,124}},10,110,100);
 assert(c.size()==3 && c[0].value==8192 && c[1].fraction==0.5);
 assert(c[1].value==8533 && c[2].value==7851);
 auto clipped=mpe::curve({{-10,10000},{200,-10000}},0,100,0);
 assert(clipped[0].fraction==0 && clipped[0].value==0);
 assert(clipped[1].fraction==1 && clipped[1].value==16383);
 assert(mpe::curve({},1,1,0).empty());
 auto reverse=mpe::curve({{20,0},{10,0},{30,0}},0,100,0);
 assert(reverse.size()==2);
 // Smooth mode is monotonic, starts/ends exactly at the drawn pitch, and
 // approaches both endpoints with near-zero slope rather than overshooting.
 auto smooth=mpe::gesture({{20,0},{40,900},{80,-48}},0,100,0,true);
 assert(smooth.front().fraction==0 && smooth.back().fraction==1);
 assert(smooth.front().value==8192 && smooth.back().value==8875);
 for(size_t i=1;i<smooth.size();++i) assert(smooth[i].value>=smooth[i-1].value);
 assert(smooth.size()==4 && smooth[0].shape==0 && smooth[1].shape==2 && smooth[2].shape==0);
 assert(smooth[1].fraction==0.2 && smooth[2].fraction==0.8);
 assert(mpe::shaped(0.25,2)==0.15625 && mpe::shaped(0.25,3)==0.578125 && mpe::shaped(0.25,4)==0.015625);
 auto free=mpe::gesture({{20,0},{40,24},{80,-48}},0,100,0,false);
 assert(free.size()==3 && free[1].value<8192 && free.front().fraction==0.2 && free.back().fraction==0.8);
 for(double height:{6.0,12.0,32.0}) {
   auto snap=mpe::gesture({{0,100+height*1.6},{100,100-height*2.7}},0,100,100,true,height,true);
   assert(snap.front().value==7851 && snap.back().value==8704);
   assert(snap.size()==2 && snap[0].shape==2); // transition remains continuous
 }
 auto shortCurve=mpe::ticks({{0,8192},{0.1,8200},{0.9,8300},{1,8400}},0,2);
 assert(shortCurve.size()==2 && shortCurve[0].fraction==0 && shortCurve[1].fraction==1 && shortCurve[1].value==8400);
 assert(mpe::ticks({{0,0},{1,16383}},10,10).empty());
 // A gesture landing three note rows away must always produce exactly
 // +/-3 semitones at the synth's +/-48 range, independent of vertical zoom.
 for(double rowHeight:{6.0,12.0,24.0,32.0,48.0}) {
   for(int direction:{-1,1}) for(bool smoothTool:{false,true}) {
     auto joined=mpe::gesture({{0,200},{100,200-direction*3*rowHeight}},0,100,200,smoothTool,rowHeight);
     assert(joined.back().value==8192+direction*512);
     double drawnRows=(joined.back().value-8192)/8192.0*48;
     assert(drawnRows==direction*3);
   }
 }
 // Flat curves have an interior handle, allowing an arch without redrawing.
 auto nodes=mpe::handles({{0,8192},{0.25,8192},{0.5,8192},{1,8192}});
 assert(nodes.size()==2);
 nodes.insert(nodes.begin()+1,{0.5,8192});
 mpe::moveHandle(nodes,1,0.7,8704);
 for(bool smoothHandles:{false,true}) {
   auto arch=mpe::handleCurve(nodes,smoothHandles);
   assert(arch.front().value==8192 && arch.back().value==8192);
   bool foundPeak=false;
   for(auto b:arch) { assert(b.value>=8192 && b.value<=8704); if(b.fraction==0.7 && b.value==8704)foundPeak=true; }
   assert(foundPeak);
 }
 mpe::moveHandle(nodes,0,0.2,-100);assert(nodes.front().fraction==0 && nodes.front().value==0);
 mpe::moveHandle(nodes,2,0.4,20000);assert(nodes.back().fraction==1 && nodes.back().value==16383);
 mpe::moveHandle(nodes,1,2,8000);assert(nodes[1].fraction<1 && nodes[1].fraction>0);
 // Segment curvature morphs from slow start to smooth in/out to fast
 // start while retaining anchors, neighbouring segments and a fixed budget.
 for(int direction:{-1,1}) {
   std::vector<mpe::Bend> anchors{{0,8192},{0.5,8192+direction*512},{1,8192}};
   auto original=mpe::handleCurve(anchors,true);
   int previousQuarter=direction>0 ? 0 : 16383;
   for(double tension:{-1.0,0.0,1.0}) {
     anchors[0].tension=tension;auto shaped=mpe::handleCurve(anchors,true);
     assert(anchors.size()==3 && shaped.size()==original.size());
     assert(shaped.front().value==8192 && shaped[256].value==8192+direction*512 && shaped.back().value==8192);
     for(size_t j=256;j<shaped.size();++j)assert(shaped[j].value==original[j].value);
     for(size_t j=0;j<=256;++j)assert(shaped[j].value>=std::min(8192,8192+direction*512) && shaped[j].value<=std::max(8192,8192+direction*512));
     assert(direction*(shaped[128].value-previousQuarter)>0);previousQuarter=shaped[128].value;
   }
 }
 for(double tension:{-1.0,1.0}) {
   auto bow=mpe::handleCurve({{0,8192,tension},{1,8192}},true);
   assert(bow.front().value==8192 && bow.back().value==8192 && bow[256].value==8192+int(tension*512));
 }
 mpe::CurveState saved;saved.channel=1;saved.pitch=60;saved.start=0;saved.end=100;saved.nodes={{0,8192,0.4},{1,8704}};
 mpe::CurveState loaded;assert(loaded.decode(saved.encode()) && loaded.nodes.size()==2 && loaded.nodes[0].tension==0.4);
 std::vector<mpe::PitchEvent> savedEvents;for(auto b:mpe::ticks(mpe::handleCurve(saved.nodes,true),0,100))savedEvents.push_back({0,1,b.value,0,b.fraction,0,false});
 assert(loaded.matches({0,1,60,0,100,true,false},savedEvents));savedEvents[1].value++;assert(!loaded.matches({0,1,60,0,100,true,false},savedEvents));
 assert(!loaded.decode(saved.encode().substr(0,20)));
 // Each native segment needs only its endpoints, even on long notes.
 for(int shape=1;shape<=4;++shape) {
   double tension=shape==3 ? 1 : shape==4 ? -1 : 0;
   auto native=mpe::midiHandleCurve({{0,8192,tension},{1,8704}},shape!=1,100,7780);
   auto timed=mpe::ticks(native,100,7780);
   assert(timed.size()==2 && timed[0].shape==shape && timed[1].shape==0);
   assert(timed[0].fraction==100 && timed[1].fraction==7779);
 }
 auto peak=mpe::midiHandleCurve({{0,8000},{0.5,8800},{1,8000}},true,0,960);
 assert(peak.size()==3 && peak[0].shape==2 && peak[1].shape==2 && peak[2].shape==0);
 auto tiny=mpe::midiHandleCurve({{0,8192},{0.5,8704},{1,9216}},true,5,6);
 assert(tiny.size()==1 && tiny.back().value==9216 && tiny.back().shape==0);
 // Custom tension, level bows and nonzero interior tangents. Compare every
 // tick with the cubic, then check that native edits invalidate saved handles.
 for(auto controls:std::vector<std::vector<mpe::Bend>>{
     {{0,8192,0.4},{1,8704}},{{0,8192,-0.8},{1,8192}},{{0,8192},{0.5,8500},{1,9150}}}) {
   auto compact=mpe::ticks(mpe::midiHandleCurve(controls,true,0,960),0,960);
   assert(compact.size()>2 && compact.size()<96);
   std::vector<mpe::PitchEvent> events;
   for(auto b:compact)events.push_back({0,1,b.value,b.shape,b.fraction,0,false});
   auto slopes=mpe::handleSlopes(controls);
   for(int t=0;t<960;++t) {
     size_t i=controls.size()==3 && t>=480 ? 1 : 0;
     double a=controls[i].fraction*960,b=std::min(959.0,controls[i+1].fraction*960);
     double actual=mpe::channelValueAt(events,t);
     assert(std::abs(actual-mpe::handlePitch(controls,slopes,i,true,(t-a)/(b-a)))<=1.5);
   }
   mpe::CurveState state{1,60,0,960,true,controls};
   mpe::Note note{0,1,60,0,960,true,false};
   assert(loaded.decode(state.encode()) && loaded.matches(note,events));
   events.front().shape=2;assert(!loaded.matches(note,events));
 }
 // Painting back over time replaces that section; vertical strokes and
 // continued vertical movement past note-off always use the newest value.
 auto back=mpe::gesture({{0,100},{50,90},{90,80},{40,64}},0,100,100,false,12);
 bool overwritten=false;for(auto b:back)if(b.fraction==0.4 && b.value==8704)overwritten=true;
 assert(overwritten);
 for(bool tool:{false,true}) {
   auto vertical=mpe::gesture({{30,100},{30,64}},0,100,100,tool,12);
   assert(vertical.front().value==8704 && vertical.back().value==8704);
   auto edge=mpe::gesture({{0,100},{110,80},{140,64}},0,100,100,tool,12);
   assert(edge.back().fraction==1 && edge.back().value==8704);
 }
 // A single eased segment needs just its two endpoints, not dozens of
 // polyline knots. Repeated complex edits have a fixed sampling budget.
 auto simple=mpe::gesture({{0,100},{100,64}},0,100,100,true,12);
 assert(mpe::handles(simple,20,true).size()==2);
 assert(mpe::handles({{0,8192},{0.25,8320},{0.5,8448},{1,8704}},20,true).size()==2);
 std::vector<mpe::Bend> complex;
 for(int i=0;i<=512;++i)complex.push_back({i/512.0,int(8192+1000*std::sin(i*0.4))});
 for(int i=0;i<30;++i) {
   auto controls=mpe::handles(complex,20,true);assert(controls.size()<=64);
   mpe::moveHandle(controls,controls.size()/2,0.5,9000);
   complex=mpe::handleCurve(controls,true);assert(complex.size()<=600);
 }
 // Independent MPE notes stay on their channel on repeat edits, including
 // adjacent notes sharing a member channel. Overlaps require a fresh channel.
 mpe::Note a{0,1,60,0,100,true,false}, b{1,1,64,50,150,false,false}, d{2,1,67,100,200,false,false};
 bool used[16]{}; used[1]=true;
 assert(mpe::allocate(a,{a,d},used)==1);
 assert(mpe::allocate(a,{a,b},used)==2);
 std::fill(used,used+16,true);
 assert(mpe::allocate(a,{a,b},used)==-1);
 mpe::Note ordinary{3,0,72,0,100,false,false}; used[7]=false;
 assert(mpe::allocate(ordinary,{ordinary},used)==7);
 // Blank notes render centred. Read existing bend data by channel, with
 // held/square and linear shapes and muted data excluded from playback.
 std::vector<mpe::PitchEvent> events{{0,1,8192,1,10,0,false},{1,1,9000,0,20,0,false},{2,2,10000,0,20,0,false},{3,1,0,0,30,0,true}};
 assert(mpe::valueAt({},1,50)==8192);
 assert(mpe::valueAt(events,1,0)==8192);
 assert(mpe::valueAt(events,1,15)==8596);
 assert(mpe::valueAt(events,1,25)==9000);
 assert(mpe::valueAt(events,1,40)==9000);
 assert(mpe::valueAt(events,1,40,true)==0);
 assert(mpe::valueAt(events,2,25)==10000);
 std::vector<mpe::PitchEvent> channel;
 for(auto e:events) if(e.channel==1 && !e.muted) channel.push_back(e);
 for(double t=-10;t<=60;t+=0.25) assert(mpe::channelValueAt(channel,t)==mpe::valueAt(events,1,t));
 assert(mpe::channelValueAt({},0)==8192);
 // Render the curve's final pitch, excluding the reset at note-off, even
 // on very short notes. Playback channel lookups still include the reset.
 std::vector<mpe::PitchEvent> reset{{0,1,8704,0,99,0,false},{1,1,8192,0,100,0,false}};
 mpe::Note ending{0,1,60,0,100,true,false};
 assert(mpe::noteValueAt(reset,ending,100)==8704);
 assert(mpe::channelValueAt(reset,100)==8192);
 ending.start=99;assert(mpe::noteValueAt(reset,ending,100)==8704);
 // The passive preview skips neutral notes and caps sampling even when
 // the editor is zoomed far in. The reset at a note boundary is excluded.
 assert(!mpe::isMemberChannel(0) && mpe::isMemberChannel(1) && mpe::isMemberChannel(15));
 std::vector<mpe::Note> previewNotes{{0,1,60,0,1000,false,false},{1,1,60,1000,2000,false,false},{2,0,60,0,1000,false,false}};
 std::vector<mpe::PitchEvent> previewBends{{0,1,8704,0,0,0,false},{1,1,8192,0,1000,0,false}};
 int previewVertices=0,previewStrokes=0;
 auto identity=[](double value){return value;};
 mpe::buildPitchPreview(previewNotes,[&](const auto&)->const auto&{return previewBends;},identity,identity,
   [](int){return 100.0;},12,2000,500,[&](double x,double y,bool muted,bool first){
     ++previewVertices;if(first)++previewStrokes;
     assert(x<=1000 && y==64 && !muted);
   });
 assert(previewVertices==257 && previewStrokes==1);
 // A wheel event can follow a timer poll in the same frame. Keep checking
 // through momentum, then resume idle polling after the last layout change.
 {
   using namespace std::chrono_literals;
   mpe::PreviewViewport viewport;
   auto start=std::chrono::steady_clock::time_point{};
   assert(viewport.due(false,start));
   assert(!viewport.due(false,start+1ms));
   viewport.follow(start+1ms);
   assert(viewport.due(false,start+1ms));
   assert(viewport.due(false,start+17ms));
   viewport.follow(start+100ms);
   assert(viewport.due(false,start+160ms));
   assert(!viewport.due(false,start+260ms));
   assert(viewport.due(false,start+310ms));
   viewport.request();
   assert(viewport.due(false,start+311ms));
   assert(viewport.due(true,start+312ms));
   assert(viewport.due(true,start+328ms));
 }
 // Read only the active take's layout; ignore other takes' CC lane heights.
 const std::string chunk="<ITEM\nCFGEDITVIEW 10 0.5 60 12\nCFGEDIT 0 0 0 0 0 0 0 0 1 0 0 0 0 0 0 0 0 0 0\nVELLANE 128 80 0\nTAKE SEL\nCFGEDITVIEW 20 2 50 16\nCFGEDIT 0 0 0 0 0 0 0 0 1 0 0 0 0 0 0 0 0 0 1\nVELLANE 1 90 0\n>\n";
 mpe::ViewState view;
 assert(mpe::parseView(chunk,0,view) && view.left==10 && view.topPitch==67 && view.lanesHeight==80 && view.beats());
 assert(mpe::parseView(chunk,1,view) && view.left==20 && view.rowHeight==16 && view.lanesHeight==90 && !view.beats());
 assert(!mpe::parseView("CFGEDITVIEW garbage",0,view));
 assert(!mpe::parseView(chunk,2,view));
 std::cout<<"Pitch mapping, curve tools, channel allocation, bend rendering and multi-take layout tests passed.\n";
}
