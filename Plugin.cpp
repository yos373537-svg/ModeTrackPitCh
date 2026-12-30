#include <juce_audio_utils/juce_audio_utils.h>
#include <juce_dsp/juce_dsp.h>
#include <atomic>
#include "Engine.h"
using APVTS=juce::AudioProcessorValueTreeState;
static const juce::StringArray keys{"C","C#","D","D#","E","F","F#","G","G#","A","A#","B"};
static const juce::StringArray scaleNames{"Major","Natural Minor","Harmonic Minor","Melodic Minor","Chromatic","Pentatonic Major","Pentatonic Minor","Blues","Dorian","Phrygian","Lydian","Mixolydian","Locrian"};
struct Knob{const char*id,*name,*unit;float lo,hi,step,def;};
static const Knob knobs[]={{"correction","Correction"," %",0,100,.1f,100},{"speed","Speed"," %",0,100,.1f,30},
 {"humanize","Humanize"," %",0,100,.1f,0},{"pass","Passing Notes"," ms",0,300,1,80},{"fine","Fine Tune"," ct",-100,100,.1f,0},
 {"ref","Reference"," Hz",400,480,.1f,440},{"mix","Mix"," %",0,100,.1f,100},{"gain","Output Gain"," dB",-24,24,.1f,0}};

struct Processor:juce::AudioProcessor{
 APVTS state;mt::Yin yin;mt::Shifter shifter;mt::Corrector corr;
 juce::dsp::DelayLine<float,juce::dsp::DelayLineInterpolationTypes::None> dry{1<<15};
 juce::SmoothedValue<float>gain,mix;
 std::vector<float>ring,frame;int pos=0,count=0,hop=512;double f0=0,semis=0;
 std::array<double,12>hist{};std::atomic<int>detected{-1};
 static APVTS::ParameterLayout layout(){APVTS::ParameterLayout l;
  l.add(std::make_unique<juce::AudioParameterChoice>(juce::ParameterID{"key",1},"Key",keys,0));
  l.add(std::make_unique<juce::AudioParameterChoice>(juce::ParameterID{"scale",1},"Scale",scaleNames,0));
  l.add(std::make_unique<juce::AudioParameterBool>(juce::ParameterID{"bypass",1},"Bypass",false));
  for(auto&k:knobs)l.add(std::make_unique<juce::AudioParameterFloat>(juce::ParameterID{k.id,1},k.name,
    juce::NormalisableRange<float>(k.lo,k.hi,k.step),k.def,juce::AudioParameterFloatAttributes().withLabel(k.unit+1)));
  return l;}
 Processor():AudioProcessor(BusesProperties().withInput("In",juce::AudioChannelSet::stereo()).withOutput("Out",juce::AudioChannelSet::stereo())),state(*this,nullptr,"MT",layout()){}
 float v(const char*id)const{return state.getRawParameterValue(id)->load();}
 bool isBusesLayoutSupported(const BusesLayout&l)const override{auto o=l.getMainOutputChannelSet();
  return o==l.getMainInputChannelSet()&&(o==juce::AudioChannelSet::mono()||o==juce::AudioChannelSet::stereo());}
 void prepareToPlay(double sr,int block)override{
  yin.prepare(sr);shifter.prepare(sr);corr={};ring.assign(yin.size(),0);frame=ring;pos=count=0;f0=semis=0;hop=int(sr*.01);
  dry.prepare({sr,(juce::uint32)block,2});dry.setDelay((float)shifter.L);setLatencySamples(shifter.L);
  gain.reset(sr,.02);mix.reset(sr,.02);hist.fill(0);}
 void releaseResources()override{}
 void processBlock(juce::AudioBuffer<float>&b,juce::MidiBuffer&)override{
  juce::ScopedNoDenormals nd;const int nch=std::min(2,b.getNumChannels());
  mt::Settings s{(int)v("key"),(int)v("scale"),v("correction")/100,v("speed")/100,v("humanize")/100,v("fine"),v("ref"),v("pass")};
  const bool off=v("bypass")>.5f;
  gain.setTargetValue(off?1.f:juce::Decibels::decibelsToGain(v("gain")));mix.setTargetValue(off?0.f:v("mix")/100);
  for(int i=0;i<b.getNumSamples();++i){
   float x[2]{},wet[2]{};for(int c=0;c<nch;++c)x[c]=wet[c]=b.getSample(c,i);
   ring[pos]=nch>1?.5f*(x[0]+x[1]):x[0];pos=(pos+1)%(int)ring.size();
   if(++count>=hop){count=0;
    std::rotate_copy(ring.begin(),ring.begin()+pos,ring.end(),frame.begin());
    f0=yin.detect(frame.data());semis=corr.step(f0,hop/getSampleRate(),s);
    if(f0>0){hist[(((int)std::lround(69+12*std::log2(f0/s.ref)))%12+12)%12]+=1;detected=mt::detectKey(hist);}}
   shifter.process(wet,nch,std::pow(2.0,semis/12),f0>0?getSampleRate()/f0:getSampleRate()/150);
   const float g=gain.getNextValue(),m=mix.getNextValue();
   for(int c=0;c<nch;++c){dry.pushSample(c,x[c]);b.setSample(c,i,g*(m*wet[c]+(1-m)*dry.popSample(c)));}}}
 juce::AudioProcessorEditor*createEditor()override;
 bool hasEditor()const override{return true;}
 const juce::String getName()const override{return "ModeTrack PitCh";}
 bool acceptsMidi()const override{return false;}bool producesMidi()const override{return false;}
 double getTailLengthSeconds()const override{return 0;}
 int getNumPrograms()override{return 1;}int getCurrentProgram()override{return 0;}
 void setCurrentProgram(int)override{}const juce::String getProgramName(int)override{return {};}
 void changeProgramName(int,const juce::String&)override{}
 void getStateInformation(juce::MemoryBlock&m)override{if(auto x=state.copyState().createXml())copyXmlToBinary(*x,m);}
 void setStateInformation(const void*d,int n)override{if(auto x=getXmlFromBinary(d,n))if(x->hasTagName("MT"))state.replaceState(juce::ValueTree::fromXml(*x));}
};

struct Dial:juce::Slider{void mouseDoubleClick(const juce::MouseEvent&)override{showTextBox();}};
struct Editor:juce::AudioProcessorEditor,juce::Timer{
 Processor&p;Dial dial[8];juce::Label name[8],info;juce::ComboBox key,scale;juce::ToggleButton bypass{"Bypass"};
 std::unique_ptr<APVTS::SliderAttachment>sa[8];std::unique_ptr<APVTS::ComboBoxAttachment>ka,ca;std::unique_ptr<APVTS::ButtonAttachment>ba;
 Editor(Processor&pr):AudioProcessorEditor(pr),p(pr){
  const juce::Colour orange(0xffff8a00);
  for(int i=0;i<8;++i){auto&d=dial[i];
   d.setSliderStyle(juce::Slider::RotaryVerticalDrag);d.setTextBoxStyle(juce::Slider::TextBoxBelow,false,90,22);
   d.setColour(juce::Slider::rotarySliderFillColourId,orange);d.setColour(juce::Slider::thumbColourId,orange);
   d.setVelocityModeParameters(.3,1,0,true,juce::ModifierKeys::shiftModifier);
   sa[i]=std::make_unique<APVTS::SliderAttachment>(p.state,knobs[i].id,d);
   d.setTextValueSuffix(knobs[i].unit);d.updateText();
   name[i].setText(knobs[i].name,juce::dontSendNotification);name[i].setJustificationType(juce::Justification::centred);
   addAndMakeVisible(d);addAndMakeVisible(name[i]);}
  key.addItemList(keys,1);scale.addItemList(scaleNames,1);
  ka=std::make_unique<APVTS::ComboBoxAttachment>(p.state,"key",key);
  ca=std::make_unique<APVTS::ComboBoxAttachment>(p.state,"scale",scale);
  ba=std::make_unique<APVTS::ButtonAttachment>(p.state,"bypass",bypass);
  for(juce::Component*c:{(juce::Component*)&key,(juce::Component*)&scale,(juce::Component*)&bypass,(juce::Component*)&info})addAndMakeVisible(c);
  setResizable(true,true);setResizeLimits(640,360,1600,900);setSize(800,450);startTimerHz(10);}
 void timerCallback()override{int k=p.detected;info.setText(k<0?"Tonalidad: --":"Tonalidad estimada: "+keys[k%12]+(k<12?" Major":" Minor"),juce::dontSendNotification);}
 void paint(juce::Graphics&g)override{g.fillAll(juce::Colour(0xff111214));g.setColour(juce::Colour(0xffff8a00));
  g.setFont(juce::Font(juce::FontOptions(26.0f,juce::Font::bold)));g.drawText("ModeTrack PitCh",16,8,300,36,juce::Justification::centredLeft);}
 void resized()override{auto r=getLocalBounds().reduced(16);r.removeFromTop(40);
  auto top=r.removeFromTop(32);key.setBounds(top.removeFromLeft(90));top.removeFromLeft(8);scale.setBounds(top.removeFromLeft(180));
  bypass.setBounds(top.removeFromRight(90));info.setBounds(top.reduced(12,0));
  int w=r.getWidth()/4,h=r.getHeight()/2;
  for(int i=0;i<8;++i){juce::Rectangle<int>c(r.getX()+i%4*w,r.getY()+i/4*h,w,h);name[i].setBounds(c.removeFromTop(24));dial[i].setBounds(c.reduced(6));}}
};
juce::AudioProcessorEditor*Processor::createEditor(){return new Editor(*this);}
juce::AudioProcessor*JUCE_CALLTYPE createPluginFilter(){return new Processor();}
