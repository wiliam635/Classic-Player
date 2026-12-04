#include "ElectricPiano.h"
#include <algorithm>
#include <cmath>
#include <complex>
#include <fstream>
#include <map>
#include <vector>
#include <sstream>
#include <stdexcept>
#include <cstdlib>
#include <cctype>
#ifndef EP_TREBLE_OVERSAMPLING
#define EP_TREBLE_OVERSAMPLING 2
#endif
namespace ep {
namespace {
constexpr double pi=3.14159265358979323846;
double clip(double x,double a,double b){return std::clamp(x,a,b);}
const char* names[]={
#define PARAM(k,v) #k,
#include "Parameters.inc"
#undef PARAM
};
constexpr int count=sizeof(names)/sizeof(*names);
double get(const Parameters& p,int i){int n=0;
#define PARAM(k,v) if(n++==i)return p.k;
#include "Parameters.inc"
#undef PARAM
return 0;}
void put(Parameters& p,int i,double x){int n=0;
#define PARAM(k,v) if(n++==i){p.k=x;return;}
#include "Parameters.inc"
#undef PARAM
}
bool commonEQ(const std::string& name){return name=="lp"||name.rfind("eq",0)==0;}
#define POINT_NOTES(...) constexpr int pointNotes[]={__VA_ARGS__};
#define POINT(key,...)
#include "Points.inc"
#undef POINT_NOTES
#undef POINT
constexpr int pointCount=int(sizeof(pointNotes)/sizeof(*pointNotes));
void applyPoints(Parameters& p,int note){
 int hi=0;while(hi<pointCount-1&&pointNotes[hi]<note)++hi;
 const int lo=hi>0?hi-1:0;
 const double t=hi==lo?0.:std::clamp((note-pointNotes[lo])/double(pointNotes[hi]-pointNotes[lo]),0.,1.);
#define POINT_NOTES(...)
#define POINT(key,...) {static constexpr double v[]={__VA_ARGS__};static_assert(sizeof(v)/sizeof(*v)==pointCount);p.key=v[lo]+t*(v[hi]-v[lo]);}
#include "Points.inc"
#undef POINT_NOTES
#undef POINT
}
double polynomial(const std::array<double,6>& c,double u){double result=c[5];for(int i=4;i>=0;--i)result=result*u+c[i];return result;}
// Parser JSON restrito, completo para objetos, listas, strings e números do formato.
struct Json {std::map<std::string,Json> obj; std::vector<Json> arr; std::string str; double num=0; char type=0;};
struct Parser {
 const std::string& s; size_t pos=0;
 void ws(){while(pos<s.size() && std::isspace(static_cast<unsigned char>(s[pos])))++pos;}
 char take(){ws();if(pos==s.size())throw std::runtime_error("JSON incompleto");return s[pos++];}
 std::string string(){if(take()!='"')throw std::runtime_error("string esperada");std::string r;while(pos<s.size()){char c=s[pos++];if(c=='"')return r;if(c=='\\'){if(pos==s.size())break;c=s[pos++];if(c!='"'&&c!='\\'&&c!='/')throw std::runtime_error("escape não suportado");}if(static_cast<unsigned char>(c)<32)throw std::runtime_error("string inválida");r+=c;}throw std::runtime_error("string incompleta");}
 Json value(int depth=0){if(depth>16)throw std::runtime_error("JSON profundo");ws();Json j; char c=pos<s.size()?s[pos]:0;j.type=c;
 if(c=='{'){++pos;ws();if(pos<s.size()&&s[pos]=='}'){++pos;return j;}for(;;){auto key=string();if(take()!=':')throw std::runtime_error("esperado :");if(j.obj.count(key))throw std::runtime_error("chave repetida");j.obj.emplace(key,value(depth+1));char end=take();if(end=='}')return j;if(end!=',')throw std::runtime_error("esperado ,");}}
 if(c=='['){++pos;ws();if(pos<s.size()&&s[pos]==']'){++pos;return j;}for(;;){j.arr.push_back(value(depth+1));char end=take();if(end==']')return j;if(end!=',')throw std::runtime_error("esperado ,");}}
 if(c=='"'){j.str=string();return j;}
 size_t start=pos;if(pos<s.size()&&s[pos]=='-')++pos;
 if(pos==s.size()||!std::isdigit(static_cast<unsigned char>(s[pos])))throw std::runtime_error("número esperado");
 if(s[pos]=='0')++pos;else while(pos<s.size()&&std::isdigit(static_cast<unsigned char>(s[pos])))++pos;
 if(pos<s.size()&&s[pos]=='.'){++pos;size_t a=pos;while(pos<s.size()&&std::isdigit(static_cast<unsigned char>(s[pos])))++pos;if(a==pos)throw std::runtime_error("fração inválida");}
 if(pos<s.size()&&(s[pos]=='e'||s[pos]=='E')){++pos;if(pos<s.size()&&(s[pos]=='+'||s[pos]=='-'))++pos;size_t a=pos;while(pos<s.size()&&std::isdigit(static_cast<unsigned char>(s[pos])))++pos;if(a==pos)throw std::runtime_error("expoente inválido");}
 j.type='n';j.num=std::stod(s.substr(start,pos-start));if(!std::isfinite(j.num)||std::abs(j.num)>1000)throw std::runtime_error("número fora do limite");return j;
 }
};
}
ElectricPiano::ElectricPiano() {
#define CURVE(key,a,b,c,d,e,f) order_[curveCount_]=int(std::find(std::begin(names),std::end(names),std::string(#key))-std::begin(names)); curves_[curveCount_++]={a,b,c,d,e,f};
#include "Curves.inc"
#undef CURVE
 for(int i=0;i<curveCount_;++i){if(order_[i]>=count||commonEQ(names[order_[i]]))throw std::invalid_argument("curva embutida inválida");}
}
void ElectricPiano::reset() noexcept { for(auto& v:voices_)v=Voice{};pedal_.fill(false);bend_.fill(0);channelGain_.fill(1);age_=0;for(auto& b:eq_){b.z1=0;b.z2=0;} }
void ElectricPiano::setRelease(double scale) noexcept {if(!std::isfinite(scale))return;scale=clip(scale,.1,40);if(scale==releaseScale_)return;releaseScale_=scale;for(auto& v:voices_)if(v.active)v.relStep=std::pow(v.relBase,1/scale);}
void ElectricPiano::allNotesOff(int channel,bool immediate) noexcept {for(auto& v:voices_)if(v.channel==channel){if(immediate)v=Voice{};else v.held=false;}}
void ElectricPiano::setChannelGain(int channel,float gain) noexcept { if(channel>=0&&channel<16)channelGain_[channel]=gain; }
double Biquad::tick(double x) noexcept {double y=b0*x+z1;z1=b1*x-a1*y+z2;z2=b2*x-a2*y;if(std::abs(z1)<1e-100)z1=0;if(std::abs(z2)<1e-100)z2=0;return y;}
double Biquad::magnitude(double f,double sr)const noexcept {auto z=std::polar(1.0,-2*pi*f/sr);return std::abs((b0+b1*z+b2*z*z)/(1.0+a1*z+a2*z*z));}
Biquad Biquad::low(double sr,double f,double q){double w=2*pi*clip(f,1,sr*.499)/sr,c=cos(w),a=sin(w)/(2*q),d=1+a;Biquad b;b.b0=(1-c)/2/d;b.b1=2*b.b0;b.b2=b.b0;b.a1=-2*c/d;b.a2=(1-a)/d;return b;}
Biquad Biquad::high(double sr,double f,double q){auto b=low(sr,f,q);double w=2*pi*clip(f,1,sr*.499)/sr,d=1+sin(w)/(2*q);b.b0=(1+cos(w))/2/d;b.b1=-2*b.b0;b.b2=b.b0;return b;}
Biquad Biquad::peak(double sr,double f,double q,double db){double w=2*pi*f/sr,a=sin(w)/(2*q),A=pow(10,db/40),d=1+a/A;Biquad b;b.b0=(1+a*A)/d;b.b1=-2*cos(w)/d;b.b2=(1-a*A)/d;b.a1=b.b1;b.a2=(1-a/A)/d;return b;}
bool ElectricPiano::loadParameters(const std::string& path,std::string* error){try{std::ifstream f(path);if(!f)throw std::runtime_error("não foi possível abrir "+path);std::ostringstream ss;ss<<f.rdbuf();auto s=ss.str();Parser parser{s};auto j=parser.value();parser.ws();if(parser.pos!=s.size()||j.type!='{')throw std::runtime_error("objeto JSON inválido");auto b=j.obj.count("base")?j.obj.at("base"):j;if(b.type!='{')throw std::runtime_error("base inválida");Parameters p;
 for(int i=0;i<count;++i){auto it=b.obj.find(names[i]);if(it==b.obj.end()||it->second.type!='n')throw std::runtime_error(std::string("parâmetro ausente: ")+names[i]);put(p,i,it->second.num);}
 auto curves=curves_;auto order=order_;int nc=0;
 if(j.obj.count("curvas")){const auto& c=j.obj.at("curvas");if(c.type!='{')throw std::runtime_error("curvas inválidas");
 for(const auto& entry:c.obj){int id=-1;for(int k=0;k<count;++k)if(entry.first==names[k])id=k;
 if(id<0||commonEQ(entry.first)||entry.second.type!='['||entry.second.arr.size()!=6)throw std::runtime_error("curva inválida: "+entry.first);
 order[nc]=id;for(int k=0;k<6;++k){if(entry.second.arr[k].type!='n')throw std::runtime_error("coeficiente inválido");curves[nc][k]=entry.second.arr[k].num;}++nc;}}
 // Rejeita configurações extremas antes de alterar o estado do instrumento.
 for(int n=0;n<128;++n){Parameters test=p;double u=clip((n-62)/34.,-1.,1.);for(int k=0;k<nc;++k){auto c=curves[k];put(test,order[k],polynomial(c,u));}for(int k=0;k<count;++k)if(std::abs(get(test,k))>100)throw std::runtime_error("curva extrema");}
 base_=p;usePoints_=false;curves_=curves;order_=order;curveCount_=nc;eqDirty_=true;prepare(sr_);return true;
 }catch(const std::exception& e){if(error)*error=e.what();return false;}}
void ElectricPiano::buildNotes(){for(int n=0;n<128;++n){auto p=base_;if(usePoints_)applyPoints(p,n);double u=clip((n-62)/34.,-1.,1.);for(int k=0;k<curveCount_;++k){auto c=curves_[k];put(p,order_[k],polynomial(c,u));}notes_[n]=p;}}
double ElectricPiano::targetMagnitude(double hz)const noexcept {double f=hz+1,db=0;auto bell=[&](double c,double g,double w){double x=log2(f/exp(c))/w;return g*exp(-.5*x*x);};db=bell(base_.eq1f,base_.eq1g,1)+bell(base_.eq2f,base_.eq2g,.9)+bell(base_.eq3f,base_.eq3g,.8);return pow(10,db/20)/(1+pow(f/exp(base_.lp),4))*f/sqrt(f*f+35*35);}
void ElectricPiano::buildEQ(){
 // HP de primeira ordem e LP Butterworth de quarta ordem; a malha de picos
 // corrige também a diferença entre Butterworth e a amplitude 1/(1+x^4).
 double k=tan(pi*35/sr_);Biquad hp;hp.b0=1/(1+k);hp.b1=-hp.b0;hp.a1=(k-1)/(k+1);eq_[bands]=hp;
 eq_[bands+1]=Biquad::low(sr_,exp(base_.lp),.5411961);eq_[bands+2]=Biquad::low(sr_,exp(base_.lp),1.306563);
 eq_[bands+3]=Biquad{};eq_[bands+4]=Biquad{};
 constexpr int points=240;std::array<double,bands> gains{},freq{};std::array<double,points> fs{},target{};
 for(int j=0;j<bands;++j)freq[j]=24*pow(14000./24,j/double(bands-1));
 for(int i=0;i<points;++i){fs[i]=40*pow(10000./40,i/double(points-1));double mag=1;for(int j=bands;j<bands+3;++j)mag*=eq_[j].magnitude(fs[i],sr_);target[i]=20*log10(targetMagnitude(fs[i])/mag);}
 for(int pass=0;pass<30;++pass){for(int j=0;j<bands;++j){double dot=0,norm=0;auto unit=Biquad::peak(sr_,freq[j],1.4,1);for(int i=0;i<points;++i){double predicted=0;for(int b=0;b<bands;++b)if(b!=j)predicted+=20*log10(eq_[b].magnitude(fs[i],sr_));double basis=20*log10(unit.magnitude(fs[i],sr_));dot+=basis*(target[i]-predicted);norm+=basis*basis;}gains[j]=clip(dot/norm,-40,40);eq_[j]=Biquad::peak(sr_,freq[j],1.4,gains[j]);}}
}
double ElectricPiano::eqMagnitude(double f)const noexcept{double a=1;for(auto& b:eq_)a*=b.magnitude(f,sr_);return a;}
void ElectricPiano::prepare(double rate){if(!std::isfinite(rate)||rate<32000||rate>192000)throw std::invalid_argument("taxa inválida");bool rebuild=eqDirty_||rate!=sr_;sr_=rate;reset();buildNotes();if(rebuild){eq_={};buildEQ();eqDirty_=false;}else for(auto& b:eq_){b.z1=0;b.z2=0;}}
void ElectricPiano::noteOn(int note,float velocity,int channel)noexcept{if(channel<0||channel>=16||note<0||note>127||!std::isfinite(velocity))return;if(velocity<=0){noteOff(note,channel);return;}double vel=clip(velocity,0,1);Voice* chosen=nullptr;for(int i=0;i<voiceLimit_;++i){auto& v=voices_[(size_t)i];if(v.active&&v.note==note&&v.channel==channel){chosen=&v;break;}}if(!chosen)for(int i=0;i<voiceLimit_;++i){auto& v=voices_[(size_t)i];if(!v.active){chosen=&v;break;}}if(!chosen){chosen=&voices_[0];for(int i=0;i<voiceLimit_;++i){auto& v=voices_[(size_t)i];if((!v.held&&chosen->held)||(v.held==chosen->held&&v.age<chosen->age))chosen=&v;}}
 double tail=chosen->last;*chosen=Voice{};auto& v=*chosen;v.tail=tail;v.tailLeft=std::max(1,int(sr_*.005));v.tailStep=tail/v.tailLeft;v.active=true;v.held=true;v.note=note;v.channel=channel;v.age=++age_;v.rng=std::uint32_t(note+1)*747796405u;v.p=notes_[note];auto& p=v.p;
 p.ham+=noise_*std::log(10.)/20.;p.hamf+=hardness_*.005;p.att-=hardness_*.006;p.off+=strike_*.008;p.drive+=timbre_*.04;p.h_a+=timbre_*.04;
 if(model_!=4){p.off+=(model_-4)*.04;p.drive+=(model_-4)*.06;}
 double n=(note-60)/12.;v.os=note>=71?EP_TREBLE_OVERSAMPLING:1;v.rate=sr_*v.os;v.f=440*pow(2.,(note-69)/12.+tuning_/1200.);v.mix=clip(clip(p.mix,0,1)+p.mix_v*(vel-.5),0,1);v.d1=exp(p.d1+p.d1_n*n+p.d1_v*(vel-.5));v.d2=v.d1+exp(p.d2);v.drive=exp(clip(p.drive+p.drive_v*(vel-.5)+p.drive_n*n+p.drive_v2*pow(vel-.6,2),-4,1.8));v.off=p.off+p.off_n*n+p.off_n2*n*n+p.off_v*vel;v.wid=exp(p.wid+p.wid_n*n);v.q=clip(p.q,.5,4);v.gain=pow(10,(p.g+p.gv*(vel-.6)+p.gn*n+p.gv2*pow(vel-.6,2)-12)/20);v.m2a=exp(std::min(p.m2a+p.m2av*vel+p.m2a_n*n,0.));v.m3a=exp(std::min(p.m3a+p.m2av*vel,0.));v.m2d=exp(p.m2d+p.m2d_n*n);v.m3d=exp(p.m3d);v.ham=exp(std::min(p.ham+p.hamv*vel+p.ham_n*n,1.))*(note>=71?std::sqrt(v.os/4.):1.);v.p.bark=exp(std::min(p.bark+2*(vel-.5),1.));v.prevFlux=pow(1+pow(v.off/v.wid,2),-v.q);
 double tau=note<=29?.11:note<60?.11+(note-29)*(.07-.11)/31:note<96?.07+(note-60)*(.04-.07)/36:.04;v.relBase=exp(-1/(tau*sr_));v.relStep=std::pow(v.relBase,1/releaseScale_);v.noise=Biquad::high(v.rate,exp(p.hamf)/2,.707);v.noiseLow=Biquad::low(v.rate,exp(p.hamf)*2,.707);v.noiseExtra=v.noise;v.noiseLowExtra=v.noiseLow; // HP/LP em cascata aproximam a banda gaussiana, reduzindo vazamento nos graves.
 for(int i=0;i<4;++i)v.anti[i]=Biquad::low(v.rate,sr_*.44,1/(2*cos(pi*(2*i+1)/16)));
 v.s1=exp(-v.d1/v.rate);v.s2=exp(-v.d2/v.rate);v.sa=exp(-1/(exp(p.att)*v.rate));v.sb=exp(-exp(p.barkd)/v.rate);v.sm2=exp(-v.m2d/v.rate);v.sm3=exp(-v.m3d/v.rate);v.sh=exp(-exp(p.hamd)/v.rate);
 double freqs[]={v.f,v.f+exp(p.beatf),v.f*p.m2r,v.f*p.m3r};
 for(int k=0;k<4;++k){v.mode[k]=k==0||(k==1?clip(p.beat,0,.5)>0:freqs[k]<v.rate*.45);v.cs[k]=1;v.rs[k]=sin(2*pi*freqs[k]/v.rate);v.rc[k]=cos(2*pi*freqs[k]/v.rate);}
 // Limite conservador de amplitude final: só descarta parciais abaixo de -140 dBFS antes do EQ.
 double amp=exp(std::min(p.h_a+p.h_v*(vel-.6),1.));
 for(int h=2;h<=16&&v.f*h<=9000;++h){double amplitude=amp*pow(double(h),-std::max(p.h_s,0.));
  if(amplitude*v.gain<1e-7)break;
  auto& part=v.harmonics[v.harmonicCount++];part.amplitude=amplitude;
  part.rs=sin(2*pi*v.f*h/v.rate);part.rc=cos(2*pi*v.f*h/v.rate);
  part.decay=exp(-exp(p.h_d+std::max(p.h_dh,0.)*h)/v.rate);
 }
 if(bend_[(size_t)channel]!=0)retune(v);
}
void ElectricPiano::setVoiceLimit(int limit) noexcept {
 voiceLimit_=std::clamp(limit,1,64);for(size_t i=(size_t)voiceLimit_;i<voices_.size();++i)voices_[i].active=false;
}
void ElectricPiano::retune(Voice& v) noexcept {
 const double f=v.f*std::exp2(bend_[(size_t)v.channel]/12.);
 const double freqs[]={f,(v.f+std::exp(v.p.beatf))*std::exp2(bend_[(size_t)v.channel]/12.),f*v.p.m2r,f*v.p.m3r};
 for(int k=0;k<4;++k){v.rs[k]=std::sin(2*pi*freqs[k]/v.rate);v.rc[k]=std::cos(2*pi*freqs[k]/v.rate);}
 for(int k=0;k<v.harmonicCount;++k){auto& h=v.harmonics[k];h.rs=std::sin(2*pi*f*(k+2)/v.rate);h.rc=std::cos(2*pi*f*(k+2)/v.rate);}
}
void ElectricPiano::pitchBend(int channel,int value) noexcept {
 if(channel<0||channel>=16)return;
 bend_[(size_t)channel]=2.*(std::clamp(value,0,16383)-8192)/8192.;
 for(auto& v:voices_)if(v.active&&v.channel==channel)retune(v);
}
void ElectricPiano::noteOff(int note,int channel)noexcept{for(auto& v:voices_)if(v.active&&v.note==note&&v.channel==channel)v.held=false;}
void ElectricPiano::sustain(bool down,int channel)noexcept{if(channel>=0&&channel<16)pedal_[channel]=down;}
double ElectricPiano::tick(Voice& v)noexcept{
 double sample=0;
 for(int s=0;s<v.os;++s){
  double env=(1-v.mix)*v.e1+v.mix*v.e2;
  double x=env*(v.sn[0]+clip(v.p.beat,0,.5)*v.sn[1]);
  x*=1+v.p.bark*v.eb;
  x+=v.m2a*v.em2*v.sn[2]+v.m3a*v.em3*v.sn[3];
  x*=(1-v.ea)*v.drive;
  double field=(x+v.off)/v.wid,denom=1+field*field;
  double flux=v.q==.5?1/sqrt(denom):pow(denom,-v.q);
  double y=(flux-v.prevFlux)*v.rate/(2*pi*v.f);v.prevFlux=flux;
  for(int k=0;k<v.harmonicCount;++k){auto& part=v.harmonics[k];
   if(part.amplitude==0)continue;
   y+=part.amplitude*(1-v.ea)*part.sn;
   part.amplitude*=part.decay;
   if(part.amplitude*v.gain<1e-7){part.amplitude=0;continue;}
   double sn=part.sn*part.rc+part.cs*part.rs;part.cs=part.cs*part.rc-part.sn*part.rs;part.sn=sn;
  }
  while(v.harmonicCount>0&&v.harmonics[v.harmonicCount-1].amplitude==0)--v.harmonicCount;
  if(v.time<.12){
   v.rng^=v.rng<<13;v.rng^=v.rng>>17;v.rng^=v.rng<<5;
   double noise=(double(v.rng)/4294967296.*2-1)*sqrt(3.);
   y+=v.ham*v.noiseLowExtra.tick(v.noiseLow.tick(v.noiseExtra.tick(v.noise.tick(noise*v.eh))));
  }
  if(v.os>1)for(auto& b:v.anti)y=b.tick(y);
  sample=y;v.time+=1/v.rate;
  v.e1*=v.s1;v.e2*=v.s2;v.ea*=v.sa;v.eb*=v.sb;
  v.em2*=v.sm2;v.em3*=v.sm3;v.eh*=v.sh;
  for(double* e:{&v.e1,&v.e2,&v.ea,&v.eb,&v.em2,&v.em3,&v.eh})if(*e<1e-100)*e=0;
  // Rotação complexa recursiva: trigonometria calculada somente em noteOn.
  for(int k=0;k<4;++k)if(v.mode[k]){double sn=v.sn[k]*v.rc[k]+v.cs[k]*v.rs[k];v.cs[k]=v.cs[k]*v.rc[k]-v.sn[k]*v.rs[k];v.sn[k]=sn;}
 }
 double y=sample*v.gain*v.release;
 if(!v.held&&!pedal_[v.channel])v.release*=v.relStep;
 if(v.tailLeft>0){y+=v.tail;v.tail-=v.tailStep;--v.tailLeft;}
 v.last=y;
 if((v.release<1e-7||v.time>120)&&v.tailLeft==0)v.active=false;
 return y;
}
void ElectricPiano::process(float* out,int n)noexcept{if(!out||n<=0)return;for(int i=0;i<n;++i){double y=0;for(auto& v:voices_)if(v.active)y+=tick(v)*channelGain_[v.channel];for(auto& b:eq_)y=b.tick(y);out[i]=static_cast<float>(y);}}
int ElectricPiano::activeVoices()const noexcept{int n=0;for(auto& v:voices_)n+=v.active;return n;}
}
