#include "ElectricPiano/ElectricPiano.h"
#include "ElectricPiano/OutputStage.h"
#include <iostream>
#include <vector>
#include <cmath>
#include <stdexcept>
#include <chrono>
#include <fstream>
#include <cstdlib>
#include <new>
static bool audioPath=false;static size_t allocations=0;
void* operator new(std::size_t n){if(audioPath)++allocations;if(auto p=std::malloc(n?n:1))return p;throw std::bad_alloc();}
void* operator new[](std::size_t n){return ::operator new(n);}
void operator delete(void* p)noexcept{std::free(p);}void operator delete[](void* p)noexcept{std::free(p);}
static void check(bool b,const char* msg){if(!b)throw std::runtime_error(msg);}
static double energy(const std::vector<float>& a){double s=0;for(auto x:a){check(std::isfinite(x),"NaN/Inf");check(std::abs(x)<128,"estouro numérico");s+=x*x;}return s/a.size();}
int main(){try{
 for(double sr:{44100.,48000.,96000.}){
 ep::ElectricPiano p;std::string e;check(p.loadParameters(EP_REFERENCE_JSON,&e),e.c_str());p.prepare(sr);
 double eqError=0;for(int i=0;i<2000;++i){double f=40*pow(250.,i/1999.);eqError=std::max(eqError,std::abs(20*log10(p.eqMagnitude(f)/p.targetMagnitude(f))));}std::cout<<"SR="<<sr<<" EQ erro máximo="<<eqError<<" dB\n";check(eqError<1.05,"EQ fora de 1 dB");
 std::vector<float> a(size_t(sr*.25));double maxPeak=0;
 for(int n=21;n<=108;++n)for(float v:{.2f,.63f,1.f}){p.prepare(sr);audioPath=true;p.noteOn(n,v);p.process(a.data(),int(a.size()));audioPath=false;check(energy(a)>1e-12,"silêncio");for(float x:a)maxPeak=std::max(maxPeak,std::abs(double(x)));}
 std::cout<<"pico individual="<<maxPeak<<'\n';
 p.prepare(sr);audioPath=true;for(int n=0;n<80;++n)p.noteOn(30+n,.7f);check(p.activeVoices()==64,"polifonia/roubo");p.process(a.data(),int(a.size()));audioPath=false;energy(a);
 p.prepare(sr);p.sustain(true);p.noteOn(60,.7f);p.noteOff(60);p.process(a.data(),int(a.size()));double held=energy(a);for(int i=0;i<8;++i)p.process(a.data(),int(a.size()));check(energy(a)>held*.005,"pedal não sustenta");p.sustain(false);for(int i=0;i<8;++i)p.process(a.data(),int(a.size()));check(energy(a)<held*1e-9,"abafador não decai");check(p.activeVoices()==0,"voz solta não termina");
 p.prepare(sr);p.noteOn(60,.8f);p.process(a.data(),int(a.size()));float previous=a.back();p.noteOn(60,.8f);float next;p.process(&next,1);check(std::abs(next-previous)<.05,"clique na repetição");check(p.activeVoices()==1,"repetição duplicada");
 p.prepare(sr);for(int n=40;n<72;++n)p.noteOn(n,.7f);std::vector<float> block(128);auto start=std::chrono::steady_clock::now();audioPath=true;for(int i=0;i<int(sr/128);++i)p.process(block.data(),128);audioPath=false;auto secs=std::chrono::duration<double>(std::chrono::steady_clock::now()-start).count();std::cout<<"CPU 32 vozes: "<<secs<<" s / ~1 s de áudio ("<<100*secs<<"%)\n";
 p.prepare(sr);for(int n=71;n<103;++n)p.noteOn(n,.7f);start=std::chrono::steady_clock::now();audioPath=true;for(int i=0;i<int(sr/128);++i){p.process(block.data(),128);}audioPath=false;secs=std::chrono::duration<double>(std::chrono::steady_clock::now()-start).count();energy(block);std::cout<<"CPU 32 agudos (sobreamostrados): "<<secs<<" s / ~1 s de áudio ("<<100*secs<<"%)\n";
 // Acorde forte: o trim deve manter o uso normal abaixo do joelho de proteção.
 p.prepare(sr);for(int note:{48,52,55,60,64,67,72,76,79,84})p.noteOn(note,1);
 double chordPeak=0;audioPath=true;p.process(a.data(),int(a.size()));audioPath=false;
 for(float raw:a){float normal=raw*ep::outputCalibration*.75f;chordPeak=std::max(chordPeak,double(std::abs(normal)));
     check(ep::protectOutput(normal)==normal,"acorde normal atingiu proteção");
     check(std::abs(ep::protectOutput(normal*100))<1,"headroom extremo");}
 std::cout<<"pico acorde forte calibrado="<<chordPeak<<'\n';
 // Pedal e note-off são independentes por canal, inclusive uníssonos.
 p.prepare(sr);audioPath=true;p.noteOn(60,.7f,0);p.noteOn(60,.7f,1);
 check(p.activeVoices()==2,"uníssono entre canais");p.sustain(true,1);p.noteOff(60,0);p.noteOff(60,1);
 for(int i=0;i<12;++i)p.process(a.data(),int(a.size()));
 check(p.activeVoices()==1,"sustain cruzou canais");p.sustain(false,1);
 for(int i=0;i<12;++i)p.process(a.data(),int(a.size()));
 check(p.activeVoices()==0,"pedal do canal não soltou");p.noteOn(62,.7f,3);p.allNotesOff(3,true);
 check(p.activeVoices()==0,"all sounds off");audioPath=false;
 // Timbre embutido: sem saltos de volume entre notas vizinhas e mais forte quando se toca mais forte.
 auto embeddedPtr=std::make_unique<ep::ElectricPiano>();auto& embedded=*embeddedPtr;embedded.prepare(sr);double before=0;
 for(int n=28;n<=100;++n){double level[2];int i=0;for(float v:{.35f,.9f}){embedded.prepare(sr);embedded.noteOn(n,v);embedded.process(a.data(),int(a.size()));level[i++]=10*log10(energy(a));}
  check(level[1]>level[0],"dinâmica invertida");if(n>28&&std::abs(level[1]-before)>=6){std::cout<<"salto na nota "<<n<<": "<<level[1]-before<<" dB\n";check(false,"salto de volume entre notas");}before=level[1];}
 // Invariância a blocos: o estado não depende do tamanho da chamada.
 auto qPtr=std::make_unique<ep::ElectricPiano>();auto& q=*qPtr;check(q.loadParameters(EP_REFERENCE_JSON,&e),e.c_str());p.prepare(sr);q.prepare(sr);p.noteOn(76,.6f);q.noteOn(76,.6f);std::vector<float>b(a.size());p.process(a.data(),int(a.size()));for(size_t i=0;i<b.size();i+=37)q.process(b.data()+i,int(std::min(size_t(37),b.size()-i)));check(a==b,"dependência de bloco");
 }
 check(allocations==0,"alocação no áudio");
 // Curvas e falhas de parsing sem alterar a configuração anterior.
 std::ifstream f(EP_REFERENCE_JSON);std::string base((std::istreambuf_iterator<char>(f)),{});
 {std::ofstream o("teste-curvas.json");o<<"{\"base\":"<<base<<",\"curvas\":{\"g\":[17.903912411924257,0,0,0,0,0]}}";}
 auto pPtr2=std::make_unique<ep::ElectricPiano>(),qPtr2=std::make_unique<ep::ElectricPiano>();auto& p=*pPtr2;auto& q=*qPtr2;std::string err;check(p.loadParameters("teste-curvas.json",&err),err.c_str());check(q.loadParameters(EP_REFERENCE_JSON,&err),err.c_str());p.noteOn(60,.5f);q.noteOn(60,.5f);std::vector<float>a(4410),b(4410);p.process(a.data(),4410);q.process(b.data(),4410);check(std::abs(10*log10(energy(a)/energy(b))-3)<1e-5,"ganho da curva");
 {std::ofstream o("teste-curvas.json");o<<"{\"base\":{}}";}check(!p.loadParameters("teste-curvas.json",&err),"JSON inválido aceito");std::remove("teste-curvas.json");
 // Todos os parâmetros individuais aceitam curvas absolutas; EQ é rejeitado.
 struct Entry {const char* name;double value;};const Entry entries[]={
#define PARAM(k,v) {#k,v},
#include "ElectricPiano/Parameters.inc"
#undef PARAM
 };
 for(const auto& entry:entries){std::string name=entry.name;bool eq=name=="lp"||name.rfind("eq",0)==0;
  {std::ofstream o("teste-curvas.json");o<<"{\"base\":"<<base<<",\"curvas\":{\""<<name<<"\":["<<std::scientific; o.precision(17);o<<entry.value<<",0,0,0,0,0]}}";}
  check(p.loadParameters("teste-curvas.json",&err)!=eq,"cobertura dos parâmetros de curva");
 }
 // Sexto coeficiente e saturação de u, com ganho absoluto fácil de medir.
 {std::ofstream o("teste-curvas.json");o<<"{\"base\":"<<base<<",\"curvas\":{\"g\":[14.903912411924257,1,0,0,0,2]}}";}
 check(p.loadParameters("teste-curvas.json",&err),err.c_str());
 for(int note:{0,28,45,62,79,96,127}){p.prepare(44100);q.prepare(44100);p.noteOn(note,.63f);q.noteOn(note,.63f);p.process(a.data(),4410);q.process(b.data(),4410);
  double u=std::max(-1.,std::min(1.,(note-62)/34.));check(std::abs(10*log10(energy(a)/energy(b))-(u+2*pow(u,5)))<1e-4,"polinômio absoluto e limites");}
 // Falha não altera o modelo carregado.
 {std::ofstream o("teste-curvas.json");o<<"{\"base\":"<<base<<",\"curvas\":{\"h_a\":[1,2]}}";}
 check(!p.loadParameters("teste-curvas.json",&err),"curva curta aceita");
 p.prepare(44100);q.prepare(44100);p.noteOn(96,.63f);q.noteOn(96,.63f);p.process(a.data(),4410);q.process(b.data(),4410);
 check(std::abs(10*log10(energy(a)/energy(b))-3)<1e-4,"falha mudou o modelo");
 // A desativação da camada nova produz diferença audível.
 {std::ofstream o("teste-curvas.json");o<<"{\"base\":"<<base<<",\"curvas\":{\"h_a\":[-100,0,0,0,0,0]}}";}
 check(p.loadParameters("teste-curvas.json",&err),err.c_str());p.noteOn(45,.8f);q.prepare(44100);q.noteOn(45,.8f);p.process(a.data(),4410);q.process(b.data(),4410);
 double difference=0;for(size_t i=0;i<a.size();++i)difference+=std::abs(a[i]-b[i]);check(difference>1e-3,"harmônicos ausentes");
 std::remove("teste-curvas.json");
 std::cout<<"OK: finitude, sinal, limites, 64 vozes, roubo, repetição, pedal, curvas, blocos e zero alocações.\n";return 0;
 }catch(const std::exception& e){audioPath=false;std::cerr<<"FALHA: "<<e.what()<<'\n';return 1;}}
