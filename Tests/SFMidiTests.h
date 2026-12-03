#pragma once
// SF MIDI: the sequence and the played take as MIDI files (Source/SFMidi.h, Arpeggiator::Sequence::toMidi).
#if __has_include("../Source/Arpeggiator.h") // the chord sequencer (Octant, Orbit 106, Vantage, Nocturne, Opera; not Oxide)
#include "../Source/Arpeggiator.h"
#define SFMIDI_HAS_SEQUENCE 1
#endif
#include "../Source/SFMidi.h"
namespace sfmiditest {
using namespace juce;
static int sfmidiFails=0;
#define SFMIDI_CHECK(c) do{if(!(c)){std::cout<<"FAIL line "<<__LINE__<<": "#c"\n";++sfmidiFails;}}while(0)
struct SfmidiNote{int note;double on,off;};
static std::vector<SfmidiNote> sfmidiNotesOf(const MidiFile& f){std::vector<SfmidiNote> r;if(f.getNumTracks()==0)return r;auto seq=*f.getTrack(0);seq.updateMatchedPairs();
 for(int i=0;i<seq.getNumEvents();++i){auto* e=seq.getEventPointer(i);if(e->message.isNoteOn())r.push_back({e->message.getNoteNumber(),e->message.getTimeStamp(),e->noteOffObject?e->noteOffObject->message.getTimeStamp():-1});}return r;}
static double sfmidiEot(const MidiFile& f){auto* t=f.getTrack(0);for(int i=0;i<t->getNumEvents();++i)if(t->getEventPointer(i)->message.isEndOfTrackMetaEvent())return t->getEventPointer(i)->message.getTimeStamp();return -1;}
inline bool sfmidiTests(){

#if SFMIDI_HAS_SEQUENCE
 // 1. sequence: C-E-G, rest, D at 1/16, gate .5
 {Arpeggiator::Sequence q;int c[]={60,64,67};q.add(c,3);q.add(nullptr,0);int d[]={62};q.add(d,1);
  auto f=q.toMidi(.25,.5f,120,"t");auto n=sfmidiNotesOf(f);SFMIDI_CHECK(n.size()==4);SFMIDI_CHECK(f.getTimeFormat()==960);
  SFMIDI_CHECK(n[0].on==0&&n[0].off==120);SFMIDI_CHECK(n[3].note==62&&n[3].on==480&&n[3].off==600);SFMIDI_CHECK(sfmidiEot(f)==720);}
#endif
 // 2. capture, free clock 120 BPM at 48 kHz (512 samples = 1/3 ... beats)
 const double sr=48000;const int bs=480; // 480 samples = 0.01 s = 0.02 beat at 120
 {sfmidi::PlayCapture cap;int block=0;
  auto run=[&](int blocks,std::function<void(int,MidiBuffer&)> f,std::optional<double> host=std::nullopt){for(int b=0;b<blocks;++b){MidiBuffer m;if(f)f(b,m);
    std::optional<double> beat;if(host)beat=*host+b*bs*2.0/sr;cap.beginBlock(beat,120,sr,bs);cap.add(m);++block;}};
  SFMIDI_CHECK(!cap.hasNotes());SFMIDI_CHECK(cap.lastTake("x").file.getNumTracks()==0);
  // phrase 1: note 50 for 0.5 s
  run(100,[](int b,MidiBuffer& m){if(b==0)m.addEvent(MidiMessage::noteOn(1,50,.5f),0);if(b==50)m.addEvent(MidiMessage::noteOff(1,50),0);});
  run(600,nullptr); // 6 s of silence
  // phrase 2: 60 at t0, 64 at +0.25 s (half a beat), both off at +1 s; 67 still held
  run(200,[](int b,MidiBuffer& m){if(b==0)m.addEvent(MidiMessage::noteOn(1,60,.8f),100);if(b==25)m.addEvent(MidiMessage::noteOn(1,64,1.f),100);
   if(b==100){m.addEvent(MidiMessage::noteOff(1,60),100);m.addEvent(MidiMessage::noteOn(1,64,0.f),100);}if(b==150)m.addEvent(MidiMessage::noteOn(1,67,.7f),0);});
  auto t=cap.lastTake("take");auto n=sfmidiNotesOf(t.file);SFMIDI_CHECK(!t.grid);SFMIDI_CHECK(t.notes==3);SFMIDI_CHECK(n.size()==3);
  SFMIDI_CHECK(n[0].note==60&&std::abs(n[0].on)<1e-6&&std::abs(n[0].off-1920)<1e-3);SFMIDI_CHECK(n[1].note==64&&std::abs(n[1].on-480)<1e-3);
  SFMIDI_CHECK(n[2].note==67&&n[2].off>n[2].on);
  // short pause (1 s) does not cut the take
  run(100,nullptr);run(10,[](int b,MidiBuffer& m){if(b==0)m.addEvent(MidiMessage::noteOff(1,67),0);});
  run(100,nullptr);run(10,[](int b,MidiBuffer& m){if(b==0)m.addEvent(MidiMessage::noteOn(1,72,.8f),0);if(b==5)m.addEvent(MidiMessage::noteOff(1,72),0);});
  SFMIDI_CHECK(cap.lastTake("t").notes==4);
  // write and read back
  auto file=sfmidi::writeMidiFile(cap.lastTake("t").file,File::getSpecialLocation(File::tempDirectory).getChildFile("SFMidiTest"),"Octant take 1");
  SFMIDI_CHECK(file.existsAsFile());FileInputStream in(file);MidiFile back;SFMIDI_CHECK(back.readFrom(in));SFMIDI_CHECK(sfmidiNotesOf(back).size()==4);
  cap.clear();SFMIDI_CHECK(!cap.hasNotes());SFMIDI_CHECK(cap.lastTake("t").file.getNumTracks()==0);
  // 3. host playing from beat 9.5: the file starts on bar 8 (tick 1440 for the first note), whole bars
  run(100,[](int b,MidiBuffer& m){if(b==0)m.addEvent(MidiMessage::noteOn(1,48,.8f),0);if(b==50)m.addEvent(MidiMessage::noteOff(1,48),0);},9.5);
  t=cap.lastTake("g");n=sfmidiNotesOf(t.file);SFMIDI_CHECK(t.grid);SFMIDI_CHECK(n.size()==1&&std::abs(n[0].on-1440)<1e-3&&std::abs(n[0].off-2400)<1e-3);SFMIDI_CHECK(t.beats==4);SFMIDI_CHECK(sfmidiEot(t.file)==3840);
  // 4. the host loops back (beat 9.5 again): a new take
  run(100,[](int b,MidiBuffer& m){if(b==0)m.addEvent(MidiMessage::noteOn(1,55,.8f),0);if(b==10)m.addEvent(MidiMessage::noteOff(1,55),0);},9.5);
  t=cap.lastTake("g");SFMIDI_CHECK(t.notes==1);SFMIDI_CHECK(sfmidiNotesOf(t.file)[0].note==55);
  // 5. host stops: free clock, new take
  run(10,[](int b,MidiBuffer& m){if(b==0)m.addEvent(MidiMessage::noteOn(1,57,.8f),0);if(b==5)m.addEvent(MidiMessage::noteOff(1,57),0);});
  t=cap.lastTake("g");SFMIDI_CHECK(!t.grid&&t.notes==1);
 }
 // 6. ring overflow: 40000 events, the take is still read
 {sfmidi::PlayCapture cap;for(int b=0;b<20000;++b){MidiBuffer m;m.addEvent(MidiMessage::noteOn(1,60+b%12,.8f),0);m.addEvent(MidiMessage::noteOff(1,60+b%12),200);cap.beginBlock(std::nullopt,120,sr,bs);cap.add(m);}
  auto t=cap.lastTake("o");SFMIDI_CHECK(t.notes>14000&&t.notes<16384);}
 std::cout<<(sfmidiFails?"FAIL":"PASS")<<" SF MIDI: sequence and capture as .mid ("<<sfmidiFails<<" failures)\n";return sfmidiFails==0;
}
}
using sfmiditest::sfmidiTests;
