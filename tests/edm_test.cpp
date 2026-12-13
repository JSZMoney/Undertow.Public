// EDM/808-focused checks on the sub alone (all bands soloed): g++ -O2 -std=c++17 -I../Source edm_test.cpp && ./a.out
#include "SubEngine.h"
#include <cstdio>
#include <vector>
#include <functional>
using namespace undertow;
static const double sr=48000;
static std::vector<float> runSub(std::vector<float> x){ std::vector<float> R=x; SubEngine e; Params p; p.solo={true,true,true}; e.setParams(p); e.prepare(sr);
 for(size_t i=0;i<x.size();i+=256){float* ch[2]={x.data()+i,R.data()+i}; e.process(ch,2,(int)std::min((size_t)256,x.size()-i));}
 int lat=e.latencySamples(); std::vector<float> o(x.size(),0); for(size_t i=0;i+lat<x.size();++i) o[i]=x[i+lat]; return o; }
static double tone(const std::vector<float>& x,double f,size_t a,size_t b){double w=2*kPi*f/sr,c=2*cos(w),s1=0,s2=0;for(size_t i=a;i<b;++i){double s=x[i]+c*s1-s2;s2=s1;s1=s;}return 20*log10(sqrt(std::max(0.0,s1*s1+s2*s2-c*s1*s2))*2/(b-a)+1e-12);}
static double rmsDb(const std::vector<float>& x,size_t a,size_t b){double e=0;for(size_t i=a;i<b;++i)e+=x[i]*x[i];return 10*log10(e/(b-a)+1e-20);}
int main(){
 // 1) Sustained notes with harmonics (saw-ish 808/reese): sub at f/2 vs junk at f, 3f/2
 printf("Sustained bass notes (saw, 20 harmonics): sub f/2 vs junk\n"); int bad=0;
 for(double f:{41.2,49.0,55.0,65.4,73.4,82.4,98.0,110.0,130.8,155.6}){ std::vector<float> x(96000); for(size_t i=0;i<x.size();++i){double t=i/sr,v=0; for(int k=1;k<=20;++k) v+=sin(2*kPi*k*f*t)/k; x[i]=0.25*v;}
  auto o=runSub(x); double s=tone(o,f/2,48000,96000), j=std::max(tone(o,f,48000,96000),tone(o,1.5*f,48000,96000)); bool b=f>=48 && s-j<20; bad+=b;
  printf("  %6.1f Hz -> sub %6.1f dB, junk %6.1f dB %s\n",f,s,j,b?"<-- BAD":""); }
 // 2) Kick: pitch sweep 160 -> 48 Hz, decays; does the sub show up within the kick?
 printf("Kick (160->48 Hz sweep, 300 ms): sub energy in each 50 ms slice (dB)\n  ");
 { std::vector<float> x(48000,0); double ph=0; for(size_t i=0;i<14400;++i){double t=i/sr; double f=48+112*exp(-t*25); ph+=2*kPi*f/sr; x[i]=0.9*sin(ph)*exp(-t*9);}
   auto o=runSub(x); for(int k=0;k<6;++k) printf("%6.1f ",rmsDb(o,k*2400,(k+1)*2400)); printf("\n"); }
 // 3) 808 with slide 65 -> 50 Hz over 200 ms then sustain: sub follows (f/2 at the end = 25 Hz)
 { std::vector<float> x(96000); double ph=0; for(size_t i=0;i<x.size();++i){double t=i/sr; double f= t<0.3?65: t<0.5? 65-15*(t-0.3)/0.2 : 50; ph+=2*kPi*f/sr; x[i]=0.6*sin(ph)+0.15*sin(2*ph);}
   auto o=runSub(x); printf("808 slide 65->50 Hz: sub @32.5 Hz before %5.1f dB, @25 Hz after %5.1f dB, junk @50 after %5.1f dB\n", tone(o,32.5,4800,14000), tone(o,25,36000,96000), tone(o,50,36000,96000)); }
 // 4) House bass: 8th-note line 55/65/73/82 Hz with gaps: sub present on each note within 30 ms
 { std::vector<float> x(96000,0); const double notes[4]={55,65.4,73.4,82.4}; for(int k=0;k<8;++k){ double f=notes[k%4]; for(size_t i=0;i<9000;++i){size_t j=k*12000+i; double t=i/sr; x[j]=0.5*sin(2*kPi*f*t)*std::min(1.0,t*400)*std::min(1.0,(9000-i)/240.0);} }
   auto o=runSub(x); printf("House bass 8ths: sub level 0-30 ms into each note (dB): "); for(int k=0;k<8;++k) printf("%5.1f ",rmsDb(o,k*12000+240,k*12000+1440)); printf("\n"); }
 printf("bad sustained cases: %d\n",bad); }
