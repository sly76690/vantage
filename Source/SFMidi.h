#pragma once
// SF MIDI : brique commune des synthés SF Instruments (Oxide, Orbit 106, Octant, Vantage, Nocturne, Opera). VERSION 1
// Le même fichier, à l'identique, dans chaque projet : une correction se fait ici, puis le fichier est recopié partout.
//  - writeMidiFile : un fichier MIDI posé dans un dossier (nom lisible, l'ancien fichier du même nom remplacé).
//  - PlayCapture : ce qui est joué au clavier est toujours gardé (environ 16 000 notes) ; la dernière prise, depuis le
//    dernier silence d'au moins 4 s, sort en fichier MIDI. Quand le DAW jouait, elle garde sa place dans la mesure.
//  - DragOutButton : un bouton .MID ; glissé, le fichier part avec la souris (DAW, Finder) ; cliqué, il va sur le Bureau.
// Header only, à inclure après les modules JUCE (juce_audio_basics ; le bouton demande juce_gui_basics).
#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <functional>
#include <optional>
#include <vector>

namespace sfmidi {

inline juce::File writeMidiFile(const juce::MidiFile& midi,const juce::File& folder,const juce::String& name){
 if(midi.getNumTracks()==0)return {};
 folder.createDirectory();auto file=folder.getChildFile(juce::File::createLegalFileName(name)+".mid");file.deleteFile();
 {juce::FileOutputStream out(file);if(!out.openedOk()||!midi.writeTo(out,1))return {};out.flush();}
 return file;
}

// The start of every track we write: tempo, 4/4, the track's name.
inline void addHeader(juce::MidiMessageSequence& seq,double bpm,const juce::String& name){
 seq.addEvent(juce::MidiMessage::tempoMetaEvent(juce::roundToInt(60000000.0/juce::jlimit(20.0,300.0,bpm))),0);
 seq.addEvent(juce::MidiMessage::timeSignatureMetaEvent(4,4),0);seq.addEvent(juce::MidiMessage::textMetaEvent(3,name),0);
}

// CAPTURE: the keys played are always kept, without anything to arm. The audio thread writes into a fixed ring
// (nothing allocated); the panel reads the last take when the .MID key is dragged or clicked.
class PlayCapture {
public:
 static constexpr int capacity=1<<15,ppq=960;
 struct Event{double beat=0,seconds=0,bpm=120;float velocity=0;int note=0;bool on=false,grid=false;};
 struct Take{juce::MidiFile file;int notes=0;double beats=0;bool grid=false;};

 // Audio thread, once per block before add(): the host's position in beats while it plays (nullopt when stopped or
 // unknown), the tempo, the sample rate and the block length. Without the host, a free clock at the tempo counts beats.
 void beginBlock(std::optional<double> hostBeat,double bpm,double sampleRate,int samples){
  bpm=juce::jlimit(20.0,300.0,bpm);sampleRate=juce::jmax(1.0,sampleRate);
  blockGrid=hostBeat.has_value();blockBeat=blockGrid?*hostBeat:freeBeat;blockSeconds=clock;blockBpm=bpm;
  beatsPerSample=bpm/(60.0*sampleRate);secondsPerSample=1.0/sampleRate;
  freeBeat=blockBeat+samples*beatsPerSample;clock+=samples*secondsPerSample;
  nowBeat.store(freeBeat);nowGrid.store(blockGrid);
 }
 // Audio thread: the note-ons and note-offs of the block (a note-on at velocity 0 is a note-off).
 void add(const juce::MidiBuffer& midi){
  for(const auto meta:midi){const auto m=meta.getMessage();if(!m.isNoteOnOrOff())continue;
   const auto n=written.load(std::memory_order_relaxed);auto& e=events[size_t(n%capacity)];
   e.beat=blockBeat+meta.samplePosition*beatsPerSample;e.seconds=blockSeconds+meta.samplePosition*secondsPerSample;e.bpm=blockBpm;
   e.velocity=m.getFloatVelocity();e.note=m.getNoteNumber();e.on=m.isNoteOn();e.grid=blockGrid;
   written.store(n+1,std::memory_order_release);}
 }
 bool hasNotes() const {return written.load(std::memory_order_acquire)>cleared.load();}
 void clear(){cleared.store(written.load(std::memory_order_acquire));} // panel: forget what was played so far

 // Panel thread. The last take: from the last silence of at least gapSeconds (or the last time the host started,
 // stopped or jumped back) to now. With the host playing, the file starts at the bar of the first note, so a clip
 // dropped on that bar lines up; free, it starts on the first note. Keys still down end now (16 beats at most).
 Take lastTake(const juce::String& name,double gapSeconds=4.0) const {
  Take take;const auto end=written.load(std::memory_order_acquire);
  const auto begin=std::max(cleared.load(),end-juce::int64(capacity-4096)); // keeps clear of what the audio thread writes meanwhile
  if(end<=begin)return take;
  std::vector<Event> all;all.reserve(size_t(end-begin));for(auto i=begin;i<end;++i)all.push_back(events[size_t(i%capacity)]);
  size_t start=0;
  {std::array<bool,128> down{};int held=0;double lastRelease=-1e9;
   for(size_t i=0;i<all.size();++i){const auto& e=all[i];
    if(i>0&&(e.grid!=all[i-1].grid||(e.grid&&e.beat<all[i-1].beat-1e-6))){down.fill(false);held=0;lastRelease=-1e9;start=i;}
    if(e.on){if(held==0&&e.seconds-lastRelease>=gapSeconds)start=i;if(!down[size_t(e.note)]){down[size_t(e.note)]=true;++held;}}
    else if(down[size_t(e.note)]){down[size_t(e.note)]=false;if(--held==0)lastRelease=e.seconds;}}}
  const auto first=std::find_if(all.begin()+long(start),all.end(),[](const Event& e){return e.on;});
  if(first==all.end())return take;
  take.grid=first->grid;const double origin=take.grid?std::floor(first->beat/4.0)*4.0:first->beat;
  auto tick=[origin](double beat){return std::max(0.0,(beat-origin)*ppq);};
  juce::MidiMessageSequence seq;addHeader(seq,first->bpm,name);
  std::array<double,128> onAt;onAt.fill(-1.0);double last=first->beat;
  auto release=[&](int note,double beat){seq.addEvent(juce::MidiMessage::noteOff(1,note).withTimeStamp(tick(std::max(beat,onAt[size_t(note)]+1.0/ppq))));onAt[size_t(note)]=-1.0;};
  for(auto it=first;it!=all.end();++it){const auto& e=*it;last=std::max(last,e.beat);
   if(e.on){if(onAt[size_t(e.note)]>=0)release(e.note,e.beat);
    seq.addEvent(juce::MidiMessage::noteOn(1,e.note,juce::jlimit(.01f,1.f,e.velocity)).withTimeStamp(tick(e.beat)));onAt[size_t(e.note)]=e.beat;++take.notes;}
   else if(onAt[size_t(e.note)]>=0)release(e.note,e.beat);}
  const double now=nowBeat.load();const double held=(nowGrid.load()==take.grid&&now>=last)?std::min(now,last+16.0):last+1.0;
  double endBeat=last;for(int note=0;note<128;++note)if(onAt[size_t(note)]>=0){release(note,held);endBeat=std::max(endBeat,held);}
  take.beats=endBeat-origin;if(take.grid)take.beats=std::ceil(take.beats/4.0-1e-9)*4.0; // whole bars with the host
  take.beats=std::max(take.beats,1.0/ppq);
  seq.addEvent(juce::MidiMessage::endOfTrack().withTimeStamp(take.beats*ppq));
  seq.sort();seq.updateMatchedPairs();take.file.setTicksPerQuarterNote(ppq);take.file.addTrack(seq);
  return take;
 }
private:
 std::array<Event,capacity> events{};std::atomic<juce::int64> written{0},cleared{0};
 std::atomic<double> nowBeat{0};std::atomic<bool> nowGrid{false};
 double blockBeat=0,freeBeat=0,blockSeconds=0,clock=0,blockBpm=120,beatsPerSample=0,secondsPerSample=0;bool blockGrid=false;
};

#if JUCE_MODULE_AVAILABLE_juce_gui_basics || defined(JUCE_GUI_BASICS_H_INCLUDED)
// .MID key. Dragged out (SlyDAW, Ableton, Logic, the Finder): the file goes with the mouse. Clicked: written on the
// Desktop and shown in the Finder. make() builds the file (no track: nothing to give, nothing happens).
class DragOutButton : public juce::TextButton {
public:
 std::function<juce::MidiFile()> make;std::function<juce::String()> fileName;
 juce::File write(const juce::File& folder){if(!make)return {};return writeMidiFile(make(),folder,fileName?fileName():juce::String("MIDI"));}
 void mouseDrag(const juce::MouseEvent& e) override {
  if(dragging||e.getDistanceFromDragStart()<6||!make){TextButton::mouseDrag(e);return;}
  dragging=true;setState(buttonNormal);
  if(const auto f=write(juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("SF Instruments MIDI"));f.existsAsFile())
   juce::DragAndDropContainer::performExternalDragDropOfFiles({f.getFullPathName()},false,this);
 }
 void mouseUp(const juce::MouseEvent& e) override {const bool dragged=dragging;dragging=false;if(dragged){setState(buttonNormal);return;}TextButton::mouseUp(e);}
 using TextButton::clicked;
 void clicked() override {if(const auto f=write(juce::File::getSpecialLocation(juce::File::userDesktopDirectory));f.existsAsFile())f.revealToUser();}
private:
 bool dragging=false;
};
#endif

} // namespace sfmidi
