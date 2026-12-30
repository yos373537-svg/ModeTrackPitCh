#include "Engine.h"
#include <cstdio>
#include <cstdlib>
using namespace mt;
#define CHECK(x) do{if(!(x)){printf("FALLO: %s\n",#x);return 1;}else printf("ok  %s\n",#x);}while(0)
int main(){
 const double sr=48000,pi=3.14159265358979;
 Yin y;y.prepare(sr);std::vector<float>x(y.size());
 for(double f:{82.4,220.0,445.0,880.0}){for(size_t i=0;i<x.size();++i)x[i]=float(.5*sin(2*pi*f*i/sr));
  double got=y.detect(x.data());printf("%.1f Hz -> %.2f\n",f,got);CHECK(std::abs(1200*log2(got/f))<5);}
 CHECK(nearestNote(61.2,0,scales[0])==62);
 CHECK(nearestNote(60.8,0,scales[4])==61);
 Shifter a;a.prepare(sr);bool exact=true;std::vector<float>in;
 for(int i=0;i<9600;++i){in.push_back(float(sin(2*pi*220*i/sr)));float s=in[i];a.process(&s,1,1.0,sr/220);
  if(i>=a.L&&std::abs(s-in[i-a.L])>1e-6)exact=false;}
 CHECK(exact);
 for(double r:{0.9439,1.0595,2.0,0.5}){Shifter b;b.prepare(sr);float prev=0;int cross=0;
  for(int i=0;i<96000;++i){float s=float(sin(2*pi*220*i/sr));b.process(&s,1,r,sr/220);
   if(i>=48000&&prev<0&&s>=0)++cross;prev=s;}
  printf("ratio %.4f -> %d Hz\n",r,cross);CHECK(std::abs(cross-220*r)<3);}
 std::array<double,12>h{};for(int n:{0,2,4,5,7,9,11})h[n]=1;h[0]=3;h[7]=2;CHECK(detectKey(h)==0);
 return 0;}
