#pragma once
// Motor monofónico de ModeTrack PitCh (C++17, sin JUCE)
#include <algorithm>
#include <array>
#include <cmath>
#include <vector>
namespace mt {
// Máscaras de 12 bits, bit 0 = tónica. Una escala propia es otra máscara.
inline int mask(std::initializer_list<int> n){int m=0;for(int i:n)m|=1<<i;return m;}
inline const std::array<int,13> scales{
 mask({0,2,4,5,7,9,11}),mask({0,2,3,5,7,8,10}),mask({0,2,3,5,7,8,11}),mask({0,2,3,5,7,9,11}),
 4095,mask({0,2,4,7,9}),mask({0,3,5,7,10}),mask({0,3,5,6,7,10}),mask({0,2,3,5,7,9,10}),
 mask({0,1,3,5,7,8,10}),mask({0,2,4,6,7,9,11}),mask({0,2,4,5,7,9,10}),mask({0,1,3,5,6,8,10})};
inline bool inScale(int note,int key,int m){return (m>>(((note-key)%12+12)%12))&1;}
inline int nearestNote(double midi,int key,int m){
 int best=(int)std::lround(midi);double d=1e9;
 for(int n=(int)midi-12;n<=(int)midi+13;++n)
  if(inScale(n,key,m)&&std::abs(n-midi)<d){d=std::abs(n-midi);best=n;}
 return best;}

// YIN. Devuelve 0 si no hay un tono claro.
struct Yin{
 double sr=48000;int W=1024,tMin=40,tMax=700;std::vector<float>d;
 void prepare(double s){sr=s;W=int(s*.021);tMin=int(s/1100);tMax=int(s/70)+1;d.assign(tMax+1,0.f);}
 int size()const{return W+tMax;}
 double detect(const float*x){
  double sum=0,energy=0;for(int i=0;i<W;++i)energy+=x[i]*x[i];
  if(energy/W<1e-6)return 0;
  d[0]=1;
  for(int t=1;t<=tMax;++t){double a=0;for(int i=0;i<W;++i){double e=x[i]-x[i+t];a+=e*e;}
   sum+=a;d[t]=sum>0?float(a*t/sum):1.f;}
  for(int t=tMin;t<tMax;++t)if(d[t]<0.15f){
   while(t+1<tMax&&d[t+1]<d[t])++t;
   double a=d[t-1],b=d[t],c=d[t+1],den=a-2*b+c;
   return sr/(t+(den!=0?0.5*(a-c)/den:0));}
  return 0;}
};

// Desplazador síncrono al periodo: con ratio 1 es un retardo exacto.
struct Shifter{
 std::vector<float>buf[2];int w=0,fade=0,fadeLen=1,L=0;double d=0,old=0;
 void prepare(double sr){L=int(sr/70)+64;for(auto&b:buf)b.assign(1<<15,0.f);w=fade=0;d=L;}
 float read(int ch,double delay)const{double p=w-delay;int i=(int)std::floor(p);float f=float(p-i);
  return buf[ch][i&32767]*(1-f)+buf[ch][(i+1)&32767]*f;}
 void process(float*s,int nch,double ratio,double period){
  for(int c=0;c<nch;++c)buf[c][w]=s[c];
  d+=1-ratio;old+=1-ratio;
  if(!fade&&period>0&&std::abs(d-L)>period*.55){old=d;d+=d<L?period:-period;fade=fadeLen=std::max(16,int(period*.5));}
  d=std::clamp(d,2.0,30000.0);
  float g=fade?float(fade)/fadeLen:0.f;
  for(int c=0;c<nch;++c)s[c]=read(c,d)*(1-g)+(g>0?read(c,std::max(2.0,old))*g:0.f);
  if(fade)--fade;
  w=(w+1)&32767;}
};

struct Settings{int key=0,scale=0;double correction=1,speed=.3,humanize=0,fine=0,ref=440,passMs=80;};
// Decide el desplazamiento en semitonos a partir del tono detectado.
struct Corrector{
 double shift=0,held=0;int last=-999;
 double step(double f0,double dt,const Settings&s){
  double want=0,tau=.03;
  if(f0>0){
   double midi=69+12*std::log2(f0/s.ref);int raw=(int)std::lround(midi);
   held=raw==last?held+dt:0;last=raw;
   bool passing=!inScale(raw,s.key,scales[s.scale])&&held*1000<s.passMs;
   if(!passing)want=(nearestNote(midi,s.key,scales[s.scale])-midi)*s.correction;
   tau=.001+.4*(1-s.speed)*(1-s.speed);
   if(held>.2)tau*=1+8*s.humanize;
  }else{last=-999;held=0;}
  shift+=(want-shift)*(1-std::exp(-dt/tau));
  return shift+s.fine/100;}
};

// Krumhansl: devuelve 0-11 mayor, 12-23 menor.
inline int detectKey(const std::array<double,12>&h){
 const double p[2][12]={{6.35,2.23,3.48,2.33,4.38,4.09,2.52,5.19,2.39,3.66,2.29,2.88},
                        {6.33,2.68,3.52,5.38,2.6,3.53,2.54,4.75,3.98,2.69,3.34,3.17}};
 double mh=0;for(double v:h)mh+=v/12;
 int best=0;double top=-1e18;
 for(int m=0;m<2;++m){double mp=0,nn=0;for(double v:p[m])mp+=v/12;for(double v:p[m])nn+=(v-mp)*(v-mp);
  for(int k=0;k<12;++k){double r=0;for(int i=0;i<12;++i)r+=(h[(i+k)%12]-mh)*(p[m][i]-mp);
   r/=std::sqrt(nn);if(r>top){top=r;best=m*12+k;}}}
 return best;}
}
