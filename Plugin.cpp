#include <juce_audio_utils/juce_audio_utils.h>
#include "Notes.h"
using juce::String;
static const juce::Colour orange(0xffff8a00),panel(0xff17181b);
static String noteName(int m){return juce::MidiMessage::getMidiNoteName(m,true,true,4);}


// Remuestreo sinc con ventana: filtra al bajar la frecuencia para evitar aliasing.
static std::vector<float> resample(const std::vector<float>&x,double from,double to){
 if(from==to)return x;const double step=from/to,fc=std::min(1.0,to/from),pi=3.14159265358979;const int half=int(16/fc);
 std::vector<float>y(size_t(x.size()/step));
 for(size_t i=0;i<y.size();++i){const double p=i*step;const long c=(long)p;double a=0,w=0;
  for(long j=c-half;j<=c+half;++j){const double d=(j-p),u=d/(half+1);if(std::abs(u)>=1)continue;
   const double h=(d==0?1:std::sin(pi*fc*d)/(pi*fc*d))*(.5+.5*std::cos(pi*u));w+=h;if(j>=0&&j<(long)x.size())a+=h*x[j];}
  y[i]=float(a/w);}
 return y;}
// El procesador guarda audio, notas e historial: cerrar la ventana no pierde nada.
struct Processor:juce::AudioProcessor,juce::Timer{
 mt::Audio original,current;mt::Track track;std::vector<std::vector<mt::Note>>undo,redo;
 juce::SpinLock lock;juce::CriticalSection stateLock;juce::MemoryBlock saved,blob;
 std::atomic<long>play{0};std::atomic<int>cap{0},revision{0};std::atomic<bool>stopReq{false},rolling{false};
 juce::AudioBuffer<float>rec;juce::int64 recStart=0;int recLen=0,keyId=1,scaleId=1;double startSec=0,peak=1;float lastGain=1;
 juce::AudioParameterFloat*gain;juce::AudioParameterBool*bypass;juce::ThreadPool pool{1};
 std::atomic<bool>preview{false},loop{false},exporting{false},cancel{false};std::atomic<double>pos{0},bpm{120};std::atomic<long>selA{0},selB{0};
 juce::String status;int statusId=0;
 void say(const juce::String&t){status=t;++statusId;}
 void play_(){preview=true;} void pause(){preview=false;}
 void stop(){preview=false;pos=(double)selA;play=selA.load();}
 void importFile(const juce::File&file){
  if(cap!=0||exporting){say("Espera a que termine la tarea actual");return;}
  cap=4;preview=false;say("Importando y analizando...");juce::WeakReference<Processor>self(this);
  pool.addJob([self,file]{
   juce::AudioFormatManager f;f.registerBasicFormats();std::unique_ptr<juce::AudioFormatReader>r(f.createReaderFor(file));
   mt::Audio a;double sr=0;
   if(r&&r->sampleRate>=8000&&r->sampleRate<=192000&&r->numChannels>0&&r->lengthInSamples>r->sampleRate/2&&r->lengthInSamples<=r->sampleRate*300){
    sr=r->sampleRate;juce::AudioBuffer<float>b((int)std::min(2u,r->numChannels),(int)r->lengthInSamples);
    if(r->read(&b,0,b.getNumSamples(),0,true,true))for(int c=0;c<b.getNumChannels();++c)a.emplace_back(b.getReadPointer(c),b.getReadPointer(c)+b.getNumSamples());}
   mt::Track t;if(!a.empty())t=mt::analyze(a,sr);
   juce::MessageManager::callAsync([self,a,t]{if(!self)return;
    if(a.empty())self->say("Archivo no valido (WAV, AIFF o MP3 de 0.5 s a 5 min)");
    else{self->startSec=0;self->selA=self->selB=0;self->pos=0;self->play=0;self->load(a,t);self->encode();self->snapshot();self->say("Audio importado");}
    self->cap=0;});});}
 // rate 0 y channels 0 conservan los del original
 void exportWav(juce::File file,int bits,double rate,int channels){
  if(current.empty()||exporting||cap!=0)return;
  exporting=true;cancel=false;say("Exportando...");
  mt::Audio a=current;const double from=track.sr,to=rate>0?rate:from;const float g=juce::Decibels::decibelsToGain(gain->get());
  juce::WeakReference<Processor>self(this);auto*stop_=&cancel;
  pool.addJob([self,stop_,a,from,to,bits,channels,file,g]()mutable{
   if(channels==1&&a.size()>1){for(size_t i=0;i<a[0].size();++i)a[0][i]=.5f*(a[0][i]+a[1][i]);a.resize(1);}
   if(channels==2&&a.size()==1)a.push_back(a[0]);
   for(auto&c:a){if(*stop_)break;c=resample(c,from,to);for(auto&v:c)v*=g;}
   bool ok=false;{juce::TemporaryFile tmp(file);
    if(auto os=tmp.getFile().createOutputStream()){juce::WavAudioFormat wav;
     if(auto*w=wav.createWriterFor(os.get(),to,(unsigned)a.size(),bits,{},0)){os.release();std::unique_ptr<juce::AudioFormatWriter>owner(w);
      ok=true;const size_t n=a[0].size();
      for(size_t i=0;ok&&i<n;i+=8192){const float*p[2]{a[0].data()+i,a.back().data()+i};
       ok=!*stop_&&w->writeFromFloatArrays(p,(int)a.size(),(int)std::min<size_t>(8192,n-i));}}}
    ok=ok&&tmp.overwriteTargetFileWithTemporary();}
   const bool stopped=*stop_;
   juce::MessageManager::callAsync([self,ok,stopped]{if(self){self->exporting=false;self->say(ok?"Exportado":stopped?"Exportacion cancelada":"Error al exportar");}});});}
 bool exportMidi(const juce::File&file){
  juce::MidiMessageSequence q;q.addEvent(juce::MidiMessage::tempoMetaEvent(int(6e7/bpm)),0);
  auto tick=[&](int f){return (startSec+f*track.hop/track.sr)*bpm/60*960;};
  for(auto&n:track.notes){const int k=juce::jlimit(0,127,(int)std::lround(n.midi+n.offset));
   q.addEvent(juce::MidiMessage::noteOn(1,k,(juce::uint8)100),tick(n.a));q.addEvent(juce::MidiMessage::noteOff(1,k),tick(n.b));}
  q.updateMatchedPairs();juce::MidiFile m;m.setTicksPerQuarterNote(960);m.addTrack(q);
  file.deleteFile();juce::FileOutputStream os(file);return os.openedOk()&&m.writeTo(os);}
 Processor():AudioProcessor(BusesProperties().withInput("In",juce::AudioChannelSet::stereo()).withOutput("Out",juce::AudioChannelSet::stereo())){
  addParameter(gain=new juce::AudioParameterFloat({"gain",1},"Output Gain",juce::NormalisableRange<float>(-24,24,.1f),0));
  addParameter(bypass=new juce::AudioParameterBool({"bypass",1},"Bypass",false));startTimerHz(20);}
 ~Processor()override{stopTimer();cancel=true;pool.removeAllJobs(true,20000);}
 void capture(){
  if(cap==0){rec.setSize(2,int(getSampleRate()*300));recLen=0;stopReq=false;cap=1;}
  else if(cap==1)cap=0;else if(cap==2)stopReq=true;}
 void processBlock(juce::AudioBuffer<float>&b,juce::MidiBuffer&)override{
  juce::ScopedNoDenormals nd;const int n=b.getNumSamples(),ch=std::min(2,b.getNumChannels());
  bool on=false;juce::int64 t=0;
  if(auto*h=getPlayHead())if(auto p=h->getPosition())if(auto ts=p->getTimeInSamples()){on=p->getIsPlaying();t=*ts;}
  if(auto*h=getPlayHead())if(auto p=h->getPosition())if(auto q=p->getBpm())bpm=*q;
  if(on||cap!=0)preview=false;
  rolling=on;
  if(cap==1&&on){recStart=t;cap=2;}
  if(cap==2){
   if(!on||stopReq||std::abs(t-(recStart+recLen))>2048||recLen+n>rec.getNumSamples())cap=3;
   else{for(int c=0;c<2;++c)rec.copyFrom(c,recLen,b,std::min(c,ch-1),0,n);recLen+=n;}}
  else if(cap==0&&on&&!bypass->get()){
   const juce::SpinLock::ScopedTryLockType l(lock);
   if(l.isLocked()&&!current.empty())for(int i=0;i<n;++i){
    const double x=(double(t+i)/getSampleRate()-startSec)*track.sr;if(x<0||x+1>=current[0].size())continue;
    const long j=(long)x;play=j;
    for(int c=0;c<ch;++c){auto&d=current[std::min<size_t>(c,current.size()-1)];b.setSample(c,i,d[j]+float(x-j)*(d[j+1]-d[j]));}}}
  else if(cap==0&&preview){
   const juce::SpinLock::ScopedTryLockType l(lock);
   if(l.isLocked()&&!current.empty()){
    auto&src=bypass->get()?original:current;const long len=(long)src[0].size(),a=selA,e=selB>a?std::min(selB.load(),len):len;
    const double step=track.sr/getSampleRate(),fadeLen=track.sr*.005;double x=pos;if(x<a||x>=e)x=a;b.clear();
    for(int i=0;i<n;++i,x+=step){
     if(x>=e-1){x=a;if(!loop){preview=false;break;}}
     const long j=(long)x;const float g=(float)juce::jlimit(0.0,1.0,std::min(x-a,e-1-x)/fadeLen);
     for(int c=0;c<ch;++c){auto&d=src[std::min<size_t>(c,src.size()-1)];b.setSample(c,i,g*(d[j]+float(x-j)*(d[j+1]-d[j])));}}
    pos=x;play=(long)x;}}
  const float g=bypass->get()?1.f:juce::Decibels::decibelsToGain(gain->get());b.applyGainRamp(0,n,lastGain,g);lastGain=g;}
 void timerCallback()override{
  if(cap!=3)return;
  if(recLen<getSampleRate()/2){cap=0;return;}
  mt::Audio a;for(int c=0;c<std::min(2,getTotalNumInputChannels());++c)a.emplace_back(rec.getReadPointer(c),rec.getReadPointer(c)+recLen);
  rec.setSize(0,0);cap=4;const double sr=getSampleRate(),start=recStart/sr;
  juce::WeakReference<Processor>self(this);
  pool.addJob([self,a,sr,start]{auto t=mt::analyze(a,sr);
   juce::MessageManager::callAsync([self,a,t,start]{if(self){self->startSec=start;self->load(a,t);self->encode();self->snapshot();self->cap=0;}});});}
 void load(const mt::Audio&a,const mt::Track&t){
  auto r=mt::render(a,t);{const juce::SpinLock::ScopedLockType l(lock);original=a;current.swap(r);track=t;}
  undo.clear();redo.clear();++revision;}
 void rerender(){auto r=mt::render(original,track);const juce::SpinLock::ScopedLockType l(lock);current.swap(r);}
 void encode(){
  peak=1;for(auto&c:original)for(float v:c)peak=std::max(peak,(double)std::abs(v));
  juce::AudioBuffer<float>tmp((int)original.size(),(int)original[0].size());
  for(int c=0;c<tmp.getNumChannels();++c)for(int i=0;i<tmp.getNumSamples();++i)tmp.setSample(c,i,float(original[c][i]/peak));
  blob.reset();auto*os=new juce::MemoryOutputStream(blob,false);juce::FlacAudioFormat f;
  std::unique_ptr<juce::AudioFormatWriter>w(f.createWriterFor(os,track.sr,(unsigned)tmp.getNumChannels(),24,{},0));
  if(w)w->writeFromAudioSampleBuffer(tmp,0,tmp.getNumSamples());else delete os;}
 void snapshot(){
  juce::MemoryOutputStream m;m.writeInt(keyId);m.writeInt(scaleId);m.writeDouble(startSec);m.writeDouble(peak);
  m.writeInt((int)blob.getSize());m.write(blob.getData(),blob.getSize());m.writeInt(track.hop);
  m.writeInt((int)track.f0.size());for(double f:track.f0)m.writeFloat((float)f);
  m.writeInt((int)track.notes.size());for(auto&n:track.notes){m.writeInt(n.a);m.writeInt(n.b);m.writeDouble(n.midi);m.writeDouble(n.offset);m.writeDouble(n.flat);}
  {const juce::ScopedLock l(stateLock);saved=m.getMemoryBlock();}
  updateHostDisplay(ChangeDetails().withNonParameterStateChanged(true));}
 void getStateInformation(juce::MemoryBlock&d)override{
  juce::MemoryOutputStream m(d,false);m.writeInt(0x4D544E31);m.writeFloat(gain->get());m.writeBool(bypass->get());
  const juce::ScopedLock l(stateLock);m.write(saved.getData(),saved.getSize());}
 void setStateInformation(const void*d,int size)override{
  juce::MemoryInputStream m(d,(size_t)size,false);if(m.readInt()!=0x4D544E31)return;
  *gain=m.readFloat();*bypass=m.readBool();
  juce::MemoryBlock rest;m.readIntoMemoryBlock(rest);if(rest.isEmpty())return;
  {const juce::ScopedLock l(stateLock);saved=rest;}
  juce::WeakReference<Processor>self(this);
  auto apply=[self,rest]{if(self)self->restore(rest);};
  if(juce::MessageManager::getInstance()->isThisTheMessageThread())apply();else juce::MessageManager::callAsync(apply);}
 void restore(const juce::MemoryBlock&d){
  juce::MemoryInputStream m(d,false);const int k=m.readInt(),sc=m.readInt();const double start=m.readDouble(),pk=m.readDouble();
  const int bytes=m.readInt();if(bytes<=0||bytes>m.getNumBytesRemaining())return;
  juce::MemoryBlock flac;m.readIntoMemoryBlock(flac,bytes);
  juce::FlacAudioFormat f;std::unique_ptr<juce::AudioFormatReader>r(f.createReaderFor(new juce::MemoryInputStream(flac,false),true));
  if(!r)return;juce::AudioBuffer<float>tmp((int)r->numChannels,(int)r->lengthInSamples);r->read(&tmp,0,tmp.getNumSamples(),0,true,true);tmp.applyGain((float)pk);
  mt::Audio a;for(int c=0;c<tmp.getNumChannels();++c)a.emplace_back(tmp.getReadPointer(c),tmp.getReadPointer(c)+tmp.getNumSamples());
  mt::Track t;t.sr=r->sampleRate;t.hop=m.readInt();const int nf=m.readInt();if(t.hop<=0||nf<0||nf>200000)return;
  for(int i=0;i<nf;++i)t.f0.push_back(m.readFloat());
  const int nn=m.readInt();if(nn<0||nn>100000)return;
  for(int i=0;i<nn;++i){mt::Note x{};x.a=m.readInt();x.b=m.readInt();x.midi=m.readDouble();x.offset=m.readDouble();x.flat=m.readDouble();if(x.a>=0&&x.b<=nf&&x.a<x.b)t.notes.push_back(x);}
  keyId=k;scaleId=sc;startSec=start;peak=pk;blob=flac;load(a,t);}
 void prepareToPlay(double,int)override{if(cap==1||cap==2)cap=0;}
 void releaseResources()override{}
 bool isBusesLayoutSupported(const BusesLayout&l)const override{auto o=l.getMainOutputChannelSet();
  return o==l.getMainInputChannelSet()&&(o==juce::AudioChannelSet::mono()||o==juce::AudioChannelSet::stereo());}
 juce::AudioProcessorParameter*getBypassParameter()const override{return bypass;}
 juce::AudioProcessorEditor*createEditor()override;bool hasEditor()const override{return true;}
 const juce::String getName()const override{return "ModeTrack PitCh";}
 bool acceptsMidi()const override{return false;}bool producesMidi()const override{return false;}
 double getTailLengthSeconds()const override{return 0;}
 int getNumPrograms()override{return 1;}int getCurrentProgram()override{return 0;}
 void setCurrentProgram(int)override{}const juce::String getProgramName(int)override{return {};}
 void changeProgramName(int,const juce::String&)override{}
 JUCE_DECLARE_WEAK_REFERENCEABLE(Processor)
};

struct Main:juce::AudioProcessorEditor,juce::Timer,juce::FileDragAndDropTarget{
 Processor&p;mt::Audio&original,&current;mt::Track&track;std::vector<std::vector<mt::Note>>&undo,&redo;std::atomic<long>&play;
 std::set<int>sel;int seenStatus=0;bool waveDrag=false;double waveFrom=0;
 juce::TextButton in{"Importar"},pl{"Play"},pa{"Pause"},sp{"Stop"},lp{"Loop"},ps{"Seleccion"},un{"Undo"},rd{"Redo"},by{"Bypass"},md{"MIDI"};juce::ComboBox bits,rate,chans;int seen=-1;long shown=0;
 juce::TextButton open{"Capturar"},save{"Exportar WAV"},snap{"Snap a escala"},fit{"Ajustar seleccion"};
 juce::ComboBox key,scale;juce::Slider flat;juce::Label info;
 std::unique_ptr<juce::FileChooser>chooser;
 double viewStart=0,viewLen=8,dragY=0;int lo=48,hi=72;std::vector<mt::Note>before;bool busy=false;
 static constexpr int top=150,left=50;
 Main(Processor&pr):AudioProcessorEditor(pr),p(pr),original(pr.original),current(pr.current),track(pr.track),undo(pr.undo),redo(pr.redo),play(pr.play){
  for(auto*c:std::initializer_list<juce::Component*>{&open,&save,&snap,&fit,&key,&scale,&flat,&info})addAndMakeVisible(c);
  for(auto*c:std::initializer_list<juce::Component*>{&open,&save,&snap,&fit,&flat})c->setWantsKeyboardFocus(false);
  key.addItemList({"C","C#","D","D#","E","F","F#","G","G#","A","A#","B"},1);
  scale.addItemList({"Major","Natural Minor","Harmonic Minor","Melodic Minor","Chromatic","Pentatonic Major","Pentatonic Minor","Blues","Dorian","Phrygian","Lydian","Mixolydian","Locrian"},1);
  key.setSelectedId(p.keyId);scale.setSelectedId(p.scaleId);key.onChange=scale.onChange=[this]{p.keyId=key.getSelectedId();p.scaleId=scale.getSelectedId();p.snapshot();repaint();};
  snap.setClickingTogglesState(true);snap.setToggleState(true,juce::dontSendNotification);
  snap.setColour(juce::TextButton::buttonOnColourId,orange.darker());
  flat.setRange(0,100,1);flat.setTextValueSuffix(" % aplanar");
  flat.onDragStart=[this]{before=track.notes;};
  flat.onValueChange=[this]{for(int i:sel)track.notes[i].flat=flat.getValue()/100;};
  flat.onDragEnd=[this]{commit();};
  open.onClick=[this]{p.capture();};save.onClick=[this]{exportWav();};
  fit.onClick=[this]{before=track.notes;for(int i:sel){auto&n=track.notes[i];n.offset=nearest(n.midi+n.offset)-n.midi;}commit();};
  setWantsKeyboardFocus(true);for(auto*c:std::initializer_list<juce::Component*>{&in,&pl,&pa,&sp,&lp,&ps,&un,&rd,&by,&md,&bits,&rate,&chans}){addAndMakeVisible(c);c->setWantsKeyboardFocus(false);}
  bits.addItemList({"16-bit","24-bit","32 float"},1);bits.setSelectedId(2);
  rate.addItemList({"Hz orig.","44.1k","48k","88.2k","96k"},1);rate.setSelectedId(1);
  chans.addItemList({"Can. orig.","Mono","Stereo"},1);chans.setSelectedId(1);
  lp.setClickingTogglesState(true);by.setClickingTogglesState(true);
  for(auto*c:{&lp,&by})c->setColour(juce::TextButton::buttonOnColourId,orange.darker());
  in.onClick=[this]{chooser=std::make_unique<juce::FileChooser>("Importar audio",juce::File(),"*.wav;*.aif;*.aiff;*.mp3");
   chooser->launchAsync(juce::FileBrowserComponent::openMode|juce::FileBrowserComponent::canSelectFiles,[this](const juce::FileChooser&c){if(c.getResult().existsAsFile())p.importFile(c.getResult());});};
  pl.onClick=[this]{p.play_();};pa.onClick=[this]{p.pause();};sp.onClick=[this]{p.stop();repaint();};
  lp.onClick=[this]{p.loop=lp.getToggleState();};
  ps.onClick=[this]{if(sel.empty())return;p.selA=(long)track.notes[*sel.begin()].a*track.hop;p.selB=(long)track.notes[*sel.rbegin()].b*track.hop;p.pos=(double)p.selA;p.play_();repaint();};
  un.onClick=[this]{if(!busy)history(undo,redo);};rd.onClick=[this]{if(!busy)history(redo,undo);};
  by.onClick=[this]{*p.bypass=by.getToggleState();};
  md.onClick=[this]{if(track.notes.empty())return;chooser=std::make_unique<juce::FileChooser>("Exportar MIDI",juce::File(),"*.mid");
   chooser->launchAsync(juce::FileBrowserComponent::saveMode|juce::FileBrowserComponent::warnAboutOverwriting,[this](const juce::FileChooser&c){
    if(c.getResult()!=juce::File())p.say(p.exportMidi(c.getResult().withFileExtension("mid"))?"MIDI exportado":"Error al exportar MIDI");});};
  setResizable(true,true);setResizeLimits(900,450,3000,1800);setSize(1100,600);startTimerHz(30);}
 int nearest(double m){return mt::nearestNote(m,key.getSelectedId()-1,mt::scales[scale.getSelectedId()-1]);}
 void rerender(){p.rerender();}
 void commit(){
  bool same=before.size()==track.notes.size();
  for(size_t i=0;same&&i<before.size();++i)same=before[i].a==track.notes[i].a&&before[i].b==track.notes[i].b&&before[i].offset==track.notes[i].offset&&before[i].flat==track.notes[i].flat;
  if(!same){undo.push_back(before);redo.clear();rerender();p.snapshot();}repaint();}
 void history(std::vector<std::vector<mt::Note>>&from,std::vector<std::vector<mt::Note>>&to){
  if(from.empty())return;to.push_back(track.notes);track.notes=from.back();from.pop_back();sel.clear();rerender();p.snapshot();repaint();}
 void exportWav(){
  if(p.exporting){p.cancel=true;return;}
  if(current.empty())return;
  chooser=std::make_unique<juce::FileChooser>("Exportar audio afinado",juce::File(),"*.wav");
  chooser->launchAsync(juce::FileBrowserComponent::saveMode|juce::FileBrowserComponent::warnAboutOverwriting,[this](const juce::FileChooser&c){
   const double rates[]{0,44100,48000,88200,96000};const int depth[]{16,24,32};
   if(c.getResult()!=juce::File())p.exportWav(c.getResult().withFileExtension("wav"),depth[bits.getSelectedItemIndex()],rates[rate.getSelectedItemIndex()],chans.getSelectedItemIndex());});}
 bool isInterestedInFileDrag(const juce::StringArray&f)override{return f.size()==1&&juce::File(f[0]).hasFileExtension("wav;aif;aiff;mp3");}
 void filesDropped(const juce::StringArray&f,int,int)override{p.importFile(juce::File(f[0]));}
 double sampleAt(float x)const{return juce::jlimit(0.0,current.empty()?0.0:(double)current[0].size(),(viewStart+(x-left)/(getWidth()-left)*viewLen)*track.sr);}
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
  if(!current.empty()){
   if(p.selB>p.selA){g.setColour(orange.withAlpha(.25f));const float x1=xOf(p.selA/track.sr);g.fillRect(x1,112.f,xOf(p.selB/track.sr)-x1,36.f);}
   g.setColour(orange);const long len=(long)current[0].size();
   for(int x=left;x<getWidth();++x){const long a=(long)sampleAt((float)x),e=std::min(len,(long)sampleAt(x+1.f));float peak=0;
    for(long i=a;i<e;i+=std::max(1L,(e-a)/64))peak=std::max(peak,std::abs(current[0][i]));
    g.drawVerticalLine(x,130-18*std::min(1.f,peak),131+18*std::min(1.f,peak));}
   g.setColour(juce::Colours::white);g.fillRect(xOf(play/track.sr),112.f,1.5f,36.f);}
  g.setColour(orange);g.setFont(22);g.drawText("ModeTrack PitCh",8,4,240,34,juce::Justification::centredLeft);}
 void resized()override{
  int x=250;for(auto*b:{&open,&save,&fit,&snap}){b->setBounds(x,8,130,28);x+=138;}
  key.setBounds(8,48,70,26);scale.setBounds(84,48,170,26);flat.setBounds(264,48,300,26);info.setBounds(574,48,getWidth()-580,26);
  const int bw=(getWidth()-16)/13;int bx=8;for(auto*c:std::initializer_list<juce::Component*>{&in,&pl,&pa,&sp,&lp,&ps,&un,&rd,&by,&md,&bits,&rate,&chans}){c->setBounds(bx,80,bw-4,26);bx+=bw;}}
 void describe(){
  if(sel.empty())return;auto&n=track.notes[*sel.begin()];const double m=n.midi+n.offset;const int near=(int)std::lround(m);
  info.setText(noteName(near)+"  "+String((m-near)*100,0)+" ct  "+String(440*std::pow(2,(m-69)/12),1)+" Hz  "
   +String((n.b-n.a)*track.hop/track.sr,2)+" s",juce::dontSendNotification);
  flat.setValue(n.flat*100,juce::dontSendNotification);}
 void mouseDown(const juce::MouseEvent&e)override{
  grabKeyboardFocus();if(busy)return;before=track.notes;dragY=e.position.y;
  waveDrag=e.position.y>=112&&e.position.y<top;
  if(waveDrag){waveFrom=sampleAt(e.position.x);p.selA=p.selB=0;p.pos=waveFrom;play=(long)waveFrom;repaint();return;}
  const int i=hit(e.position);
  if(i<0){sel.clear();if(e.position.x>left){p.selA=p.selB=0;p.pos=sampleAt(e.position.x);play=(long)p.pos.load();}}
  else if(e.mods.isCommandDown()){if(!sel.erase(i))sel.insert(i);}
  else if(!sel.count(i))sel={i};
  describe();repaint();}
 void mouseDrag(const juce::MouseEvent&e)override{
  if(waveDrag){const double v=sampleAt(e.position.x);if(std::abs(e.getDistanceFromDragStartX())>4){p.selA=(long)std::min(v,waveFrom);p.selB=(long)std::max(v,waveFrom);p.pos=(double)p.selA;repaint();}return;}
  if(busy||sel.empty()||before.size()!=track.notes.size())return;
  const double d=(dragY-e.position.y)/rowH();
  for(int i:sel){auto&n=track.notes[i];double target=n.midi+before[i].offset+d;
   if(e.mods.isShiftDown())target=n.midi+before[i].offset+d*.1;
   else if(snap.getToggleState()&&std::abs(e.getDistanceFromDragStartY())>3)target=nearest(target);
   n.offset=std::abs(e.getDistanceFromDragStartY())>3?target-n.midi:before[i].offset;}
  describe();repaint();}
 void mouseUp(const juce::MouseEvent&)override{if(!busy&&!waveDrag)commit();waveDrag=false;}
 void mouseDoubleClick(const juce::MouseEvent&e)override{ // separar nota
  const int i=busy?-1:hit(e.position);if(i<0)return;
  const int f=int((viewStart+(e.position.x-left)/(getWidth()-left)*viewLen)*track.sr/track.hop);
  auto n=track.notes[i];if(f-n.a<4||n.b-f<4)return;
  before=track.notes;auto second=n;second.a=f;second.midi=mt::median(track,f,n.b);
  n.b=f;n.midi=mt::median(track,n.a,f);track.notes[i]=n;track.notes.insert(track.notes.begin()+i+1,second);sel={i};commit();}
 void mouseWheelMove(const juce::MouseEvent&e,const juce::MouseWheelDetails&w)override{
  if(e.mods.isAltDown()){const int d=w.deltaY>0?-1:1;if(hi-lo+2*d>=11&&hi-lo+2*d<=60){lo-=d;hi+=d;}}
  else if(e.mods.isCommandDown())viewLen=juce::jlimit(1.0,120.0,viewLen*(w.deltaY>0?.8:1.25));
  else viewStart=std::max(0.0,viewStart-w.deltaY*viewLen*.3);repaint();}
 bool keyPressed(const juce::KeyPress&k)override{
  if(busy)return false;const int c=k.getKeyCode();const bool cmd=k.getModifiers().isCommandDown();
  if(cmd&&c=='Z')history(undo,redo);
  else if(cmd&&c=='Y')history(redo,undo);
  else if(c==juce::KeyPress::upKey||c==juce::KeyPress::downKey){
   before=track.notes;const double d=(c==juce::KeyPress::upKey?1:-1)*(k.getModifiers().isShiftDown()?.01:1);
   for(int i:sel)track.notes[i].offset+=d;describe();commit();}
  else if(c=='J'&&sel.size()==1&&*sel.begin()+1<(int)track.notes.size()){
   const int i=*sel.begin();before=track.notes;auto&n=track.notes[i];
   if(track.notes[i+1].a-n.b>5)return true;
   n.b=track.notes[i+1].b;n.midi=mt::median(track,n.a,n.b);track.notes.erase(track.notes.begin()+i+1);commit();}
  else return false;return true;}
 void timerCallback()override{
  const int c=p.cap;busy=c==4;
  save.setButtonText(p.exporting?"Cancelar":"Exportar WAV");by.setToggleState(p.bypass->get(),juce::dontSendNotification);
  if(seenStatus!=p.statusId){seenStatus=p.statusId;info.setText(p.status,juce::dontSendNotification);}
  open.setButtonText(c==0?"Capturar":c==1?"Pulsa PLAY...":c==2?"Detener captura":"Analizando...");
  if(seen!=p.revision){seen=p.revision;sel.clear();viewStart=0;key.setSelectedId(p.keyId,juce::dontSendNotification);scale.setSelectedId(p.scaleId,juce::dontSendNotification);
   lo=127;hi=0;for(auto&n:track.notes){lo=std::min(lo,(int)n.midi-5);hi=std::max(hi,(int)n.midi+6);}
   if(track.notes.empty()){lo=48;hi=72;}
   info.setText(juce::String((int)track.notes.size())+" notas",juce::dontSendNotification);repaint();}
  if(shown!=play){shown=play;const double t=shown/track.sr;if((p.rolling||p.preview)&&(t<viewStart||t>viewStart+viewLen))viewStart=t;repaint();}}
};
juce::AudioProcessorEditor*Processor::createEditor(){return new Main(*this);}
juce::AudioProcessor*JUCE_CALLTYPE createPluginFilter(){return new Processor();}
