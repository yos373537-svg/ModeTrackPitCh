#include <juce_audio_utils/juce_audio_utils.h>
#include "Notes.h"
using juce::String;
static const juce::Colour orange(0xffff8a00),panel(0xff17181b);
static String noteName(int m){return juce::MidiMessage::getMidiNoteName(m,true,true,4);}

struct Main:juce::AudioAppComponent,juce::Timer{
 mt::Audio original,current;mt::Track track;
 juce::SpinLock lock;std::atomic<long>play{0};std::atomic<bool>playing{false};double outRate=48000;
 std::vector<std::vector<mt::Note>>undo,redo;std::set<int>sel;
 juce::TextButton open{"Importar audio"},start{"Play / Stop"},save{"Exportar WAV"},snap{"Snap a escala"},fit{"Ajustar seleccion"};
 juce::ComboBox key,scale;juce::Slider flat;juce::Label info;
 std::unique_ptr<juce::FileChooser>chooser;
 double viewStart=0,viewLen=8,dragY=0;int lo=48,hi=72;std::vector<mt::Note>before;bool busy=false;
 static constexpr int top=96,left=50;
 Main(){
  for(auto*c:std::initializer_list<juce::Component*>{&open,&start,&save,&snap,&fit,&key,&scale,&flat,&info})addAndMakeVisible(c);
  for(auto*c:std::initializer_list<juce::Component*>{&open,&start,&save,&snap,&fit,&flat})c->setWantsKeyboardFocus(false);
  key.addItemList({"C","C#","D","D#","E","F","F#","G","G#","A","A#","B"},1);
  scale.addItemList({"Major","Natural Minor","Harmonic Minor","Melodic Minor","Chromatic","Pentatonic Major","Pentatonic Minor","Blues","Dorian","Phrygian","Lydian","Mixolydian","Locrian"},1);
  key.setSelectedId(1);scale.setSelectedId(1);key.onChange=scale.onChange=[this]{repaint();};
  snap.setClickingTogglesState(true);snap.setToggleState(true,juce::dontSendNotification);
  snap.setColour(juce::TextButton::buttonOnColourId,orange.darker());
  flat.setRange(0,100,1);flat.setTextValueSuffix(" % aplanar");
  flat.onDragStart=[this]{before=track.notes;};
  flat.onValueChange=[this]{for(int i:sel)track.notes[i].flat=flat.getValue()/100;};
  flat.onDragEnd=[this]{commit();};
  open.onClick=[this]{load();};save.onClick=[this]{exportWav();};start.onClick=[this]{toggle();};
  fit.onClick=[this]{before=track.notes;for(int i:sel){auto&n=track.notes[i];n.offset=nearest(n.midi+n.offset)-n.midi;}commit();};
  setWantsKeyboardFocus(true);setSize(1200,700);setAudioChannels(0,2);startTimerHz(30);}
 ~Main()override{shutdownAudio();}
 int nearest(double m){return mt::nearestNote(m,key.getSelectedId()-1,mt::scales[scale.getSelectedId()-1]);}
 void prepareToPlay(int,double r)override{outRate=r;}
 void releaseResources()override{}
 void getNextAudioBlock(const juce::AudioSourceChannelInfo&i)override{
  i.clearActiveBufferRegion();const juce::SpinLock::ScopedTryLockType l(lock);
  if(!l.isLocked()||!playing||current.empty())return;
  const double step=track.sr/outRate;double p=(double)play.load();
  for(int s=0;s<i.numSamples;++s,p+=step){long j=(long)p;
   if(j+1>=(long)current[0].size()){playing=false;break;}
   for(int c=0;c<i.buffer->getNumChannels();++c){auto&d=current[std::min<size_t>(c,current.size()-1)];
    i.buffer->setSample(c,i.startSample+s,d[j]+float(p-j)*(d[j+1]-d[j]));}}
  play=(long)std::llround(p);}
 void toggle(){if(!playing&&!current.empty()&&play>=(long)current[0].size()-2)play=0;playing=!playing;}
 void rerender(){auto r=mt::render(original,track);const juce::SpinLock::ScopedLockType l(lock);current.swap(r);}
 void commit(){
  bool same=before.size()==track.notes.size();
  for(size_t i=0;same&&i<before.size();++i)same=before[i].a==track.notes[i].a&&before[i].b==track.notes[i].b&&before[i].offset==track.notes[i].offset&&before[i].flat==track.notes[i].flat;
  if(!same){undo.push_back(before);redo.clear();rerender();}repaint();}
 void history(std::vector<std::vector<mt::Note>>&from,std::vector<std::vector<mt::Note>>&to){
  if(from.empty())return;to.push_back(track.notes);track.notes=from.back();from.pop_back();sel.clear();rerender();repaint();}
 void load(){
  chooser=std::make_unique<juce::FileChooser>("Importar voz",juce::File(),"*.wav;*.aif;*.aiff;*.mp3");
  chooser->launchAsync(juce::FileBrowserComponent::openMode|juce::FileBrowserComponent::canSelectFiles,[this](const juce::FileChooser&c){
   juce::AudioFormatManager f;f.registerBasicFormats();
   std::unique_ptr<juce::AudioFormatReader>r(f.createReaderFor(c.getResult()));
   if(!r||r->lengthInSamples<1||r->lengthInSamples>r->sampleRate*600){info.setText("No se pudo abrir (maximo 10 min)",juce::dontSendNotification);return;}
   juce::AudioBuffer<float>b((int)std::min(2u,r->numChannels),(int)r->lengthInSamples);
   r->read(&b,0,b.getNumSamples(),0,true,true);
   mt::Audio a;for(int ch=0;ch<b.getNumChannels();++ch)a.emplace_back(b.getReadPointer(ch),b.getReadPointer(ch)+b.getNumSamples());
   busy=true;playing=false;open.setEnabled(false);info.setText("Analizando...",juce::dontSendNotification);
   juce::Component::SafePointer<Main>self(this);const double sr=r->sampleRate;
   juce::Thread::launch([self,a,sr]{auto t=mt::analyze(a,sr);
    juce::MessageManager::callAsync([self,a,t]{if(self)self->loaded(a,t);});});});}
 void loaded(const mt::Audio&a,const mt::Track&t){
  {const juce::SpinLock::ScopedLockType l(lock);original=current=a;track=t;play=0;}
  undo.clear();redo.clear();sel.clear();busy=false;open.setEnabled(true);viewStart=0;
  lo=127;hi=0;for(auto&n:track.notes){lo=std::min(lo,(int)n.midi-5);hi=std::max(hi,(int)n.midi+6);}
  if(track.notes.empty()){lo=48;hi=72;}
  info.setText(String((int)track.notes.size())+" notas detectadas",juce::dontSendNotification);repaint();}
 void exportWav(){
  if(current.empty())return;
  chooser=std::make_unique<juce::FileChooser>("Exportar",juce::File(),"*.wav");
  chooser->launchAsync(juce::FileBrowserComponent::saveMode|juce::FileBrowserComponent::warnAboutOverwriting,[this](const juce::FileChooser&c){
   if(c.getResult()==juce::File())return;
   auto file=c.getResult().withFileExtension("wav");juce::TemporaryFile tmp(file);bool ok=false;
   if(auto os=tmp.getFile().createOutputStream()){
    juce::WavAudioFormat wav;
    if(auto*w=wav.createWriterFor(os.get(),track.sr,(unsigned)current.size(),24,{},0)){
     os.release();std::unique_ptr<juce::AudioFormatWriter>owner(w);
     std::vector<const float*>p;for(auto&ch:current)p.push_back(ch.data());
     ok=w->writeFromFloatArrays(p.data(),(int)p.size(),(int)current[0].size());}}
   ok=ok&&tmp.overwriteTargetFileWithTemporary();
   info.setText(ok?"Exportado (24-bit)":"Error al exportar",juce::dontSendNotification);});}
 float rowH()const{return float(getHeight()-top)/(hi-lo+1);}
 float yOf(double m)const{return top+float(hi-m)*rowH();}
 float xOf(double sec)const{return left+float((sec-viewStart)/viewLen)*(getWidth()-left);}
 juce::Rectangle<float> box(const mt::Note&n)const{double s=track.hop/track.sr;
  return {xOf(n.a*s),yOf(n.midi+n.offset)-rowH()/2,xOf(n.b*s)-xOf(n.a*s),rowH()};}
 int hit(juce::Point<float>p)const{for(int i=0;i<(int)track.notes.size();++i)if(box(track.notes[i]).contains(p))return i;return -1;}
 void paint(juce::Graphics&g)override{
  g.fillAll(panel);
  for(int m=lo;m<=hi;++m){const float y=yOf(m)-rowH()/2;
   const bool in=mt::inScale(m,key.getSelectedId()-1,mt::scales[scale.getSelectedId()-1]);
   g.setColour(juce::Colour(in?0xff25272b:0xff1a1b1e));g.fillRect((float)left,y,(float)getWidth(),rowH()-1);
   g.setColour(juce::Colours::lightgrey);g.drawText(noteName(m),4,(int)y,left-6,(int)rowH(),juce::Justification::centredLeft);}
  for(int i=0;i<(int)track.notes.size();++i){auto&n=track.notes[i];auto r=box(n);
   g.setColour(sel.count(i)?orange.brighter(.6f):orange.withAlpha(.75f));g.fillRoundedRectangle(r,4);
   juce::Path curve;bool on=false;
   for(int f=n.a;f<n.b;++f){if(track.f0[f]<=0){on=false;continue;}
    double m=mt::toMidi(track.f0[f]);m+=n.offset+n.flat*(n.midi-m);
    juce::Point<float>p(xOf(f*track.hop/track.sr),yOf(m));if(on)curve.lineTo(p);else curve.startNewSubPath(p);on=true;}
   g.setColour(juce::Colours::white);g.strokePath(curve,juce::PathStrokeType(1.5f));}
  g.setColour(juce::Colours::white);g.fillRect(xOf(play/track.sr),(float)top,1.5f,(float)getHeight());
  g.setColour(panel);g.fillRect(0,0,getWidth(),top);
  g.setColour(orange);g.setFont(22);g.drawText("ModeTrack PitCh",8,4,240,34,juce::Justification::centredLeft);}
 void resized()override{
  int x=250;for(auto*b:{&open,&start,&save,&fit,&snap}){b->setBounds(x,8,130,28);x+=138;}
  key.setBounds(8,48,70,26);scale.setBounds(84,48,170,26);flat.setBounds(264,48,300,26);info.setBounds(574,48,getWidth()-580,26);}
 void describe(){
  if(sel.empty())return;auto&n=track.notes[*sel.begin()];const double m=n.midi+n.offset;const int near=(int)std::lround(m);
  info.setText(noteName(near)+"  "+String((m-near)*100,0)+" ct  "+String(440*std::pow(2,(m-69)/12),1)+" Hz  "
   +String((n.b-n.a)*track.hop/track.sr,2)+" s",juce::dontSendNotification);
  flat.setValue(n.flat*100,juce::dontSendNotification);}
 void mouseDown(const juce::MouseEvent&e)override{
  grabKeyboardFocus();if(busy)return;before=track.notes;dragY=e.position.y;
  const int i=hit(e.position);
  if(i<0){sel.clear();if(e.position.x>left)play=(long)std::max(0.0,(viewStart+(e.position.x-left)/(getWidth()-left)*viewLen)*track.sr);}
  else if(e.mods.isCommandDown()){if(!sel.erase(i))sel.insert(i);}
  else if(!sel.count(i))sel={i};
  describe();repaint();}
 void mouseDrag(const juce::MouseEvent&e)override{
  if(busy||sel.empty()||before.size()!=track.notes.size())return;
  const double d=(dragY-e.position.y)/rowH();
  for(int i:sel){auto&n=track.notes[i];double target=n.midi+before[i].offset+d;
   if(e.mods.isShiftDown())target=n.midi+before[i].offset+d*.1;
   else if(snap.getToggleState()&&std::abs(e.getDistanceFromDragStartY())>3)target=nearest(target);
   n.offset=std::abs(e.getDistanceFromDragStartY())>3?target-n.midi:before[i].offset;}
  describe();repaint();}
 void mouseUp(const juce::MouseEvent&)override{if(!busy)commit();}
 void mouseDoubleClick(const juce::MouseEvent&e)override{ // separar nota
  const int i=busy?-1:hit(e.position);if(i<0)return;
  const int f=int((viewStart+(e.position.x-left)/(getWidth()-left)*viewLen)*track.sr/track.hop);
  auto n=track.notes[i];if(f-n.a<4||n.b-f<4)return;
  before=track.notes;auto second=n;second.a=f;second.midi=mt::median(track,f,n.b);
  n.b=f;n.midi=mt::median(track,n.a,f);track.notes[i]=n;track.notes.insert(track.notes.begin()+i+1,second);sel={i};commit();}
 void mouseWheelMove(const juce::MouseEvent&e,const juce::MouseWheelDetails&w)override{
  if(e.mods.isCommandDown())viewLen=juce::jlimit(1.0,120.0,viewLen*(w.deltaY>0?.8:1.25));
  else viewStart=std::max(0.0,viewStart-w.deltaY*viewLen*.3);repaint();}
 bool keyPressed(const juce::KeyPress&k)override{
  if(busy)return false;const int c=k.getKeyCode();const bool cmd=k.getModifiers().isCommandDown();
  if(c==juce::KeyPress::spaceKey)toggle();
  else if(cmd&&c=='Z')history(undo,redo);
  else if(cmd&&c=='Y')history(redo,undo);
  else if(c==juce::KeyPress::upKey||c==juce::KeyPress::downKey){
   before=track.notes;const double d=(c==juce::KeyPress::upKey?1:-1)*(k.getModifiers().isShiftDown()?.01:1);
   for(int i:sel)track.notes[i].offset+=d;describe();commit();}
  else if(c=='J'&&sel.size()==1&&*sel.begin()+1<(int)track.notes.size()){
   const int i=*sel.begin();before=track.notes;auto&n=track.notes[i];
   if(track.notes[i+1].a-n.b>5)return true;
   n.b=track.notes[i+1].b;n.midi=mt::median(track,n.a,n.b);track.notes.erase(track.notes.begin()+i+1);commit();}
  else return false;return true;}
 void timerCallback()override{if(playing)repaint();}
};
struct App:juce::JUCEApplication{
 struct Window:juce::DocumentWindow{Window():DocumentWindow("ModeTrack PitCh Editor",panel,allButtons){
  setUsingNativeTitleBar(true);setContentOwned(new Main(),true);setResizable(true,false);setResizeLimits(900,500,4000,2400);centreWithSize(getWidth(),getHeight());setVisible(true);}
  void closeButtonPressed()override{juce::JUCEApplication::getInstance()->systemRequestedQuit();}};
 std::unique_ptr<Window>w;
 const String getApplicationName()override{return "ModeTrack PitCh Editor";}
 const String getApplicationVersion()override{return "0.2.0";}
 void initialise(const String&)override{w=std::make_unique<Window>();}
 void shutdown()override{w=nullptr;}
};
START_JUCE_APPLICATION(App)
