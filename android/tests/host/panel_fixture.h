#pragma once
// Non-neutral panel fixture shared only by the two test harnesses.
template<class Params> void densePanel(Params& p){
 p.preampOn=p.panOn=p.compOn=p.chorusOn=p.phaserOn=p.delayOn=1;
 p.volume=.62f;p.envelope=.25f;p.drive=.36f;p.eqLow=2;p.eqMidGain=-3;p.eqMidFreq=740;p.eqHigh=1.5f;
 p.panRate=3.2f;p.panDepth=.72f;p.panWave=1;p.panSmooth=.4f;
 p.compMakeup=2;p.compAmount=.6f;p.compThresh=-20;
 p.chorusRate=1.3f;p.chorusDepth=.4f;p.chorusDelay=13;p.chorusSpread=.8f;
 p.phaserRate=.8f;p.phaserDepth=.5f;p.phaserRes=.3f;p.phaserSpread=.9f;
 p.delayTime=175;p.delayFeed=.42f;p.delayMix=.24f;p.delayPing=1;
 p.tuning=7;p.mechNoise=2;p.timbre=1.5f;p.hardness=12;p.strike=-7;p.damper=18;
 p.velCurve=.7f;p.velDepth=.85f;p.pedalNoise=.5f;p.level=-1.5f;p.ampType=1;p.micType=1;p.model=3;
}
