#pragma once
#include <memory>
struct DesktopRouting {
 float gain=.8f,level=1,pan=0,cutoff=100,reverb=0,size=55,damping=45,width=100,chorus=0;
 float comp=0,threshold=.1259f,ratio=4,attack=.01f,release=.12f,makeup=0;
 float low=0,mid=0,high=0,lowHz=220,midHz=1200,highHz=4200,lowQ=.707f,midQ=1,highQ=.707f;
 bool rhodes=false;
};
class DesktopLayer {
public:DesktopLayer();~DesktopLayer();void reset();float tailPeak() const;void process(float* interleaved,int frames,const DesktopRouting&);
private:struct Impl;std::unique_ptr<Impl> impl;
};
