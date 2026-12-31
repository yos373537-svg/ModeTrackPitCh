#pragma once
// Análisis por notas y resíntesis TD-PSOLA (conserva duración y, en gran parte, formantes)
#include "Engine.h"
namespace mt {
using Audio=std::vector<std::vector<float>>;
struct Note{int a,b;double midi,offset=0,flat=0;bool edited()const{return std::abs(offset)>1e-4||flat>0;}};
struct Track{double sr=48000;int hop=480;std::vector<double>f0;std::vector<Note>notes;};
inline double toMidi(double f){return 69+12*std::log2(f/440);}
inline double median(const Track&t,int a,int b){std::vector<double>v;
 for(int i=a;i<b;++i)if(t.f0[i]>0)v.push_back(toMidi(t.f0[i]));
 if(v.empty())return 60;std::nth_element(v.begin(),v.begin()+v.size()/2,v.end());return v[v.size()/2];}
inline Track analyze(const Audio&x,double sr){
 Track t;t.sr=sr;t.hop=int(sr*.01);Yin y;y.prepare(sr);std::vector<float>fr(y.size());
 const long n=(long)x[0].size();
 for(long p=0;p<n;p+=t.hop){
  for(int i=0;i<y.size();++i){long j=p+i-y.size()/2;float s=0;if(j>=0&&j<n)for(auto&c:x)s+=c[j]/x.size();fr[i]=s;}
  t.f0.push_back(y.detect(fr.data()));}
 const int N=(int)t.f0.size();
 for(int i=0;i<N;){
  if(t.f0[i]<=0){++i;continue;}
  int j=i+1;double ref=toMidi(t.f0[i]);
  while(j<N&&t.f0[j]>0){
   // nueva nota si el tono se aleja de forma sostenida (50 ms)
   int far=0;for(int k=j;k<std::min(N,j+5);++k)far+=t.f0[k]>0&&std::abs(toMidi(t.f0[k])-ref)>.7;
   if(far==5)break;
   if(j-i<15)ref=median(t,i,j+1);
   ++j;}
  if(j-i>=6)t.notes.push_back({i,j,median(t,i,j)});
  i=j;}
 return t;}
// Solo se reprocesan las notas editadas: el resto queda idéntico al original.
inline Audio render(const Audio&x,const Track&t){
 Audio out=x;const long n=(long)x[0].size();
 for(auto&nt:t.notes){
  if(!nt.edited())continue;
  const long a=nt.a*(long)t.hop,b=std::min(n,nt.b*(long)t.hop);if(b-a<t.hop*3)continue;
  auto frame=[&](long s){return std::clamp(int(s/t.hop),nt.a,std::min(nt.b,(int)t.f0.size())-1);};
  auto period=[&](long s){double f=t.f0[frame(s)];return t.sr/(f>0?f:440*std::pow(2,(nt.midi-69)/12));};
  auto mono=[&](long i){float s=0;for(auto&c:x)s+=c[i];return s;};
  std::vector<long>m;
  auto peak=[&](long lo,long hi){lo=std::max(0L,lo);hi=std::min(n-1,hi);long best=lo;
   for(long i=lo;i<=hi;++i)if(mono(i)>mono(best))best=i;return best;};
  for(long p=peak(a,a+long(period(a)));p<b;){m.push_back(p);double T=period(p);p=peak(p+long(T*.8),p+long(T*1.2));if(p<=m.back())break;}
  if(m.size()<3)continue;
  Audio y(x.size(),std::vector<float>(b-a,0.f));std::vector<float>w(b-a,0.f);size_t k=0;
  for(double s=m[0];s<b;){
   while(k+1<m.size()&&std::abs(m[k+1]-s)<=std::abs(m[k]-s))++k;
   const long T=long(period(m[k]));
   for(long i=-T;i<=T;++i){long src=m[k]+i,dst=long(s)+i-a;
    if(src<0||src>=n||dst<0||dst>=b-a)continue;
    float h=.5f+.5f*(float)std::cos(3.14159265358979*i/T);w[dst]+=h;
    for(size_t c=0;c<x.size();++c)y[c][dst]+=h*x[c][src];}
   double f=t.f0[frame(long(s))],semi=nt.offset;
   if(f>0)semi+=nt.flat*(nt.midi-toMidi(f));
   s+=period(long(s))/std::pow(2,semi/12);}
  const long ramp=std::min<long>(long(t.sr*.012),(b-a)/3);
  for(long i=0;i<b-a;++i){float g=std::min(1.f,std::min(i,b-a-1-i)/float(ramp));
   for(size_t c=0;c<x.size();++c)if(w[i]>.05f)out[c][a+i]=x[c][a+i]*(1-g)+g*y[c][i]/w[i];}}
 return out;}
}
