#pragma once
// Same linear ramp and target-change semantics as JUCE SmoothedValue<float>.
struct LinearRamp {
 float current=0,target=0,step=0;int remaining=0,length=882;
 void reset(float value=0){current=target=value;step=0;remaining=0;}
 void set(float value){if(value==target)return;target=value;remaining=length;step=(target-current)/remaining;}
 float next(){if(remaining==0)return target;if(--remaining>0)current+=step;else current=target;return current;}
};
