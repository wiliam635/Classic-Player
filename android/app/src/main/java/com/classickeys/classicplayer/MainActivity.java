package com.classickeys.classicplayer;

import android.app.Activity;
import android.app.AlertDialog;
import android.app.Dialog;
import android.app.ActivityManager;
import android.content.Context;
import android.content.SharedPreferences;
import android.database.Cursor;
import android.content.pm.ActivityInfo;
import android.graphics.Bitmap;
import android.graphics.BitmapFactory;
import android.graphics.Canvas;
import android.graphics.Color;
import android.graphics.Paint;
import android.graphics.Path;
import android.graphics.Rect;
import android.graphics.RectF;
import android.graphics.drawable.Drawable;
import android.graphics.drawable.StateListDrawable;
import android.media.AudioDeviceInfo;
import android.media.AudioDeviceCallback;
import android.media.AudioManager;
import android.media.midi.MidiDeviceInfo;
import android.media.midi.MidiDevice;
import android.media.midi.MidiInputPort;
import android.media.midi.MidiOutputPort;
import android.media.midi.MidiManager;
import android.media.midi.MidiReceiver;
import android.os.Build;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.content.Intent;
import android.net.Uri;
import android.provider.Settings;
import android.provider.OpenableColumns;
import android.view.MotionEvent;
import android.view.View;
import android.view.ViewConfiguration;
import android.view.Window;
import android.view.WindowManager;
import android.view.Gravity;
import android.widget.Button;
import android.widget.EditText;
import android.widget.LinearLayout;
import android.widget.ArrayAdapter;
import android.widget.ListView;
import android.widget.SeekBar;
import android.widget.Spinner;
import android.widget.TextView;
import java.io.IOException;
import java.io.InputStream;
import java.io.File;
import java.io.FileOutputStream;
import java.io.ByteArrayOutputStream;
import java.io.OutputStream;
import org.json.JSONObject;
import java.net.HttpURLConnection;
import java.net.URL;
import java.nio.charset.StandardCharsets;
import java.util.ArrayList;
import java.util.LinkedHashMap;

/**
 * First Android surface for Classic Player. The audio monitor runs alongside
 * the UI so MIDI/SoundFont integration can be tested without blocking it.
 */
public final class MainActivity extends Activity {
    private static final int[] PAD_COLOURS={
            0xfff3e4d8,0xffeef0d8,0xffdff1d7,0xffd8f0e5,
            0xffd9f0f1,0xffdbe8f5,0xffe3def5,0xffefdff1,
            0xfff5e1d5,0xffe7edcf,0xffd8eceb,0xffe9e0f5
    };
    private static String padSampleKey(boolean continuous,int pad){return (continuous?"pad_continuous_":"pad_drum_")+pad;}
    private static String padNameKey(boolean continuous,int pad){return (continuous?"pad_continuous_name_":"pad_drum_name_")+pad;}
    private static int padColour(int pad){return PAD_COLOURS[Math.floorMod(pad,PAD_COLOURS.length)];}
    private ClassicPlayerView screen;
    private MidiManager midiManager;
    private PolySynthEngine audioEngine;
    private MidiDevice midiDevice;
    private MidiOutputPort midiInput;
    private int pendingLayer = -1;
    private int pendingEngine = 1;
    private String pendingNordCategory = "Piano Acústico";
    private static final String[] NORD_CATEGORIES={"Piano Acústico","Piano Elétrico","Piano DX","Órgão","Outros"};
    private int nordCalibrationLayer=-1,nordCalibrationStage=-1,nordCalibrationCount=0;
    private final int[][] nordCalibrationSamples=new int[3][5];
    private AlertDialog nordCalibrationDialog;
    private final java.util.concurrent.ExecutorService fontImporter = java.util.concurrent.Executors.newSingleThreadExecutor();
    private final Object importLifecycleLock = new Object();
    private final java.util.concurrent.atomic.AtomicIntegerArray muteGenerations = new java.util.concurrent.atomic.AtomicIntegerArray(6);
    private volatile boolean closing;
    private final String[] sf2Uris = new String[6];
    private SoundFontLayer[] soundFontLayers;
    private LicenseManager licenseManager;
    private AudioOutputManager audioOutputManager;
    private volatile String audioCapabilityStatus = "FORMATOS: aguardando rota de áudio";
    private final AudioDeviceCallback audioDeviceCallback = new AudioDeviceCallback() {
        @Override public void onAudioDevicesAdded(AudioDeviceInfo[] added) { refreshMidiDevices(); restorePreferredAudioDevice(); if(audioEngine!=null&&audioOutputManager!=null&&audioOutputManager.outputsChanged())audioEngine.reopenForRouteChange(); if(screen!=null)screen.postDelayed(MainActivity.this::restorePreferredAudioDevice,1000); }
        @Override public void onAudioDevicesRemoved(AudioDeviceInfo[] removed) { refreshMidiDevices(); restorePreferredAudioDevice(); if(audioEngine!=null&&audioOutputManager!=null&&audioOutputManager.outputsChanged())audioEngine.reopenForRouteChange(); }
    };
    private PadEngine padEngine;
    private int pendingPad = -1;
    private boolean pendingContinuous;
    private boolean padLayerActive;
    private boolean continuousPadActive;
    private int pendingLearnTarget = -1;
    private volatile int pendingLayerLearn = -1,pendingLayerLearnTarget = -1;
    private Button pendingLayerLearnButton;
    private final boolean[][][] learnedStepDown=new boolean[6][2][16];
    private final boolean[][][] learnedMuteCcDown = new boolean[6][16][128];
    private final EditorUi.Knob[][] layerMidiKnobs = new EditorUi.Knob[6][4];
    private static final class MidiLearnCandidate {
        final int cc,channel;int min,max,last,count;
        MidiLearnCandidate(int cc,int channel,int value){this.cc=cc;this.channel=channel;min=max=last=value;count=1;}
        void add(int value){min=Math.min(min,value);max=Math.max(max,value);last=value;count++;}
        String label(){return "CC "+cc+" · CH "+(channel+1)+" · "+min+"–"+max+" ("+count+")";}
    }
    private final Object midiLearnCaptureLock=new Object();
    private final LinkedHashMap<Integer,MidiLearnCandidate> midiLearnCandidates=new LinkedHashMap<>();
    private static final long MIDI_LEARN_QUIET_MS=650;
    private final Runnable finishLayerLearnCapture=this::finishLayerLearnCapture;
    private boolean midiDiagnosticsEnabled;
    private int selectedMidiDeviceId=-1,selectedMidiPort=-1;
    private String selectedMidiName="nenhum",selectedMidiPortName="—";
    private volatile int pendingPadMidiLearn=-1,pendingPadCcLearn=-1;
    private int padLayerIndex=-1;
    private String pendingEffectPresetJson;
    private int pendingEffectPresetLayer=-1;
    private String pendingEffectPresetType="";
    private String pendingLayerPresetJson;
    private int pendingLayerPresetLayer=-1;
    private int midiIndex;
    private final MidiByteParser midiByteParser=new MidiByteParser();
    private boolean isPadEngine(int layer){return screen!=null&&layer>=0&&layer<6&&screen.engineNames[layer].contains("PADS");}
    // Keep the same per-channel key state used by the desktop engines. It is
    // essential for distinguishing a real release from a sustain-pedal change.
    private final boolean[][] midiHeld = new boolean[16][128];
    // Identical Note On/Off packets (same timestamp, note and value) are one event delivered twice.
    private final long[][][] midiLastEventTime=new long[2][16][128];
    private final int[][][] midiLastEventValue=new int[2][16][128];
    private final boolean[] midiSustain = new boolean[16];
    private final boolean[][] padCcDown=new boolean[16][128];
    private final Handler mainHandler = new Handler(Looper.getMainLooper());
    private int midiBoostedTid=-1;
    private final MidiReceiver midiReceiver = new MidiReceiver() {
        @Override public synchronized void onSend(byte[] data, int offset, int count, long timestamp) {
            if(midiBoostedTid!=android.os.Process.myTid()){
                // The framework delivers MIDI on its own thread; raise it to audio priority once
                // so note events are not queued behind UI and decoding work (157 ms seen on a tablet).
                try{android.os.Process.setThreadPriority(android.os.Process.THREAD_PRIORITY_URGENT_AUDIO);}catch(RuntimeException ignored){}
                midiBoostedTid=android.os.Process.myTid();
            }
            if(timestamp>0){double lag=(System.nanoTime()-timestamp)/1e6;if(lag>=0&&lag<600000){PolySynthEngine.midiAppLagLastMs=lag;if(lag>PolySynthEngine.midiAppLagMaxMs)PolySynthEngine.midiAppLagMaxMs=lag;}}
            midiByteParser.accept(data,offset,count,timestamp,(status,data1,data2,time)->{
                if((status&0xf0)==0xb0&&data1==88)return;
                logMidiMessage(status,data1,data2,time);
                int kind=status&0xf0;
                if((kind==0x80||kind==0x90)&&time>0){
                    int slot=(kind==0x90&&data2>0)?1:0,ch=status&0x0f,value=slot==1?data2:0;
                    if(midiLastEventTime[slot][ch][data1]==time&&midiLastEventValue[slot][ch][data1]==value)return;
                    midiLastEventTime[slot][ch][data1]=time;midiLastEventValue[slot][ch][data1]=value;
                }
                processMidiMessage(status&0xf0,status&0x0f,data1,data2);
            });
        }
        @Override public void onFlush() { panicMidiState(); }
    };

    private void processMidiMessage(int type, int channel, int first, int second) {
        if (type == 0xb0 && first == 88) return; // MIDI velocity prefix is intentionally ignored, including learn/HUD.
        if (audioEngine == null) return;
        if (type == 0xb0) {
            screen.setMidiSignal();
            screen.setLastMidiControl(first,channel,second,midiControlName(first,channel));
            if(first==64){
                // Match desktop: CC64 is reserved for sustain and cannot be
                // assigned to a layer parameter through MIDI Learn.
                midiSustain[channel] = second >= 64;
                audioEngine.setSustain(channel,midiSustain[channel]);
                return;
            }
            if(pendingLayerLearn>=0&&pendingLayerLearnTarget>=0){
                collectLayerLearnCandidate(first,channel,second);return;
            }
            if(pendingKnobLearn!=null){
                if(first>=120){screen.setMidiStatus("MIDI: CC 120–127 são comandos reservados; mova outro controle");return;}
                saveKnobCc(pendingKnobLearn,first,channel);
                final String assigned=pendingKnobLearn;pendingKnobLearn=null;
                screen.setMidiStatus("MIDI: "+ccKeyName(assigned)+" ← CC "+first+" · CH "+(channel+1));
                mainHandler.post(()->android.widget.Toast.makeText(this,"ATRIBUÍDO: CC "+first+" → "+ccKeyName(assigned),android.widget.Toast.LENGTH_LONG).show());
                return;
            }
            if(pendingPadCcLearn>=0&&first!=64&&padChannelOk(channel)){
                getSharedPreferences("pads",MODE_PRIVATE).edit().putInt(pendingPadCcLearn==12?"pad_stop_cc":"pad_cc_"+pendingPadCcLearn,first).apply();
                screen.setMidiStatus(pendingPadCcLearn==12?"MIDI: STOP CC "+first+" aprendido":"MIDI: PAD "+(pendingPadCcLearn+1)+" CC "+first+" aprendido");final String padToast="ATRIBUÍDO: CC "+first;mainHandler.post(()->android.widget.Toast.makeText(this,padToast,android.widget.Toast.LENGTH_SHORT).show());pendingPadCcLearn=-1;return;
            }
            if(pendingTransposeLearn>=0){
                String key=pendingTransposeLearn==0?"transpose_cc":pendingTransposeLearn==1?"transpose_up_cc":"transpose_down_cc";
                getSharedPreferences("midi_learn",MODE_PRIVATE).edit().putInt(key,first).apply();
                screen.setMidiStatus("MIDI: TRANSPOSE "+(pendingTransposeLearn==0?"":pendingTransposeLearn==1?"+ ":"− ")+"CC "+first+" aprendido");
                pendingTransposeLearn=-1;return;
            }
            {
                SharedPreferences tp=getSharedPreferences("midi_learn",MODE_PRIVATE);
                int upCc=tp.getInt("transpose_up_cc",-1),downCc=tp.getInt("transpose_down_cc",-1);
                if(first==upCc||first==downCc){
                    boolean up=first==upCc,pressed=second>=64,was=transposeButtonDown[up?0:1][channel];
                    transposeButtonDown[up?0:1][channel]=pressed;
                    if(pressed&&!was){int next=Math.max(-12,Math.min(12,audioEngine.globalTranspose()+(up?1:-1)));mainHandler.post(()->applyGlobalTranspose(next));}
                    return;
                }
            }
            // Learn is handled before the reserved MIDI CC filters so STOP
            // can intentionally use CC 120/123 when a controller provides it.
            if (pendingLearnTarget >= 0) {
                if(first>=120&&pendingLearnTarget!=7){
                    screen.setMidiStatus("MIDI: CC 120–127 são comandos reservados; mova outro controle");
                    return;
                }
                SharedPreferences legacyLearn=getSharedPreferences("midi_learn",MODE_PRIVATE);
                if(pendingLearnTarget<6)for(int t=5;t<7;t++)if(MidiLearnMapping.load(legacyLearn,pendingLearnTarget,t).matches(first,channel))MidiLearnMapping.clear(legacyLearn,pendingLearnTarget,t);
                legacyLearn.edit()
                        .putInt("cc_"+pendingLearnTarget,first)
                        .putInt("cc_channel_"+pendingLearnTarget,channel).apply();
                screen.setMidiStatus("MIDI: CC "+first+" · CH "+(channel+1)+" aprendido"); pendingLearnTarget=-1; return;
            }
            // CC1 remains the dedicated performance wheel for Hammond/Analog
            // even when it is also assigned to a learned layer or master target.
            if(first==1){
                audioEngine.control(first,second,channel);
                final int wheelValue=second,wheelChannel=channel;
                mainHandler.post(()->{
                    if(closing||screen==null)return;
                    SharedPreferences.Editor e=getSharedPreferences("layers",MODE_PRIVATE).edit();
                    for(int l=0;l<6;l++)if("RHODES".equals(screen.engineName(l))&&screen.modulationEnabled[l]&&(screen.routeChannel[l]<0||screen.routeChannel[l]==wheelChannel))e.putFloat("ep_control_"+l+"_16",.2f+11.8f*wheelValue/127f);
                    e.apply();
                });
            }
            SharedPreferences layerLearn=getSharedPreferences("midi_learn",MODE_PRIVATE);
            boolean learnedLayerControl=false;
            for(int layer=0;layer<6;layer++){
                for(int direction=0;direction<2;direction++)if(MidiLearnMapping.load(layerLearn,layer,5+direction).matches(first,channel)){
                    boolean down=second>=64,was=learnedStepDown[layer][direction][channel];learnedStepDown[layer][direction][channel]=down;
                    if(down&&!was){final int l=layer,d=direction;mainHandler.post(()->stepLayerPreset(l,d==0?-1:1));}learnedLayerControl=true;
                }
                MidiLearnMapping muteMapping=MidiLearnMapping.load(layerLearn,layer,4);
                if(muteMapping.matches(first,channel)){
                    boolean pressed=second>=64;
                    boolean wasPressed=learnedMuteCcDown[layer][channel][first];
                    learnedMuteCcDown[layer][channel][first]=pressed;
                    if(pressed&&!wasPressed)setLayerSilenced(layer,!screen.silenced[layer]);
                    learnedLayerControl=true;
                    continue;
                }
                for(int target=0;target<4;target++){
                    MidiLearnMapping mapping=MidiLearnMapping.load(layerLearn,layer,target);
                    if(!mapping.matches(first,channel))continue;
                    applyLayerMidiLearn(layer,target,second);
                    learnedLayerControl=true;
                }
            }
            if(learnedLayerControl)return;
            if(applyKnobCc(first,channel,second))return;
            if(padLayerActive&&continuousPadActive&&first!=64&&padChannelOk(channel)){
                SharedPreferences padMap=getSharedPreferences("pads",MODE_PRIVATE);int stopCc=padMap.getInt("pad_stop_cc",-1);
                boolean down=second>=64,edge=down&&!padCcDown[channel][first];padCcDown[channel][first]=down;
                if(first==stopCc&&down){padEngine.stopAll(true);screen.setMidiStatus("MIDI: pads parados");return;}
                if(edge)for(int pad=0;pad<12;pad++)if(padMap.getInt("pad_cc_"+pad,-1)==first){padEngine.trigger(pad,true);return;}
            }
            if(first!=64&&first!=120&&first!=123){
                SharedPreferences learn=getSharedPreferences("midi_learn",MODE_PRIVATE);for(int target=0;target<8;target++){int learnedChannel=learn.getInt("cc_channel_"+target,-1);if(learn.getInt("cc_"+target,-1)==first&&(learnedChannel<0||learnedChannel==channel)){if(target==7){padEngine.stopAll();screen.setMidiStatus("MIDI: pads parados");}else screen.setLearnedVolume(target,second/127f);return;}}
            } else if (getSharedPreferences("midi_learn",MODE_PRIVATE).getInt("cc_7",-1)==first
                    &&(getSharedPreferences("midi_learn",MODE_PRIVATE).getInt("cc_channel_7",-1)<0
                    ||getSharedPreferences("midi_learn",MODE_PRIVATE).getInt("cc_channel_7",-1)==channel)) {
                padEngine.stopAll(); screen.setMidiStatus("MIDI: pads parados"); return;
            }
            if(first==getSharedPreferences("midi_learn",MODE_PRIVATE).getInt("transpose_cc",85)){
                final int shifted=Math.round(second/127f*24f)-12;
                mainHandler.post(()->applyGlobalTranspose(shifted));
                return;
            }
            if (first == 120 || first == 123) {
                panicMidiState();
            } else if(first!=1)audioEngine.control(first,second,channel);
            return;
        }
        if (type == 0xe0) { audioEngine.pitchBend(first | (second << 7), channel); return; }
        if (type != 0x80 && type != 0x90) return;
        screen.setMidiSignal();
        if (type == 0x90 && second > 0) {
            captureNordCalibration(second);
            if(pendingPadMidiLearn>=0&&padChannelOk(channel)){getSharedPreferences("pads",MODE_PRIVATE).edit().putInt("pad_note_"+pendingPadMidiLearn,first).apply();screen.setMidiStatus("MIDI: PAD "+(pendingPadMidiLearn+1)+" nota "+first+" aprendida");final String noteToast="ATRIBUÍDO: NOTA "+first;mainHandler.post(()->android.widget.Toast.makeText(this,noteToast,android.widget.Toast.LENGTH_SHORT).show());pendingPadMidiLearn=-1;return;}
            // Some controllers resend Note On before a missing release. Kill
            // the previous instance first so the voice can never accumulate.
            if (midiHeld[channel][first]) audioEngine.noteOff(first,channel);
            midiHeld[channel][first] = true;
            if(padLayerActive&&padChannelOk(channel)){SharedPreferences padMap=getSharedPreferences("pads",MODE_PRIVATE);for(int pad=0;pad<(continuousPadActive?12:8);pad++)if(padMap.getInt("pad_note_"+pad,36+pad)==first){padEngine.trigger(pad,continuousPadActive);break;}}
            lastIncomingVelocity=second;
            audioEngine.noteOn(first, second,channel);
        }
        else {
            // Note On with velocity zero is the MIDI-standard equivalent of
            // Note Off. Both paths must reach every internal engine.
            midiHeld[channel][first] = false;
            audioEngine.noteOff(first,channel);
            screen.setLastNoteOff(first);
        }
    }

    private void logMidiMessage(int status,int data1,int data2,long receiverTimestamp){
        if(!BuildConfig.DEBUG||!midiDiagnosticsEnabled)return;
        int type=status&0xf0,channel=(status&0x0f)+1;
        String kind=type==0x80?"NOTE_OFF":type==0x90?"NOTE_ON":type==0xa0?"POLY_PRESSURE":type==0xb0?"CC":type==0xc0?"PROGRAM":type==0xd0?"PRESSURE":type==0xe0?"PITCH_BEND":"OTHER";
        String datum=type==0xb0?"cc="+data1:type==0x80||type==0x90||type==0xa0?"note="+data1:"data1="+data1;
        String learn=pendingLayerLearn>=0&&pendingLayerLearnTarget>=0?"layer="+(pendingLayerLearn+1)+" target="+new String[]{"volume","cutoff","reverb","comp","mute"}[Math.min(pendingLayerLearnTarget,4)]:"idle";
        long clock=receiverTimestamp>=0?receiverTimestamp:android.os.SystemClock.elapsedRealtimeNanos();
        android.util.Log.d("ClassicMidi","device='"+selectedMidiName+"' id="+selectedMidiDeviceId+" port="+selectedMidiPort+"('"+selectedMidiPortName+") status=0x"+Integer.toHexString(status)+" type="+kind+" ch="+channel+" "+datum+" value="+data2+" timestampNs="+clock+" learn="+learn);
    }

    private void collectLayerLearnCandidate(int cc,int channel,int value){
        int candidateKey=channel*128+cc;
        synchronized(midiLearnCaptureLock){
            MidiLearnCandidate candidate=midiLearnCandidates.get(candidateKey);
            if(candidate==null)midiLearnCandidates.put(candidateKey,new MidiLearnCandidate(cc,channel,value));else candidate.add(value);
        }
        mainHandler.removeCallbacks(finishLayerLearnCapture);
        mainHandler.postDelayed(finishLayerLearnCapture,MIDI_LEARN_QUIET_MS);
        screen.setMidiStatus("MIDI Learn: capturando CC/canal; mova apenas o controle desejado");
    }

    private void finishLayerLearnCapture(){
        final ArrayList<MidiLearnCandidate> candidates;
        synchronized(midiLearnCaptureLock){candidates=new ArrayList<>(midiLearnCandidates.values());midiLearnCandidates.clear();}
        if(candidates.isEmpty()||pendingLayerLearn<0||pendingLayerLearnTarget<0)return;
        final int layer=pendingLayerLearn,target=pendingLayerLearnTarget;
        final Button button=pendingLayerLearnButton;
        pendingLayerLearn=-1;pendingLayerLearnTarget=-1;pendingLayerLearnButton=null;
        if(button!=null)button.setText(layerLearnLabel(layer,target));
        if(candidates.size()==1){saveLayerLearnCandidate(layer,target,candidates.get(0),button);return;}
        String[] choices=new String[candidates.size()];for(int i=0;i<choices.length;i++)choices[i]=candidates.get(i).label();
        String details="Foram recebidos vários pares CC/canal. Escolha o evento que mudou ao mover o controle pretendido.";
        new EditorUi.Alert(this).setTitle("ESCOLHER CC APRENDIDO").setMessage(details).setItems(choices,(dialog,index)->saveLayerLearnCandidate(layer,target,candidates.get(index),button))
                .setNegativeButton("CANCELAR",(dialog,which)->screen.setMidiStatus("MIDI Learn cancelado · mapeamento anterior preservado"))
                .setOnCancelListener(dialog->screen.setMidiStatus("MIDI Learn cancelado · mapeamento anterior preservado")).show();
    }

    private void saveLayerLearnCandidate(int layer,int target,MidiLearnCandidate candidate,Button button){
        SharedPreferences preferences=getSharedPreferences("midi_learn",MODE_PRIVATE);
        if(target>=5){
            int oldChannel=preferences.getInt("cc_channel_"+layer,-1);
            if(preferences.getInt("cc_"+layer,-1)==candidate.cc&&(oldChannel<0||oldChannel==candidate.channel))preferences.edit().remove("cc_"+layer).remove("cc_channel_"+layer).apply();
            SharedPreferences kp=getSharedPreferences("knob_cc",MODE_PRIVATE);SharedPreferences.Editor ke=kp.edit();
            for(java.util.Map.Entry<String,?> entry:kp.getAll().entrySet())if(entry.getKey().startsWith("CAMADA "+(layer+1)+" ·")){
                String[] parts=String.valueOf(entry.getValue()).split(",");try{if(Integer.parseInt(parts[0])==candidate.cc&&(parts.length<2||Integer.parseInt(parts[1])<0||Integer.parseInt(parts[1])==candidate.channel))ke.remove(entry.getKey());}catch(NumberFormatException ignored){}
            }ke.apply();loadKnobCcMap();
        }
        MidiLearnMapping.save(preferences,layer,target,candidate.cc,candidate.channel);
        if(target==4)learnedMuteCcDown[layer][candidate.channel][candidate.cc]=candidate.last>=64;
        if(target==5||target==6)learnedStepDown[layer][target-5][candidate.channel]=candidate.last>=64;
        if(button!=null)button.setText(layerLearnLabel(layer,target));
        screen.setMidiStatus("MIDI: layer "+(layer+1)+" "+new String[]{"VOLUME","CUTOFF","REVERB","COMP","MUTE","TIMBRE ANTERIOR","PRÓXIMO TIMBRE"}[target]+" · "+candidate.label()+" aprendido");
        android.widget.Toast.makeText(this,"ATRIBUÍDO: "+candidate.label(),android.widget.Toast.LENGTH_SHORT).show();
    }

    private void resetLayerLearnCapture(){
        mainHandler.removeCallbacks(finishLayerLearnCapture);
        synchronized(midiLearnCaptureLock){midiLearnCandidates.clear();}
    }

    private void applyLayerMidiLearn(int layer,int target,int value){
        if(android.os.Looper.myLooper()!=Looper.getMainLooper()){
            mainHandler.post(()->applyLayerMidiLearn(layer,target,value));return;
        }
        float normalized=MidiLearnMapping.normalizedValue(value);
        switch(target){
            case 0:screen.setLearnedVolume(layer,normalized);break;
            case 1:screen.setLayerTone(layer,normalized*100f,screen.layerReverb[layer],screen.layerCompMix[layer],screen.layerChorus[layer]);break;
            case 2:screen.setLayerTone(layer,screen.layerCutoff[layer],normalized,screen.layerCompMix[layer],screen.layerChorus[layer]);break;
            case 3:screen.setLayerTone(layer,screen.layerCutoff[layer],screen.layerReverb[layer],normalized,screen.layerChorus[layer]);break;
        }
        if(target>=0&&target<4&&layerMidiKnobs[layer][target]!=null)
            layerMidiKnobs[layer][target].setValue(normalized*100f);
        screen.setMidiStatus("MIDI: CC aplicado à layer "+(layer+1)+" · valor "+value);
    }

    private static String layerLearnKey(int layer,int target){return MidiLearnMapping.key(layer,target);}
    private String layerLearnLabel(int layer,int target){
        return MidiLearnMapping.load(getSharedPreferences("midi_learn",MODE_PRIVATE),layer,target).label();
    }
    private void toggleLayerMidiLearn(int layer,int target,Button button){
        if(pendingLayerLearn==layer&&pendingLayerLearnTarget==target){
            resetLayerLearnCapture();pendingLayerLearn=-1;pendingLayerLearnTarget=-1;pendingLayerLearnButton=null;button.setText(layerLearnLabel(layer,target));screen.setMidiStatus("MIDI: Learn cancelado");return;
        }
        if(pendingLayerLearnButton!=null)pendingLayerLearnButton.setText(layerLearnLabel(pendingLayerLearn,pendingLayerLearnTarget));
        resetLayerLearnCapture();pendingLayerLearn=layer;pendingLayerLearnTarget=target;pendingLayerLearnButton=button;button.setText("MOVA CC");
        screen.setMidiStatus(midiInput==null?"MIDI: aguardando entrada MIDI; verifique o controlador":"MIDI: mova o controle CC para aprender");
    }

    /** Long-press on a knob: assign a CC (MIDI Learn) or clear it, showing the mapped CC. */
    private void showKnobLearnMenu(final int layer,final int target){
        final String[] names={"VOLUME","CUTOFF","REVERB","COMP","MUTE","TIMBRE ANTERIOR","PRÓXIMO TIMBRE"};
        final String current=layerLearnLabel(layer,target);
        final boolean mapped=!"LEARN".equals(current);
        String[] items=mapped?new String[]{"Atribuir MIDI (mova o controle físico)","Excluir mapeamento"}:new String[]{"Atribuir MIDI (mova o controle físico)"};
        new EditorUi.Alert(this).setTitle(names[target]+" · "+(mapped?"mapeado: "+current:"sem mapeamento MIDI"))
                .setItems(items,(dialog,which)->{
                    final Button holder=new Button(this);
                    if(which==0){toggleLayerMidiLearn(layer,target,holder);android.widget.Toast.makeText(this,"MOVA O CONTROLE MIDI…",android.widget.Toast.LENGTH_SHORT).show();}
                    else{clearLayerMidiLearn(layer,target,holder);android.widget.Toast.makeText(this,"MAPEAMENTO EXCLUÍDO",android.widget.Toast.LENGTH_SHORT).show();}
                }).setNegativeButton("CANCELAR",null).show();
    }
    private void armKnobLearn(final int layer){
        for(int t=0;t<4;t++){final int target=t;if(layerMidiKnobs[layer][t]!=null)layerMidiKnobs[layer][t].onLongPress=()->showKnobLearnMenu(layer,target);}
    }
    private void clearLayerMidiLearn(int layer,int target,Button button){
        MidiLearnMapping.clear(getSharedPreferences("midi_learn",MODE_PRIVATE),layer,target);
        if(pendingLayerLearn==layer&&pendingLayerLearnTarget==target)resetLayerLearnCapture();
        if(target==5||target==6)java.util.Arrays.fill(learnedStepDown[layer][target-5],false);
        if(target==4)for(int channel=0;channel<16;channel++)java.util.Arrays.fill(learnedMuteCcDown[layer][channel],false);
        if(pendingLayerLearn==layer&&pendingLayerLearnTarget==target){pendingLayerLearn=-1;pendingLayerLearnTarget=-1;pendingLayerLearnButton=null;}
        button.setText("LEARN");screen.setMidiStatus("MIDI Learn apagado");
    }

    private void panicMidiState() {
        for (int channel = 0; channel < 16; channel++)
            java.util.Arrays.fill(midiHeld[channel], false);
        java.util.Arrays.fill(midiSustain, false);
        if (audioEngine != null) audioEngine.allNotesOff();
    }
    private final MidiManager.DeviceCallback midiCallback = new MidiManager.DeviceCallback() {
        @Override public void onDeviceAdded(MidiDeviceInfo device) { refreshMidiDevices(); if(screen!=null)screen.postDelayed(MainActivity.this::restorePreferredAudioDevice,1000); }
        @Override public void onDeviceRemoved(MidiDeviceInfo device) {
            if(midiDevice!=null&&midiDevice.getInfo().getId()==device.getId())closeMidi();
            refreshMidiDevices();
        }
    };

    @Override public void onCreate(Bundle state) {
        super.onCreate(state);
        {
            SharedPreferences appearance=getSharedPreferences("appearance",MODE_PRIVATE);
            int saved=appearance.contains("themeV2")?appearance.getInt("themeV2",0):EditorUi.migrateSavedTheme(appearance.getInt("theme",-1));
            EditorUi.applyTheme(saved);
        }
        midiDiagnosticsEnabled=BuildConfig.DEBUG&&getSharedPreferences("midi_diagnostics",MODE_PRIVATE).getBoolean("enabled",false);
        setRequestedOrientation(ActivityInfo.SCREEN_ORIENTATION_SENSOR_LANDSCAPE);
        final Window window = getWindow();
        window.setFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON,
                WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
        screen = new ClassicPlayerView(this);
        setContentView(screen);
        EditorUi.Panel.dockHook=p->{EditorUi.knobDp=92;EditorUi.compact=true;dockedInspector=p;final int resetLayer=dockedLayer;p.onReset=()->resetDockedLayer(resetLayer);updateDockReserve();setMixerRightInset(EditorUi.Panel.dockWidth(this));screen.setOnlyLayer(dockedLayer);p.onClose=()->{if(dockedInspector==p){dockedInspector=null;EditorUi.knobDp=EditorUi.KNOB_BASE_DP;EditorUi.compact=false;setMixerRightInset(0);screen.setOnlyLayer(-1);}};};
        midiManager = (MidiManager) getSystemService(MIDI_SERVICE);
        audioEngine = new PolySynthEngine(this);
        SharedPreferences audioPrefs=getSharedPreferences("audio",MODE_PRIVATE);
        if(!audioPrefs.getBoolean("approved_audio_config_migration_3",false)){
            audioPrefs.edit().putBoolean("oboe_preferred",true).putInt("sample_rate_mode",0)
                    .putInt("buffer_frames",512).putBoolean("approved_audio_config_migration_3",true).apply();
        }
        audioEngine.setSampleRateMode(audioPrefs.getInt("sample_rate_mode",audioPrefs.getBoolean("native_rate",true)?0:1));
        audioEngine.setOboePreferred(getSharedPreferences("audio",MODE_PRIVATE).getBoolean("oboe_preferred",false));
        audioEngine.setBufferFrames(getSharedPreferences("audio",MODE_PRIVATE).getInt("buffer_frames",512));
        audioEngine.setUsbDirectWanted(getSharedPreferences("audio",MODE_PRIVATE).getBoolean("usb_direct",false));
        audioEngine.setGlobalTranspose(audioPrefs.getInt("global_transpose",0));
        loadKnobCcMap();EditorUi.knobHook=this::showKnobCcMenu;
        audioEngine.setSustainInverted(audioPrefs.getBoolean("sustain_inverted",false));
        audioEngine.setMaster(screen.faderGain(screen.masterVolume));
        audioEngine.setMasterEffects(screen.masterReverb,screen.masterChorus);
        licenseManager = new LicenseManager(this);
        audioOutputManager = new AudioOutputManager(this);
        padEngine = new PadEngine(this);

        padEngine.setMaster(screen.faderGain(screen.masterVolume));
        SharedPreferences padPrefs=getSharedPreferences("pads",MODE_PRIVATE);
        padEngine.setFadeSeconds(padPrefs.getFloat("crossfade_seconds",1f));
        SharedPreferences storedLayers=getSharedPreferences("layers",MODE_PRIVATE);
        boolean legacyContinuous=false;
        for(int i=0;i<6;i++){int engine=storedLayers.getInt("engine_"+i,0);if(engine==5||engine==6)legacyContinuous=engine==6;}
        SharedPreferences.Editor padMigration=padPrefs.edit();
        for(int p=0;p<12;p++)if(padPrefs.contains("pad_"+p)){
            String legacy=padPrefs.getString("pad_"+p,null);String target=padSampleKey(legacyContinuous,p);
            if(legacy!=null&&!padPrefs.contains(target))padMigration.putString(target,legacy);
            padMigration.remove("pad_"+p);
        }
        padMigration.apply();
        for(int p=0;p<12;p++){
            String drumPath=padPrefs.getString(padSampleKey(false,p),null);if(drumPath!=null)padEngine.load(p,drumPath,false,padPrefs.getString(padNameKey(false,p),null));
            String continuousPath=padPrefs.getString(padSampleKey(true,p),null);if(continuousPath!=null)padEngine.load(p,continuousPath,true,padPrefs.getString(padNameKey(true,p),null));
        }
        soundFontLayers = new SoundFontLayer[6];
        for (int i = 0; i < soundFontLayers.length; i++) soundFontLayers[i] = new SoundFontLayer(this);
        android.content.SharedPreferences prefs = getSharedPreferences("layers", MODE_PRIVATE);
        for (int i = 0; i < sf2Uris.length; i++) {
            int engine = prefs.getInt("engine_" + i, 1);
            boolean muted=screen.muted[i];
            if(engine==9){
                final int layer=i,request=audioEngine.beginLayerLoad(i);
                String name=prefs.getString("name_"+i,"Classic Rhodes");
                screen.setLayerName(i,name);screen.setEngineName(i,"RHODES");
                screen.setPresetName(i,muted?"MUTE · Rhodes":"Carregando Rhodes…");
                if(!muted)try{fontImporter.execute(()->{
                    String restored=restoreLayerMotor(layer,9,request);
                    runOnUiThread(()->{
                        if(closing||isFinishing()||isDestroyed()||!audioEngine.layerLoadCurrent(layer,request))return;
                        if(restored==null){screen.setPresetName(layer,"Rhodes indisponível");screen.setAudioStatus("Falha ao reabrir Rhodes da layer "+(layer+1));}
                        else{screen.applyLoadedEditorState(layer);screen.setPresetName(layer,restored);}
                    });
                });}catch(java.util.concurrent.RejectedExecutionException ignored){}
                continue;
            }
            if(engine==7){
                final int layer=i,request=audioEngine.beginLayerLoad(i);
                String name=prefs.getString("name_"+i,"Piano Nord");
                screen.setLayerName(i,name);screen.setEngineName(i,"NPNO");
                screen.setPresetName(i,muted?"MUTE · NPNO":"Carregando NPNO…");
                if(!muted)try{fontImporter.execute(()->{
                    String restored=restoreLayerMotor(layer,7,request);
                    runOnUiThread(()->{
                        if(closing||isFinishing()||isDestroyed()||!audioEngine.layerLoadCurrent(layer,request))return;
                        if(restored==null){screen.setPresetName(layer,"NPNO indisponível");screen.setAudioStatus("Falha ao reabrir NPNO da layer "+(layer+1));}
                        else{screen.applyLoadedEditorState(layer);screen.setPresetName(layer,restored);}
                    });
                });}catch(java.util.concurrent.RejectedExecutionException ignored){}
                continue;
            }
            if(engine==8){
                final int layer=i,request=audioEngine.beginLayerLoad(i);
                String name=prefs.getString("name_"+i,"Nord Sample");
                screen.setLayerName(i,name);screen.setEngineName(i,"NSMP");
                screen.setPresetName(i,muted?"MUTE · NSMP":"Carregando NSMP…");
                if(!muted)try{fontImporter.execute(()->{
                    String restored=restoreLayerMotor(layer,8,request);
                    runOnUiThread(()->{
                        if(closing||isFinishing()||isDestroyed()||!audioEngine.layerLoadCurrent(layer,request))return;
                        if(restored==null){screen.setPresetName(layer,"NSMP indisponível");screen.setAudioStatus("Falha ao reabrir NSMP da layer "+(layer+1));}
                        else{screen.applyLoadedEditorState(layer);screen.setPresetName(layer,restored);}
                    });
                });}catch(java.util.concurrent.RejectedExecutionException ignored){}
                continue;
            }
            if (engine == 2) {
                String dx7Path=prefs.getString("dx7_"+i,null);
                String dx7Name=prefs.getString("name_"+i,"Banco DX7");
                screen.setLayerName(i,dx7Name); screen.setEngineName(i,"DX7");
                if(!muted&&dx7Path!=null&&audioEngine.loadDx7(i,dx7Path)){
                    int patch=prefs.getInt("dx7_patch_"+i,0); audioEngine.setDx7Patch(i,patch);
                    screen.setPresetName(i,audioEngine.dx7PatchName(i,patch));
                }else screen.setPresetName(i,muted?"MUTE · DX7":"");
                continue;
            }
            if(engine==3){
                int preset=prefs.getInt("analog_preset_"+i,0);
                if(!muted){audioEngine.activateAnalog(i);audioEngine.setAnalogPreset(i,preset);}
                screen.setLayerName(i,"Classic Keys Analog"); screen.setEngineName(i,"ANALOG"); screen.setPresetName(i,(muted?"MUTE · ":"")+audioEngine.analogPresetName(preset));
                continue;
            }
            if(engine==4){
                int preset=prefs.getInt("hammond_preset_"+i,0);
                if(!muted){audioEngine.activateHammond(i);audioEngine.setHammondPreset(i,preset);}
                screen.setLayerName(i,"Classic Keys Hammond"); screen.setEngineName(i,"HAMMOND"); screen.setPresetName(i,(muted?"MUTE · ":"")+audioEngine.hammondPresetName(preset));
                screen.setLayerModulationEnabled(i,prefs.getBoolean("modulation_enabled_"+i,true));
                if(!prefs.contains("hammond_bar_"+i+"_0"))screen.setHammondPresetDefaults(i,preset);
                continue;
            }
            if(engine==5||engine==6){
                padLayerActive=true;continuousPadActive=engine==6;padLayerIndex=i;padEngine.setEnabled(!muted,engine==6);audioEngine.clearLayer(i);screen.setLayerName(i,engine==6?"Pads contínuos":"Drum Pads");screen.setEngineName(i,engine==6?"CONT. PADS":"DRUM PADS");screen.setPresetName(i,(muted?"MUTE · ":"")+(continuousPadActive?"12 pads":"8 pads"));continue;
            }
            sf2Uris[i] = prefs.getString("sf2_" + i, null);
            String name = displaySafeSoundFontName(prefs.getString("name_" + i, null));
            if (sf2Uris[i] != null) {
                Uri saved = Uri.parse(sf2Uris[i]);
                File savedFile = new File(sf2Uris[i]);
                if (savedFile.isFile()) saved = Uri.fromFile(savedFile);
                soundFontLayers[i].load(saved, name);
                screen.setLayerName(i,name==null?"SF2 carregado":name);
                screen.setEngineName(i,"SF2");
                if(muted){
                    soundFontLayers[i].setPreset(prefs.getInt("preset_"+i,0));
                    screen.setPresetName(i,"MUTE · SF2");
                }else{
                    String cachedPath = restoreSoundFont(sf2Uris[i], i);
                    if (cachedPath != null && audioEngine.loadLayer(i, cachedPath)) {
                    soundFontLayers[i].load(Uri.fromFile(new File(cachedPath)), name);
                    int preset = prefs.getInt("preset_" + i, 0);
                    if (audioEngine.setPreset(i, preset)) {
                        soundFontLayers[i].setPreset(preset);
                        screen.setPresetName(i, audioEngine.presetName(i, preset));
                    }
                    }
                }
            } else if (name != null) screen.setLayerName(i, name);
        }
        // One-time migration: old builds saved non-neutral SF2 effects even
        // when the user only wanted the SoundFont's own sound. Fresh imports
        // are reset separately when their files are selected.
        if(!prefs.getBoolean("sf2_neutral_migration_1",false)){
            for(int i=0;i<6;i++)if("SF2".equals(screen.engineName(i)))screen.resetSf2Processing(i);
            prefs.edit().putBoolean("sf2_neutral_migration_1",true).apply();
        }
        // Earlier builds could persist attack/release values as absolute times
        // and restore old EQ/compressor settings, shortening or dulling SF2.
        // Version 2 uses additive SF2 envelope offsets, where zero preserves
        // every region's SoundFont envelope exactly.
        if(!prefs.getBoolean("sf2_envelope_migration_2",false)){
            for(int i=0;i<6;i++)if("SF2".equals(screen.engineName(i)))screen.resetSf2Processing(i);
            prefs.edit().putBoolean("sf2_envelope_migration_2",true).apply();
        }
        // SF2 layers start flat: don't inherit compressor presets or EQ
        // shaping from older builds unless the user explicitly reapplies it.
        if(!prefs.getBoolean("sf2_effects_neutral_migration_3",false)){
            for(int i=0;i<6;i++)if("SF2".equals(screen.engineName(i)))screen.resetSf2Processing(i);
            prefs.edit().putBoolean("sf2_effects_neutral_migration_3",true).apply();
        }
        // Older Android builds could retain a non-zero compressor mix on any
        // engine. Start every layer uncompressed once; the COMP control remains
        // available and only applies again after the user explicitly enables it.
        if(!prefs.getBoolean("all_layers_comp_mix_neutral_migration_1",false)){
            SharedPreferences.Editor compressorMigration=prefs.edit();
            for(int i=0;i<6;i++){
                screen.layerCompMix[i]=0f;
                compressorMigration.putFloat("control_comp_"+i,0f);
            }
            compressorMigration.putBoolean("all_layers_comp_mix_neutral_migration_1",true).apply();
        }
        // Some installs already ran the global migration before importing
        // NPNO layers, so clear any previously saved COMP mix on those layers
        // once as well. The COMP control remains manually available afterward.
        if(!prefs.getBoolean("nord_comp_mix_neutral_migration_1",false)){
            SharedPreferences.Editor nordCompressorMigration=prefs.edit();
            for(int i=0;i<6;i++)if("NPNO".equals(screen.engineName(i))){
                screen.layerCompMix[i]=0f;
                nordCompressorMigration.putFloat("control_comp_"+i,0f);
            }
            nordCompressorMigration.putBoolean("nord_comp_mix_neutral_migration_1",true).apply();
        }
        // Desktop's Acoustic Piano release default is 30 on a 0-100 control;
        // that maps to 300 ms here. Keep its separate 15-second sample decay.
        if(!prefs.getBoolean("nord_acoustic_release_migration_4",false)){
            SharedPreferences.Editor nordReleaseMigration=prefs.edit();
            for(int i=0;i<6;i++)if("NPNO".equals(screen.engineName(i))
                    &&"Piano Acústico".equals(prefs.getString("nord_category_"+i,NORD_CATEGORIES[0]))){
                screen.layerRelease[i]=0.30f;
                nordReleaseMigration.putFloat("control_release_"+i,0.30f);
            }
            nordReleaseMigration.putBoolean("nord_acoustic_release_migration_4",true).apply();
        }
        for(int i=0;i<6;i++)screen.applyLoadedEditorState(i);
        String account = licenseManager.userName();
        if (account == null || account.isEmpty()) account = licenseManager.userEmail();
        if (account != null && !account.isEmpty()) screen.setAccount(account + (licenseManager.userEmail().isEmpty() || account.equals(licenseManager.userEmail()) ? "" : " · " + licenseManager.userEmail()));
        if (!licenseManager.isUsableOffline()) showLoginScreen();
    }

    private boolean audioResumedOnce;
    @Override public void onResume() {
        super.onResume();
        hideSystemBars();
        if (audioEngine != null) {audioEngine.start();if(audioResumedOnce)audioEngine.reopenForRouteChange();audioResumedOnce=true;}
        startPlaybackService();
        offerBatteryExemption();
        PolySynthEngine.switchFade(1,getSharedPreferences("audio",MODE_PRIVATE).getInt("switch_in_ms",8));
        restorePreferredAudioDevice();
        if(screen!=null)screen.postDelayed(this::restorePreferredAudioDevice,1000);
        AudioManager audioManager = (AudioManager) getSystemService(AUDIO_SERVICE);
        if (audioManager != null) audioManager.registerAudioDeviceCallback(audioDeviceCallback, null);
        if (midiManager != null) {
            if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.TIRAMISU) {
                midiManager.registerDeviceCallback(MidiManager.TRANSPORT_MIDI_BYTE_STREAM,
                        command -> mainHandler.post(command), midiCallback);
            } else {
                midiManager.registerDeviceCallback(midiCallback, mainHandler);
            }
        }
        refreshMidiDevices();
        if (licenseManager != null && licenseManager.isActivated()) revalidateLicenseAsync();
    }

    @Override public void onPause() {
        resetLayerLearnCapture();
        AudioManager audioManager = (AudioManager) getSystemService(AUDIO_SERVICE);
        if (audioManager != null) audioManager.unregisterAudioDeviceCallback(audioDeviceCallback);
        if (midiManager != null) midiManager.unregisterDeviceCallback(midiCallback);
        // Background operation: the foreground service keeps the process alive, so sound and the MIDI keyboard
        // stay on when the app is not in front. Switching this off (pref "background_audio") restores the old stop-on-pause.
        if (!getSharedPreferences("audio",MODE_PRIVATE).getBoolean("background_audio",true)) {
            if (audioEngine != null) audioEngine.allNotesOff();
            if (audioEngine != null) audioEngine.stop();
            if (padEngine != null) padEngine.stopImmediately();
            closeMidi();
        }
        super.onPause();
    }

    private boolean backgroundAudio() { return getSharedPreferences("audio",MODE_PRIVATE).getBoolean("background_audio",true); }

    // A recreation while the app is hidden (Live Set switched by MIDI) may stop before reaching onResume.
    @Override protected void onStart() {
        super.onStart();
        if (audioEngine != null && backgroundAudio()) {
            audioEngine.start();
            if (midiDevice == null) refreshMidiDevices();
        }
    }

    // "Back" on the main screen leaves the app playing instead of closing it.
    @SuppressWarnings("deprecation")
    @Override public void onBackPressed() {
        if(dockedInspector!=null){closeDockedInspector();return;}
        if(screen!=null&&(screen.settings||screen.liveSet)){screen.settings=false;screen.liveSet=false;screen.invalidate();return;}
        if (backgroundAudio()) moveTaskToBack(true); else super.onBackPressed();
    }

    /** Battery saving is what most often silences a background app; Android asks the user to confirm. Offered once. */
    private void offerBatteryExemption() {
        if (Build.VERSION.SDK_INT < 23 || !backgroundAudio() || licenseManager == null || !licenseManager.isUsableOffline()) return;
        final SharedPreferences prefs = getSharedPreferences("audio",MODE_PRIVATE);
        android.os.PowerManager power = (android.os.PowerManager) getSystemService(POWER_SERVICE);
        if (prefs.getBoolean("asked_battery",false) || power == null || power.isIgnoringBatteryOptimizations(getPackageName())) return;
        prefs.edit().putBoolean("asked_battery",true).apply();
        new EditorUi.Alert(this).setTitle("TOCAR EM SEGUNDO PLANO")
                .setMessage("Para o som e o teclado MIDI continuarem com outro aplicativo na frente ou com a tela apagada, permita que o Classic Player funcione sem a economia de bateria.")
                .setPositiveButton("PERMITIR",(d,w)->{
                    try { startActivity(new Intent(android.provider.Settings.ACTION_REQUEST_IGNORE_BATTERY_OPTIMIZATIONS, Uri.parse("package:"+getPackageName()))); }
                    catch (RuntimeException ignored) {}
                }).setNegativeButton("AGORA NÃO",null).show();
    }

    private void startPlaybackService() {
        if (!getSharedPreferences("audio",MODE_PRIVATE).getBoolean("background_audio",true)) return;
        try {
            if (Build.VERSION.SDK_INT >= 33 && checkSelfPermission(android.Manifest.permission.POST_NOTIFICATIONS) != android.content.pm.PackageManager.PERMISSION_GRANTED
                    && !getSharedPreferences("audio",MODE_PRIVATE).getBoolean("asked_notifications",false)) {
                getSharedPreferences("audio",MODE_PRIVATE).edit().putBoolean("asked_notifications",true).apply();
                requestPermissions(new String[]{android.Manifest.permission.POST_NOTIFICATIONS}, 77);
            }
            android.content.Intent intent = new android.content.Intent(this, PlaybackService.class);
            if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.O) startForegroundService(intent); else startService(intent);
        } catch (RuntimeException ignored) { /* the app still works in the foreground */ }
    }

    @Override protected void onDestroy() {
        // Kept through a recreation: Android does not allow starting it again from the background.
        if (!isChangingConfigurations()) stopService(new android.content.Intent(this, PlaybackService.class));
        if(usbPermissionReceiver!=null){try{unregisterReceiver(usbPermissionReceiver);}catch(IllegalArgumentException ignored){}usbPermissionReceiver=null;}
        if (padEngine != null) padEngine.stopImmediately();
        closing = true;
        if (audioEngine != null) {
            final PolySynthEngine retiringEngine = audioEngine;
            retiringEngine.stop();
            // Do not let a finishing import publish after native teardown.
            synchronized (importLifecycleLock) { retiringEngine.close(); }
        }
        fontImporter.shutdown();
        super.onDestroy();
    }

    private void hideSystemBars() {
        getWindow().getDecorView().setSystemUiVisibility(
                View.SYSTEM_UI_FLAG_FULLSCREEN | View.SYSTEM_UI_FLAG_HIDE_NAVIGATION
                        | View.SYSTEM_UI_FLAG_IMMERSIVE_STICKY | View.SYSTEM_UI_FLAG_LAYOUT_STABLE);
    }

    private void refreshMidiDevices() {
        if (screen == null) return;
        MidiDeviceInfo[] devices=midiInputDevices();
        int count=devices.length;
        screen.setMidiStatus(count == 0 ? "MIDI: nenhuma entrada disponível" :
                "MIDI: " + count + (count == 1 ? " entrada" : " entradas"));
        AudioDeviceInfo routed = audioEngine == null ? null : audioEngine.routedDevice();
        screen.setAudioStatus(routed == null ? "ÁUDIO: saída do sistema" : "ÁUDIO: " + routed.getProductName());
        refreshAudioCapabilityStatus();
        if (count > 0 && midiDevice == null) {
            String preferred=getSharedPreferences("midi_device",MODE_PRIVATE).getString("identity","");int selected=-1;
            if(!preferred.isEmpty())for(int i=0;i<count;i++)if(preferred.equals(midiDeviceIdentity(devices[i]))){selected=i;break;}
            if(selected<0)selected=Math.min(midiIndex,count-1);
            midiIndex=selected;openMidi(devices[selected]);
        }
    }

    private MidiDeviceInfo[] midiInputDevices(){
        if(midiManager==null)return new MidiDeviceInfo[0];
        java.util.Collection<MidiDeviceInfo> devices;
        if(Build.VERSION.SDK_INT >= Build.VERSION_CODES.TIRAMISU){
            devices=midiManager.getDevicesForTransport(MidiManager.TRANSPORT_MIDI_BYTE_STREAM);
        }else{
            devices=java.util.Arrays.asList(midiManager.getDevices());
        }
        java.util.ArrayList<MidiDeviceInfo> available=new java.util.ArrayList<>();
        for(MidiDeviceInfo device:devices)
            for(MidiDeviceInfo.PortInfo port:device.getPorts())
                if(port.getType()==MidiDeviceInfo.PortInfo.TYPE_OUTPUT){available.add(device);break;}
        return available.toArray(new MidiDeviceInfo[0]);
    }

    private void restorePreferredAudioDevice() {
        if (audioOutputManager == null || audioEngine == null) return;
        android.content.SharedPreferences preferences = getSharedPreferences("audio", MODE_PRIVATE);
        int id = preferences.getInt("output_id", -1);
        AudioDeviceInfo device = audioOutputManager.deviceById(id);
        // Android assigns a new transient ID after a USB reconnection.
        String savedName = preferences.getString("output_name", "");
        int savedType = preferences.getInt("output_type", -1);
        String currentName = device == null || device.getProductName() == null
                ? "" : device.getProductName().toString();
        if (!savedName.isEmpty() && (device == null || device.getType() != savedType
                || !savedName.equals(currentName)))
            device = audioOutputManager.deviceByIdentity(savedType, savedName);
        boolean automaticUsbSelection = false;
        // Prefer a connected CK61 over a legacy/default tablet route. Keep an
        // endpoint explicitly selected in this version unless it disappeared.
        if (!preferences.getBoolean("output_user_selected", false) || device == null) {
            AudioDeviceInfo usbOutput = audioOutputManager.automaticUsbOutput();
            if (usbOutput != null) {
                device = usbOutput;
                automaticUsbSelection = true;
            }
        }
        if (device == null) {
            if(!preferences.getBoolean("output_user_selected",false)||savedType==AudioDeviceInfo.TYPE_WIRED_HEADPHONES||savedType==AudioDeviceInfo.TYPE_WIRED_HEADSET)audioEngine.setPreferredDevice(null);
            AudioDeviceInfo routed=audioEngine.routedDevice();
            screen.setAudioStatus(routed==null?"ÁUDIO: saída do sistema":"ÁUDIO: "+routed.getProductName());
            refreshAudioCapabilityStatus();
            return;
        }

        String outputName = device.getProductName() == null
                ? "Saída USB" : device.getProductName().toString();
        if (audioEngine.setPreferredDevice(device)) {
            if (automaticUsbSelection) {
                // Remember the automatically selected USB route like an
                // explicit choice, so connecting another output cannot steal it.
                preferences.edit().putInt("output_id", device.getId())
                        .putInt("output_type", device.getType())
                        .putString("output_name", outputName)
                        .putBoolean("output_user_selected", false).apply();
            }
            screen.setAudioStatus("ÁUDIO: " + outputName + " (ID " + device.getId() + ")");
        } else if (device.getType() == AudioDeviceInfo.TYPE_USB_DEVICE
                || device.getType() == AudioDeviceInfo.TYPE_USB_HEADSET) {
            screen.setAudioStatus("ÁUDIO USB detectado · falha ao abrir: " + outputName);
            android.util.Log.w("ClassicAudio", "Could not route audio to USB device "
                    + outputName + " (ID " + device.getId() + ")");
        }
        refreshAudioCapabilityStatus();
    }

    private void refreshAudioCapabilityStatus() {
        AudioDeviceInfo routed = audioEngine == null ? null : audioEngine.routedDevice();
        audioCapabilityStatus = audioOutputManager == null ? "FORMATOS: consulta indisponível"
                : audioOutputManager.formatCapabilities(routed);
    }

    private static final String ACTION_USB_AUDIO_PERMISSION="com.classickeys.classicplayer.USB_AUDIO_PERMISSION";
    private android.content.BroadcastReceiver usbPermissionReceiver;

    /** MOTOR button: choose between the normal Android output and the experimental direct USB driver. */
    private void showAudioEngineChooser() {
        String[] choices={"Oboe / AAudio · saída normal do Android (padrão)","USB direto · driver próprio (experimental)"};
        new EditorUi.Alert(this).setTitle("MOTOR DE SAÍDA")
            .setSingleChoiceItems(choices,audioEngine.usbDirectWanted()?1:0,(dialog,which)->{
                dialog.dismiss();
                if(which==0){
                    getSharedPreferences("audio",MODE_PRIVATE).edit().putBoolean("usb_direct",false).apply();
                    audioEngine.setUsbDirectWanted(false);screen.invalidate();
                }else requestUsbDirect();
            }).setNegativeButton("CANCELAR",null).show();
    }

    private void requestUsbDirect() {
        android.hardware.usb.UsbManager manager=(android.hardware.usb.UsbManager)getSystemService(USB_SERVICE);
        android.hardware.usb.UsbDevice device=UsbDirectAudio.findCandidate(manager);
        if(device==null){
            new EditorUi.Alert(this).setTitle("USB DIRETO")
                .setMessage("Nenhuma interface de áudio USB foi encontrada. Conecte a interface e tente de novo.")
                .setPositiveButton("OK",null).show();
            return;
        }
        if(manager.hasPermission(device)){enableUsbDirect();return;}
        if(usbPermissionReceiver==null){
            usbPermissionReceiver=new android.content.BroadcastReceiver(){
                @Override public void onReceive(Context context,Intent intent){
                    if(!ACTION_USB_AUDIO_PERMISSION.equals(intent.getAction()))return;
                    if(intent.getBooleanExtra(android.hardware.usb.UsbManager.EXTRA_PERMISSION_GRANTED,false))enableUsbDirect();
                    else screen.setMidiStatus("USB direto: permissão USB negada");
                }
            };
            android.content.IntentFilter filter=new android.content.IntentFilter(ACTION_USB_AUDIO_PERMISSION);
            if(android.os.Build.VERSION.SDK_INT>=33)registerReceiver(usbPermissionReceiver,filter,Context.RECEIVER_NOT_EXPORTED);
            else registerReceiver(usbPermissionReceiver,filter);
        }
        int flags=android.os.Build.VERSION.SDK_INT>=31?android.app.PendingIntent.FLAG_MUTABLE:0;
        Intent intent=new Intent(ACTION_USB_AUDIO_PERMISSION).setPackage(getPackageName());
        manager.requestPermission(device,android.app.PendingIntent.getBroadcast(this,0,intent,flags));
    }

    private void enableUsbDirect() {
        getSharedPreferences("audio",MODE_PRIVATE).edit().putBoolean("usb_direct",true).apply();
        audioEngine.setUsbDirectWanted(true);
        screen.invalidate();
        String message=audioEngine.usbDirectActive()?null:audioEngine.usbDirectMessage();
        if(message!=null&&!message.isEmpty())
            new EditorUi.Alert(this).setTitle("USB DIRETO").setMessage(message+"\n\nO app continua na saída normal.")
                .setPositiveButton("OK",null).show();
    }

    /** Global transpose, -12..+12 semitones, applied to every engine except channel 10 (drums). */
    private void showTransposeChooser() {
        String[] labels=new String[25];
        for(int i=0;i<25;i++){int v=i-12;labels[i]=(v>0?"+"+v:String.valueOf(v))+(v==0?" · sem transpose":v==1||v==-1?" semitom":" semitons");}
        new EditorUi.Alert(this).setTitle("TRANSPOSE GERAL")
            .setSingleChoiceItems(labels,audioEngine.globalTranspose()+12,(dialog,which)->{
                dialog.dismiss();
                applyGlobalTranspose(which-12);
            }).setNeutralButton("APRENDER CC",(d,w)->showTransposeLearnChooser()).setNegativeButton("CANCELAR",null).show();
    }

    // ---- MIDI assignment of any knob (long-press the knob, then move the physical control) ----
    private volatile String pendingKnobLearn;
    private final java.util.HashMap<Integer,java.util.ArrayList<String>> knobCcMap=new java.util.HashMap<>();
    private void loadKnobCcMap(){
        knobCcMap.clear();
        for(java.util.Map.Entry<String,?> e:getSharedPreferences("knob_cc",MODE_PRIVATE).getAll().entrySet()){
            try{String[] parts=String.valueOf(e.getValue()).split(",");int cc=Integer.parseInt(parts[0]);
                knobCcMap.computeIfAbsent(cc,k->new java.util.ArrayList<>()).add(e.getKey()+"\u0001"+(parts.length>1?parts[1]:"-1"));}catch(RuntimeException ignored){}
        }
    }
    private void saveKnobCc(String key,int cc,int channel){
        SharedPreferences mp=getSharedPreferences("midi_learn",MODE_PRIVATE);
        for(int l=0;l<6;l++)if(key.startsWith("CAMADA "+(l+1)+" ·"))for(int t=5;t<7;t++)if(MidiLearnMapping.load(mp,l,t).matches(cc,channel))MidiLearnMapping.clear(mp,l,t);
        getSharedPreferences("knob_cc",MODE_PRIVATE).edit().putString(key,cc+","+channel).apply();
        loadKnobCcMap();
    }
    private void clearKnobCc(String key){getSharedPreferences("knob_cc",MODE_PRIVATE).edit().remove(key).apply();loadKnobCcMap();}
    /** Applies a CC to every knob assigned to it; true if one was. */
    private boolean applyKnobCc(int cc,int channel,int value){
        java.util.ArrayList<String> entries=knobCcMap.get(cc);if(entries==null)return false;
        boolean used=false;
        for(String entry:entries){
            String[] parts=entry.split("\u0001");int mappedChannel=Integer.parseInt(parts[1]);
            if(mappedChannel>=0&&mappedChannel!=channel)continue;
            if(parts[0].startsWith("CANVAS|")){used=true;final String key=parts[0];mainHandler.post(()->applyCanvasCc(key,value));continue;}
            final EditorUi.Knob knob=EditorUi.knobRegistry.get(parts[0]);
            if(knob==null)continue;
            used=true;final float normalized=value/127f;
            mainHandler.post(()->knob.setNormalized(normalized));
        }
        return used;
    }
    private String knobCcName(int cc,int channel){
        java.util.ArrayList<String> entries=knobCcMap.get(cc);if(entries==null)return "";
        for(String entry:entries){String[] parts=entry.split("\u0001");int mapped=Integer.parseInt(parts[1]);if(mapped<0||mapped==channel)return ccKeyName(parts[0]);}
        return "";
    }
    private InstrumentCanvas.Learn canvasLearn(int layer,String kind){return (page,x,y,name)->showCcMenu("CANVAS|"+layer+"|"+kind+"|"+page+"|"+x+"|"+y+"|"+name);}
    /** Readable name of a stored assignment key. */
    private static String ccKeyName(String key){
        if(!key.startsWith("CANVAS|"))return key;String[] p=key.split("\\|",7);
        return "CAMADA "+(Integer.parseInt(p[1])+1)+" · "+("EP".equals(p[2])?"RHODES ":"B3".equals(p[2])?"B3 ":"")+p[6];
    }
    private void applyCanvasCc(String key,int value){
        String[] p=key.split("\\|",7);int layer=Integer.parseInt(p[1]);String kind=p[2],engine=screen.engineName(layer);
        boolean organ="HAMMOND".equals(engine),rhodes="RHODES".equals(engine);
        if("B3".equals(kind)?!organ:"EP".equals(kind)?!rhodes:!(organ||rhodes))return;
        boolean strip="STRIP".equals(kind);
        InstrumentCanvas view=strip?instrumentStrips[layer]:instrumentViews[layer];
        boolean live=view!=null&&view.isAttachedToWindow()&&(strip||("B3".equals(kind)?view instanceof InstrumentCanvas.Hammond:view instanceof InstrumentCanvas.Rhodes));
        if(!live)view=strip?newStripCanvas(layer,organ):organ?newHammondCanvas(layer,null,0,null):newRhodesCanvas(layer,electricPianoControls(layer));
        view.midi(Integer.parseInt(p[3]),Integer.parseInt(p[4]),Integer.parseInt(p[5]),value);
    }
    private void showKnobCcMenu(final EditorUi.Knob knob){showCcMenu(knob.key);}
    private void showCcMenu(final String key){
        String current=getSharedPreferences("knob_cc",MODE_PRIVATE).getString(key,null);
        String[] items=current!=null?new String[]{"Atribuir MIDI (mova o controle físico)","Excluir mapeamento"}:new String[]{"Atribuir MIDI (mova o controle físico)"};
        new EditorUi.Alert(this).setTitle(ccKeyName(key)+(current!=null?" · CC "+current.split(",")[0]:" · sem MIDI"))
            .setItems(items,(d,which)->{
                if(which==0){pendingKnobLearn=key;screen.setMidiStatus("MIDI: mova o controle para "+ccKeyName(key));android.widget.Toast.makeText(this,"MOVA O CONTROLE MIDI…",android.widget.Toast.LENGTH_SHORT).show();}
                else{clearKnobCc(key);android.widget.Toast.makeText(this,"MAPEAMENTO EXCLUÍDO",android.widget.Toast.LENGTH_SHORT).show();}
            }).setNegativeButton("CANCELAR",null).show();
    }

    private int pendingTransposeLearn=-1;
    private final boolean[][] transposeButtonDown=new boolean[2][16];

    private void showTransposeLearnChooser(){
        String[] choices={"Slider de transpose (CC padrão 85)","Botão + (um passo por toque)","Botão − (um passo por toque)","Restaurar padrão (CC 85, sem botões)"};
        new EditorUi.Alert(this).setTitle("APRENDER CC · TRANSPOSE")
            .setMessage("Escolha a função e mova o controle no teclado.")
            .setItems(choices,(dialog,which)->{
                if(which==3){
                    getSharedPreferences("midi_learn",MODE_PRIVATE).edit().remove("transpose_cc").remove("transpose_up_cc").remove("transpose_down_cc").apply();
                    screen.setMidiStatus("MIDI: transpose restaurado (CC 85)");return;
                }
                pendingTransposeLearn=which;screen.setMidiStatus("MIDI: mova o controle para o TRANSPOSE");
            }).setNegativeButton("CANCELAR",null).show();
    }

    /** Name of the function a CC currently controls, for the on-screen HUD. */
    private String midiControlName(int cc,int channel){
        if(cc==64)return "SUSTAIN";
        if(cc==120||cc==123)return "PÂNICO";
        SharedPreferences tp=getSharedPreferences("midi_learn",MODE_PRIVATE);
        if(cc==tp.getInt("transpose_up_cc",-1))return "TRANSPOSE +";
        if(cc==tp.getInt("transpose_down_cc",-1))return "TRANSPOSE −";
        String[] targets={"VOLUME","FILTRO","REVERB","COMP","MUTE","TIMBRE ANTERIOR","PRÓXIMO TIMBRE"};
        for(int layer=0;layer<6;layer++)for(int t=0;t<7;t++)
            if(MidiLearnMapping.load(tp,layer,t).matches(cc,channel))return "CAMADA "+(layer+1)+" "+targets[t];
        for(int t=0;t<8;t++){
            int learnedChannel=tp.getInt("cc_channel_"+t,-1);
            if(tp.getInt("cc_"+t,-1)==cc&&(learnedChannel<0||learnedChannel==channel))
                return t<6?"CAMADA "+(t+1)+" VOLUME":t==6?"MASTER":"PARAR PADS";
        }
        String knobName=knobCcName(cc,channel);if(!knobName.isEmpty())return knobName;
        if(cc==tp.getInt("transpose_cc",85))return "TRANSPOSE";
        if(cc==1)return "MOD WHEEL";
        return "";
    }

    private void applyGlobalTranspose(int semitones){
        audioEngine.setGlobalTranspose(semitones);
        getSharedPreferences("audio",MODE_PRIVATE).edit().putInt("global_transpose",audioEngine.globalTranspose()).apply();
        screen.invalidate();
    }

    private long lastTransposeTap;
    private final Runnable openTranspose=this::showTransposeChooser;
    /** One tap opens the list, a double tap resets the transpose to 0 (like double-clicking the desktop slider). */
    private void onTransposeTap(){
        long now=android.os.SystemClock.uptimeMillis();
        if(now-lastTransposeTap<350){mainHandler.removeCallbacks(openTranspose);lastTransposeTap=0;applyGlobalTranspose(0);}
        else{lastTransposeTap=now;mainHandler.postDelayed(openTranspose,360);}
    }

    private void toggleSustainPolarity(){
        boolean inverted=!audioEngine.sustainInverted();
        audioEngine.setSustainInverted(inverted);
        audioEngine.allNotesOff();
        getSharedPreferences("audio",MODE_PRIVATE).edit().putBoolean("sustain_inverted",inverted).apply();
        screen.invalidate();
    }

    private void showAudioBufferChooser() {
        final int[] frames={128,256,512,1024,2048,4800};
        String[] labels={"128 frames","256 frames","512 frames","1024 frames","2048 frames","4800 frames"};
        int selected=2;for(int i=0;i<frames.length;i++)if(frames[i]==audioEngine.bufferFrames())selected=i;
        new EditorUi.Alert(this).setTitle("BUFFER DE SAÍDA")
            .setSingleChoiceItems(labels,selected,(dialog,which)->{
                audioEngine.setBufferFrames(frames[which]);
                getSharedPreferences("audio",MODE_PRIVATE).edit().putInt("buffer_frames",frames[which]).apply();
                screen.invalidate();dialog.dismiss();
            }).setNeutralButton("SOBRE",(dialog,which)->new EditorUi.Alert(this)
                .setTitle("BUFFER DE SAÍDA")
                .setMessage("Este ajuste altera o buffer de fila do AudioTrack, não a taxa de amostragem nem a latência total. O Android pode limitar valores menores ao mínimo da interface. Em ÁUDIO/MIDI, confira pedido, tamanho ativo e capacidade para ver o que foi aplicado. 4800 frames equivalem a cerca de 109 ms em 44,1 kHz e aumentam a latência.")
                .setPositiveButton("FECHAR",null).show())
            .setNegativeButton("CANCELAR",null).show();
    }

    private void showThemeChooser(){
        new EditorUi.Alert(this).setTitle("TEMA DE CORES")
                .setSingleChoiceItems(EditorUi.THEME_NAMES,EditorUi.themeIndex,(dialog,which)->{
                    EditorUi.applyTheme(which);
                    getSharedPreferences("appearance",MODE_PRIVATE).edit().putInt("themeV2",which).apply();
                    dialog.dismiss();
                    if(screen!=null)screen.invalidate();
                }).setNegativeButton("CANCELAR",null).show();
    }

    private void showAudioSampleRateChooser() {
        String[] choices={"Taxa nativa do dispositivo · Oboe SRC","44.100 Hz · motor e saída","48.000 Hz · saída Oboe com conversão"};
        int selected=audioEngine.sampleRateMode();
        new EditorUi.Alert(this).setTitle("TAXA DE AMOSTRAGEM")
            .setSingleChoiceItems(choices,selected,(dialog,which)->{
                audioEngine.setSampleRateMode(which);
                if(which!=1&&!audioEngine.oboePreferred()){
                    audioEngine.setOboePreferred(true);
                    getSharedPreferences("audio",MODE_PRIVATE).edit().putBoolean("oboe_preferred",true).apply();
                }
                getSharedPreferences("audio",MODE_PRIVATE).edit().putInt("sample_rate_mode",which).apply();
                screen.invalidate();dialog.dismiss();
            }).setNegativeButton("CANCELAR",null).show();
    }

    private String routedAudioLabel() {
        AudioDeviceInfo routed=audioEngine==null?null:audioEngine.routedDevice();
        return routed==null?"ÁUDIO: rota de saída não confirmada"
                :"ÁUDIO: "+routed.getProductName()+" (ID "+routed.getId()+")";
    }

    private void showAudioOutputChooser() {
        if (audioOutputManager == null) return;
        java.util.List<String> names = audioOutputManager.outputs();
        if (names.isEmpty()) {
            new EditorUi.Alert(this).setTitle("SAÍDA DE ÁUDIO")
                    .setMessage("Nenhuma saída de áudio foi encontrada. Reconecte a interface USB e tente novamente.")
                    .setPositiveButton("OK", null).show();
            return;
        }
        new EditorUi.Alert(this).setTitle("ESCOLHER SAÍDA DE ÁUDIO")
                .setItems(names.toArray(new String[0]), (dialog, which) -> {
                    AudioDeviceInfo device = audioOutputManager.deviceAt(which);
                    if (device != null && audioEngine != null && audioEngine.setPreferredDevice(device)) {
                        getSharedPreferences("audio", MODE_PRIVATE).edit().putInt("output_id", device.getId())
                                .putInt("output_type", device.getType()).putString("output_name", device.getProductName().toString())
                                .putBoolean("output_user_selected", true).apply();
                        screen.setAudioStatus("ÁUDIO: " + names.get(which));
                        refreshAudioCapabilityStatus();
                    } else {
                        new EditorUi.Alert(this).setTitle("SAÍDA DE ÁUDIO")
                                .setMessage("O Android não permitiu selecionar esta saída. Desconecte e reconecte a interface USB.")
                                .setPositiveButton("OK", null).show();
                    }
                }).setNegativeButton("CANCELAR", null).show();
    }
    private void showMidiLearnChooser(){
        String[] targets={"VOLUME LAYER 1","VOLUME LAYER 2","VOLUME LAYER 3","VOLUME LAYER 4","VOLUME LAYER 5","VOLUME LAYER 6","VOLUME MASTER","PARAR PADS CONTÍNUOS"};
        new EditorUi.Alert(this).setTitle("MIDI LEARN").setItems(targets,(d,which)->{pendingLearnTarget=which;screen.setMidiStatus("MIDI: mova agora o controle CC · CANCELAR para sair");}).setNeutralButton("LIMPAR MAPEAMENTOS",(d,w)->getSharedPreferences("midi_learn",MODE_PRIVATE).edit().clear().apply()).setNegativeButton("CANCELAR",(d,w)->{pendingLearnTarget=-1;screen.setMidiStatus("MIDI: pronto");}).show();
    }

    // Every openMidi() call is asynchronous. Several can be in flight at once
    // (audio and MIDI hot-plug events, onResume); a stale callback must close
    // its device instead of connecting a second receiver, which delivered each
    // key to the engine two or three times.
    private int midiOpenGeneration;
    private void openMidi(MidiDeviceInfo info) {
        if (midiManager == null) return;
        closeMidi();
        final int generation=++midiOpenGeneration;
        String identity=midiDeviceIdentity(info);SharedPreferences saved=getSharedPreferences("midi_device",MODE_PRIVATE);
        int preferredPort=identity.equals(saved.getString("identity",""))?saved.getInt("port",-1):-1;
        MidiDeviceInfo.PortInfo selected=null;
        for(MidiDeviceInfo.PortInfo port:info.getPorts())if(port.getType()==MidiDeviceInfo.PortInfo.TYPE_OUTPUT){if(selected==null)selected=port;if(port.getPortNumber()==preferredPort){selected=port;break;}}
        if(selected==null){screen.setMidiStatus("MIDI: dispositivo sem porta de saída");return;}
        final MidiDeviceInfo.PortInfo inputPort=selected;
        selectedMidiDeviceId=info.getId();selectedMidiName=identity;selectedMidiPort=selected.getPortNumber();selectedMidiPortName=selected.getName();
        applyNordVelocityProfile();
        saved.edit().putString("identity",identity).putInt("port",selectedMidiPort).apply();
        midiManager.openDevice(info, device -> {
            if(device==null){screen.setMidiStatus("MIDI: falha ao abrir entrada");return;}
            if(generation!=midiOpenGeneration){try{device.close();}catch(IOException ignored){}return;}
            midiDevice = device;
            midiInput = device.openOutputPort(inputPort.getPortNumber());
            if (midiInput != null){midiInput.connect(midiReceiver);screen.setMidiStatus("MIDI: "+selectedMidiName+" · porta "+selectedMidiPort+" conectada");}
            else screen.setMidiStatus("MIDI: porta indisponível · "+selectedMidiName+" #"+selectedMidiPort);
        }, mainHandler);
    }
    private static String midiDeviceIdentity(MidiDeviceInfo info){
        android.os.Bundle properties=info.getProperties();String name=properties.getString(MidiDeviceInfo.PROPERTY_NAME,"Dispositivo MIDI");
        String manufacturer=properties.getString(MidiDeviceInfo.PROPERTY_MANUFACTURER,"");String product=properties.getString(MidiDeviceInfo.PROPERTY_PRODUCT,"");
        return manufacturer.isEmpty()&&product.isEmpty()?name:name+" / "+manufacturer+" / "+product;
    }
    private String nordVelocityProfileKey(){
        String identity=selectedMidiName==null||selectedMidiName.isEmpty()?"entrada-padrao":selectedMidiName;
        return "velocity_"+identity+"_";
    }
    private void applyNordVelocityProfile(){
        if(audioEngine==null)return;
        SharedPreferences profile=getSharedPreferences("nord_velocity",MODE_PRIVATE);
        String key=nordVelocityProfileKey();
        int soft=profile.getInt(key+"soft",0),mid=profile.getInt(key+"mid",0),hard=profile.getInt(key+"hard",0);
        for(int layer=0;layer<6;++layer)audioEngine.setNordVelocityCalibration(layer,soft,mid,hard);
    }
    private void startNordVelocityCalibration(int layer){
        if(selectedMidiName==null||selectedMidiName.isEmpty()){
            new EditorUi.Alert(this).setMessage("Selecione e conecte primeiro uma entrada MIDI.").setPositiveButton("OK",null).show();return;
        }
        synchronized(nordCalibrationSamples){nordCalibrationLayer=layer;nordCalibrationStage=0;nordCalibrationCount=0;}
        nordCalibrationDialog=new AlertDialog.Builder(this).setTitle("CALIBRAR VELOCIDADE NPNO")
                .setMessage("Toque cinco notas SUAVES no teclado. Depois, cinco MÉDIAS e cinco FORTES.")
                .setNegativeButton("CANCELAR",(d,w)->{synchronized(nordCalibrationSamples){nordCalibrationStage=-1;nordCalibrationLayer=-1;}}).create();
        nordCalibrationDialog.setOnDismissListener(d->{synchronized(nordCalibrationSamples){if(nordCalibrationStage>=0){nordCalibrationStage=-1;nordCalibrationLayer=-1;}}});
        nordCalibrationDialog.show();
    }
    private void captureNordCalibration(int velocity){
        final int layer,stage,count;
        synchronized(nordCalibrationSamples){
            if(nordCalibrationStage<0||nordCalibrationStage>2||nordCalibrationCount>=5)return;
            layer=nordCalibrationLayer;
            nordCalibrationSamples[nordCalibrationStage][nordCalibrationCount++]=velocity;
            count=nordCalibrationCount;stage=nordCalibrationStage;
            if(count==5){nordCalibrationStage++;nordCalibrationCount=0;}
        }
        runOnUiThread(()->{
            if(stage<2||count<5){
                String[] levels={"SUAVES","MÉDIAS","FORTES"};
                int next=count==5?stage+1:stage;
                if(nordCalibrationDialog!=null&&nordCalibrationDialog.isShowing())
                    nordCalibrationDialog.setMessage("Toque cinco notas "+levels[next]+" ("+(count==5?0:count)+"/5).");
                return;
            }
            int[] medians=new int[3];
            synchronized(nordCalibrationSamples){
                for(int i=0;i<3;++i){int[] copy=nordCalibrationSamples[i].clone();java.util.Arrays.sort(copy);medians[i]=copy[2];}
                nordCalibrationStage=-1;nordCalibrationLayer=-1;
            }
            if(nordCalibrationDialog!=null)nordCalibrationDialog.dismiss();
            if(medians[0]<1||medians[1]-medians[0]<8||medians[2]-medians[1]<8){
                new EditorUi.Alert(this).setMessage("As intensidades ficaram próximas demais. Repita tocando suave, médio e forte com maior diferença.").setPositiveButton("OK",null).show();return;
            }
            String key=nordVelocityProfileKey();
            getSharedPreferences("nord_velocity",MODE_PRIVATE).edit().putInt(key+"soft",medians[0]).putInt(key+"mid",medians[1]).putInt(key+"hard",medians[2]).apply();
            applyNordVelocityProfile();
            screen.setLayerRouting(layer,screen.routeChannel[layer],screen.routeOctave[layer],3,screen.routeSustain[layer]);
            screen.setMidiStatus("VELOCIDADE NPNO CALIBRADA · "+selectedMidiName);
        });
    }
    private void showMidiDeviceChooser(){
        if(midiManager==null)return;MidiDeviceInfo[] devices=midiInputDevices();
        if(devices.length==0){new EditorUi.Alert(this).setTitle("CONTROLADOR MIDI").setMessage("O Android não disponibilizou nenhuma entrada MIDI. Uma interface de áudio USB pode aparecer separadamente sem oferecer uma porta MIDI.").setPositiveButton("OK",null).show();return;}
        String[] names=new String[devices.length];for(int i=0;i<devices.length;i++)names[i]=midiDeviceIdentity(devices[i])+" (ID "+devices[i].getId()+")";
        new EditorUi.Alert(this).setTitle("ESCOLHER CONTROLADOR MIDI").setItems(names,(d,which)->{midiIndex=which;openMidi(devices[which]);screen.setMidiStatus("MIDI USB: "+names[which]);}).setNegativeButton("CANCELAR",null).show();
    }

    private void closeMidi() {
        closeMidiInput();
        if (midiDevice != null) { try { midiDevice.close(); } catch (IOException ignored) {} midiDevice = null; }
    }

    private void closeMidiInput() {
        panicMidiState();
        midiByteParser.reset();
        if (midiInput != null) { try { midiInput.close(); } catch (IOException ignored) {} midiInput = null; }
    }

    private void revalidateLicenseAsync() {
        new Thread(() -> {
            Boolean result = validateOnline();
            if (Boolean.FALSE.equals(result)) runOnUiThread(this::showLoginScreen);
        }, "license-refresh").start();
    }

    /** null means transport failure (keep the offline grace period); false means server rejection. */
    private Boolean validateOnline() {
        try {
            HttpURLConnection c = (HttpURLConnection) new URL("https://licenca.classickeys.com.br/v1/license/validate").openConnection();
            c.setRequestMethod("POST"); c.setConnectTimeout(8000); c.setReadTimeout(8000); c.setDoOutput(true);
            c.setRequestProperty("Content-Type", "application/json"); c.setRequestProperty("Authorization", "Bearer " + licenseManager.accessToken());
            String deviceId = Settings.Secure.getString(getContentResolver(), Settings.Secure.ANDROID_ID);
            if (deviceId == null || deviceId.isEmpty()) deviceId = "android-" + android.os.Build.MODEL;
            String body = "{\"device_id\":\"" + jsonEscape(deviceId) + "\",\"device_name\":\""
                    + jsonEscape(android.os.Build.MANUFACTURER + " " + android.os.Build.MODEL) + "\",\"platform\":\"Android\"}";
            c.getOutputStream().write(body.getBytes(StandardCharsets.UTF_8));
            int code = c.getResponseCode();
            if (code == 401 || code == 403) { licenseManager.clear(); return false; }
            if (code < 200 || code >= 300) return null;
            InputStream in = c.getInputStream(); byte[] bytes = new byte[4096]; int n = in.read(bytes);
            String responseBody = n < 0 ? "" : new String(bytes, 0, n, StandardCharsets.UTF_8);
            if (responseBody.contains("\"valid\":false")) { licenseManager.clear(); return false; }
            licenseManager.refreshOfflineWindow();
            return true;
        } catch (Exception ignored) { return null; }
    }

    private void openSf2Picker(int layer) {
        File[] library = soundFontLibraryFiles();
        EditorUi.Panel panel = new EditorUi.Panel(this, "BANCO DE TIMBRES SF2", "Toque no nome para carregar o SoundFont nesta layer.");
        EditorUi.addButton(EditorUi.gridRow(panel.body), "IMPORTAR SF2", () -> {
            panel.dialog.dismiss();
            openSf2FilePicker(layer);
        });
        if (library.length == 0) {
            panel.body.addView(EditorUi.label(this, "Nenhum SF2 importado ainda.", 11));
        } else {
            for (File file : library) {
                String current = getSharedPreferences("layers", MODE_PRIVATE).getString("sf2_" + layer, null);
                String label = (file.getAbsolutePath().equals(current) ? "✓  " : "") + soundFontFileDisplayName(file);
                Button item = EditorUi.button(this, label, () -> {
                    panel.dialog.dismiss();
                    boolean reset = !file.getAbsolutePath().equals(current)
                            || !"SF2".equals(screen.engineName(layer));
                    loadSoundFontLibraryFile(layer, file, reset);
                });
                panel.body.addView(item, new LinearLayout.LayoutParams(-1, EditorUi.dp(this, 44)));
            }
        }
        EditorUi.addButton(panel.footer, "FECHAR", panel.dialog::dismiss);
        panel.show();
    }

    private void openSf2FilePicker(int layer) {
        pendingLayer = layer;
        pendingEngine = 1;
        Intent i = new Intent(Intent.ACTION_OPEN_DOCUMENT);
        i.addCategory(Intent.CATEGORY_OPENABLE);
        // Many Android file managers report .sf2 as octet-stream (or no known
        // MIME type). Showing all files makes SoundFonts on Downloads/USB visible.
        i.setType("*/*");
        i.putExtra(Intent.EXTRA_MIME_TYPES, new String[]{
                "audio/x-soundfont", "audio/sf2", "application/octet-stream"
        });
        startActivityForResult(i, 700);
    }

    private File soundFontLibraryDirectory() {
        return new File(new File(getFilesDir(), "soundfonts"), "library");
    }

    /** Includes older per-layer cached files so upgrades keep those timbres available in the bank. */
    private File[] soundFontLibraryFiles() {
        ArrayList<File> files = new ArrayList<>();
        File root = new File(getFilesDir(), "soundfonts");
        File[] legacy = root.listFiles((dir, name) -> name.toLowerCase(java.util.Locale.ROOT).endsWith(".sf2"));
        if (legacy != null) java.util.Collections.addAll(files, legacy);
        File[] stored = soundFontLibraryDirectory().listFiles((dir, name) -> name.toLowerCase(java.util.Locale.ROOT).endsWith(".sf2"));
        if (stored != null) java.util.Collections.addAll(files, stored);
        for (int i = files.size() - 1; i >= 0; i--) if (!files.get(i).isFile()) files.remove(i);
        java.util.Collections.sort(files, (a, b) -> soundFontFileDisplayName(a).compareToIgnoreCase(soundFontFileDisplayName(b)));
        return files.toArray(new File[0]);
    }

    private String soundFontFileDisplayName(File file) {
        String path = file.getAbsolutePath();
        SharedPreferences prefs = getSharedPreferences("layers", MODE_PRIVATE);
        for (int i = 0; i < 6; i++) {
            if (path.equals(prefs.getString("sf2_" + i, null))) {
                String saved = displaySafeSoundFontName(prefs.getString("name_" + i, null));
                if (saved != null && !saved.isEmpty()) return saved;
            }
        }
        String name = file.getName();
        return name.replaceFirst("(?i)\\.sf2$", "");
    }

    private String cacheSoundFontToLibrary(Uri source, String displayName) {
        if (source == null) return null;
        File directory = soundFontLibraryDirectory();
        if (!directory.exists() && !directory.mkdirs()) return null;
        String base = displayName == null ? "SoundFont" : new File(displayName).getName();
        base = base.replaceFirst("(?i)\\.sf2$", "").replaceAll("[^\\p{L}\\p{N} _.-]", "_").trim();
        if (base.isEmpty()) base = "SoundFont";
        if (base.length() > 100) base = base.substring(0, 100);
        File target = new File(directory, base + ".sf2");
        int suffix = 2;
        while (target.exists()) target = new File(directory, base + " (" + (suffix++) + ").sf2");
        try (InputStream input = getContentResolver().openInputStream(source);
             FileOutputStream output = new FileOutputStream(target, false)) {
            if (input == null) {
                target.delete();
                return null;
            }
            byte[] block = new byte[64 * 1024];
            int count;
            while ((count = input.read(block)) >= 0) output.write(block, 0, count);
            output.flush();
            getSharedPreferences("sf2_categories",MODE_PRIVATE).edit().putString(target.getName(),getSharedPreferences("sf2_categories",MODE_PRIVATE).getString("import_category",NORD_CATEGORIES[4])).apply();
            return target.getAbsolutePath();
        } catch (Exception ignored) {
            if (target.exists()) target.delete();
            return null;
        }
    }

    // The editor that asked for a library change stays on screen while the new sound decodes;
    // it is swapped for the refreshed editor only when the load finishes.
    private EditorUi.Panel libraryReplacePanel;
    private void finishLibraryReplace(){EditorUi.Panel old=libraryReplacePanel;libraryReplacePanel=null;if(old!=null)old.dialog.dismiss();}
    private void loadSoundFontLibraryFile(int layer, File file, boolean resetControls) {
        if (layer < 0 || layer >= 6 || file == null || !file.isFile() || audioEngine == null) return;
        screen.setAudioStatus("SF2: carregando " + soundFontFileDisplayName(file) + "…");
        try {
            fontImporter.execute(() -> {
                final boolean loaded;
                synchronized (importLifecycleLock) {
                    loaded = !closing && audioEngine != null && audioEngine.loadLayer(layer, file.getAbsolutePath());
                }
                runOnUiThread(() -> {
                    if (closing || isFinishing() || isDestroyed()) return;
                    if (!loaded) {
                        libraryReplacePanel=null;
                        screen.setAudioStatus("SF2: falha ao abrir " + soundFontFileDisplayName(file));
                        new EditorUi.Alert(this).setTitle("FALHA AO ABRIR SF2")
                                .setMessage("O arquivo " + soundFontFileDisplayName(file) + " não pôde ser carregado.")
                                .setPositiveButton("TENTAR NOVAMENTE", (d,w)->loadSoundFontLibraryFile(layer,file,resetControls)).setNegativeButton("FECHAR",null).show();
                        return;
                    }
                    prepareLayerMotorReplacement(layer);
                    deactivatePadLayer(layer);
                    String name = soundFontFileDisplayName(file);
                    screen.setLayerName(layer, name);
                    screen.setEngineName(layer, "SF2");
                    if (resetControls) screen.resetSf2Processing(layer);
                    if(zeroCategoryRelease(sf2Category(file)))screen.setLayerEnvelope(layer,screen.layerAttack[layer],0f);
                    if (audioEngine.presetCount(layer) > 0) audioEngine.setPreset(layer, 0);
                    String firstPreset = audioEngine.presetCount(layer) > 0
                            ? audioEngine.presetName(layer, 0) : "Preset 1";
                    screen.setPresetName(layer, firstPreset);
                    soundFontLayers[layer].load(Uri.fromFile(file), name);
                    soundFontLayers[layer].setPreset(0);
                    getSharedPreferences("layers", MODE_PRIVATE).edit()
                            .putString("sf2_" + layer, file.getAbsolutePath())
                            .putString("name_" + layer, name)
                            .putInt("preset_" + layer, 0)
                            .putInt("engine_" + layer, 1)
                            .apply();
                    sf2Uris[layer] = file.getAbsolutePath();
                    screen.applyLoadedEditorState(layer);
                    restorePreferredAudioDevice();
                    screen.setAudioStatus("SF2: " + name + " carregado da biblioteca");
                    screen.invalidate();
                    finishLibraryReplace();
                    openSoundFontEditor(layer);
                });
            });
        } catch (java.util.concurrent.RejectedExecutionException ignored) {
            screen.setAudioStatus("SF2: importação indisponível");
        }
    }

    private void openDx7Picker(int layer) {
        java.util.ArrayList<File> banks=new java.util.ArrayList<>();
        File[] cached=new File(getFilesDir(),"soundfonts").listFiles((dir,name)->name.endsWith(".syx"));
        if(cached!=null){java.util.Arrays.sort(cached,(x,y)->x.getName().compareToIgnoreCase(y.getName()));java.util.Collections.addAll(banks,cached);}
        java.util.ArrayList<String> choices=new java.util.ArrayList<>();
        choices.add("BANCO DX7 1 · DIVINE MASQUERADE");choices.add("BANCO DX7 2 · DIVINE MASQUERADE");
        for(File bank:banks)choices.add(bank.getName());choices.add("IMPORTAR BANCO .SYX");
        new EditorUi.Alert(this).setTitle("BANCO DE TIMBRES DX7").setItems(choices.toArray(new String[0]), (dialog, which) -> {
            if(which<2){activateBundledDx7(layer,which==0?R.raw.dx7_bank_1:R.raw.dx7_bank_2,which==0?"Divine Masquerade 1":"Divine Masquerade 2");if(audioEngine.dx7PatchCount(layer)>0)openDx7Editor(layer);}
            else if(which<2+banks.size()){
                File bank=banks.get(which-2);
                if(audioEngine!=null&&audioEngine.loadDx7(layer,bank.getAbsolutePath())){
                    prepareLayerMotorReplacement(layer);deactivatePadLayer(layer);
                    screen.setLayerName(layer,bank.getName());screen.setEngineName(layer,"DX7");screen.setPresetName(layer,audioEngine.dx7PatchName(layer,0));
                    getSharedPreferences("layers",MODE_PRIVATE).edit().putInt("engine_"+layer,2).putString("dx7_"+layer,bank.getAbsolutePath()).putString("name_"+layer,bank.getName()).putInt("dx7_patch_"+layer,0).apply();
                    screen.applyLoadedEditorState(layer);openDx7Editor(layer);
                }else{screen.setAudioStatus("DX7: falha ao carregar banco · tente novamente na biblioteca");openDx7Picker(layer);}
            }else openExternalDx7Picker(layer);
        }).setNegativeButton("CANCELAR", null).show();
    }

    private void openExternalDx7Picker(int layer) {
        pendingLayer = layer; pendingEngine = 2;
        Intent i = new Intent(Intent.ACTION_OPEN_DOCUMENT);
        i.addCategory(Intent.CATEGORY_OPENABLE); i.setType("application/octet-stream");
        startActivityForResult(i, 701);
    }

    private static boolean nordFinite(String category){return !"Órgão".equals(category);}
    private long nordDecodedBudget(){
        ActivityManager manager=(ActivityManager)getSystemService(ACTIVITY_SERVICE);
        ActivityManager.MemoryInfo info=new ActivityManager.MemoryInfo();
        if(manager!=null)manager.getMemoryInfo(info);
        long available=info.availMem>0?info.availMem:512L*1024*1024;
        long total=info.totalMem>0?info.totalMem:2L*1024*1024*1024;
        // 4 GB class tablets: keep one piano below ~450 MB (large NPNOs then load with fewer velocity layers).
        long ceiling=total<=4608L*1024*1024?450L*1024*1024:1536L*1024*1024;
        return Math.max(64L*1024*1024,Math.min(ceiling,Math.min(available/2,total/3)));
    }
    private File nordDirectory(String category){
        int index=java.util.Arrays.asList(NORD_CATEGORIES).indexOf(category);
        return new File(new File(getFilesDir(),"nord"),"category-"+Math.max(0,index));
    }
    private String cacheNord(Uri uri,String category){
        if(uri==null)return null;File dir=nordDirectory(category);if(!dir.exists()&&!dir.mkdirs())return null;
        String raw=soundFontDisplayName(uri);raw=new File(raw).getName();
        if(raw.toLowerCase(java.util.Locale.ROOT).endsWith(".npno"))raw=raw.substring(0,raw.length()-5);
        String base=raw.replaceAll("[^\\p{L}\\p{N} _.-]","_").trim();
        if(base.isEmpty())base="Piano Nord";
        if(base.length()>80)base=base.substring(0,80);
        File target=new File(dir,base+".npno");int suffix=2;
        while(target.exists())target=new File(dir,base+" ("+(suffix++)+").npno");
        try(InputStream in=getContentResolver().openInputStream(uri);FileOutputStream out=new FileOutputStream(target)){
            if(in==null)return null;byte[] block=new byte[65536];int n;
            while((n=in.read(block))>=0)out.write(block,0,n);
            return target.getAbsolutePath();
        }catch(Exception ex){target.delete();return null;}
    }
    private void openNordPicker(int layer,String category){
        pendingLayer=layer;pendingNordCategory=category;
        Intent intent=new Intent(Intent.ACTION_OPEN_DOCUMENT).addCategory(Intent.CATEGORY_OPENABLE).setType("*/*");
        startActivityForResult(intent,702);
    }
    private final String[] pendingLibraryPath=new String[6],previousLibraryPreset=new String[6];
    private void loadNordLibraryFile(int layer,File file,String category,boolean resetControls){
        if(audioEngine==null||file==null||!file.isFile())return;
        if(pendingLibraryPath[layer]==null)previousLibraryPreset[layer]=screen.presetNames[layer];
        final int request=audioEngine.beginLayerLoad(layer);pendingLibraryPath[layer]=file.getAbsolutePath();
        screen.setPresetName(layer,"Carregando…");
        screen.setAudioStatus("NPNO: decodificando "+file.getName()+"…");
        try{fontImporter.execute(()->{
            if(closing||!audioEngine.layerLoadCurrent(layer,request))return;
            final String error;
            synchronized(importLifecycleLock){
                error=closing?"Importação cancelada":audioEngine.loadNord(layer,file.getAbsolutePath(),nordDecodedBudget(),nordFinite(category),request);
            }
            runOnUiThread(()->{
                if(closing||isFinishing()||isDestroyed()||!audioEngine.layerLoadCurrent(layer,request))return;
                pendingLibraryPath[layer]=null;
                if(error!=null){screen.setPresetName(layer,previousLibraryPreset[layer]);libraryReplacePanel=null;screen.setAudioStatus("NPNO: "+error);new EditorUi.Alert(this).setTitle("FALHA AO IMPORTAR NPNO").setMessage(error).setPositiveButton("TENTAR NOVAMENTE",(d,w)->loadNordLibraryFile(layer,file,category,resetControls)).setNegativeButton("FECHAR",null).show();return;}
                prepareLayerMotorReplacement(layer);deactivatePadLayer(layer);
                String name=file.getName().replaceFirst("(?i)\\.npno$","");
                screen.setLayerName(layer,name);screen.setEngineName(layer,"NPNO");screen.setPresetName(layer,name);
                SharedPreferences.Editor save=getSharedPreferences("layers",MODE_PRIVATE).edit()
                        .putInt("engine_"+layer,7).putString("npno_"+layer,file.getAbsolutePath())
                        .putString("nord_category_"+layer,category).putString("nord_browser_category_"+layer,category).putString("name_"+layer,name);
                screen.setLayerEnvelope(layer,resetControls?.005f:screen.layerAttack[layer],"Piano Acústico".equals(category)?0.65f:.0f);
                if(resetControls){
                    screen.setLayerRouting(layer,-1,0,0,true);
                    screen.setLearnedVolume(layer,.8f);screen.setLayerPan(layer,0f);
                    screen.setLayerTone(layer,100f,0f,0f,0f);
                    screen.setLayerEq(layer,0f,0f,0f,220f,1200f,4200f,.707f,1f,.707f,20f,20000f);
                    save.putInt("nord_eq_mode_"+layer,0);
                }
                save.apply();screen.applyLoadedEditorState(layer);
                audioEngine.setNordEqMode(layer,getSharedPreferences("layers",MODE_PRIVATE).getInt("nord_eq_mode_"+layer,0));
                screen.setAudioStatus("NPNO: "+name+" carregado ("+audioEngine.nordLoadInfo()+")");screen.invalidate();
                if(libraryReplacePanel!=null){finishLibraryReplace();openLayerEditor(layer);}
            });
        });}catch(java.util.concurrent.RejectedExecutionException ex){pendingLibraryPath[layer]=null;screen.setPresetName(layer,previousLibraryPreset[layer]);screen.setAudioStatus("NPNO: importação indisponível");}
    }
    // ---- Nord Sample (.nsmp / .nsmp3 / .nsmp4) ----
    private static final String[] NSMP_EXTENSIONS={".nsmp4",".nsmp3",".nsmp"};
    private static boolean isNsmpName(String name){
        String lower=name.toLowerCase(java.util.Locale.ROOT);
        for(String extension:NSMP_EXTENSIONS)if(lower.endsWith(extension))return true;
        return false;
    }
    private static String stripNsmpExtension(String name){
        String lower=name.toLowerCase(java.util.Locale.ROOT);
        for(String extension:NSMP_EXTENSIONS)if(lower.endsWith(extension))return name.substring(0,name.length()-extension.length());
        return name;
    }
    private File nsmpDirectory(){return new File(getFilesDir(),"nsmp");}
    private String cacheNsmp(Uri uri){
        if(uri==null)return null;File dir=nsmpDirectory();if(!dir.exists()&&!dir.mkdirs())return null;
        String raw=new File(soundFontDisplayName(uri)).getName();
        String lower=raw.toLowerCase(java.util.Locale.ROOT);
        String extension=".nsmp4";
        for(String candidate:NSMP_EXTENSIONS)if(lower.endsWith(candidate)){extension=candidate;break;}
        String base=stripNsmpExtension(raw).replaceAll("[^\\p{L}\\p{N} _.-]","_").trim();
        if(base.isEmpty())base="Nord Sample";
        if(base.length()>80)base=base.substring(0,80);
        File target=new File(dir,base+extension);int suffix=2;
        while(target.exists())target=new File(dir,base+" ("+(suffix++)+")"+extension);
        try(InputStream in=getContentResolver().openInputStream(uri);FileOutputStream out=new FileOutputStream(target)){
            if(in==null)return null;byte[] block=new byte[65536];int n;
            while((n=in.read(block))>=0)out.write(block,0,n);
            return target.getAbsolutePath();
        }catch(Exception ex){target.delete();return null;}
    }
    private void openNsmpPicker(int layer){
        pendingLayer=layer;
        Intent intent=new Intent(Intent.ACTION_OPEN_DOCUMENT).addCategory(Intent.CATEGORY_OPENABLE).setType("*/*");
        startActivityForResult(intent,703);
    }
    private void loadNsmpLibraryFile(int layer,File file,boolean resetControls){
        if(audioEngine==null||file==null||!file.isFile())return;
        if(!isNsmpName(file.getName())){screen.setAudioStatus("NSMP: escolha um arquivo .nsmp, .nsmp3 ou .nsmp4");return;}
        if(pendingLibraryPath[layer]==null)previousLibraryPreset[layer]=screen.presetNames[layer];
        final int request=audioEngine.beginLayerLoad(layer);pendingLibraryPath[layer]=file.getAbsolutePath();
        screen.setPresetName(layer,"Carregando…");
        screen.setAudioStatus("NSMP: decodificando "+file.getName()+"…");
        try{fontImporter.execute(()->{
            if(closing||!audioEngine.layerLoadCurrent(layer,request))return;
            final String error;
            synchronized(importLifecycleLock){
                error=closing?"Importação cancelada":audioEngine.loadNsmp(layer,file.getAbsolutePath(),nordDecodedBudget(),request);
            }
            runOnUiThread(()->{
                if(closing||isFinishing()||isDestroyed()||!audioEngine.layerLoadCurrent(layer,request))return;
                pendingLibraryPath[layer]=null;
                if(error!=null){screen.setPresetName(layer,previousLibraryPreset[layer]);libraryReplacePanel=null;screen.setAudioStatus("NSMP: "+error);new EditorUi.Alert(this).setTitle("FALHA AO IMPORTAR NSMP").setMessage(error).setPositiveButton("TENTAR NOVAMENTE",(d,w)->loadNsmpLibraryFile(layer,file,resetControls)).setNegativeButton("FECHAR",null).show();return;}
                prepareLayerMotorReplacement(layer);deactivatePadLayer(layer);
                String name=stripNsmpExtension(file.getName());
                screen.setLayerName(layer,name);screen.setEngineName(layer,"NSMP");screen.setPresetName(layer,name);
                SharedPreferences.Editor save=getSharedPreferences("layers",MODE_PRIVATE).edit()
                        .putInt("engine_"+layer,8).putString("nsmp_"+layer,file.getAbsolutePath()).putString("name_"+layer,name).putString("nord_category_"+layer,nsmpCategory(file));
                screen.setLayerEnvelope(layer,resetControls?.005f:screen.layerAttack[layer],zeroCategoryRelease(nsmpCategory(file))?0f:(resetControls?0.30f:screen.layerRelease[layer]));
                if(resetControls){
                    screen.setLayerRouting(layer,-1,0,0,true);
                    screen.setLearnedVolume(layer,.8f);screen.setLayerPan(layer,0f);
                    screen.setLayerTone(layer,100f,0f,0f,0f);
                    screen.setLayerEq(layer,0f,0f,0f,220f,1200f,4200f,.707f,1f,.707f,20f,20000f);
                }
                save.apply();screen.applyLoadedEditorState(layer);
                applyLayerPolyphony(layer);
                screen.setAudioStatus("NSMP: "+name+" carregado ("+audioEngine.nsmpLoadInfo()+")");screen.invalidate();
                if(libraryReplacePanel!=null){finishLibraryReplace();openLayerEditor(layer);}
            });
        });}catch(java.util.concurrent.RejectedExecutionException ex){pendingLibraryPath[layer]=null;screen.setPresetName(layer,previousLibraryPreset[layer]);screen.setAudioStatus("NSMP: importação indisponível");}
    }
    private void openNsmpEditor(int layer){
        SharedPreferences p=getSharedPreferences("layers",MODE_PRIVATE);
        EditorUi.Panel panel=new EditorUi.Panel(this,"LAYER "+(layer+1)+" · NSMP","Biblioteca Nord Sample e controles da layer.");
        String category=p.getString("nsmp_browser_category_"+layer,p.getString("nord_category_"+layer,NORD_CATEGORIES[4]));
        EditorUi.selector(panel.body,"CATEGORIA",NORD_CATEGORIES,Math.max(0,java.util.Arrays.asList(NORD_CATEGORIES).indexOf(category)),which->{
            p.edit().putString("nsmp_browser_category_"+layer,NORD_CATEGORIES[which]).apply();panel.dialog.dismiss();openNsmpEditor(layer);
        });
        String loaded=p.getString("nsmp_"+layer,"");
        if(!loaded.isEmpty())EditorUi.addButton(EditorUi.gridRow(panel.body),"CATEGORIZAR TIMBRE ATUAL",()->chooseImportCategory("NSMP",category,chosen->{
            getSharedPreferences("nsmp_categories",MODE_PRIVATE).edit().putString(new File(loaded).getName(),chosen).apply();p.edit().putString("nord_category_"+layer,chosen).apply();panel.dialog.dismiss();openNsmpEditor(layer);
        }));
        File[] files=nsmpDirectory().listFiles((dir,name)->isNsmpName(name)&&category.equals(nsmpCategory(new File(dir,name))));
        if(files==null)files=new File[0];java.util.Arrays.sort(files,(a,b)->a.getName().compareToIgnoreCase(b.getName()));
        String[] names=new String[files.length];int selected=0;String current=p.getString("nsmp_"+layer,"");
        for(int i=0;i<files.length;++i){names[i]=stripNsmpExtension(files[i].getName());if(files[i].getAbsolutePath().equals(current))selected=i;}
        if(files.length>0){final File[] library=files;final int off=promptOffset(library,current,"NSMP".equals(screen.engineName(layer)));EditorUi.selector(panel.body,"BIBLIOTECA NSMP",withPrompt(names,off),off==0?selected:0,which->{if(which<off)return;libraryReplacePanel=panel;loadNsmpLibraryFile(layer,library[which-off],!"NSMP".equals(screen.engineName(layer)));});}
        else panel.body.addView(EditorUi.label(this,"Nenhum NSMP importado ainda.",11));
        LinearLayout actions=EditorUi.gridRow(panel.body);
        EditorUi.addButton(actions,"IMPORTAR NSMP",()->{panel.dialog.dismiss();openNsmpPicker(layer);});
        if("NSMP".equals(screen.engineName(layer)))EditorUi.addButton(actions,"CONTROLES",()->{panel.dialog.dismiss();showPresetEditor(layer,"LAYER "+(layer+1)+" · NSMP","Ajuste a layer Nord Sample.",new String[]{screen.layerNames[layer]},0,i->{},"BIBLIOTECA NSMP",()->openNsmpEditor(layer));});
        EditorUi.addButton(panel.footer,"FECHAR",panel.dialog::dismiss);panel.show();
    }

    /** A spinner only reports a change, so a list with nothing loaded needs an extra first entry:
     *  otherwise the first file looks selected and touching it never loads it. */
    /** 0 when the loaded timbre is in the list, so the selector shows it; 1 adds the "ESCOLHER…" entry. */
    private static int promptOffset(File[] library,String current,boolean engineActive){
        if(engineActive)for(File file:library)if(file.getAbsolutePath().equals(current))return 0;
        return 1;
    }
    private static String[] withPrompt(String[] names,int off){
        if(off==0)return names;
        String[] out=new String[names.length+1];out[0]="ESCOLHER…";System.arraycopy(names,0,out,1,names.length);return out;
    }
    private void openNordEditor(int layer){
        SharedPreferences p=getSharedPreferences("layers",MODE_PRIVATE);
        String category=p.getString("nord_browser_category_"+layer,p.getString("nord_category_"+layer,NORD_CATEGORIES[0]));
        int selectedCategory=Math.max(0,java.util.Arrays.asList(NORD_CATEGORIES).indexOf(category));
        EditorUi.Panel panel=new EditorUi.Panel(this,"LAYER "+(layer+1)+" · NPNO","Biblioteca Nord e controles da layer.");
        EditorUi.selector(panel.body,"CATEGORIA",NORD_CATEGORIES,selectedCategory,which->{
            p.edit().putString("nord_browser_category_"+layer,NORD_CATEGORIES[which]).apply();panel.dialog.dismiss();openNordEditor(layer);
        });
        File[] files=nordDirectory(category).listFiles((dir,name)->name.toLowerCase(java.util.Locale.ROOT).endsWith(".npno"));
        if(files==null)files=new File[0];java.util.Arrays.sort(files,(a,b)->a.getName().compareToIgnoreCase(b.getName()));
        String[] names=new String[files.length];int selected=0;String current=p.getString("npno_"+layer,"");
        for(int i=0;i<files.length;++i){names[i]=files[i].getName().replaceFirst("(?i)\\.npno$","");if(files[i].getAbsolutePath().equals(current))selected=i;}
        if(files.length>0){final File[] library=files;final int off=promptOffset(library,current,"NPNO".equals(screen.engineName(layer)));EditorUi.selector(panel.body,"BIBLIOTECA NPNO",withPrompt(names,off),off==0?selected:0,which->{if(which<off)return;libraryReplacePanel=panel;loadNordLibraryFile(layer,library[which-off],category,!"NPNO".equals(screen.engineName(layer)));});}
        else panel.body.addView(EditorUi.label(this,"Nenhum NPNO nesta categoria.",11));
        LinearLayout actions=EditorUi.gridRow(panel.body);
        EditorUi.addButton(actions,"IMPORTAR NPNO",()->{panel.dialog.dismiss();openNordPicker(layer,category);});
        if(panel.docked&&"NPNO".equals(screen.engineName(layer)))buildDockedLayerBox(layer,panel.body);
        else if("NPNO".equals(screen.engineName(layer)))EditorUi.addButton(actions,"CONTROLES",()->{panel.dialog.dismiss();showPresetEditor(layer,"LAYER "+(layer+1)+" · NPNO","Ajuste a layer Nord.",new String[]{screen.layerNames[layer]},0,i->{},"BIBLIOTECA NPNO",()->openNordEditor(layer));});
        EditorUi.addButton(panel.footer,"FECHAR",panel.dialog::dismiss);panel.show();
    }

    private void activateBundledDx7(int layer, int resourceId, String displayName) {
        File target = new File(getFilesDir(), "dx7_" + layer + "_" + resourceId + ".syx");
        try (InputStream in = getResources().openRawResource(resourceId);
             FileOutputStream out = new FileOutputStream(target)) {
            byte[] buffer = new byte[4096]; int n;
            while ((n = in.read(buffer)) > 0) out.write(buffer, 0, n);
        } catch (Exception e) {
            screen.setAudioStatus("ÁUDIO: falha ao abrir banco DX7 interno"); return;
        }
        if (audioEngine == null || !audioEngine.loadDx7(layer, target.getAbsolutePath())) {
            screen.setAudioStatus("ÁUDIO: falha ao preparar DX7 (formato ou memória)"); return;
        }
        deactivatePadLayer(layer);
        screen.setLayerName(layer, displayName); screen.setEngineName(layer, "DX7");
        screen.setPresetName(layer, audioEngine.dx7PatchName(layer, 0));
        getSharedPreferences("layers", MODE_PRIVATE).edit().putInt("engine_" + layer, 2)
                .putString("dx7_" + layer, target.getAbsolutePath()).putString("name_" + layer, displayName)
                .putInt("dx7_patch_" + layer, 0).apply();
        screen.setAudioStatus("ÁUDIO: " + displayName + " carregado");
    }

    private void chooseLayerSource(int layer) {
        closeDockedInspector();
        if(audioEngine!=null)audioEngine.beginLayerLoad(layer);if(pendingLibraryPath[layer]!=null)screen.setPresetName(layer,previousLibraryPreset[layer]);pendingLibraryPath[layer]=null;
        EditorUi.Panel panel=new EditorUi.Panel(this,"ADICIONAR MOTOR · LAYER "+(layer+1),"Escolha o motor sonoro desta camada.");
        String[] names={"SOUNDFONT 2 (.sf2)","NORD PIANO (.npno)","DX7 SYSEX (.syx)","CLASSIC KEYS ANALOG","HAMMOND / LESLIE","DRUM PADS","NORD SAMPLE (.nsmp)","CLASSIC RHODES"};
        for(int i=0;i<names.length;i+=2){LinearLayout row=EditorUi.gridRow(panel.body);for(int j=i;j<Math.min(i+2,names.length);j++){final int which=j;Button b=EditorUi.button(this,names[which],()->{
            panel.dialog.dismiss();if(which==0)openSf2Picker(layer);else if(which==1)openNordEditor(layer);else if(which==2)openDx7Picker(layer);
            else if(which==3){activateAnalog(layer);openAnalogEditor(layer);}
            else if(which==4){activateHammond(layer);openHammondEditor(layer);}
            else if(which==7)activateElectricPiano(layer);
            else if(which==6)openNsmpEditor(layer);
            else openPadEditor(layer,false); // continuous pads live in the PADS page
            });row.addView(b,new LinearLayout.LayoutParams(0,EditorUi.dp(this,44),1));}}
        EditorUi.addButton(panel.footer,"CANCELAR",panel.dialog::dismiss);panel.show();
    }

    volatile int lastIncomingVelocity=0;
    private LayerVelocity layerVelocity;
    LayerVelocity velocity(){if(layerVelocity==null)layerVelocity=new LayerVelocity(getSharedPreferences("velocity",MODE_PRIVATE));return layerVelocity;}
    private EditorUi.Panel dockedInspector;
    private int dockedLayer=-1;
    /** Closes the docked inspector (if any) and gives the whole width back to the mixer. */
    private void closeDockedInspector(){
        EditorUi.Panel old=dockedInspector;dockedInspector=null;
        if(old!=null){old.onClose=null;try{old.dialog.dismiss();}catch(RuntimeException ignored){}}
        EditorUi.knobDp=EditorUi.KNOB_BASE_DP;EditorUi.compact=false;setMixerRightInset(0);
        screen.setOnlyLayer(-1);
    }
    /** The header stays full width, like the desktop; only the area below it is shared with the inspector. */
    /** The docked inspector keeps only the selected layer strip on the left, like the desktop. */
    private void updateDockReserve(){
        EditorUi.Panel.dockReserveDp=dockedLayer>=0&&dockedLayer<6&&screen.isPadLayer(dockedLayer)?18+300+10:18+142+10;
    }
    /** Desktop RESET: unload the layer and restore its mixer controls to their defaults. */
    private void resetDockedLayer(int layer){
        if(layer<0||layer>=6)return;
        closeDockedInspector();
        deleteLayerCompletely(layer);
        screen.setAudioStatus("Layer "+(layer+1)+" restaurada");
    }
    private void setMixerRightInset(int px){
        screen.setDockInset(px);
        EditorUi.Panel.dockTop=Math.round(screen.getHeight()*.15f);
        EditorUi.Panel.dockHeight=Math.round(screen.getHeight()*(screen.padsOn()?.775f:.925f))-EditorUi.Panel.dockTop;
    }
    private void openLayerEditor(int layer) {
        if (screen.muted[layer]) { screen.setAudioStatus("DESMUTE A LAYER "+(layer+1)+" PARA EDITAR O MOTOR"); return; }
        closeDockedInspector();
        dockedLayer=layer;
        updateDockReserve();
        setMixerRightInset(EditorUi.Panel.dockWidth(this));
        screen.setOnlyLayer(layer);
        EditorUi.Panel.dockNext=true;
        try{openLayerEditorNow(layer);}finally{
            EditorUi.Panel.dockNext=false;
            if(dockedInspector==null){setMixerRightInset(0);screen.setOnlyLayer(-1);}
        }
    }
    private void openLayerEditorNow(int layer) {
        String engine=screen.engineName(layer);
        if(engine.equals("DX7"))openDx7Editor(layer);
        else if(engine.equals("NPNO")){
            SharedPreferences np=getSharedPreferences("layers",MODE_PRIVATE);
            final String ncat=np.getString("nord_browser_category_"+layer,np.getString("nord_category_"+layer,NORD_CATEGORIES[0]));
            showPresetEditor(layer,"LAYER "+(layer+1)+" · NPNO","Ajuste a layer Nord.",new String[]{screen.layerNames[layer]==null?"":screen.layerNames[layer]},0,i->{},"BIBLIOTECA NPNO",()->openNordEditor(layer));
        }
        else if(engine.equals("NSMP"))showPresetEditor(layer,"LAYER "+(layer+1)+" · NSMP","Ajuste a layer Nord Sample.",new String[]{screen.layerNames[layer]==null?"":screen.layerNames[layer]},0,i->{},"BIBLIOTECA NSMP",()->openNsmpEditor(layer));
        else if(engine.equals("ANALOG"))openAnalogEditor(layer);
        else if(engine.equals("RHODES"))openElectricPianoEditor(layer);
        else if(engine.equals("HAMMOND"))openHammondEditor(layer);
        else if(engine.contains("PADS"))openPadEditor(layer,engine.startsWith("CONT"));
        else openSoundFontEditor(layer);
    }

    /** Asks which library category an imported sample belongs to before it is copied. */
    private void chooseImportCategory(String what,String current,java.util.function.Consumer<String> done){
        new EditorUi.Alert(this).setTitle("CATEGORIA DO "+what).setItems(NORD_CATEGORIES,(d,which)->done.accept(NORD_CATEGORIES[which])).show();
    }
    /** Empties a layer (it leaves the mixer) and restores its mixer controls to their defaults. */
    private void deleteLayerCompletely(int layer){
        if(layer<0||layer>=6)return;
        clearLayer(layer);
        setLayerSilenced(layer,false);
        screen.setLearnedVolume(layer,.8f);screen.setLayerPan(layer,0f);
        screen.setLayerTone(layer,100f,0f,0f,0f);screen.setLayerPreGain(layer,0f);
        screen.setLayerEq(layer,0f,0f,0f,220f,1200f,4200f,.707f,1f,.707f,20f,20000f);
        screen.applyLayerGains();screen.invalidate();
    }
    private void confirmDeleteLayer(final int layer){
        new EditorUi.Alert(this).setTitle("EXCLUIR LAYER "+(layer+1))
                .setMessage("A layer sai do mixer e volta aos valores padrão. Os arquivos importados continuam na biblioteca.")
                .setPositiveButton("EXCLUIR",(d,w)->{closeDockedInspector();deleteLayerCompletely(layer);screen.setAudioStatus("Layer "+(layer+1)+" excluída");})
                .setNegativeButton("CANCELAR",null).show();
    }
    /** Starts from zero: every layer is emptied; the library, master level and saved performances stay. */
    private void confirmResetMixer(){
        new EditorUi.Alert(this).setTitle("ZERAR MIXER")
                .setMessage("Remove todas as layers e devolve volume, EQ e efeitos ao padrão. A biblioteca e as performances salvas não são apagadas.")
                .setPositiveButton("ZERAR",(d,w)->{
                    closeDockedInspector();
                    if(audioEngine!=null)audioEngine.allNotesOff();
                    for(int i=0;i<6;i++)deleteLayerCompletely(i);
                    screen.setAudioStatus("Mixer zerado");
                }).setNegativeButton("CANCELAR",null).show();
    }

    private void showLayerActions(final int layer) {
        closeDockedInspector();
        final String engine = screen.engineName(layer);
        EditorUi.Panel panel=new EditorUi.Panel(this,"LAYER "+(layer+1)+" · "+engine,"Escolha o que deseja ajustar.");
        String[] actions={"EDITAR MOTOR ATUAL","TROCAR MOTOR","EXCLUIR LAYER"};for(int i=0;i<actions.length;i+=2){LinearLayout row=EditorUi.gridRow(panel.body);for(int j=i;j<Math.min(i+2,actions.length);j++){final int action=j;Button b=EditorUi.button(this,actions[action],()->{panel.dialog.dismiss();if(action==1){panicAndChooseLayerSource(layer);return;}if(action==2){confirmDeleteLayer(layer);return;}openLayerEditor(layer);});row.addView(b,new LinearLayout.LayoutParams(0,EditorUi.dp(this,44),1));}}
        LinearLayout mix=EditorUi.knobRow(panel.body);
        EditorUi.knob(mix,"VOLUME",screen.layerVolumes[layer]*100f,0,100," %",v->screen.setLearnedVolume(layer,v/100f));
        EditorUi.addButton(EditorUi.gridRow(panel.body),screen.silenced[layer]?"DESMUTAR":"MUTE",()->{setLayerSilenced(layer,!screen.silenced[layer]);panel.dialog.dismiss();});
        LinearLayout move=EditorUi.gridRow(panel.body);
        Button left=EditorUi.button(this,"← MOVER LAYER",()->{screen.moveLayer(layer,-1);panel.dialog.dismiss();});
        Button right=EditorUi.button(this,"MOVER LAYER →",()->{screen.moveLayer(layer,1);panel.dialog.dismiss();});
        left.setEnabled(screen.canMoveLayer(layer,-1));right.setEnabled(screen.canMoveLayer(layer,1));
        move.addView(left,new LinearLayout.LayoutParams(0,EditorUi.dp(this,44),1));
        move.addView(right,new LinearLayout.LayoutParams(0,EditorUi.dp(this,44),1));
        EditorUi.addButton(panel.footer,"FECHAR",panel.dialog::dismiss);panel.show();
    }

    private void panicAndChooseLayerSource(int layer) {
        if (audioEngine != null) audioEngine.allNotesOff();
        closeDockedInspector();
        chooseLayerSource(layer);
    }

    /** Mute is a resource state: unload the motor, then restore it off the UI/audio threads. */
    /** MUTE (M button, MIDI Learn, editors): silence only; the motor keeps running and nothing is unloaded. */
    private void setLayerSilenced(int layer,boolean silenced){
        if(layer<0||layer>=6||screen==null)return;
        if(android.os.Looper.myLooper()!=android.os.Looper.getMainLooper()){mainHandler.post(()->setLayerSilenced(layer,silenced));return;}
        screen.silenced[layer]=silenced;
        getSharedPreferences("layers",MODE_PRIVATE).edit().putBoolean("silenced_"+layer,silenced).apply();
        screen.applyLayerGains();screen.invalidate();
    }
    /** ON/OFF: OFF stops the motor and frees its voices so the layer costs no CPU. */
    private void setLayerMuted(int layer,boolean muted) {
        if(layer<0||layer>=6||screen==null)return;
        if(android.os.Looper.myLooper()!=android.os.Looper.getMainLooper()){
            mainHandler.post(()->setLayerMuted(layer,muted));return;
        }
        if(screen.muted[layer]==muted)return;
        screen.muted[layer]=muted;
        getSharedPreferences("layers",MODE_PRIVATE).edit().putBoolean("muted_"+layer,muted).apply();
        final int generation=muteGenerations.incrementAndGet(layer);
        if(muted){
            if(audioEngine!=null){audioEngine.setLayerGain(layer,0f);audioEngine.clearLayer(layer);}
            if(isPadEngine(layer)&&padEngine!=null)padEngine.setEnabled(false,screen.engineName(layer).startsWith("CONT"));
            screen.applyLayerGains();
            screen.setAudioStatus("LAYER "+(layer+1)+" desligada · motor parado e vozes liberadas");
            screen.invalidate();
            return;
        }

        final int savedEngine=getSharedPreferences("layers",MODE_PRIVATE).getInt("engine_"+layer,0);
        if(savedEngine==5||savedEngine==6||screen.engineName(layer).contains("PADS")){
            if(padEngine!=null)padEngine.setEnabled(true,savedEngine==6);
            screen.applyLayerGains();
            screen.setAudioStatus("LAYER "+(layer+1)+" reativada");
            screen.invalidate();
            return;
        }
        if(savedEngine==0||"VAZIA".equals(screen.engineName(layer))){
            screen.applyLayerGains();screen.invalidate();return;
        }

        screen.applyLayerGains();
        screen.setAudioStatus("REATIVANDO LAYER "+(layer+1)+"…");
        try{
            fontImporter.execute(()->{
                String presetName=null;
                boolean loaded=false,stale=false;
                synchronized(importLifecycleLock){
                    if(closing||muteGenerations.get(layer)!=generation)return;
                    presetName=restoreLayerMotor(layer,savedEngine);
                    loaded=presetName!=null;
                    if(loaded&&(closing||muteGenerations.get(layer)!=generation)){
                        if(audioEngine!=null)audioEngine.clearLayer(layer);
                        stale=true;
                    }
                }
                if(stale||closing)return;
                final boolean success=loaded;
                final String restoredName=presetName;
                mainHandler.post(()->{
                    if(closing||isFinishing()||isDestroyed()||muteGenerations.get(layer)!=generation)return;
                    if(!success){
                        screen.muted[layer]=true;
                        muteGenerations.incrementAndGet(layer);
                        getSharedPreferences("layers",MODE_PRIVATE).edit().putBoolean("muted_"+layer,true).apply();
                        if(audioEngine!=null)audioEngine.clearLayer(layer);
                        screen.applyLayerGains();
                        screen.setAudioStatus("FALHA AO REATIVAR LAYER "+(layer+1)+" · continua mutada");
                    }else{
                        screen.applyLoadedEditorState(layer);
                        screen.setPresetName(layer,restoredName);
                        screen.setAudioStatus("LAYER "+(layer+1)+" reativada");
                    }
                    screen.invalidate();
                });
            });
        }catch(java.util.concurrent.RejectedExecutionException ignored){
            screen.muted[layer]=true;
            getSharedPreferences("layers",MODE_PRIVATE).edit().putBoolean("muted_"+layer,true).apply();
            if(audioEngine!=null)audioEngine.clearLayer(layer);
            screen.applyLayerGains();
            screen.setAudioStatus("NÃO FOI POSSÍVEL REATIVAR A LAYER");
        }
    }

    private String restoreLayerMotor(int layer,int engine){return restoreLayerMotor(layer,engine,audioEngine.beginLayerLoad(layer));}
    private String restoreLayerMotor(int layer,int engine,int request){
        if(closing||!audioEngine.layerLoadCurrent(layer,request))return null;
        String result=restoreLayerMotorRaw(layer,engine,request);
        if(result!=null&&audioEngine!=null){applyLayerPolyphony(layer);if(engine==7)applyNordOptions(layer);}
        return result;
    }
    private void applyLayerPolyphony(int layer){if(audioEngine!=null)audioEngine.setLayerPolyphony(layer,getSharedPreferences("layers",MODE_PRIVATE).getInt("poly_"+layer,128));}
    private void applyNordOptions(int layer){
        if(audioEngine==null)return;SharedPreferences p=getSharedPreferences("layers",MODE_PRIVATE);
        audioEngine.setNordEqMode(layer,p.getInt("nord_eq_mode_"+layer,0));
        audioEngine.setNordOptions(layer,p.getInt("nord_dyn_"+layer,0),p.getBoolean("nord_soft_"+layer,false),false,p.getFloat("nord_decay_"+layer,15f));
        audioEngine.setNordExtras(layer,p.getBoolean("nord_long_rel_"+layer,false),p.getBoolean("nord_string_res_"+layer,false));
    }
    private String restoreLayerMotorRaw(int layer,int engine,int request){
        if(audioEngine==null)return null;
        SharedPreferences prefs=getSharedPreferences("layers",MODE_PRIVATE);
        if(engine==1){
            String stored=prefs.getString("sf2_"+layer,null);
            String path=restoreSoundFont(stored,layer);
            if(path==null||!audioEngine.loadLayer(layer,path))return null;
            int count=audioEngine.presetCount(layer),selected=prefs.getInt("preset_"+layer,0);
            if(count<=0)return null;
            if(selected<0||selected>=count)selected=0;
            if(!audioEngine.setPreset(layer,selected))audioEngine.setPreset(layer,0);
            sf2Uris[layer]=path;
            prefs.edit().putString("sf2_"+layer,path).apply();
            String name=prefs.getString("name_"+layer,"SF2 carregado");
            soundFontLayers[layer].load(Uri.fromFile(new File(path)),name);
            soundFontLayers[layer].setPreset(selected);
            String preset=audioEngine.presetName(layer,selected);
            return preset==null||preset.isEmpty()?"Preset "+(selected+1):preset;
        }
        if(engine==2){
            String path=prefs.getString("dx7_"+layer,null);
            if(path==null||!audioEngine.loadDx7(layer,path))return null;
            int count=audioEngine.dx7PatchCount(layer),selected=prefs.getInt("dx7_patch_"+layer,0);
            if(count<=0)return null;
            if(selected<0||selected>=count)selected=0;
            if(!audioEngine.setDx7Patch(layer,selected))audioEngine.setDx7Patch(layer,0);
            String name=audioEngine.dx7PatchName(layer,selected);
            return name==null||name.isEmpty()?"DX7 · Timbre "+(selected+1):name;
        }
        if(engine==7){
            String path=prefs.getString("npno_"+layer,null);
            String category=prefs.getString("nord_category_"+layer,NORD_CATEGORIES[0]);
            if(path==null)return null;
            String error=audioEngine.loadNord(layer,path,nordDecodedBudget(),nordFinite(category),request);
            if(error!=null)return null;
            audioEngine.setNordEqMode(layer,prefs.getInt("nord_eq_mode_"+layer,0));
            return prefs.getString("name_"+layer,new File(path).getName());
        }
        if(engine==8){
            String path=prefs.getString("nsmp_"+layer,null);
            if(path==null)return null;
            String error=audioEngine.loadNsmp(layer,path,nordDecodedBudget(),request);
            if(error!=null)return null;
            return prefs.getString("name_"+layer,new File(path).getName());
        }
        if(engine==9){
            if(!audioEngine.activateElectricPiano(layer,request))return null;audioEngine.setElectricPianoControls(layer,electricPianoControls(layer));
            return EP_NAMES[Math.max(0,Math.min(6,prefs.getInt("ep_preset_"+layer,0)))];
        }
        if(engine==3){
            int preset=prefs.getInt("analog_preset_"+layer,0);
            audioEngine.activateAnalog(layer);
            if(!audioEngine.setAnalogPreset(layer,preset))audioEngine.setAnalogPreset(layer,0);
            return audioEngine.analogPresetName(preset);
        }
        if(engine==4){
            int preset=prefs.getInt("hammond_preset_"+layer,0);
            audioEngine.activateHammond(layer);
            if(!audioEngine.setHammondPreset(layer,preset))audioEngine.setHammondPreset(layer,0);
            return audioEngine.hammondPresetName(preset);
        }
        return null;
    }

    /** A newly chosen motor replaces the muted one; do not reload the old motor first. */
    private void prepareLayerMotorReplacement(int layer){
        if(layer<0||layer>=6)return;
        audioEngine.beginLayerLoad(layer);pendingLibraryPath[layer]=null;
        screen.setLayerModulationEnabled(layer,false);
        if(screen.muted[layer]){
            screen.muted[layer]=false;
            muteGenerations.incrementAndGet(layer);
            getSharedPreferences("layers",MODE_PRIVATE).edit().putBoolean("muted_"+layer,false).apply();
            screen.applyLayerGains();
            screen.invalidate();
        }
    }

    private void deactivatePadLayer(int layer) {
        if(!isPadEngine(layer))return;
        boolean continuous=screen.engineName(layer).startsWith("CONT");
        if(padEngine!=null){padEngine.setEnabled(false,continuous);padEngine.stopImmediately(continuous);}
        if(padLayerIndex==layer){padLayerActive=false;continuousPadActive=false;padLayerIndex=-1;}
    }

    private void clearLayer(int layer) {
        if(layer<0||layer>=6)return;
        muteGenerations.incrementAndGet(layer);
        deactivatePadLayer(layer);
        screen.setLayerModulationEnabled(layer,false);
        if (audioEngine != null) { audioEngine.allNotesOff(); audioEngine.clearLayer(layer); }
        screen.muted[layer]=false;
        getSharedPreferences("layers", MODE_PRIVATE).edit()
                .remove("engine_"+layer).remove("sf2_"+layer).remove("dx7_"+layer).remove("npno_"+layer).remove("nsmp_"+layer)
                .remove("nord_category_"+layer).remove("nord_browser_category_"+layer).remove("nord_eq_mode_"+layer)
                .remove("name_"+layer).remove("preset_"+layer).remove("dx7_patch_"+layer)
                .remove("analog_preset_"+layer).remove("hammond_preset_"+layer)
                .putBoolean("muted_"+layer,false).apply();
        screen.setLayerName(layer,"Sem SoundFont"); screen.setEngineName(layer,"VAZIA"); screen.setPresetName(layer,"");
        screen.applyLayerGains();
    }

    private final InstrumentCanvas[] instrumentViews=new InstrumentCanvas[6],instrumentStrips=new InstrumentCanvas[6];
    private final float[][] visibleEpValues=new float[6][];
    private void refreshInstrument(int layer){if(layer<0||layer>=6)return;if(instrumentViews[layer]!=null)instrumentViews[layer].postInvalidate();if(instrumentStrips[layer]!=null)instrumentStrips[layer].postInvalidate();}
    private static final String[] EP_NAMES={"Clássico","Suitcase","Brilhante","Suave","Bark","Vari-Pan","Estúdio"};
    private static final float[][] EP_PRESETS={{.75f,0,.65f,0,.2173913f,0},{.78f,0,.55f,.08f,.26f,.25f},{.70f,0,.94f,.05f,.2173913f,0},{.82f,0,.30f,0,.13f,0},{.68f,0,.73f,.55f,.2173913f,0},{.75f,0,.63f,.10f,.3043478f,.8f},{.72f,0,.77f,.03f,.2173913f,0}};

    private static final int EP_COUNT=55;
    private static final String[] EP_PANEL_NAMES={"Volume","Envelope","Drive","Preamp Ligado","EQ Low","EQ Mid Gain","EQ Mid Freq","EQ High","Vari-Pan Ligado","Vari-Pan Sync","Vari-Pan Rate","Vari-Pan Depth","Vari-Pan Onda","Vari-Pan Suavizar","Comp Ligado","Comp Makeup","Comp Amount","Comp Threshold","Chorus Ligado","Chorus Sync","Chorus Rate","Chorus Depth","Chorus Delay","Chorus Spread","Phaser Ligado","Phaser Sync","Phaser Rate","Phaser Depth","Phaser Resonance","Phaser Spread","Delay Ligado","Delay Sync","Delay Time","Delay Feedback","Delay Mix","Delay Ping-Pong","Tuning","Mech Noise","Timbre Shift","Hammer Hardness","Strike Point","Release","Velocity Curve","Velocity Depth","Pedal Noise","Level","Amp / Cab","Mic","Modelo"};
    private static final float[] EP_PANEL_MIN={0.f,0.f,0.f,0.f,-15.f,-15.f,100.f,-15.f,0.f,0.f,0.f,0.f,0.f,0.f,0.f,0.f,0.f,-36.f,0.f,0.f,0.05f,0.f,2.f,0.f,0.f,0.f,0.05f,0.f,0.f,0.f,0.f,0.f,30.f,0.f,0.f,0.f,-50.f,-50.f,-12.f,-100.f,-50.f,-80.f,-5.f,0.f,0.f,-20.f,0.f,0.f,0.f};
    private static final float[] EP_PANEL_MAX={1.f,1.f,1.f,1.f,15.f,15.f,2000.f,15.f,1.f,1.f,12.f,1.f,3.f,1.f,1.f,18.f,1.f,0.f,1.f,1.f,8.f,1.f,30.f,1.f,1.f,1.f,8.f,1.f,0.9f,1.f,1.f,1.f,1000.f,0.92f,1.f,1.f,50.f,20.f,12.f,100.f,50.f,400.f,5.f,1.f,1.f,20.f,2.f,1.f,5.f};
    private static final float[] EP_PANEL_DEFAULT={0.75f,0.f,0.f,0.f,0.f,0.f,500.f,0.f,0.f,0.f,0.f,0.65f,3.f,0.25f,0.f,4.f,0.5f,-18.f,0.f,0.f,0.8f,0.5f,9.f,0.7f,0.f,0.f,0.5f,0.7f,0.4f,0.5f,0.f,0.f,360.f,0.35f,0.25f,0.f,0.f,0.f,0.f,0.f,0.f,0.f,0.f,1.f,0.35f,0.f,0.f,0.f,4.f};
    private static final float[] EP_PANEL_STEP={0.f,0.f,0.f,1.f,0.f,0.f,0.f,0.f,1.f,1.f,0.f,0.f,1.f,0.f,1.f,0.f,0.f,0.f,1.f,1.f,0.f,0.f,0.f,0.f,1.f,1.f,0.f,0.f,0.f,0.f,1.f,1.f,0.f,0.f,0.f,1.f,0.f,0.f,0.f,0.f,0.f,0.f,0.f,0.f,0.f,0.f,1.f,1.f,1.f};
    private float[] electricPianoControls(int layer){
        SharedPreferences p=getSharedPreferences("layers",MODE_PRIVATE);int preset=Math.max(0,Math.min(6,p.getInt("ep_preset_"+layer,0)));
        float[] values=new float[EP_COUNT];System.arraycopy(EP_PRESETS[preset],0,values,0,6);for(int k=6;k<EP_COUNT;k++)values[k]=EP_PANEL_DEFAULT[k-6];for(int k=0;k<EP_COUNT;k++)values[k]=p.getFloat("ep_control_"+layer+"_"+k,values[k]);return values;
    }
    private void electricPianoPreset(int layer,int preset){
        preset=Math.floorMod(preset,7);SharedPreferences.Editor e=getSharedPreferences("layers",MODE_PRIVATE).edit().putInt("ep_preset_"+layer,preset);
        float[] values=new float[EP_COUNT];System.arraycopy(EP_PRESETS[preset],0,values,0,6);for(int k=6;k<EP_COUNT;k++)values[k]=EP_PANEL_DEFAULT[k-6];values[14]=1;if(values[5]>0){values[17]=values[5];values[5]=0;}
        for(int k=0;k<EP_COUNT;k++)e.putFloat("ep_control_"+layer+"_"+k,values[k]);e.apply();
        audioEngine.setElectricPianoControls(layer,values);screen.setPresetName(layer,EP_NAMES[preset]);if(visibleEpValues[layer]!=null)System.arraycopy(values,0,visibleEpValues[layer],0,EP_COUNT);refreshInstrument(layer);
    }
    private void activateElectricPiano(int layer){
        final int request=audioEngine.beginLayerLoad(layer);
        screen.setAudioStatus("Rhodes: preparando motor…");
        fontImporter.execute(()->{
            if(closing||!audioEngine.layerLoadCurrent(layer,request))return;final boolean loaded=audioEngine.activateElectricPiano(layer,request);
            runOnUiThread(()->{
                if(closing||!audioEngine.layerLoadCurrent(layer,request))return;if(!loaded){screen.setAudioStatus("Rhodes: memória insuficiente ou falha ao preparar o motor");return;}prepareLayerMotorReplacement(layer);deactivatePadLayer(layer);
                getSharedPreferences("layers",MODE_PRIVATE).edit().putInt("engine_"+layer,9).putString("name_"+layer,"Classic Rhodes").apply();
                screen.setLayerName(layer,"Classic Rhodes");screen.setEngineName(layer,"RHODES");screen.setLayerEnvelope(layer,0,0);screen.setLayerModulationEnabled(layer,true);
                electricPianoPreset(layer,0);screen.applyLoadedEditorState(layer);screen.applyLayerGains();openElectricPianoEditor(layer);
            });
        });
    }
    private void openElectricPianoEditor(int layer){
        int preset=Math.max(0,Math.min(6,getSharedPreferences("layers",MODE_PRIVATE).getInt("ep_preset_"+layer,0)));
        showPresetEditor(layer,"LAYER "+(layer+1)+" · CLASSIC RHODES","Motor próprio · Vari-Pan estéreo",EP_NAMES,preset,
                which->electricPianoPreset(layer,which),"TROCAR MOTOR",()->panicAndChooseLayerSource(layer));
    }
    private void buildElectricPianoControls(int layer,LinearLayout body){
        final float[] values=electricPianoControls(layer);visibleEpValues[layer]=values;
        InstrumentCanvas view=newRhodesCanvas(layer,values);instrumentViews[layer]=view;body.addView(view,new LinearLayout.LayoutParams(-1,-2));
    }
    private InstrumentCanvas newRhodesCanvas(int layer,float[] values){
        InstrumentCanvas.Value[] bindings=new InstrumentCanvas.Value[EP_COUNT];
        for(int k=0;k<EP_COUNT;k++){final int id=k;bindings[k]=new InstrumentCanvas.Value(){public float get(){return values[id];}public void set(float v){values[id]=v;saveRhodesControl(layer,id,v);}};}
        InstrumentCanvas.Rhodes view=new InstrumentCanvas.Rhodes(this,bindings,EP_PANEL_MIN,EP_PANEL_MAX,EP_PANEL_STEP,EP_NAMES,getSharedPreferences("layers",MODE_PRIVATE).getInt("ep_preset_"+layer,0),which->{electricPianoPreset(layer,which);float[] next=electricPianoControls(layer);System.arraycopy(next,0,values,0,EP_COUNT);});
        view.learn=canvasLearn(layer,"EP");return view;
    }
    private void addRhodesControl(int layer,LinearLayout row,int k,float[] values){
        String[] legacy={"VOLUME","RELEASE","TIMBRE","BARK","RATE","DEPTH"};
        String name=k<6?legacy[k]:EP_PANEL_NAMES[k-6];
        if(k<6){
            float shown=k==4?.5f+11.5f*values[k]:100f*values[k];
            EditorUi.knob(row,name,shown,k==4?.5f:0,k==4?12:100,k==4?" Hz":" %",v->{values[k]=k==4?(v-.5f)/11.5f:v/100f;saveRhodesControl(layer,k,values[k]);});return;
        }
        float low=EP_PANEL_MIN[k-6],high=EP_PANEL_MAX[k-6];
        if(k>=6&&EP_PANEL_STEP[k-6]>0){
            int n=k-6;String[] choices;
            if(high==1)choices=new String[]{"OFF","ON"};
            else if(n==12)choices=new String[]{"SINE","TRI","SQUARE","SOFT"};
            else if(n==46)choices=new String[]{"DI","SUITCASE","COMBO"};
            else if(n==47)choices=new String[]{"CONDENSER","DYNAMIC"};
            else choices=new String[]{"MODEL 1","MODEL 2","MODEL 3","MODEL 4","MODEL 5","MODEL 6"};
            EditorUi.selectorCell(row,name,choices,Math.max(0,Math.min(choices.length-1,Math.round(values[k]))),v->{values[k]=v;saveRhodesControl(layer,k,v);});
        }else EditorUi.knob(row,name,values[k],low,high,"",v->{values[k]=v;saveRhodesControl(layer,k,v);});
    }
    private void saveRhodesControl(int layer,int k,float value){
        getSharedPreferences("layers",MODE_PRIVATE).edit().putFloat("ep_control_"+layer+"_"+k,value).apply();
        if(audioEngine!=null)audioEngine.setElectricPianoControls(layer,electricPianoControls(layer));
    }

    private void stepLayerPreset(int layer,int direction){
        if(closing||audioEngine==null||screen.muted[layer])return;
        SharedPreferences p=getSharedPreferences("layers",MODE_PRIVATE);String engine=screen.engineName(layer);int count,index;
        if(engine.equals("RHODES")){electricPianoPreset(layer,p.getInt("ep_preset_"+layer,0)+direction);return;}
        if(engine.equals("SF2")){
            count=audioEngine.presetCount(layer);if(count<=0)return;index=Math.floorMod(p.getInt("preset_"+layer,0)+direction,count);
            if(audioEngine.setPreset(layer,index)){p.edit().putInt("preset_"+layer,index).apply();soundFontLayers[layer].setPreset(index);screen.setPresetName(layer,audioEngine.presetName(layer,index));}return;
        }
        if(engine.equals("DX7")){
            count=audioEngine.dx7PatchCount(layer);if(count<=0)return;index=Math.floorMod(p.getInt("dx7_patch_"+layer,0)+direction,count);
            if(audioEngine.setDx7Patch(layer,index)){p.edit().putInt("dx7_patch_"+layer,index).apply();screen.setPresetName(layer,audioEngine.dx7PatchName(layer,index));}return;
        }
        if(engine.equals("ANALOG")){
            count=audioEngine.analogPresetCount();if(count<=0)return;index=Math.floorMod(p.getInt("analog_preset_"+layer,0)+direction,count);
            if(audioEngine.setAnalogPreset(layer,index)){screen.setAnalogPresetDefaults(layer,index);screen.setPresetName(layer,audioEngine.analogPresetName(index));}return;
        }
        if(engine.equals("HAMMOND")){
            count=audioEngine.hammondPresetCount();if(count<=0)return;index=Math.floorMod(p.getInt("hammond_preset_"+layer,0)+direction,count);
            if(audioEngine.setHammondPreset(layer,index)){p.edit().putInt("hammond_preset_"+layer,index).apply();screen.setHammondPresetDefaults(layer,index);screen.setPresetName(layer,audioEngine.hammondPresetName(index));}return;
        }
        String category=p.getString("nord_category_"+layer,NORD_CATEGORIES[4]);File[] files;
        boolean nord=engine.equals("NPNO");if(!nord&&!engine.equals("NSMP"))return;
        if(nord)files=nordDirectory(category).listFiles((dir,name)->name.toLowerCase(java.util.Locale.ROOT).endsWith(".npno"));
        else files=nsmpDirectory().listFiles((dir,name)->isNsmpName(name)&&category.equals(nsmpCategory(new File(dir,name))));
        if(files==null||files.length==0)return;java.util.Arrays.sort(files,(a,b)->a.getName().compareToIgnoreCase(b.getName()));
        String current=pendingLibraryPath[layer]!=null?pendingLibraryPath[layer]:p.getString((nord?"npno_":"nsmp_")+layer,"");index=direction>0?-1:0;
        for(int i=0;i<files.length;i++)if(files[i].getAbsolutePath().equals(current)){index=i;break;}
        File next=files[Math.floorMod(index+direction,files.length)];
        if(nord)loadNordLibraryFile(layer,next,category,false);else loadNsmpLibraryFile(layer,next,false);
    }
    private static boolean zeroCategoryRelease(String category){return "Piano Elétrico".equals(category)||"Piano DX".equals(category)||"Órgão".equals(category)||"Organ".equals(category);}
    private String nsmpCategory(File file){return getSharedPreferences("nsmp_categories",MODE_PRIVATE).getString(file.getName(),NORD_CATEGORIES[4]);}

    private void activateAnalog(int layer) {
        boolean preserveAnalogModulation="ANALOG".equals(screen.engineName(layer))&&screen.modulationEnabled[layer];
        prepareLayerMotorReplacement(layer);
        deactivatePadLayer(layer);
        audioEngine.activateAnalog(layer); audioEngine.setAnalogPreset(layer,0);
        screen.setLayerName(layer,"Classic Keys Analog"); screen.setEngineName(layer,"ANALOG"); screen.setPresetName(layer,audioEngine.analogPresetName(0));
        boolean analogModulation=preserveAnalogModulation;
        screen.setLayerModulationEnabled(layer,analogModulation);
        getSharedPreferences("layers",MODE_PRIVATE).edit().putInt("engine_"+layer,3).putInt("analog_preset_"+layer,0).putBoolean("modulation_enabled_"+layer,analogModulation).putString("name_"+layer,"Classic Keys Analog").apply();
        screen.setAnalogPresetDefaults(layer,0);
    }

    private void openAnalogEditor(final int layer) {
        int count=audioEngine.analogPresetCount(); String[] presets=new String[count];
        for(int i=0;i<count;++i)presets[i]=audioEngine.analogPresetName(i);
        int selectedPreset=getSharedPreferences("layers",MODE_PRIVATE).getInt("analog_preset_"+layer,0);
        showPresetEditor(layer, "LAYER "+(layer+1)+" · CLASSIC KEYS ANALOG", "Selecione o banco e o timbre desta layer", presets, selectedPreset,
                which -> { if(audioEngine.setAnalogPreset(layer,which)){screen.setPresetName(layer,audioEngine.analogPresetName(which));screen.setAnalogPresetDefaults(layer,which);} }, "TROCAR MOTOR", () -> panicAndChooseLayerSource(layer));
    }

    private void activateHammond(int layer) {
        prepareLayerMotorReplacement(layer);
        deactivatePadLayer(layer);
        audioEngine.activateHammond(layer); audioEngine.setHammondPreset(layer,0);
        screen.setLayerName(layer,"Classic Keys Hammond"); screen.setEngineName(layer,"HAMMOND"); screen.setPresetName(layer,audioEngine.hammondPresetName(0));
        screen.setLayerModulationEnabled(layer,true);
        screen.hammondExtras[layer][0]=.1f;screen.setHammondPresetDefaults(layer,0);
        getSharedPreferences("layers",MODE_PRIVATE).edit().putInt("engine_"+layer,4).putInt("hammond_preset_"+layer,0).putBoolean("modulation_enabled_"+layer,true).putString("name_"+layer,"Classic Keys Hammond").apply();
    }
    private void openHammondEditor(final int layer) {
        int count=audioEngine.hammondPresetCount(); String[] presets=new String[count];
        for(int i=0;i<count;++i)presets[i]=audioEngine.hammondPresetName(i);
        int selected=getSharedPreferences("layers",MODE_PRIVATE).getInt("hammond_preset_"+layer,0);
        showPresetEditor(layer, "LAYER "+(layer+1)+" · HAMMOND / LESLIE", "Selecione o banco e o registro desta layer", presets, selected,
                which -> {audioEngine.setHammondPreset(layer,which);screen.setHammondPresetDefaults(layer,which);screen.setPresetName(layer,audioEngine.hammondPresetName(which));getSharedPreferences("layers",MODE_PRIVATE).edit().putInt("hammond_preset_"+layer,which).apply();}, "TROCAR MOTOR", () -> panicAndChooseLayerSource(layer));
    }


    private boolean factoryPadsRequested;
    /** Copies the bundled pad audio only when the PADS tab is first opened, so launch-time I/O never competes with the layers loading. */
    private void ensureFactoryPads(){
        if(factoryPadsRequested||padEngine==null)return;factoryPadsRequested=true;
        Thread worker=        new Thread(()->{try{java.io.File dir=new java.io.File(getFilesDir(),"factory_pads");dir.mkdirs();String[] f={"C","C_sharp","D","D_sharp","E","F","F_sharp","G","G_sharp","A","A_sharp","B"};
            for(int i=0;i<12;i++){java.io.File out=new java.io.File(dir,f[i]+".flac");
                if(!out.isFile()){try(java.io.InputStream in=getAssets().open(f[i]+".flac");java.io.FileOutputStream os=new java.io.FileOutputStream(out)){byte[] b=new byte[65536];int n;while((n=in.read(b))>0)os.write(b,0,n);}}
                final int pad=i;final String path=out.getAbsolutePath();runOnUiThread(()->{if(!padEngine.loaded(pad,true))padEngine.load(pad,path,true,f[pad].replace("_sharp","#"));});}
            runOnUiThread(()->{if(screen!=null)screen.postInvalidate();});}catch(Exception ignored){}});
        worker.setPriority(Thread.MIN_PRIORITY);worker.start();
    }
    private void openPadEditor(final int layer, final boolean continuous) {
        prepareLayerMotorReplacement(layer);
        if (padLayerIndex >= 0 && padLayerIndex != layer) deactivatePadLayer(padLayerIndex);
        audioEngine.clearLayer(layer);padLayerActive=true;continuousPadActive=continuous;if(padEngine!=null)padEngine.setEnabled(true,continuous);
        padLayerIndex=layer;SharedPreferences padSettings=getSharedPreferences("pads",MODE_PRIVATE);padEngine.setFadeSeconds(padSettings.getFloat("crossfade_seconds",1f));screen.applyLoadedEditorState(layer);
        screen.setLayerName(layer,continuous?"Pads contínuos":"Drum Pads");
        screen.setEngineName(layer,continuous?"CONT. PADS":"DRUM PADS"); screen.setPresetName(layer,continuous?"12 pads":"8 pads");
        getSharedPreferences("layers",MODE_PRIVATE).edit().putInt("engine_"+layer,continuous?6:5).putString("name_"+layer,continuous?"Pads contínuos":"Drum Pads").apply();
        showPadEditorScreen(layer, continuous);
    }

    private void showPadEditorScreen(final int layer, final boolean continuous) {
        final int padCount=continuous?12:8;
        final int padColumns=continuous?3:2;
        final EditorUi.Panel panel=new EditorUi.Panel(this,(continuous?"PADS CONTÍNUOS":"DRUM PADS")+" · LAYER "+(layer+1),padCount+" pads · toque para tocar · LEARN à esquerda · LIMPAR à direita");
        String[] tabs=continuous?new String[]{"PADS","MIDI","CROSSFADE / EQ"}:new String[]{"PADS","MIDI","CONFIGURAÇÕES"};
        class PadNav{void show(int page){panel.setTabs(tabs,page,this::show);panel.body.removeAllViews();
            if(page==0){
                for(int rowIndex=0;rowIndex<4;rowIndex++){LinearLayout row=EditorUi.gridRow(panel.body);for(int col=0;col<padColumns;col++){final int pad=rowIndex*padColumns+col;LinearLayout cell=EditorUi.column(MainActivity.this);cell.setPadding(EditorUi.dp(MainActivity.this,2),EditorUi.dp(MainActivity.this,2),EditorUi.dp(MainActivity.this,2),EditorUi.dp(MainActivity.this,2));
                    boolean loaded=padEngine.loaded(pad,continuous);String padName=padEngine.name(pad,continuous);Button trigger=EditorUi.button(MainActivity.this,loaded?padName:"PAD "+(pad+1),()->{if(padEngine.loaded(pad,continuous))padEngine.trigger(pad,continuous);else openPadPicker(pad,continuous);});if(loaded)stylePadTrigger(trigger,pad);row.addView(cell,new LinearLayout.LayoutParams(0,-2,1));cell.addView(trigger,new LinearLayout.LayoutParams(-1,EditorUi.dp(MainActivity.this,48)));
                    LinearLayout controls=EditorUi.gridRow(cell);Button learn=EditorUi.button(MainActivity.this,pendingPadMidiLearn==pad||pendingPadCcLearn==pad?"CANCELAR":"LEARN",()->beginPadMappingLearn(pad,continuous));Button clear=EditorUi.button(MainActivity.this,"LIMPAR",()->{clearPadAudio(pad,continuous);trigger.setText("PAD "+(pad+1));trigger.setBackground(EditorUi.background(EditorUi.SURFACE));trigger.setTextColor(EditorUi.TEXT);});controls.addView(learn,new LinearLayout.LayoutParams(0,EditorUi.dp(MainActivity.this,44),1));controls.addView(clear,new LinearLayout.LayoutParams(0,EditorUi.dp(MainActivity.this,44),1));
                }}
                if(continuous){
                    LinearLayout actions=EditorUi.gridRow(panel.body);EditorUi.addButton(actions,"STOP",()->padEngine.stopAll(true));
                    LinearLayout stopLearn=EditorUi.gridRow(panel.body);EditorUi.addButton(stopLearn,pendingPadCcLearn==12?"CANCELAR LEARN STOP":"LEARN STOP",MainActivity.this::beginPadStopLearn);
                    addPadCrossfadeControl(panel.body);
                }
                addPadLayerLearnRow(panel.body,layer,0,"LEARN VOLUME");
                addPadLayerLearnRow(panel.body,layer,4,"LEARN MUTE");
                if(continuous){LinearLayout eq=EditorUi.gridRow(panel.body);EditorUi.addButton(eq,"EDITAR EQ / FILTROS",()->showEffectEditor(layer,"EQ"));}
            }else if(page==1){
                SharedPreferences mapping=getSharedPreferences("pads",MODE_PRIVATE);String title=continuous?"CC DE DISPARO":"NOTA MIDI DE DISPARO";TextView caption=EditorUi.label(MainActivity.this,title+" · LEARN captura o próximo controle",9);caption.setTextColor(EditorUi.MUTED);panel.body.addView(caption,new LinearLayout.LayoutParams(-1,EditorUi.dp(MainActivity.this,21)));
                for(int rowIndex=0;rowIndex<(continuous?6:4);rowIndex++){LinearLayout row=EditorUi.gridRow(panel.body);for(int col=0;col<2;col++){final int pad=rowIndex*2+col;int learned=mapping.getInt((continuous?"pad_cc_":"pad_note_")+pad,continuous?-1:36+pad);LinearLayout item=EditorUi.column(MainActivity.this);row.addView(item,new LinearLayout.LayoutParams(0,-2,1));TextView label=EditorUi.label(MainActivity.this,"PAD "+(pad+1)+" · "+(learned<0?"SEM MAPA":(continuous?"CC ":"NOTA ")+learned),9);label.setGravity(Gravity.START|Gravity.CENTER_VERTICAL);item.addView(label,new LinearLayout.LayoutParams(-1,EditorUi.dp(MainActivity.this,22)));LinearLayout buttons=EditorUi.gridRow(item);EditorUi.addButton(buttons,pendingPadMidiLearn==pad||pendingPadCcLearn==pad?"CANCELAR":"LEARN",()->beginPadMappingLearn(pad,continuous));EditorUi.addButton(buttons,"LIMPAR",()->clearPadMapping(pad,continuous));}}
                if(continuous){LinearLayout stop=EditorUi.gridRow(panel.body);int cc=mapping.getInt("pad_stop_cc",-1);EditorUi.addButton(stop,pendingPadCcLearn==12?"CANCELAR STOP LEARN":cc<0?"LEARN STOP CC":"STOP · CC "+cc,()->beginPadStopLearn());EditorUi.addButton(stop,"LIMPAR STOP",()->clearPadMapping(12,true));}
                addPadLayerLearnRow(panel.body,layer,0,"LEARN VOLUME");addPadLayerLearnRow(panel.body,layer,4,"LEARN MUTE");
            }else{
                if(continuous){TextView label=EditorUi.label(MainActivity.this,"CROSSFADE ENTRE CAMADAS DE ÁUDIO",10);label.setGravity(Gravity.START|Gravity.CENTER_VERTICAL);panel.body.addView(label,new LinearLayout.LayoutParams(-1,EditorUi.dp(MainActivity.this,22)));SeekBar fade=new SeekBar(MainActivity.this);fade.setMax(998);fade.setProgress(Math.max(0,Math.min(998,Math.round((padEngine.fadeSeconds()-.02f)*100))));fade.setContentDescription("Duração do crossfade dos pads contínuos");panel.body.addView(fade,new LinearLayout.LayoutParams(-1,EditorUi.dp(MainActivity.this,32)));TextView value=EditorUi.label(MainActivity.this,String.format(java.util.Locale.ROOT,"%.2f s",padEngine.fadeSeconds()),9);value.setTextColor(EditorUi.MUTED);panel.body.addView(value,new LinearLayout.LayoutParams(-1,EditorUi.dp(MainActivity.this,18)));fade.setOnSeekBarChangeListener(new SeekBar.OnSeekBarChangeListener(){public void onProgressChanged(SeekBar s,int n,boolean user){if(user){float seconds=.02f+n/100f;padEngine.setFadeSeconds(seconds);getSharedPreferences("pads",MODE_PRIVATE).edit().putFloat("crossfade_seconds",seconds).apply();value.setText(String.format(java.util.Locale.ROOT,"%.2f s",seconds));}}public void onStartTrackingTouch(SeekBar s){}public void onStopTrackingTouch(SeekBar s){}});
                    LinearLayout eq=EditorUi.gridRow(panel.body);EditorUi.addButton(eq,"EDITAR EQ / FILTROS…",()->showEffectEditor(layer,"EQ"));
                }else{TextView info=EditorUi.label(MainActivity.this,"Drum Pads: 12 disparos one-shot, volumen y mute MIDI Learn.",10);info.setTextColor(EditorUi.MUTED);panel.body.addView(info,new LinearLayout.LayoutParams(-1,EditorUi.dp(MainActivity.this,32)));}
                LinearLayout actions=EditorUi.gridRow(panel.body);EditorUi.addButton(actions,"PARAR TODOS",()->padEngine.stopAll(continuous));EditorUi.addButton(actions,"CARREGAR ÁUDIO…",()->choosePadToLoad(continuous));
            }
        }}
        new PadNav().show(0);EditorUi.addButton(panel.footer,"TROCAR MOTOR",()->{panel.dialog.dismiss();panicAndChooseLayerSource(layer);});EditorUi.addButton(panel.footer,"FECHAR",panel.dialog::dismiss);panel.show();
    }
    private void stylePadTrigger(Button button,int pad){
        StateListDrawable states=new StateListDrawable();
        states.addState(new int[]{android.R.attr.state_pressed},EditorUi.background(EditorUi.HIGHLIGHT));
        states.addState(new int[]{},EditorUi.background(padColour(pad)));
        button.setBackground(states);button.setTextColor(Color.rgb(21,25,29));
    }
    private void clearPadAudio(int pad,boolean continuous){
        if(pad<0||pad>=12)return;
        SharedPreferences prefs=getSharedPreferences("pads",MODE_PRIVATE);
        String key=padSampleKey(continuous,pad),path=prefs.getString(key,null);
        prefs.edit().remove(key).remove(padNameKey(continuous,pad)).apply();
        if(padEngine!=null)padEngine.load(pad,null,continuous,null);
        if(path!=null)try{
            File cached=new File(path).getCanonicalFile();
            File expected=new File(new File(new File(getFilesDir(),"pads"),continuous?"continuous":"drum"),"pad-"+pad+".audio").getCanonicalFile();
            if(cached.equals(expected))cached.delete();
        }catch(IOException ignored){}
        screen.invalidate();
        screen.setAudioStatus("ÁUDIO: PAD "+(pad+1)+" limpo");
    }
    private void beginPadMappingLearn(int pad,boolean continuous){if(continuous){if(pendingPadCcLearn==pad)pendingPadCcLearn=-1;else{pendingPadCcLearn=pad;pendingPadMidiLearn=-1;}}else{if(pendingPadMidiLearn==pad)pendingPadMidiLearn=-1;else{pendingPadMidiLearn=pad;pendingPadCcLearn=-1;}}screen.setMidiStatus("MIDI: toque agora o pad/controlador que deseja aprender");}
    private void addPadCrossfadeControl(LinearLayout body){
        TextView label=EditorUi.label(this,"CROSSFADE",10);label.setGravity(Gravity.START|Gravity.CENTER_VERTICAL);
        body.addView(label,new LinearLayout.LayoutParams(-1,EditorUi.dp(this,20)));
        LinearLayout row=EditorUi.gridRow(body);
        TextView value=EditorUi.label(this,String.format(java.util.Locale.ROOT,"%.2f s",padEngine.fadeSeconds()),9);
        row.addView(value,new LinearLayout.LayoutParams(EditorUi.dp(this,58),EditorUi.dp(this,31)));
        SeekBar fade=new SeekBar(this);fade.setMax(998);
        fade.setProgress(Math.max(0,Math.min(998,Math.round((padEngine.fadeSeconds()-.02f)*100))));
        fade.setContentDescription("Duração do crossfade dos pads contínuos");
        row.addView(fade,new LinearLayout.LayoutParams(0,EditorUi.dp(this,31),1));
        fade.setOnSeekBarChangeListener(new SeekBar.OnSeekBarChangeListener(){
            public void onProgressChanged(SeekBar s,int n,boolean user){if(user){float seconds=.02f+n/100f;padEngine.setFadeSeconds(seconds);getSharedPreferences("pads",MODE_PRIVATE).edit().putFloat("crossfade_seconds",seconds).apply();value.setText(String.format(java.util.Locale.ROOT,"%.2f s",seconds));}}
            public void onStartTrackingTouch(SeekBar s){}
            public void onStopTrackingTouch(SeekBar s){}
        });
    }

    /** Long-press on a pad in the mixer: assign (or clear) its CC / note. */
    private void showPadLearnMenu(final int pad,final boolean continuous){
        final SharedPreferences mapping=getSharedPreferences("pads",MODE_PRIVATE);
        final int learned=mapping.getInt((continuous?"pad_cc_":"pad_note_")+pad,continuous?-1:36+pad);
        final String current=learned<0?"sem mapeamento MIDI":"mapeado: "+(continuous?"CC ":"NOTA ")+learned;
        final boolean mapped=continuous?learned>=0:mapping.contains("pad_note_"+pad);
        String[] items=mapped?new String[]{"Atribuir MIDI (toque/mova o controle físico)","Excluir mapeamento"}:new String[]{"Atribuir MIDI (toque/mova o controle físico)"};
        new EditorUi.Alert(this).setTitle("PAD "+(pad+1)+" · "+current).setItems(items,(dialog,which)->{
            if(which==0){beginPadMappingLearn(pad,continuous);android.widget.Toast.makeText(this,"MOVA O CONTROLE MIDI…",android.widget.Toast.LENGTH_SHORT).show();}
            else{clearPadMapping(pad,continuous);android.widget.Toast.makeText(this,"MAPEAMENTO EXCLUÍDO",android.widget.Toast.LENGTH_SHORT).show();}
        }).setNegativeButton("CANCELAR",null).show();
    }
    private void beginPadStopLearn(){pendingPadCcLearn=pendingPadCcLearn==12?-1:12;pendingPadMidiLearn=-1;screen.setMidiStatus(pendingPadCcLearn==12?"MIDI: mova agora o controle STOP":"MIDI: STOP Learn cancelado");}
    private void clearPadMapping(int target,boolean continuous){SharedPreferences.Editor e=getSharedPreferences("pads",MODE_PRIVATE).edit();if(target==12)e.remove("pad_stop_cc");else e.remove((continuous?"pad_cc_":"pad_note_")+target);e.apply();if(pendingPadMidiLearn==target)pendingPadMidiLearn=-1;if(pendingPadCcLearn==target)pendingPadCcLearn=-1;}
    private void addPadLayerLearnRow(LinearLayout body,int layer,int target,String title){LinearLayout row=EditorUi.gridRow(body);TextView label=EditorUi.label(this,title,10);label.setGravity(Gravity.START|Gravity.CENTER_VERTICAL);row.addView(label,new LinearLayout.LayoutParams(0,EditorUi.dp(this,44),1));final int layerIndex=layer,targetIndex=target;Button learn=EditorUi.button(this,layerLearnLabel(layerIndex,targetIndex),()->{});learn.setOnClickListener(v->toggleLayerMidiLearn(layerIndex,targetIndex,learn));row.addView(learn,new LinearLayout.LayoutParams(0,EditorUi.dp(this,44),1));EditorUi.addButton(row,"LIMPAR",()->clearLayerMidiLearn(layerIndex,targetIndex,learn));}
    private void choosePadToLoad(boolean continuous){
        String[] pads=new String[continuous?12:8];for(int i=0;i<pads.length;i++)pads[i]="PAD "+(i+1);
        new EditorUi.Alert(this).setTitle("ESCOLHA O PAD").setItems(pads,(d,p)->openPadPicker(p,continuous)).show();
    }
    private void openPadPicker(int pad,boolean continuous){
        pendingPad=pad;pendingContinuous=continuous;Intent i=new Intent(Intent.ACTION_OPEN_DOCUMENT);i.addCategory(Intent.CATEGORY_OPENABLE);i.setType("audio/*");startActivityForResult(i,710);
    }
    private void choosePerformanceSlot(){
        SharedPreferences live=getSharedPreferences("live_set",MODE_PRIVATE);
        String[] banks=new String[8];for(int i=0;i<8;i++)banks[i]="BANCO "+(i+1);
        new EditorUi.Alert(this).setTitle("SALVAR PERFORMANCE · BANCO").setItems(banks,(d,bank)->{
            String[] slots=new String[8];for(int i=0;i<8;i++)slots[i]=(i+1)+" · "+live.getString("bank_"+bank+"_slot_"+i+"_name","VAZIO");
            new EditorUi.Alert(this).setTitle("BANCO "+(bank+1)+" · SLOT").setItems(slots,(d2,slot)->saveLiveSlot(bank,slot)).show();
        }).show();
    }
    private void saveLiveSlot(final int bank,final int slot){
        EditText input=new EditText(this);input.setHint("Nome da programação");input.setSingleLine(true);
        new EditorUi.Alert(this).setTitle("SALVAR NO LIVE SET "+(slot+1)).setView(input)
                .setPositiveButton("SALVAR",(d,w)->{
                    SharedPreferences layers=getSharedPreferences("layers",MODE_PRIVATE),live=getSharedPreferences("live_set",MODE_PRIVATE);SharedPreferences.Editor e=live.edit();
                    String root="bank_"+bank+"_slot_"+slot;e.putInt(root+"_version",14).putFloat(root+"_master",screen.masterVolume);for(int layer=0;layer<6;layer++){String p=root+"_"+layer+"_";e.putInt(p+"engine",layers.getInt("engine_"+layer,0));e.putString(p+"sf2",layers.getString("sf2_"+layer,null));e.putString(p+"dx7",layers.getString("dx7_"+layer,null));e.putString(p+"npno",layers.getString("npno_"+layer,null));e.putString(p+"nsmp",layers.getString("nsmp_"+layer,null));e.putString(p+"nordCategory",layers.getString("nord_category_"+layer,NORD_CATEGORIES[0]));e.putInt(p+"nordEq",layers.getInt("nord_eq_mode_"+layer,-1));e.putString(p+"name",layers.getString("name_"+layer,null));e.putInt(p+"preset",layers.getInt("preset_"+layer,0));e.putInt(p+"dx7_patch",layers.getInt("dx7_patch_"+layer,0));e.putInt(p+"analog",layers.getInt("analog_preset_"+layer,0));e.putInt(p+"hammond",layers.getInt("hammond_preset_"+layer,0));e.putInt(p+"epPreset",layers.getInt("ep_preset_"+layer,0));for(int k=0;k<EP_COUNT;k++)e.putFloat(p+"epControl"+k,electricPianoControls(layer)[k]);e.putFloat(p+"volume",screen.layerVolumes[layer]).putFloat(p+"pan",screen.layerPan[layer]).putBoolean(p+"muted",screen.muted[layer]).putBoolean(p+"solo",screen.solo[layer]).putBoolean(p+"modulation",screen.modulationEnabled[layer]);}
                    SharedPreferences pads=getSharedPreferences("pads",MODE_PRIVATE);e.putFloat(root+"_pad_fade",pads.getFloat("crossfade_seconds",1f)).putInt(root+"_pad_stop_cc",pads.getInt("pad_stop_cc",-1));for(int pad=0;pad<12;pad++){e.putString(root+"_drum_pad_"+pad,pads.getString(padSampleKey(false,pad),null)).putString(root+"_continuous_pad_"+pad,pads.getString(padSampleKey(true,pad),null)).putString(root+"_drum_pad_name_"+pad,pads.getString(padNameKey(false,pad),null)).putString(root+"_continuous_pad_name_"+pad,pads.getString(padNameKey(true,pad),null)).putInt(root+"_pad_note_"+pad,pads.getInt("pad_note_"+pad,36+pad)).putInt(root+"_pad_cc_"+pad,pads.getInt("pad_cc_"+pad,-1));}
                    e.putInt(root+"_version",14).putFloat(root+"_reverb",screen.masterReverb).putFloat(root+"_chorus",screen.masterChorus);
                    SharedPreferences midiLearn=getSharedPreferences("midi_learn",MODE_PRIVATE);
                    for(int layer=0;layer<6;layer++)for(int target=0;target<7;target++){
                        String key="layer_"+layer+"_"+target;
                        e.putInt(root+"_learn_"+layer+"_"+target,midiLearn.getInt(key,-1))
                                .putInt(root+"_learn_channel_"+layer+"_"+target,midiLearn.getInt(key+"_channel",-1));
                    }
                    for(int target=0;target<8;target++)e.putInt(root+"_global_learn_"+target,midiLearn.getInt("cc_"+target,-1))
                            .putInt(root+"_global_learn_channel_"+target,midiLearn.getInt("cc_channel_"+target,-1));
                    for(int layer=0;layer<6;layer++){String p=root+"_"+layer+"_";
                        e.putFloat(p+"attack",screen.layerAttack[layer]).putFloat(p+"release",screen.layerRelease[layer]).putFloat(p+"eqLow",screen.eqLow[layer]).putFloat(p+"eqMid",screen.eqMid[layer]).putFloat(p+"eqHigh",screen.eqHigh[layer])
                         .putFloat(p+"eqLowFreq",screen.eqLowFreq[layer]).putFloat(p+"eqMidFreq",screen.eqMidFreq[layer]).putFloat(p+"eqHighFreq",screen.eqHighFreq[layer]).putFloat(p+"eqLowQ",screen.eqLowQ[layer]).putFloat(p+"eqMidQ",screen.eqMidQ[layer]).putFloat(p+"eqHighQ",screen.eqHighQ[layer]).putFloat(p+"eqHighPass",screen.eqHighPass[layer]).putFloat(p+"eqLowPass",screen.eqLowPass[layer])
                         .putFloat(p+"compThreshold",screen.compressorThreshold[layer]).putFloat(p+"compRatio",screen.compressorRatio[layer]).putFloat(p+"compAttack",screen.compressorAttackMs[layer]).putFloat(p+"compRelease",screen.compressorReleaseMs[layer]).putFloat(p+"compMakeup",screen.compressorMakeupDb[layer])
                         .putFloat(p+"cutoff",screen.layerCutoff[layer]).putFloat(p+"reverbSend",screen.layerReverb[layer]).putFloat(p+"compMix",screen.layerCompMix[layer]).putFloat(p+"chorus",screen.layerChorus[layer]).putFloat(p+"reverbSize",screen.reverbSize[layer]).putFloat(p+"reverbDamping",screen.reverbDamping[layer]).putFloat(p+"reverbWidth",screen.reverbWidth[layer])
                         .putInt(p+"routeChannel",screen.routeChannel[layer]).putInt(p+"routeOctave",screen.routeOctave[layer]).putInt(p+"routeVelocity",screen.routeVelocity[layer]).putInt(p+"routeMode",screen.routeMode[layer]).putBoolean(p+"routeSustain",screen.routeSustain[layer])
                         .putInt(p+"hammondLeslie",screen.hammondLeslie[layer]).putInt(p+"hammondPercussion",screen.hammondPercussion[layer]);
                        for(int bar=0;bar<9;bar++)e.putInt(p+"hammondBar"+bar,screen.hammondBars[layer][bar]);
                        for(int control=0;control<4;control++)e.putFloat(p+"hammondExtra"+control,screen.hammondExtras[layer][control]);e.putInt(p+"hammondVibrato",screen.hammondVibrato[layer]).putInt(p+"hammondVibratoType",screen.hammondVibratoType[layer]).putBoolean(p+"hammondPercSoft",screen.hammondPercSoft[layer]).putBoolean(p+"hammondPercSlow",screen.hammondPercSlow[layer]).putFloat(p+"hammondBalance",screen.hammondBalance[layer]);
                        for(int a=0;a<18;a++)e.putFloat(p+"b3Extra"+a,b3Advanced(layer)[a]);
                        for(int control=0;control<19;control++)e.putFloat(p+"analogControl"+control,screen.analogControls[layer][control]);
                        e.putFloat(p+"analogOsc1Tune",screen.analogOsc1Tune[layer]);
                        for(int osc=0;osc<3;osc++)e.putInt(p+"analogWave"+osc,screen.analogWaves[layer][osc]).putBoolean(p+"analogEnabled"+osc,screen.analogOscillatorEnabled[layer][osc]);
                        e.putBoolean(p+"analogPink",screen.analogPinkNoise[layer]).putBoolean(p+"analogMono",screen.analogMonophonic[layer]);
                    }
                    for(int layer=0;layer<6;layer++)e.putBoolean(root+"_"+layer+"_sf2Original",screen.sf2OriginalSound[layer]);
                    for(int position=0;position<6;position++)e.putInt(root+"_layer_order_"+position,screen.layerOrder[position]);
                    String name=input.getText().toString().trim();if(name.isEmpty())name="PROGRAMA "+(slot+1);e.putBoolean(root+"_valid",true).putString(root+"_name",name).apply();screen.setLiveName(slot,name);
                }).setNegativeButton("CANCELAR",null).show();
    }
    /** TEMPO DA TROCA: the sound fades out before the program changes and back in afterwards (no click on the switch). */
    private void loadLiveSlot(int bank,int slot){
        SharedPreferences live=getSharedPreferences("live_set",MODE_PRIVATE);
        if(live.getBoolean("bank_"+bank+"_slot_"+slot+"_valid",false)&&audioEngine!=null){
            int outMs=getSharedPreferences("audio",MODE_PRIVATE).getInt("switch_out_ms",35);
            PolySynthEngine.switchFade(0,outMs);
            mainHandler.postDelayed(()->loadLiveSlotNow(bank,slot),outMs+10L);
        }else loadLiveSlotNow(bank,slot);
    }
    private void showSwitchTimeChooser(){
        final int[][] options={{20,5},{35,8},{60,15},{100,25}};
        SharedPreferences a=getSharedPreferences("audio",MODE_PRIVATE);
        int selected=1;for(int i=0;i<options.length;i++)if(options[i][0]==a.getInt("switch_out_ms",35))selected=i;
        String[] labels={"Curta · 20 ms saída / 5 ms entrada","Padrão · 35 ms saída / 8 ms entrada","Média · 60 ms saída / 15 ms entrada","Longa · 100 ms saída / 25 ms entrada"};
        new EditorUi.Alert(this).setTitle("TEMPO DA TROCA").setMessage("Fade do som ao trocar de programa no Live Set.")
            .setSingleChoiceItems(labels,selected,(d,which)->{
                d.dismiss();
                a.edit().putInt("switch_out_ms",options[which][0]).putInt("switch_in_ms",options[which][1]).apply();
                screen.invalidate();
            }).setNegativeButton("CANCELAR",null).show();
    }
    private boolean padChannelOk(int channel){int c=getSharedPreferences("pads",MODE_PRIVATE).getInt("pad_midi_channel",-1);return c<0||c==channel;}
    private void showPadChannelChooser(){
        String[] labels=new String[17];labels[0]="Todos os canais";for(int i=1;i<=16;i++)labels[i]="Canal "+i;
        SharedPreferences pr=getSharedPreferences("pads",MODE_PRIVATE);
        new EditorUi.Alert(this).setTitle("CANAL MIDI DOS PADS").setMessage("Vale para o aprendizado, os pads e o STOP.")
            .setSingleChoiceItems(labels,pr.getInt("pad_midi_channel",-1)+1,(d,which)->{
                d.dismiss();pr.edit().putInt("pad_midi_channel",which-1).apply();screen.invalidate();
            }).setNegativeButton("CANCELAR",null).show();
    }
    private void loadLiveSlotNow(int bank,int slot){
        SharedPreferences live=getSharedPreferences("live_set",MODE_PRIVATE);String root="bank_"+bank+"_slot_"+slot;if(!live.getBoolean(root+"_valid",false)){new EditorUi.Alert(this).setMessage("Este slot está vazio. Ative SALVAR SLOT e toque nele para guardar o programa atual.").setPositiveButton("OK",null).show();return;}
        int version=live.getInt(root+"_version",1);boolean legacyContinuous=false;for(int layer=0;layer<6;layer++){int engine=live.getInt(root+"_"+layer+"_engine",0);if(engine==5||engine==6)legacyContinuous=engine==6;}SharedPreferences.Editor e=getSharedPreferences("layers",MODE_PRIVATE).edit();
        screen.masterReverb=live.getFloat(root+"_reverb",0f);screen.masterChorus=live.getFloat(root+"_chorus",0f);if(audioEngine!=null)audioEngine.setMasterEffects(screen.masterReverb,screen.masterChorus);
        for(int layer=0;layer<6;layer++)if("SF2".equals(screen.engineName(layer)))screen.setSf2OriginalSound(layer,false);
        e.putFloat("master_volume",live.getFloat(root+"_master",screen.masterVolume))
            .putFloat("master_reverb",screen.masterReverb).putFloat("master_chorus",screen.masterChorus);
        if(version>=7){SharedPreferences.Editor learned=getSharedPreferences("midi_learn",MODE_PRIVATE).edit();
            for(int layer=0;layer<6;layer++)for(int target=0;target<7;target++){
                int cc=live.getInt(root+"_learn_"+layer+"_"+target,-1);String key="layer_"+layer+"_"+target;
                if(cc<0)learned.remove(key).remove(key+"_channel");else{
                    learned.putInt(key,cc).putInt(key+"_channel",version>=9?live.getInt(root+"_learn_channel_"+layer+"_"+target,-1):-1);
                }
                learned.putBoolean(key+"_relative",false);
            }
            if(version>=14)for(int target=0;target<8;target++){
                int cc=live.getInt(root+"_global_learn_"+target,-1);String key="cc_"+target;
                int channel=live.getInt(root+"_global_learn_channel_"+target,-1);
                if(cc<0)learned.remove(key).remove("cc_channel_"+target);else learned.putInt(key,cc).putInt("cc_channel_"+target,channel);
            }
            learned.apply();}
        for(boolean[][] perLayer:learnedStepDown)for(boolean[] perDirection:perLayer)java.util.Arrays.fill(perDirection,false);
        for(int layer=0;layer<6;layer++){String p=root+"_"+layer+"_";int savedEngine=live.getInt(p+"engine",0);e.putInt("engine_"+layer,savedEngine).putString("sf2_"+layer,live.getString(p+"sf2",null)).putString("dx7_"+layer,live.getString(p+"dx7",null)).putString("npno_"+layer,live.getString(p+"npno",null)).putString("nsmp_"+layer,live.getString(p+"nsmp",null)).putString("nord_category_"+layer,live.getString(p+"nordCategory",NORD_CATEGORIES[0])).putInt("nord_eq_mode_"+layer,live.getInt(p+"nordEq",-1)).putString("name_"+layer,live.getString(p+"name",null)).putInt("preset_"+layer,live.getInt(p+"preset",0)).putInt("dx7_patch_"+layer,live.getInt(p+"dx7_patch",0)).putInt("analog_preset_"+layer,live.getInt(p+"analog",0)).putInt("hammond_preset_"+layer,live.getInt(p+"hammond",0)).putBoolean("modulation_enabled_"+layer,version>=14?live.getBoolean(p+"modulation",savedEngine==4):savedEngine==4)
            .putFloat("control_volume_"+layer,live.getFloat(p+"volume",screen.layerVolumes[layer])).putFloat("control_pan_"+layer,live.getFloat(p+"pan",0)).putBoolean("muted_"+layer,live.getBoolean(p+"muted",false)).putBoolean("solo_"+layer,live.getBoolean(p+"solo",false))
            .putFloat("control_attack_"+layer,live.getFloat(p+"attack",screen.layerAttack[layer])).putFloat("control_release_"+layer,live.getFloat(p+"release",screen.layerRelease[layer]))
            .putFloat("eq_low_db_"+layer,version>=4?live.getFloat(p+"eqLow",screen.eqLow[layer]):(float)(20*Math.log10(Math.max(.125f,live.getFloat(p+"eqLow",1f)))))
            .putFloat("eq_mid_db_"+layer,version>=4?live.getFloat(p+"eqMid",screen.eqMid[layer]):(float)(20*Math.log10(Math.max(.125f,live.getFloat(p+"eqMid",1f)))))
            .putFloat("eq_high_db_"+layer,version>=4?live.getFloat(p+"eqHigh",screen.eqHigh[layer]):(float)(20*Math.log10(Math.max(.125f,live.getFloat(p+"eqHigh",1f)))))
            .putFloat("eq_low_freq_"+layer,live.getFloat(p+"eqLowFreq",220)).putFloat("eq_mid_freq_"+layer,live.getFloat(p+"eqMidFreq",1200)).putFloat("eq_high_freq_"+layer,live.getFloat(p+"eqHighFreq",4200)).putFloat("eq_low_q_"+layer,live.getFloat(p+"eqLowQ",.707f)).putFloat("eq_mid_q_"+layer,live.getFloat(p+"eqMidQ",1)).putFloat("eq_high_q_"+layer,live.getFloat(p+"eqHighQ",.707f)).putFloat("eq_highpass_"+layer,live.getFloat(p+"eqHighPass",20)).putFloat("eq_lowpass_"+layer,live.getFloat(p+"eqLowPass",20000))
            .putFloat("comp_threshold_"+layer,live.getFloat(p+"compThreshold",.126f)).putFloat("comp_ratio_"+layer,live.getFloat(p+"compRatio",4)).putFloat("comp_attack_"+layer,live.getFloat(p+"compAttack",10)).putFloat("comp_release_"+layer,live.getFloat(p+"compRelease",120)).putFloat("comp_makeup_"+layer,live.getFloat(p+"compMakeup",0))
            .putFloat("control_cutoff_"+layer,live.getFloat(p+"cutoff",100)).putFloat("control_reverb_"+layer,live.getFloat(p+"reverbSend",0)).putFloat("control_comp_"+layer,version>=13?live.getFloat(p+"compMix",0):0f).putFloat("control_chorus_"+layer,live.getFloat(p+"chorus",0)).putFloat("reverb_size_"+layer,live.getFloat(p+"reverbSize",55)).putFloat("reverb_damping_"+layer,live.getFloat(p+"reverbDamping",45)).putFloat("reverb_width_"+layer,live.getFloat(p+"reverbWidth",100))
            .putInt("route_channel_"+layer,live.getInt(p+"routeChannel",-1)).putInt("route_octave_"+layer,live.getInt(p+"routeOctave",0)).remove("route_low_"+layer).remove("route_high_"+layer).putInt("route_velocity_"+layer,live.getInt(p+"routeVelocity",0)).putInt("route_mode_"+layer,live.getInt(p+"routeMode",0)).putBoolean("route_sustain_"+layer,live.getBoolean(p+"routeSustain",true))
            .putInt("hammond_leslie_"+layer,live.getInt(p+"hammondLeslie",1)).putInt("hammond_percussion_"+layer,live.getInt(p+"hammondPercussion",0)).putInt("hammond_vibrato_"+layer,live.getInt(p+"hammondVibrato",0)).putInt("hammond_vibrato_type_"+layer,live.getInt(p+"hammondVibratoType",0)).putBoolean("hammond_perc_soft_"+layer,live.getBoolean(p+"hammondPercSoft",false)).putBoolean("hammond_perc_slow_"+layer,live.getBoolean(p+"hammondPercSlow",false)).putFloat("hammond_balance_"+layer,live.getFloat(p+"hammondBalance",.5f));
            for(int a=0;a<18;a++)e.putFloat("b3_extra_"+layer+"_"+a,live.getFloat(p+"b3Extra"+a,a==4?1-live.getFloat(p+"hammondBalance",.5f):B3_EXTRA_DEFAULT[a]));
            e.putInt("ep_preset_"+layer,live.getInt(p+"epPreset",0));for(int k=0;k<EP_COUNT;k++)e.putFloat("ep_control_"+layer+"_"+k,live.getFloat(p+"epControl"+k,k<6?EP_PRESETS[0][k]:EP_PANEL_DEFAULT[k-6]));
            for(int bar=0;bar<9;bar++)e.putInt("hammond_bar_"+layer+"_"+bar,live.getInt(p+"hammondBar"+bar,6));
            for(int control=0;control<4;control++)e.putFloat(new String[]{"hammond_click_","hammond_leakage_","hammond_drive_","hammond_level_"}[control]+layer,live.getFloat(p+"hammondExtra"+control,new float[]{.15f,.12f,.12f,.8f}[control]));
            for(int control=0;control<19;control++)e.putFloat("analog_control_"+layer+"_"+control,live.getFloat(p+"analogControl"+control,screen.analogControls[layer][control]));
            e.putFloat("analog_osc1_tune_"+layer,live.getFloat(p+"analogOsc1Tune",screen.analogOsc1Tune[layer]));
            for(int osc=0;osc<3;osc++)e.putInt("analog_wave_"+layer+"_"+osc,live.getInt(p+"analogWave"+osc,screen.analogWaves[layer][osc])).putBoolean("analog_enabled_"+layer+"_"+osc,live.getBoolean(p+"analogEnabled"+osc,screen.analogOscillatorEnabled[layer][osc]));
            e.putBoolean("analog_pink_"+layer,live.getBoolean(p+"analogPink",screen.analogPinkNoise[layer])).putBoolean("analog_mono_"+layer,live.getBoolean(p+"analogMono",screen.analogMonophonic[layer]));
            // Old live sets saved absolute envelope/effect values; on SF2
            // those can shorten the SoundFont's own envelope or apply stale
            // compression/filtering. New live-set format stores SF2 offsets.
            if(version<10&&live.getInt(p+"engine",0)==1){
                e.putFloat("control_attack_"+layer,0f).putFloat("control_release_"+layer,0f)
                        .putFloat("eq_low_db_"+layer,0f).putFloat("eq_mid_db_"+layer,0f).putFloat("eq_high_db_"+layer,0f)
                        .putFloat("eq_highpass_"+layer,20f).putFloat("eq_lowpass_"+layer,20000f)
                        .putFloat("control_cutoff_"+layer,100f).putFloat("control_reverb_"+layer,0f)
                        .putFloat("control_comp_"+layer,0f).putFloat("control_chorus_"+layer,0f)
                        .putFloat("comp_threshold_"+layer,1f).putFloat("comp_ratio_"+layer,1f)
                        .putFloat("comp_attack_"+layer,.1f).putFloat("comp_release_"+layer,5f)
                        .putFloat("comp_makeup_"+layer,0f);
            }
            // v10 stored compressor's old preset-like values even when its
            // mix was off. Keep explicitly enabled user settings, but remove
            // that dormant configuration from older flat SF2 live sets.
            if(version<11&&live.getInt(p+"engine",0)==1&&live.getFloat(p+"compMix",0f)<=0f){
                e.putFloat("comp_threshold_"+layer,1f).putFloat("comp_ratio_"+layer,1f)
                        .putFloat("comp_attack_"+layer,.1f).putFloat("comp_release_"+layer,5f)
                        .putFloat("comp_makeup_"+layer,0f);
            }
        }
        for(int position=0;position<6;position++)e.putInt("layer_order_"+position,live.getInt(root+"_layer_order_"+position,screen.layerOrder[position]));
        e.apply();screen.masterVolume=live.getFloat(root+"_master",screen.masterVolume);// The continuous pad strip (samples, names, fade, MIDI notes/CCs, STOP) is global: a program change never overwrites it.
        SharedPreferences.Editor pads=getSharedPreferences("pads",MODE_PRIVATE).edit();for(int pad=0;pad<12;pad++){
            if(version>=6){String drum=live.getString(root+"_drum_pad_"+pad,null),continuous=live.getString(root+"_continuous_pad_"+pad,null);if(drum==null)pads.remove(padSampleKey(false,pad));else pads.putString(padSampleKey(false,pad),drum);}
            else if(!legacyContinuous){String path=live.getString(root+"_pad_"+pad,null);if(path==null)pads.remove(padSampleKey(false,pad));else pads.putString(padSampleKey(false,pad),path);}
            {String name=version>=8?live.getString(root+"_drum_pad_name_"+pad,null):null;if(name==null)pads.remove(padNameKey(false,pad));else pads.putString(padNameKey(false,pad),name);}
        }pads.apply();recreate();
    }

    private void showLoginScreen() {
        LinearLayout root = new LinearLayout(this);
        root.setOrientation(LinearLayout.VERTICAL); root.setGravity(Gravity.CENTER);
        root.setPadding(EditorUi.dp(this,24), EditorUi.dp(this,12), EditorUi.dp(this,24), EditorUi.dp(this,12)); root.setBackgroundColor(EditorUi.BACKGROUND);
        TextView title = new TextView(this); title.setText("CLASSIC PLAYER\nLICENÇA");
        title.setTextColor(EditorUi.TEXT); title.setTextSize(26); title.setGravity(Gravity.CENTER);
        root.addView(title, new LinearLayout.LayoutParams(-1, -2));
        TextView hint = new TextView(this); hint.setText("Entre com o e-mail e a senha da sua conta para liberar este dispositivo.");
        hint.setTextColor(EditorUi.MUTED); hint.setGravity(Gravity.CENTER); hint.setPadding(0, EditorUi.dp(this,12), 0, EditorUi.dp(this,9));
        root.addView(hint, new LinearLayout.LayoutParams(-1, -2));
        EditText email = new EditText(this); email.setHint("E-mail"); email.setSingleLine(true); email.setTextColor(Color.WHITE); email.setHintTextColor(Color.GRAY);
        root.addView(email, new LinearLayout.LayoutParams(-1, -2));
        EditText password = new EditText(this); password.setHint("Senha"); password.setSingleLine(true); password.setInputType(0x81); password.setTextColor(Color.WHITE); password.setHintTextColor(Color.GRAY);
        root.addView(password, new LinearLayout.LayoutParams(-1, -2));
        Button login = new Button(this); login.setText("ENTRAR E ATIVAR");
        LinearLayout.LayoutParams bp = new LinearLayout.LayoutParams(-2, -2); bp.gravity = Gravity.CENTER; bp.topMargin = 24; root.addView(login, bp);
        TextView status = new TextView(this); status.setTextColor(Color.rgb(255,110,100)); status.setGravity(Gravity.CENTER); root.addView(status, new LinearLayout.LayoutParams(-1, -2));
        setContentView(root);
        login.setOnClickListener(v -> {
            login.setEnabled(false); status.setText("Autenticando…");
            new Thread(() -> {
                String result = authenticate(email.getText().toString().trim(), password.getText().toString());
                runOnUiThread(() -> { login.setEnabled(true); if (result == null) { status.setText("Falha no login. Verifique os dados e a conexão."); return; } showMixerAfterLogin(result); });
            }, "license-login").start();
        });
    }

    private String authenticate(String email, String password) {
        try {
            HttpURLConnection c = (HttpURLConnection) new URL("https://licenca.classickeys.com.br/v1/auth/login").openConnection();
            c.setRequestMethod("POST"); c.setConnectTimeout(10000); c.setReadTimeout(10000); c.setDoOutput(true); c.setRequestProperty("Content-Type", "application/json");
            String deviceId = Settings.Secure.getString(getContentResolver(), Settings.Secure.ANDROID_ID);
            if (deviceId == null || deviceId.isEmpty()) deviceId = "android-" + android.os.Build.MODEL;
            String body = "{\"email\":\"" + jsonEscape(email) + "\",\"password\":\"" + jsonEscape(password)
                    + "\",\"device_id\":\"" + jsonEscape(deviceId) + "\",\"device_name\":\""
                    + jsonEscape(android.os.Build.MANUFACTURER + " " + android.os.Build.MODEL) + "\",\"platform\":\"Android\"}";
            c.getOutputStream().write(body.getBytes(StandardCharsets.UTF_8));
            InputStream in = c.getResponseCode() >= 400 ? c.getErrorStream() : c.getInputStream(); if (in == null || c.getResponseCode() >= 400) return null;
            byte[] bytes = new byte[8192]; int n = in.read(bytes); String json = n < 0 ? "" : new String(bytes, 0, n, StandardCharsets.UTF_8);
            String token = jsonValue(json, "access_token"); if (token == null) return null;
            licenseManager.storeSession(token, jsonValue(json, "display_name"), jsonValue(json, "email")); return token;
        } catch (Exception ignored) { return null; }
    }
    private static String jsonEscape(String s) { return s.replace("\\", "\\\\").replace("\"", "\\\""); }
    private static String jsonValue(String json, String key) { java.util.regex.Matcher m = java.util.regex.Pattern.compile("\\\"" + key + "\\\"\\s*:\\s*\\\"([^\\\"]*)").matcher(json); return m.find() ? m.group(1) : null; }
    private void showMixerAfterLogin(String ignored) {
        String name = licenseManager.userName();
        if (name == null || name.isEmpty()) name = licenseManager.userEmail();
        screen.setAccount(name + (licenseManager.userEmail().isEmpty() || name.equals(licenseManager.userEmail()) ? "" : " · " + licenseManager.userEmail()));
        setContentView(screen);
    }

    @Override protected void onActivityResult(int requestCode, int resultCode, Intent data) {
        super.onActivityResult(requestCode, resultCode, data);
        if(requestCode==720){
            if(resultCode==RESULT_OK&&data!=null&&data.getData()!=null&&pendingEffectPresetJson!=null){
                try(OutputStream out=getContentResolver().openOutputStream(data.getData())){if(out!=null)out.write(pendingEffectPresetJson.getBytes(java.nio.charset.StandardCharsets.UTF_8));screen.setAudioStatus("Preset "+pendingEffectPresetType+" exportado");}
                catch(Exception ex){new EditorUi.Alert(this).setMessage("Não foi possível salvar o preset selecionado.").setPositiveButton("OK",null).show();}
            }
            pendingEffectPresetJson=null;pendingEffectPresetLayer=-1;pendingEffectPresetType="";return;
        }
        if(requestCode==721){
            if(resultCode==RESULT_OK&&data!=null&&data.getData()!=null){
                try(InputStream in=getContentResolver().openInputStream(data.getData());ByteArrayOutputStream bytes=new ByteArrayOutputStream()){
                    if(in==null)throw new IOException("Arquivo indisponível");byte[] buffer=new byte[8192];int count;while((count=in.read(buffer))>=0)bytes.write(buffer,0,count);
                    JSONObject preset=new JSONObject(new String(bytes.toByteArray(),java.nio.charset.StandardCharsets.UTF_8));
                    if(!"ClassicPlayerAndroidEffectPreset".equals(preset.optString("format"))||!pendingEffectPresetType.equals(preset.optString("effect")))throw new IOException("O arquivo não é um preset compatível de "+pendingEffectPresetType+".");
                    applyEffectPresetJson(pendingEffectPresetLayer,pendingEffectPresetType,preset);screen.setAudioStatus("Preset "+pendingEffectPresetType+" importado");
                }catch(Exception ex){new EditorUi.Alert(this).setTitle("PRESET INVÁLIDO").setMessage(ex.getMessage()==null?"Não foi possível importar este preset.":ex.getMessage()).setPositiveButton("OK",null).show();}
            }
            pendingEffectPresetLayer=-1;pendingEffectPresetType="";return;
        }
        if(requestCode==722){
            if(resultCode==RESULT_OK&&data!=null&&data.getData()!=null&&pendingLayerPresetJson!=null){try(OutputStream out=getContentResolver().openOutputStream(data.getData())){if(out==null)throw new IOException("Destino indisponível");out.write(pendingLayerPresetJson.getBytes(java.nio.charset.StandardCharsets.UTF_8));screen.setAudioStatus("Preset da layer exportado");}catch(Exception ex){new EditorUi.Alert(this).setMessage("Não foi possível salvar o preset da layer.").setPositiveButton("OK",null).show();}}
            pendingLayerPresetJson=null;pendingLayerPresetLayer=-1;return;
        }
        if(requestCode==723){
            if(resultCode==RESULT_OK&&data!=null&&data.getData()!=null){try(InputStream in=getContentResolver().openInputStream(data.getData());ByteArrayOutputStream bytes=new ByteArrayOutputStream()){if(in==null)throw new IOException("Arquivo indisponível");byte[] buffer=new byte[8192];int count;while((count=in.read(buffer))>=0)bytes.write(buffer,0,count);applyLayerPresetJson(pendingLayerPresetLayer,new JSONObject(new String(bytes.toByteArray(),java.nio.charset.StandardCharsets.UTF_8)));screen.setAudioStatus("Preset da layer importado");}catch(Exception ex){new EditorUi.Alert(this).setTitle("PRESET INVÁLIDO").setMessage(ex.getMessage()==null?"Não foi possível importar este preset.":ex.getMessage()).setPositiveButton("OK",null).show();}}
            pendingLayerPresetLayer=-1;return;
        }
        if(requestCode==710&&resultCode==RESULT_OK&&data!=null&&data.getData()!=null&&pendingPad>=0){
            boolean continuous=pendingContinuous;String path=cachePad(data.getData(),pendingPad,continuous);if(path!=null){String name=padDisplayName(data.getData(),pendingPad);padEngine.load(pendingPad,path,continuous,name);getSharedPreferences("pads",MODE_PRIVATE).edit().putString(padSampleKey(continuous,pendingPad),path).putString(padNameKey(continuous,pendingPad),name).apply();screen.setAudioStatus("ÁUDIO: PAD "+(pendingPad+1)+" carregado");screen.invalidate();}pendingPad=-1;return;
        }
        if(requestCode==702&&resultCode==RESULT_OK&&data!=null&&data.getData()!=null&&pendingLayer>=0){
            final Uri uri=data.getData();final int layer=pendingLayer;final String defaultCategory=pendingNordCategory;
            pendingLayer=-1;
            chooseImportCategory("NPNO",defaultCategory,category->{
            screen.setAudioStatus("NPNO: copiando para a biblioteca…");
            try{fontImporter.execute(()->{
                String path=cacheNord(uri,category);
                runOnUiThread(()->{
                    if(closing||isFinishing()||isDestroyed())return;
                    if(path==null){screen.setAudioStatus("NPNO: falha ao copiar arquivo");return;}
                    loadNordLibraryFile(layer,new File(path),category,!"NPNO".equals(screen.engineName(layer)));
                });
            });}catch(java.util.concurrent.RejectedExecutionException ex){pendingLibraryPath[layer]=null;screen.setPresetName(layer,previousLibraryPreset[layer]);screen.setAudioStatus("NPNO: importação indisponível");}
            });
            return;
        }
        if(requestCode==703&&resultCode==RESULT_OK&&data!=null&&data.getData()!=null&&pendingLayer>=0){
            final Uri uri=data.getData();final int layer=pendingLayer;
            pendingLayer=-1;
            chooseImportCategory("NSMP",NORD_CATEGORIES[4],category->{
            screen.setAudioStatus("NSMP: copiando para a biblioteca…");
            try{fontImporter.execute(()->{
                String path=cacheNsmp(uri);
                runOnUiThread(()->{
                    if(closing||isFinishing()||isDestroyed())return;
                    if(path==null){screen.setAudioStatus("NSMP: falha ao copiar arquivo");return;}
                    getSharedPreferences("nsmp_categories",MODE_PRIVATE).edit().putString(new File(path).getName(),category).apply();
                    loadNsmpLibraryFile(layer,new File(path),!"NSMP".equals(screen.engineName(layer)));
                });
            });}catch(java.util.concurrent.RejectedExecutionException ex){pendingLibraryPath[layer]=null;screen.setPresetName(layer,previousLibraryPreset[layer]);screen.setAudioStatus("NSMP: importação indisponível");}
            });
            return;
        }
        if (requestCode == 701 && resultCode == RESULT_OK && data != null && data.getData() != null && pendingLayer >= 0) {
            Uri uri=data.getData(); final int layer=pendingLayer;
            String cachedPath=cacheDocument(uri,layer,"syx");
            if(cachedPath==null||audioEngine==null||!audioEngine.loadDx7(layer,cachedPath)){
                screen.setAudioStatus("ÁUDIO: falha ao preparar DX7 (formato ou memória)"); pendingLayer=-1; return;
            }
            prepareLayerMotorReplacement(layer);
            deactivatePadLayer(layer);
            String name=uri.getLastPathSegment()==null?"Banco DX7":uri.getLastPathSegment();
            screen.setLayerName(layer,name); screen.setEngineName(layer,"DX7");
            screen.setPresetName(layer,audioEngine.dx7PatchName(layer,0));
            getSharedPreferences("layers",MODE_PRIVATE).edit().putInt("engine_"+layer,2)
                    .putString("dx7_"+layer,cachedPath).putString("name_"+layer,name).putInt("dx7_patch_"+layer,0).apply();
            screen.setAudioStatus("ÁUDIO: banco DX7 carregado"); pendingLayer=-1; openDx7Editor(layer); return;
        }
        if (requestCode == 700 && resultCode == RESULT_OK && data != null && data.getData() != null && pendingLayer >= 0) {
            Uri uri = data.getData();
            try { getContentResolver().takePersistableUriPermission(uri, Intent.FLAG_GRANT_READ_URI_PERMISSION); }
            catch (SecurityException ignored) { }
            final int layer = pendingLayer;
            pendingLayer = -1;
            final SharedPreferences sfCategories = getSharedPreferences("sf2_categories", MODE_PRIVATE);
            chooseImportCategory("SF2", sfCategories.getString("import_category", NORD_CATEGORIES[4]), category -> {
            sfCategories.edit().putString("import_category", category).apply();
            screen.setAudioStatus("ÁUDIO: importando SF2…");
            try {
                fontImporter.execute(() -> {
                    if (closing) return;
                    String cachedPath = cacheSoundFont(uri, layer);
                    runOnUiThread(() -> {
                        if (closing || isFinishing() || isDestroyed()) return;
                        if (cachedPath == null) {
                            screen.setAudioStatus("SF2: falha ao copiar para a biblioteca");
                            return;
                        }
                        loadSoundFontLibraryFile(layer, new File(cachedPath), true);
                    });
                });
            } catch (java.util.concurrent.RejectedExecutionException ignored) {
                screen.setAudioStatus("SF2: importação indisponível");
            }
            });
        }
    }

    /** Android document URIs are not file paths; make a private copy for the native SF2 renderer. */
    private String restoreSoundFont(String stored, int layer) {
        if(stored==null||stored.isEmpty())return null;
        File existing = new File(stored);
        if (existing.isFile()) return existing.getAbsolutePath();
        try {
            String cached = cacheSoundFont(Uri.parse(stored), layer);
            if (cached != null) getSharedPreferences("layers", MODE_PRIVATE).edit().putString("sf2_" + layer, cached).apply();
            return cached;
        }
        catch (Exception ignored) { return null; }
    }

    /** Use the document provider's human-readable filename instead of opaque URI IDs (e.g. msf:27442). */
    private String soundFontDisplayName(Uri uri) {
        String name = null;
        if (uri != null) {
            try (Cursor cursor = getContentResolver().query(uri,
                    new String[]{OpenableColumns.DISPLAY_NAME}, null, null, null)) {
                if (cursor != null && cursor.moveToFirst()) {
                    int column = cursor.getColumnIndex(OpenableColumns.DISPLAY_NAME);
                    if (column >= 0) name = cursor.getString(column);
                }
            } catch (Exception ignored) { }
            if (name == null || name.trim().isEmpty()) name = uri.getLastPathSegment();
        }
        return displaySafeSoundFontName(name);
    }

    private String displaySafeSoundFontName(String name) {
        if (name == null || name.trim().isEmpty() || name.matches("(?i)msf:\\d+")) {
            return "SoundFont carregado";
        }
        return name;
    }

    private String cacheSoundFont(Uri source, int layer) {
        return cacheSoundFontToLibrary(source, soundFontDisplayName(source));
    }

    private String padDisplayName(Uri source,int pad){
        String name=null;
        try(android.database.Cursor cursor=getContentResolver().query(source,new String[]{OpenableColumns.DISPLAY_NAME},null,null,null)){
            if(cursor!=null&&cursor.moveToFirst())name=cursor.getString(0);
        }catch(Exception ignored){}
        if(name==null||name.trim().isEmpty())name=source.getLastPathSegment();
        if(name==null||name.trim().isEmpty())return "PAD "+(pad+1);
        name=new File(name).getName().trim();
        int extension=name.lastIndexOf('.');
        if(extension>0)name=name.substring(0,extension);
        return name.isEmpty()?"PAD "+(pad+1):name;
    }

    private String cachePad(Uri source,int pad,boolean continuous){
        File directory=new File(new File(getFilesDir(),"pads"),continuous?"continuous":"drum");if(!directory.exists()&&!directory.mkdirs())return null;
        File target=new File(directory,"pad-"+pad+".audio");
        try(InputStream input=getContentResolver().openInputStream(source);FileOutputStream output=new FileOutputStream(target,false)){if(input==null)return null;byte[] buffer=new byte[65536];int read;while((read=input.read(buffer))>=0)output.write(buffer,0,read);return target.getAbsolutePath();}catch(Exception ignored){return null;}
    }

    private String cacheDocument(Uri source, int layer, String extension) {
        if (source == null || layer < 0 || layer >= 6) return null;
        File directory = new File(getFilesDir(), "soundfonts");
        if (!directory.exists() && !directory.mkdirs()) return null;
        String base=soundFontDisplayName(source).replaceAll("[^\\p{L}\\p{N} _.-]","_");
        File target = new File(directory,base.endsWith("."+extension)?base:base+"."+extension);
        int suffix=2;while(target.exists())target=new File(directory,base+" ("+(suffix++)+")."+extension);
        try (InputStream input = getContentResolver().openInputStream(source);
             FileOutputStream output = new FileOutputStream(target, false)) {
            if (input == null) return null;
            byte[] block = new byte[64 * 1024];
            int count;
            while ((count = input.read(block)) >= 0) output.write(block, 0, count);
            output.flush();
            return target.getAbsolutePath();
        } catch (Exception ignored) {
            if (target.exists()) target.delete();
            return null;
        }
    }

    private void openSoundFontEditor(final int layer) {
        if (layer < 0 || layer >= 6 || audioEngine == null) return;
        final int count = audioEngine.presetCount(layer);
        if (count <= 0) { openSf2Picker(layer); return; }
        final ArrayList<String> presets = new ArrayList<>();
        for (int preset = 0; preset < count; ++preset) {
            String name = audioEngine.presetName(layer, preset);
            presets.add(String.format("%03d  %s", preset + 1, name == null || name.isEmpty() ? "Preset" : name));
        }
        int selectedPreset = soundFontLayers[layer].preset();
        showPresetEditor(layer, "LAYER " + (layer + 1) + " · TIMBRE SF2", "Selecione um preset do SoundFont", presets.toArray(new String[0]), selectedPreset, which -> {
                    if (audioEngine.setPreset(layer, which)) {
                        soundFontLayers[layer].setPreset(which);
                        screen.setPresetName(layer, audioEngine.presetName(layer, which));
                        getSharedPreferences("layers", MODE_PRIVATE).edit().putInt("preset_" + layer, which).apply();
                    }
                }, "BIBLIOTECA SF2", () -> openSf2Picker(layer));
    }

    private void openDx7Editor(final int layer) {
        if (audioEngine == null) return;
        int count=audioEngine.dx7PatchCount(layer);
        if(count<=0){openDx7Picker(layer);return;}
        String[] names=new String[count];
        for(int i=0;i<count;i++)names[i]=String.format(java.util.Locale.ROOT,"%02d: %s",i+1,audioEngine.dx7PatchName(layer,i));
        showPresetEditor(layer,"DX7 · LAYER "+(layer+1),"Selecione o banco e o timbre desta camada.",names,
            getSharedPreferences("layers",MODE_PRIVATE).getInt("dx7_patch_"+layer,0),which->{
                if(audioEngine.setDx7Patch(layer,which)){
                    screen.setPresetName(layer,audioEngine.dx7PatchName(layer,which));
                    getSharedPreferences("layers",MODE_PRIVATE).edit().putInt("dx7_patch_"+layer,which).apply();
                }
            },"BIBLIOTECA DX7",()->openDx7Picker(layer));
    }

    private interface PresetSelection { void apply(int index); }

    private void showPresetEditor(final int layer,String title,String subtitle,String[] items,int selected,
                                  PresetSelection selection,String secondaryLabel,Runnable secondaryAction) {
        if(layer>=0&&layer<6&&dockedInspector==null){dockedLayer=layer;EditorUi.Panel.dockNext=true;}
        EditorUi.Panel panel=new EditorUi.Panel(this,title,subtitle);
        final boolean analogEngine=screen.engineName(layer).equals("ANALOG");
        final boolean analogDocked=analogEngine&&panel.docked;
        final String[] tabNames=analogDocked?new String[]{"SOM","MIDI","EFEITOS"}:analogEngine?new String[]{"OSCILADORES","FILTRO / ADSR","CONTROLES","EFEITOS","MIDI"}:new String[]{"SOM","ENVELOPE","MIDI","EFEITOS","VELOCIDADE"};
        class PageNav { void show(int page){panel.setTabs(tabNames,page,this::show);
            if(analogDocked){if(page==2)renderDesktopStylePage(layer,panel,3,items,selected,selection,secondaryLabel,secondaryAction);else renderLayerEditorPage(layer,panel,page==0?0:4,items,selected,selection,secondaryLabel,secondaryAction);}
            else if(analogEngine)renderLayerEditorPage(layer,panel,page,items,selected,selection,secondaryLabel,secondaryAction);
            else renderDesktopStylePage(layer,panel,page,items,selected,selection,secondaryLabel,secondaryAction);} }
        PageNav nav=new PageNav();nav.show(0);
        EditorUi.addButton(panel.footer,"FECHAR",panel.dialog::dismiss);
        panel.show();
    }


    /** Desktop faceplate (red NPNO / blue SF2) with LCD, plus the Nord library card. */
    private void buildEngineFaceplate(final int layer,final EditorUi.Panel panel,String engine,LinearLayout body,String[] items,int selected,
                                      PresetSelection selection,String secondaryLabel,Runnable secondaryAction){
        SharedPreferences p=getSharedPreferences("layers",MODE_PRIVATE);
        final boolean nord="NPNO".equals(engine);
        String category=p.getString("nord_browser_category_"+layer,p.getString("nord_category_"+layer,NORD_CATEGORIES[0]));
        String name=screen.layerNames[layer]==null?"":screen.layerNames[layer];
        boolean loaded=!name.isEmpty()&&!name.toLowerCase(java.util.Locale.ROOT).contains("sem soundfont");
        String section=nord?(category.startsWith("Piano Ac")?"PIANO":category.startsWith("Piano El")?"E-PIANO":category.startsWith("Piano DX")?"DX PIANO":category.startsWith("Org")?"ORGAN":"SAMPLE"):"SF2";
        String preset=screen.presetNames[layer]==null?"":screen.presetNames[layer];
        EditorUi.Faceplate plate=new EditorUi.Faceplate(this,nord?0xffb01f2c:0xff1f5fa8,section,nord?"SECTION":"SOUNDFONT",loaded,loaded?"LOADED":"EMPTY","LAYER "+(layer+1),
                nord?"PIANO · NPNO":"SOUNDFONT",loaded?name:(nord?"Nenhum NPNO carregado":"Nenhum SoundFont carregado"),
                loaded?(nord?category:(preset.isEmpty()?"Escolha o preset abaixo":preset)):"Escolha na biblioteca abaixo");
        LinearLayout.LayoutParams lp=new LinearLayout.LayoutParams(-1,-2);lp.setMargins(EditorUi.dp(this,3),EditorUi.dp(this,6),EditorUi.dp(this,3),EditorUi.dp(this,4));body.addView(plate,lp);
        if(!nord){buildSf2Library(layer,panel,body,items,selected,selection,secondaryLabel,secondaryAction);return;}
        LinearLayout holder=new LinearLayout(this);body.addView(holder,new LinearLayout.LayoutParams(-1,-2));
        LinearLayout card=desktopBox("",holder);
        LinearLayout top=new LinearLayout(this);top.setGravity(Gravity.CENTER_VERTICAL);card.addView(top,new LinearLayout.LayoutParams(-1,-2));
        LinearLayout sel=new LinearLayout(this);top.addView(sel,new LinearLayout.LayoutParams(0,-2,1.5f));
        EditorUi.selectorCell(sel,"CATEGORIA",NORD_CATEGORIES,Math.max(0,java.util.Arrays.asList(NORD_CATEGORIES).indexOf(category)),which->{
            p.edit().putString("nord_browser_category_"+layer,NORD_CATEGORIES[which]).apply();
            renderLayerEditorPage(layer,panel,0,items,selected,selection,secondaryLabel,secondaryAction);});
        final String cat=category;
        File[] files=nordDirectory(category).listFiles((dir,n)->n.toLowerCase(java.util.Locale.ROOT).endsWith(".npno"));
        if(files==null)files=new File[0];java.util.Arrays.sort(files,(a,b)->a.getName().compareToIgnoreCase(b.getName()));
        String[] names=new String[files.length];int cur=0;String current=p.getString("npno_"+layer,"");
        for(int i=0;i<files.length;++i){names[i]=files[i].getName().replaceFirst("(?i)\\.npno$","");if(files[i].getAbsolutePath().equals(current))cur=i;}
        final File[] library=files;
        final int off=promptOffset(library,current,"NPNO".equals(screen.engineName(layer)));
        if(files.length>0)EditorUi.selectorCell(sel,"BIBLIOTECA NPNO",withPrompt(names,off),off==0?cur:0,which->{if(which<off)return;libraryReplacePanel=panel;loadNordLibraryFile(layer,library[which-off],cat,false);});
        else sel.addView(EditorUi.label(this,"Nenhum NPNO nesta categoria.",11),new LinearLayout.LayoutParams(0,-2,1));
        LinearLayout acts=EditorUi.column(this);top.addView(acts,new LinearLayout.LayoutParams(0,-2,1));
        LinearLayout acts1=EditorUi.gridRow(acts);
        EditorUi.addButton(acts1,"IMPORTAR NPNO",()->{panel.dialog.dismiss();openNordPicker(layer,cat);});
        EditorUi.addButton(acts1,"BANCOS IMPORTADOS",()->showImportedNord(layer,panel));
        LinearLayout acts2=EditorUi.gridRow(acts);
        EditorUi.addConfirmButton(acts2,"EXCLUIR NPNO","CONFIRMAR EXCLUSÃO?",()->confirmDeleteNord(layer,panel));
        // Desktop second box: EQ mode plus DYN COMP / SOFT REL / CAUDA NPNO on one row.
        LinearLayout holder2=new LinearLayout(this);body.addView(holder2,new LinearLayout.LayoutParams(-1,-2));
        LinearLayout card2=desktopBox("",holder2);
        LinearLayout opts=EditorUi.gridRow(card2);
        segmented(opts,"EQ",new String[]{"OFF","SOFT","MID","BRIGHT"},p.getInt("nord_eq_mode_"+layer,0)+1,which->{p.edit().putInt("nord_eq_mode_"+layer,which-1).apply();if(audioEngine!=null)audioEngine.setNordEqMode(layer,which-1);});
        ((LinearLayout.LayoutParams)opts.getChildAt(0).getLayoutParams()).weight=2.6f;
        EditorUi.selectorCell(opts,"DYN COMP",new String[]{"OFF","1","2","3"},p.getInt("nord_dyn_"+layer,0),i->{p.edit().putInt("nord_dyn_"+layer,i).apply();applyNordOptions(layer);});
        segmented(opts,"SOFT REL",new String[]{"NAO","SIM"},p.getBoolean("nord_soft_"+layer,false)?1:0,i->{p.edit().putBoolean("nord_soft_"+layer,i==1).apply();applyNordOptions(layer);});
        final float[] decays={4f,8f,12f,15f};float curDecay=p.getFloat("nord_decay_"+layer,15f);int decayIdx=3;for(int d=0;d<decays.length;d++)if(Math.abs(decays[d]-curDecay)<.5f)decayIdx=d;
        EditorUi.selectorCell(opts,"CAUDA NPNO",new String[]{"CURTA 4s","MEDIA 8s","LONGA 12s","ORIGINAL 15s"},decayIdx,i->{p.edit().putFloat("nord_decay_"+layer,decays[i]).apply();applyNordOptions(layer);});
        segmented(opts,"LONG REL",new String[]{"NAO","SIM"},p.getBoolean("nord_long_rel_"+layer,false)?1:0,i->{p.edit().putBoolean("nord_long_rel_"+layer,i==1).apply();applyNordOptions(layer);});
        segmented(opts,"STRING RES",new String[]{"NAO","SIM"},p.getBoolean("nord_string_res_"+layer,false)?1:0,i->{p.edit().putBoolean("nord_string_res_"+layer,i==1).apply();applyNordOptions(layer);});
    }

    private void showImportedNord(final int layer,final EditorUi.Panel host){
        EditorUi.Panel list=new EditorUi.Panel(this,"BANCOS NPNO IMPORTADOS","Toque para carregar nesta layer.");
        boolean any=false;
        for(final String cat:NORD_CATEGORIES){
            File[] files=nordDirectory(cat).listFiles((d,n)->n.toLowerCase(java.util.Locale.ROOT).endsWith(".npno"));if(files==null)continue;
            java.util.Arrays.sort(files,(a,b)->a.getName().compareToIgnoreCase(b.getName()));
            for(final File f:files){any=true;list.body.addView(EditorUi.button(this,cat+" · "+f.getName().replaceFirst("(?i)\\.npno$",""),()->{list.dialog.dismiss();host.dialog.dismiss();loadNordLibraryFile(layer,f,cat,false);}),new LinearLayout.LayoutParams(-1,EditorUi.dp(this,44)));}
        }
        if(!any)list.body.addView(EditorUi.label(this,"Nenhum NPNO importado ainda.",11));
        EditorUi.addButton(list.footer,"FECHAR",list.dialog::dismiss);list.show();
    }
    private void confirmDeleteNord(final int layer,final EditorUi.Panel host){
        final String path=getSharedPreferences("layers",MODE_PRIVATE).getString("npno_"+layer,"");
        if(path.isEmpty()){android.widget.Toast.makeText(this,"Nenhum NPNO carregado nesta layer.",android.widget.Toast.LENGTH_SHORT).show();return;}
        host.dialog.dismiss();clearLayer(layer);new File(path).delete();new File(path+".cpfc").delete();screen.invalidate();
    }
    private String sf2Category(File f){return getSharedPreferences("sf2_categories",MODE_PRIVATE).getString(f.getName(),NORD_CATEGORIES[4]);}
    private void buildSf2Library(final int layer,final EditorUi.Panel panel,LinearLayout body,final String[] items,final int selected,
                                 final PresetSelection selection,final String secondaryLabel,final Runnable secondaryAction){
        final SharedPreferences cats=getSharedPreferences("sf2_categories",MODE_PRIVATE);
        final String category=cats.getString("browser",NORD_CATEGORIES[0]);
        LinearLayout holder=new LinearLayout(this);body.addView(holder,new LinearLayout.LayoutParams(-1,-2));
        LinearLayout card=desktopBox("BIBLIOTECA SF2",holder);
        LinearLayout sel=EditorUi.gridRow(card);
        EditorUi.selectorCell(sel,"CATEGORIA",NORD_CATEGORIES,Math.max(0,java.util.Arrays.asList(NORD_CATEGORIES).indexOf(category)),i->{cats.edit().putString("browser",NORD_CATEGORIES[i]).apply();renderLayerEditorPage(layer,panel,0,items,selected,selection,secondaryLabel,secondaryAction);});
        final ArrayList<File> shown=new ArrayList<>();for(File f:soundFontLibraryFiles())if(sf2Category(f).equals(category))shown.add(f);
        String current=getSharedPreferences("layers",MODE_PRIVATE).getString("sf2_"+layer,"");int cur=0;String[] names=new String[Math.max(1,shown.size())];
        if(shown.isEmpty())names[0]="ESCOLHA O SF2";
        for(int i=0;i<shown.size();i++){names[i]=soundFontFileDisplayName(shown.get(i));if(shown.get(i).getAbsolutePath().equals(current))cur=i;}
        final int off=shown.isEmpty()?0:promptOffset(shown.toArray(new File[0]),current,"SF2".equals(screen.engineName(layer)));
        EditorUi.selectorCell(sel,"BIBLIOTECA SF2",withPrompt(names,off),cur+off,w->{final int i=w-off;if(i>=0&&i<shown.size()&&!shown.get(i).getAbsolutePath().equals(current)){libraryReplacePanel=panel;loadSoundFontLibraryFile(layer,shown.get(i),true);}});
        if(items!=null&&items.length>0&&panel.docked)EditorUi.selectorCell(EditorUi.gridRow(card),"PRESET",items,selected,i->selection.apply(i));
        LinearLayout acts=EditorUi.gridRow(card);
        EditorUi.addButton(acts,"IMPORTAR SF2",()->{cats.edit().putString("import_category",category).apply();panel.dialog.dismiss();openSf2FilePicker(layer);});
        EditorUi.addConfirmButton(acts,"EXCLUIR SF2","CONFIRMAR EXCLUSÃO?",()->{
            if(current.isEmpty()){android.widget.Toast.makeText(this,"Nenhum SF2 carregado nesta layer.",android.widget.Toast.LENGTH_SHORT).show();return;}
            panel.dialog.dismiss();clearLayer(layer);new File(current).delete();cats.edit().remove(new File(current).getName()).apply();screen.invalidate();});
    }

    private LinearLayout moogSection(String title,LinearLayout parent){
        LinearLayout box=EditorUi.column(this);box.setBackground(EditorUi.outlined(0xff10141a,0xff2a313c,1,this));
        int pad=EditorUi.dp(this,6);box.setPadding(pad,pad,pad,pad);
        TextView caption=EditorUi.label(this,title,9);caption.setGravity(Gravity.CENTER);caption.setTextColor(0xffd9a441);caption.setTypeface(android.graphics.Typeface.DEFAULT,android.graphics.Typeface.BOLD);
        box.addView(caption,new LinearLayout.LayoutParams(-1,EditorUi.dp(this,20)));
        LinearLayout.LayoutParams lp=new LinearLayout.LayoutParams(0,-2,1);lp.setMargins(EditorUi.dp(this,3),0,EditorUi.dp(this,3),0);parent.addView(box,lp);return box;
    }
    private void moogRow(LinearLayout box,String[] labels,float[] mins,float[] maxs,String[] units,float[] values,java.util.function.BiConsumer<Integer,Float> set){
        LinearLayout row=EditorUi.knobRow(box);
        for(int i=0;i<labels.length;i++){final int index=i;EditorUi.knob(row,labels[i],values[i],mins[i],maxs[i],units[i],v->set.accept(index,v));}
    }
    /** Desktop Minimoog-style panel: oscillator bank, mixer, modifiers, output. */
    private void buildMinimoogPanel(final int layer,final EditorUi.Panel panel,LinearLayout body,String[] items,int selected,PresetSelection selection){
        final int l=layer;
        LinearLayout header=new LinearLayout(this);header.setGravity(Gravity.CENTER_VERTICAL);header.setBackground(EditorUi.background(0xff8a4a1f));
        int hp=EditorUi.dp(this,8);header.setPadding(hp,hp/2,hp,hp/2);
        TextView title=EditorUi.label(this,"CLASSIC KEYS ANALOG",12);title.setTextColor(0xfff2e6d6);title.setGravity(Gravity.START|Gravity.CENTER_VERTICAL);title.setTypeface(android.graphics.Typeface.DEFAULT,android.graphics.Typeface.BOLD);
        header.addView(title,new LinearLayout.LayoutParams(0,-2,1));
        LinearLayout presetHost=new LinearLayout(this);header.addView(presetHost,new LinearLayout.LayoutParams(0,-2,2));
        EditorUi.selectorCell(presetHost,"",items,selected,which->{selection.apply(which);renderLayerEditorPage(l,panel,0,items,which,selection,null,null);});
        body.addView(header,new LinearLayout.LayoutParams(-1,-2));
        LinearLayout inner=new LinearLayout(this);inner.setBackground(EditorUi.background(0xff171b21));int ip=EditorUi.dp(this,6);inner.setPadding(ip,ip,ip,ip);
        body.addView(inner,new LinearLayout.LayoutParams(-1,-2));
        final String[] shapes={"TRIANGLE","SAW","SQUARE","PULSE","SINE","REVERSE SAW"};
        // OSCILLATOR BANK
        LinearLayout bank=moogSection("OSCILLATOR BANK",inner);
        final String[] tuneLabels={"OSC 1 RANGE","OSC 2 TUNE","OSC 3 TUNE"};
        for(int osc=0;osc<3;osc++){
            final int index=osc;
            LinearLayout line=new LinearLayout(this);line.setGravity(Gravity.CENTER_VERTICAL);bank.addView(line,new LinearLayout.LayoutParams(-1,-2));
            LinearLayout k=new LinearLayout(this);line.addView(k,new LinearLayout.LayoutParams(0,-2,1));
            if(osc==0)EditorUi.knob(k,tuneLabels[0],screen.analogOsc1Tune[l],-24,24," st",v->screen.setAnalogOsc1Tune(l,v));
            else EditorUi.knob(k,tuneLabels[osc],screen.analogControls[l][osc+2],-24,24," st",v->screen.setAnalogControl(l,index+2,v));
            LinearLayout right=EditorUi.column(this);line.addView(right,new LinearLayout.LayoutParams(0,-2,1));
            EditorUi.selectorCell(EditorUi.gridRow(right),"OSC "+(osc+1),shapes,screen.analogWaves[l][osc],v->screen.setAnalogWave(l,index,v));
            segmented(EditorUi.gridRow(right),"",new String[]{"OFF","ON"},screen.analogOscillatorEnabled[l][osc]?1:0,v->screen.setAnalogOption(l,index,v==1));
        }
        // MIXER
        LinearLayout mixer=moogSection("MIXER",inner);
        moogRow(mixer,new String[]{"OSC 1 LEVEL","OSC 2 LEVEL"},new float[]{0,0},new float[]{100,100},new String[]{" %"," %"},new float[]{screen.analogControls[l][0],screen.analogControls[l][1]},(i,v)->screen.setAnalogControl(l,i,v));
        moogRow(mixer,new String[]{"OSC 3 LEVEL","NOISE"},new float[]{0,0},new float[]{100,100},new String[]{" %"," %"},new float[]{screen.analogControls[l][2],screen.analogControls[l][5]},(i,v)->screen.setAnalogControl(l,i==0?2:5,v));
        moogRow(mixer,new String[]{"DRIVE"},new float[]{0},new float[]{100},new String[]{" %"},new float[]{screen.analogControls[l][16]},(i,v)->screen.setAnalogControl(l,16,v));
        segmented(EditorUi.gridRow(mixer),"NOISE",new String[]{"WHITE","PINK"},screen.analogPinkNoise[l]?1:0,v->screen.setAnalogOption(l,3,v==1));
        // MODIFIERS
        LinearLayout mods=moogSection("MODIFIERS",inner);
        moogRow(mods,new String[]{"EMPHASIS","CONTOUR AMT","KEY TRACK"},new float[]{0,0,0},new float[]{100,100,100},new String[]{" %"," %"," %"},new float[]{screen.analogControls[l][7],screen.analogControls[l][8],screen.analogControls[l][17]},(i,v)->screen.setAnalogControl(l,i==0?7:i==1?8:17,v));
        final float autoDecay=screen.analogExtra[l][1]>0?screen.analogExtra[l][1]:screen.analogControls[l][10]*2f;
        moogRow(mods,new String[]{"FLT ATTACK","FLT DECAY","FLT SUSTAIN"},new float[]{0,1,0},new float[]{2000,5000,100},new String[]{" ms"," ms"," %"},new float[]{screen.analogExtra[l][0],Math.min(5000f,autoDecay),screen.analogExtra[l][2]},(i,v)->screen.setAnalogExtra(l,i==0?0:i==1?1:2,v));
        moogRow(mods,new String[]{"AMP DECAY","AMP SUSTAIN"},new float[]{1,0},new float[]{5000,100},new String[]{" ms"," %"},new float[]{screen.analogControls[l][10],screen.analogControls[l][11]},(i,v)->screen.setAnalogControl(l,i==0?10:11,v));
        TextView hint=EditorUi.label(this,"CUTOFF, ATTACK e RELEASE: controles da camada, abaixo",8);hint.setTextColor(EditorUi.MUTED);mods.addView(hint,new LinearLayout.LayoutParams(-1,-2));
        // OUTPUT
        LinearLayout out=moogSection("OUTPUT",inner);
        moogRow(out,new String[]{"LFO RATE","LFO PITCH"},new float[]{.05f,0},new float[]{20,12},new String[]{" Hz"," st"},new float[]{screen.analogControls[l][13],screen.analogControls[l][14]},(i,v)->screen.setAnalogControl(l,13+i,v));
        moogRow(out,new String[]{"LFO FILTER","MOD WHEEL"},new float[]{0,0},new float[]{100,100},new String[]{" %"," %"},new float[]{screen.analogControls[l][15],screen.analogControls[l][18]},(i,v)->screen.setAnalogControl(l,15+i*3,v));
        moogRow(out,new String[]{"GLIDE"},new float[]{0},new float[]{2000},new String[]{" ms"},new float[]{screen.analogExtra[l][3]},(i,v)->screen.setAnalogExtra(l,3,v));
        segmented(EditorUi.gridRow(out),"VOICES",new String[]{"POLI","MONO / LEGATO"},screen.analogMonophonic[l]?1:0,v->screen.setAnalogOption(l,4,v==1));
        // presets row
        LinearLayout presets=EditorUi.gridRow(body);EditorUi.addButton(presets,"EXPORTAR PRESET",()->exportLayerPreset(l));EditorUi.addButton(presets,"IMPORTAR PRESET",()->importLayerPreset(l));
        // layer controls
        LinearLayout wrap=new LinearLayout(this);body.addView(wrap,new LinearLayout.LayoutParams(-1,-2));
        LinearLayout box=desktopBox("CONTROLES DA CAMADA",wrap);
        LinearLayout row=EditorUi.knobRow(box);
        layerMidiKnobs[l][0]=EditorUi.knob(row,"VOLUME",screen.layerVolumes[l]*100f,0,100," %",v->screen.setLearnedVolume(l,v/100f));
        EditorUi.knob(row,"ATTACK ms",screen.analogControls[l][9],1,2000," ms",v->screen.setAnalogControl(l,9,v));
        EditorUi.knob(row,"RELEASE ms",screen.analogControls[l][12],1,5000," ms",v->screen.setAnalogControl(l,12,v));
        layerMidiKnobs[l][1]=EditorUi.knob(row,"CUTOFF",screen.analogControls[l][6],0,100," %",v->screen.setAnalogControl(l,6,v));
        layerMidiKnobs[l][2]=EditorUi.knob(row,"REVERB",screen.layerReverb[l]*100f,0,100," %",v->screen.setLayerTone(l,screen.layerCutoff[l],v/100f,screen.layerCompMix[l],screen.layerChorus[l]));
        layerMidiKnobs[l][3]=EditorUi.knob(row,"COMP",screen.layerCompMix[l]*100f,0,100," %",v->screen.setLayerTone(l,screen.layerCutoff[l],screen.layerReverb[l],v/100f,screen.layerChorus[l]));
        Button modulation=EditorUi.button(this,"MODULATION DO TECLADO: "+(screen.modulationEnabled[l]?"ON":"OFF"),()->{});
        modulation.setOnClickListener(v->{boolean enabled=!screen.modulationEnabled[l];screen.setLayerModulationEnabled(l,enabled);modulation.setText("MODULATION DO TECLADO: "+(enabled?"ON":"OFF"));});
        body.addView(modulation,new LinearLayout.LayoutParams(-1,EditorUi.dp(this,40)));
    }
    private void renderLayerEditorPage(final int layer,EditorUi.Panel panel,int page,String[] items,int selected,
                                       PresetSelection selection,String secondaryLabel,Runnable secondaryAction){
        LinearLayout body=panel.body;body.removeAllViews();panel.scroll.setVerticalScrollBarEnabled(true);java.util.Arrays.fill(layerMidiKnobs[layer],null);String engine=screen.engineName(layer);boolean analog=engine.equals("ANALOG");int controlsPage=analog?2:1,effectsPage=analog?3:2,midiPage=analog?4:3;SharedPreferences prefs=getSharedPreferences("layers",MODE_PRIVATE);
        if(page==0&&("RHODES".equals(engine)||"HAMMOND".equals(engine))){
            if("RHODES".equals(engine))buildElectricPianoControls(layer,body);
            else buildHammondControls(layer,body,items,selected,ix->{selection.apply(ix);renderLayerEditorPage(layer,panel,0,items,ix,selection,secondaryLabel,secondaryAction);});
            panel.scroll.setVerticalScrollBarEnabled(false);panel.scroll.scrollTo(0,0);
            View instrument=body.getChildAt(0);
            LinearLayout presets=EditorUi.gridRow(body);EditorUi.addButton(presets,"EXPORTAR PRESET",()->exportLayerPreset(layer));EditorUi.addButton(presets,"IMPORTAR PRESET",()->importLayerPreset(layer));
            buildInstrumentLayerStrip(layer,body,"HAMMOND".equals(engine));
            panel.scroll.addOnLayoutChangeListener(new View.OnLayoutChangeListener(){public void onLayoutChange(View v,int left,int top,int right,int bottom,int ol,int ot,int oright,int ob){
                if(instrument.getParent()!=body){v.removeOnLayoutChangeListener(this);return;}
                int available=bottom-top;if(available<=0)return;
                int natural=Math.round((right-left)*("RHODES".equals(engine)?420f/1036:330f/1140));
                int reserved=presets.getMeasuredHeight()+body.getChildAt(2).getMeasuredHeight()+body.getPaddingTop()+body.getPaddingBottom();
                int h=Math.max(1,Math.min(natural,available-reserved));
                if(instrument.getLayoutParams().height!=h){instrument.getLayoutParams().height=h;instrument.requestLayout();}
            }});
            return;
        }
        if(page==0){
            if(analog&&panel.docked){buildMinimoogPanel(layer,panel,body,items,selected,selection);return;}
            final boolean plate=panel.docked&&("SF2".equals(engine)||"NPNO".equals(engine));
            if(plate)buildEngineFaceplate(layer,panel,engine,body,items,selected,selection,secondaryLabel,secondaryAction);
            if("DX7".equals(engine)){
                String path=prefs.getString("dx7_"+layer,"");boolean first=path.endsWith("_"+R.raw.dx7_bank_1+".syx"),second=path.endsWith("_"+R.raw.dx7_bank_2+".syx");
                String[] banks=first||second?new String[]{"Divine Masquerade 1","Divine Masquerade 2"}:new String[]{"Divine Masquerade 1","Divine Masquerade 2",prefs.getString("name_"+layer,"Banco importado")};
                EditorUi.selector(body,"BANCO DX7",banks,first?0:second?1:2,which->{if(which<2){panel.dialog.dismiss();activateBundledDx7(layer,which==0?R.raw.dx7_bank_1:R.raw.dx7_bank_2,which==0?"Divine Masquerade 1":"Divine Masquerade 2");openDx7Editor(layer);}});
            }else if("SF2".equals(engine)&&!plate){
                TextView loaded=EditorUi.label(this,screen.layerNames[layer],11);loaded.setGravity(Gravity.START|Gravity.CENTER_VERTICAL);loaded.setSingleLine(true);loaded.setEllipsize(android.text.TextUtils.TruncateAt.MIDDLE);body.addView(loaded,new LinearLayout.LayoutParams(-1,EditorUi.dp(this,22)));
            }
            if(!plate&&!("HAMMOND".equals(engine)&&panel.docked))EditorUi.selector(body,"TIMBRE",items,selected,which->{selection.apply(which);if(analog||"RHODES".equals(engine))renderLayerEditorPage(layer,panel,page,items,which,selection,secondaryLabel,secondaryAction);});
            LinearLayout source=EditorUi.gridRow(body);if(secondaryLabel!=null&&!plate&&!(panel.docked&&"TROCAR MOTOR".equals(secondaryLabel)))EditorUi.addButton(source,secondaryLabel,()->{panel.dialog.dismiss();secondaryAction.run();});if(!panel.docked&&(secondaryLabel==null||!secondaryLabel.equals("TROCAR MOTOR")))EditorUi.addButton(source,"TROCAR MOTOR",()->{panel.dialog.dismiss();panicAndChooseLayerSource(layer);});
            if(source.getChildCount()==0)body.removeView(source);
            if("HAMMOND".equals(engine))buildHammondControls(layer,body,panel.docked?items:null,selected,ix->{selection.apply(ix);renderLayerEditorPage(layer,panel,0,items,ix,selection,secondaryLabel,secondaryAction);});
            if("RHODES".equals(engine))buildElectricPianoControls(layer,body);
            if(analog)buildAnalogOscillatorControls(layer,body);
            if(!plate){LinearLayout presets=EditorUi.gridRow(body);EditorUi.addButton(presets,"EXPORTAR PRESET…",()->exportLayerPreset(layer));EditorUi.addButton(presets,"IMPORTAR PRESET…",()->importLayerPreset(layer));}
            if("NPNO".equals(engine)&&!plate){
                int eqMode=Math.max(0,prefs.getInt("nord_eq_mode_"+layer,-1));
                EditorUi.selector(body,"EQUALIZER",new String[]{"SOFT","MID","BRIGHT"},eqMode,which->{
                    prefs.edit().putInt("nord_eq_mode_"+layer,which).apply();
                    if(audioEngine!=null)audioEngine.setNordEqMode(layer,which);
                });
                EditorUi.addButton(EditorUi.gridRow(body),"BIBLIOTECA NPNO",()->{panel.dialog.dismiss();openNordEditor(layer);});
            }
            if (!analog && ("SF2".equals(engine) || "DX7".equals(engine) || "NPNO".equals(engine) || "NSMP".equals(engine))) {
                // Desktop layout: PARAMETROS GERAIS and CONTROLES DA CAMADA as two boxes side by side.
                LinearLayout rightBox=body;
                final boolean stacked=panel.docked&&("SF2".equals(engine)||"NPNO".equals(engine));
                if(panel.docked){
                    LinearLayout leftBox,wrapParams=new LinearLayout(this);wrapParams.setOrientation(LinearLayout.HORIZONTAL);body.addView(wrapParams,new LinearLayout.LayoutParams(-1,-2));
                    if(stacked){
                        // SF2 / NPNO desktop layout: general parameters full width, then the knob box full width.
                        if("SF2".equals(engine)){leftBox=desktopBox("PARAMETROS GERAIS",wrapParams);buildDockedGeneralParams(layer,leftBox,5);}
                        LinearLayout presetsRow=EditorUi.gridRow(body);
                        EditorUi.addButton(presetsRow,"EXPORTAR PRESET",()->exportLayerPreset(layer));EditorUi.addButton(presetsRow,"IMPORTAR PRESET",()->importLayerPreset(layer));
                        LinearLayout wrapKnobs=new LinearLayout(this);wrapKnobs.setOrientation(LinearLayout.HORIZONTAL);body.addView(wrapKnobs,new LinearLayout.LayoutParams(-1,-2));
                        rightBox=desktopBox("CONTROLES DA CAMADA",wrapKnobs);
                    }else{
                        leftBox=desktopBox("PARAMETROS GERAIS",wrapParams);rightBox=desktopBox("CONTROLES DA CAMADA",wrapParams);
                        buildDockedGeneralParams(layer,leftBox,3);
                    }
                }else{
                    TextView routing=EditorUi.label(this,"MIDI · MODO, CANAL E FAIXA",10);routing.setTextColor(EditorUi.MUTED);body.addView(routing);
                    buildRoutingControls(layer,body);
                    TextView quick=EditorUi.label(this,"CONTROLES DA LAYER",10);quick.setTextColor(EditorUi.MUTED);body.addView(quick);
                }
                // Same grid as the desktop CONTROLES DA CAMADA box (5 x 2 for SF2/NPNO, 4 x 2 for DX7).
                final boolean sf2Env="SF2".equals(engine);
                LinearLayout row=EditorUi.knobRow(rightBox);
                layerMidiKnobs[layer][0]=EditorUi.knob(row,"VOLUME",screen.layerVolumes[layer]*100f,0,100," %",v->screen.setLearnedVolume(layer,v/100f));
                EditorUi.knob(row,sf2Env?"ATTACK +ms":"ATTACK ms",screen.layerAttack[layer]*1000f,sf2Env?0f:.1f,100," ms",v->screen.setLayerEnvelope(layer,v/1000f,screen.layerRelease[layer]));
                EditorUi.knob(row,sf2Env?"RELEASE +ms":"RELEASE ms",screen.layerRelease[layer]*1000f,0f,"NPNO".equals(engine)?2000:100," ms",v->screen.setLayerEnvelope(layer,screen.layerAttack[layer],v/1000f));
                layerMidiKnobs[layer][1]=EditorUi.knob(row,"CUTOFF",screen.layerCutoff[layer],0,100," %",v->screen.setLayerTone(layer,v,screen.layerReverb[layer],screen.layerCompMix[layer],screen.layerChorus[layer]));
                if(stacked){
                    layerMidiKnobs[layer][2]=EditorUi.knob(row,"REVERB",screen.layerReverb[layer]*100f,0,100," %",v->screen.setLayerTone(layer,screen.layerCutoff[layer],v/100f,screen.layerCompMix[layer],screen.layerChorus[layer]));
                    row=EditorUi.knobRow(rightBox);
                    layerMidiKnobs[layer][3]=EditorUi.knob(row,"COMP",screen.layerCompMix[layer]*100f,0,100," %",v->screen.setLayerTone(layer,screen.layerCutoff[layer],screen.layerReverb[layer],v/100f,screen.layerChorus[layer]));
                    EditorUi.knob(row,"EQ LOW dB",screen.eqLow[layer],-18,18," dB",v->{screen.eqLow[layer]=v;applyLayerEqFromScreen(layer);});
                    EditorUi.knob(row,"EQ MID dB",screen.eqMid[layer],-18,18," dB",v->{screen.eqMid[layer]=v;applyLayerEqFromScreen(layer);});
                    EditorUi.knob(row,"EQ HIGH dB",screen.eqHigh[layer],-18,18," dB",v->{screen.eqHigh[layer]=v;applyLayerEqFromScreen(layer);});
                    EditorUi.knob(row,"GAIN MOTOR dB",screen.layerPreGainDb[layer],-18,18," dB",v->screen.setLayerPreGain(layer,v));
                }else{
                    row=EditorUi.knobRow(rightBox);
                    layerMidiKnobs[layer][2]=EditorUi.knob(row,"REVERB",screen.layerReverb[layer]*100f,0,100," %",v->screen.setLayerTone(layer,screen.layerCutoff[layer],v/100f,screen.layerCompMix[layer],screen.layerChorus[layer]));
                    layerMidiKnobs[layer][3]=EditorUi.knob(row,"COMP",screen.layerCompMix[layer]*100f,0,100," %",v->screen.setLayerTone(layer,screen.layerCutoff[layer],screen.layerReverb[layer],v/100f,screen.layerChorus[layer]));
                    EditorUi.knob(row,"CHORUS",screen.layerChorus[layer]*100,0,100," %",v->screen.setLayerTone(layer,screen.layerCutoff[layer],screen.layerReverb[layer],screen.layerCompMix[layer],v/100));
                    EditorUi.knob(row,"PAN",screen.layerPan[layer]*100,-100,100,"",v->screen.setLayerPan(layer,v/100));
                }
                if(!panel.docked){
                    EditorUi.selector(rightBox,"MUTE",new String[]{"SOM ATIVO","MUTE"},screen.silenced[layer]?1:0,i->setLayerSilenced(layer,i==1));
                    EditorUi.selector(rightBox,"SOLO",new String[]{"NORMAL","SOLO"},screen.solo[layer]?1:0,i->{screen.solo[layer]=i==1;prefs.edit().putBoolean("solo_"+layer,screen.solo[layer]).apply();screen.applyLayerGains();screen.invalidate();});
                }
            }
        }else if(analog&&page==1){
            buildAnalogFilterControls(layer,body);
        }else if(page==controlsPage){
            if("HAMMOND".equals(engine)||"ANALOG".equals(engine)){
                Button modulation=EditorUi.button(this,"MODULATION DO TECLADO: "+(screen.modulationEnabled[layer]?"ON":"OFF"),()->{});
                modulation.setOnClickListener(v->{boolean enabled=!screen.modulationEnabled[layer];screen.setLayerModulationEnabled(layer,enabled);modulation.setText("MODULATION DO TECLADO: "+(enabled?"ON":"OFF"));});
                body.addView(modulation,new LinearLayout.LayoutParams(-1,EditorUi.dp(this,44)));
            }
            LinearLayout row=EditorUi.knobRow(body);layerMidiKnobs[layer][0]=EditorUi.knob(row,"VOLUME",screen.layerVolumes[layer]*100f,0,100," %",v->screen.setLearnedVolume(layer,v/100f));
            boolean sf2Envelope="SF2".equals(engine);EditorUi.knob(row,sf2Envelope?"ATTACK +ms":"ATTACK ms",screen.layerAttack[layer]*1000f,sf2Envelope?0f:.1f,100," ms",v->screen.setLayerEnvelope(layer,v/1000f,screen.layerRelease[layer]));
            EditorUi.knob(row,sf2Envelope?"RELEASE +ms":"RELEASE ms",screen.layerRelease[layer]*1000f,sf2Envelope?0f:0f,"NPNO".equals(engine)?2000:100," ms",v->screen.setLayerEnvelope(layer,screen.layerAttack[layer],v/1000f));
            row=EditorUi.knobRow(body);layerMidiKnobs[layer][1]=EditorUi.knob(row,"CUTOFF",screen.layerCutoff[layer],0,100," %",v->screen.setLayerTone(layer,v,screen.layerReverb[layer],screen.layerCompMix[layer],screen.layerChorus[layer]));
            layerMidiKnobs[layer][2]=EditorUi.knob(row,"REVERB",screen.layerReverb[layer]*100f,0,100," %",v->screen.setLayerTone(layer,screen.layerCutoff[layer],v/100f,screen.layerCompMix[layer],screen.layerChorus[layer]));
            layerMidiKnobs[layer][3]=EditorUi.knob(row,"COMP",screen.layerCompMix[layer]*100f,0,100," %",v->screen.setLayerTone(layer,screen.layerCutoff[layer],screen.layerReverb[layer],v/100f,screen.layerChorus[layer]));
            row=EditorUi.knobRow(body);EditorUi.knob(row,"PAN",screen.layerPan[layer]*100,-100,100,"",v->screen.setLayerPan(layer,v/100));
            EditorUi.knob(row,"CHORUS",screen.layerChorus[layer]*100,0,100," %",v->screen.setLayerTone(layer,screen.layerCutoff[layer],screen.layerReverb[layer],screen.layerCompMix[layer],v/100));
            row=EditorUi.knobRow(body);EditorUi.knob(row,"EQ LOW dB",screen.eqLow[layer],-18,18," dB",v->screen.setLayerEq(layer,v,screen.eqMid[layer],screen.eqHigh[layer],screen.eqLowFreq[layer],screen.eqMidFreq[layer],screen.eqHighFreq[layer],screen.eqLowQ[layer],screen.eqMidQ[layer],screen.eqHighQ[layer],screen.eqHighPass[layer],screen.eqLowPass[layer]));
            EditorUi.knob(row,"EQ MID dB",screen.eqMid[layer],-18,18," dB",v->screen.setLayerEq(layer,screen.eqLow[layer],v,screen.eqHigh[layer],screen.eqLowFreq[layer],screen.eqMidFreq[layer],screen.eqHighFreq[layer],screen.eqLowQ[layer],screen.eqMidQ[layer],screen.eqHighQ[layer],screen.eqHighPass[layer],screen.eqLowPass[layer]));
            EditorUi.knob(row,"EQ HIGH dB",screen.eqHigh[layer],-18,18," dB",v->screen.setLayerEq(layer,screen.eqLow[layer],screen.eqMid[layer],v,screen.eqLowFreq[layer],screen.eqMidFreq[layer],screen.eqHighFreq[layer],screen.eqLowQ[layer],screen.eqMidQ[layer],screen.eqHighQ[layer],screen.eqHighPass[layer],screen.eqLowPass[layer]));
            EditorUi.selector(body,"MUTE",new String[]{"SOM ATIVO","MUTE"},screen.silenced[layer]?1:0,i->setLayerSilenced(layer,i==1));
            EditorUi.selector(body,"SOLO",new String[]{"NORMAL","SOLO"},screen.solo[layer]?1:0,i->{screen.solo[layer]=i==1;prefs.edit().putBoolean("solo_"+layer,screen.solo[layer]).apply();screen.applyLayerGains();screen.invalidate();});
        }else if(page==effectsPage){
            TextView note=EditorUi.label(this,"Ajuste os efeitos desta layer. Toque para abrir os parâmetros.",11);note.setTextColor(EditorUi.MUTED);body.addView(note,new LinearLayout.LayoutParams(-1,EditorUi.dp(this,26)));
            LinearLayout row=EditorUi.gridRow(body);EditorUi.addButton(row,"REVERB…",()->showEffectEditor(layer,"REVERB"));EditorUi.addButton(row,"COMP…",()->showEffectEditor(layer,"COMP"));
            row=EditorUi.gridRow(body);EditorUi.addButton(row,"CHORUS…",()->showEffectEditor(layer,"CHORUS"));EditorUi.addButton(row,"EQ…",()->showEffectEditor(layer,"EQ"));
        }else if(page==midiPage){
            if(panel.docked){LinearLayout wrapMidi=new LinearLayout(this);body.addView(wrapMidi,new LinearLayout.LayoutParams(-1,-2));buildDockedGeneralParams(layer,desktopBox("PARAMETROS GERAIS",wrapMidi),5);}
            else buildRoutingControls(layer,body);
            TextView heading=EditorUi.label(this,"MIDI LEARN · mapeamento por layer/alvo (CC + canal) · mova um controle por vez",10);heading.setTextColor(EditorUi.MUTED);heading.setGravity(Gravity.START|Gravity.CENTER_VERTICAL);body.addView(heading,new LinearLayout.LayoutParams(-1,EditorUi.dp(this,26)));
            String[] targets={"VOLUME","CUTOFF","REVERB","COMP","MUTE","TIMBRE ANTERIOR","PRÓXIMO TIMBRE"};
            for(int target=0;target<targets.length;target++){
                final int t=target;LinearLayout line=EditorUi.gridRow(body);TextView label=EditorUi.label(this,targets[t],10);label.setGravity(Gravity.START|Gravity.CENTER_VERTICAL);line.addView(label,new LinearLayout.LayoutParams(0,EditorUi.dp(this,44),1));
                final int layerIndex=layer,targetIndex=t;Button learnButton=EditorUi.button(this,layerLearnLabel(layerIndex,targetIndex),()->{});learnButton.setOnClickListener(v->toggleLayerMidiLearn(layerIndex,targetIndex,learnButton));line.addView(learnButton,new LinearLayout.LayoutParams(0,EditorUi.dp(this,44),1));
                EditorUi.addButton(line,"LIMPAR",()->clearLayerMidiLearn(layerIndex,targetIndex,learnButton));
            }
        }
        armKnobLearn(layer);
    }


    private final int[] effectsInlineView=new int[6];
    /** Desktop Conceito D tabs: SOM | ENVELOPE | MIDI | EFEITOS | VELOCIDADE (SF2, DX7 and NPNO layers). */
    private void renderDesktopStylePage(final int layer,final EditorUi.Panel panel,int page,String[] items,int selected,
                                        PresetSelection selection,String secondaryLabel,Runnable secondaryAction){
        EditorUi.knobScope="CAMADA "+(layer+1)+" · pág "+page;
        final LinearLayout body=panel.body;final String engine=screen.engineName(layer);
        if(page==0){renderLayerEditorPage(layer,panel,0,items,selected,selection,secondaryLabel,secondaryAction);return;}
        if(page==2){renderLayerEditorPage(layer,panel,3,items,selected,selection,secondaryLabel,secondaryAction);return;}
        body.removeAllViews();java.util.Arrays.fill(layerMidiKnobs[layer],null);
        if(page==1){
            final boolean sf2Envelope="SF2".equals(engine);
            final float maxRelease="NPNO".equals(engine)?2000f:100f;final LayerVelocity env=velocity();
            final EditorUi.EnvelopeGraph envelopeGraph=new EditorUi.EnvelopeGraph(this,screen.layerAttack[layer]*1000f,env.decayMs[layer],env.sustainPercent[layer],screen.layerRelease[layer]*1000f,100f,maxRelease);
            body.addView(envelopeGraph,new LinearLayout.LayoutParams(-1,EditorUi.dp(this,190)));
            final Runnable[] knobsRefresh={null};
            LinearLayout presetRow=EditorUi.gridRow(body);
            final String[][] adsrNames={{"PIANO NATURAL","PIANO SUAVE","PLUCK / STACCATO","ORGAO","STRINGS / CORDAS","PAD AMBIENTE"}};
            final float[][] adsrValues={{0,0,100,19},{4,260,72,28},{0,220,0,5},{0,0,100,5},{24,700,82,48},{62,1800,78,78}};
            String[] adsrChoices=new String[adsrNames[0].length+1];adsrChoices[0]="ESCOLHER PRESET";System.arraycopy(adsrNames[0],0,adsrChoices,1,adsrNames[0].length);
            EditorUi.selectorCell(presetRow,"",adsrChoices,0,i->{
                if(i==0)return;float[] v=adsrValues[i-1];
                // Desktop presets use its 0-100 attack/release scale; convert with the same laws.
                double attackSeconds=v[0]<=50?v[0]*.001:.05*Math.pow(40.0,(v[0]-50)/50.0);
                double releaseSeconds=v[3]<=50?Math.max(.005,v[3]*.01):.5*Math.pow(20.0,(v[3]-50)/50.0);
                float attackMs=(float)Math.min(100.0,attackSeconds*1000.0),releaseMs=(float)Math.min((double)maxRelease,releaseSeconds*1000.0);
                screen.setLayerEnvelope(layer,attackMs/1000f,releaseMs/1000f);env.decayMs[layer]=v[1];env.sustainPercent[layer]=v[2];env.save(layer);env.apply(audioEngine,layer);
                renderDesktopStylePage(layer,panel,1,items,selected,selection,secondaryLabel,secondaryAction);
            });
            EditorUi.addButton(presetRow,"SALVAR CONFIG",()->{getSharedPreferences("adsr_saved",MODE_PRIVATE).edit().putFloat("attack",screen.layerAttack[layer]).putFloat("release",screen.layerRelease[layer]).putFloat("decay",env.decayMs[layer]).putFloat("sustain",env.sustainPercent[layer]).apply();android.widget.Toast.makeText(this,"Configuração ADSR salva",android.widget.Toast.LENGTH_SHORT).show();});
            EditorUi.addButton(presetRow,"CARREGAR CONFIG",()->{SharedPreferences saved=getSharedPreferences("adsr_saved",MODE_PRIVATE);
                if(!saved.contains("attack")){android.widget.Toast.makeText(this,"Nenhuma configuração salva",android.widget.Toast.LENGTH_SHORT).show();return;}
                screen.setLayerEnvelope(layer,saved.getFloat("attack",0f),saved.getFloat("release",.05f));env.decayMs[layer]=saved.getFloat("decay",0f);env.sustainPercent[layer]=saved.getFloat("sustain",100f);env.save(layer);env.apply(audioEngine,layer);
                renderDesktopStylePage(layer,panel,1,items,selected,selection,secondaryLabel,secondaryAction);});
            LinearLayout row=EditorUi.knobRow(body);
            EditorUi.knob(row,sf2Envelope?"ATTACK +ms":"ATTACK ms",screen.layerAttack[layer]*1000f,sf2Envelope?0f:.1f,100," ms",v->{screen.setLayerEnvelope(layer,v/1000f,screen.layerRelease[layer]);envelopeGraph.set(v,env.decayMs[layer],env.sustainPercent[layer],screen.layerRelease[layer]*1000f);});
            EditorUi.knob(row,"DECAY ms",env.decayMs[layer],0,5000," ms",v->{env.decayMs[layer]=v;env.save(layer);env.apply(audioEngine,layer);envelopeGraph.set(screen.layerAttack[layer]*1000f,v,env.sustainPercent[layer],screen.layerRelease[layer]*1000f);});
            EditorUi.knob(row,"SUSTAIN %",env.sustainPercent[layer],0,100," %",v->{env.sustainPercent[layer]=v;env.save(layer);env.apply(audioEngine,layer);envelopeGraph.set(screen.layerAttack[layer]*1000f,env.decayMs[layer],v,screen.layerRelease[layer]*1000f);});
            EditorUi.knob(row,sf2Envelope?"RELEASE +ms":"RELEASE ms",screen.layerRelease[layer]*1000f,0f,maxRelease," ms",v->{screen.setLayerEnvelope(layer,screen.layerAttack[layer],v/1000f);envelopeGraph.set(screen.layerAttack[layer]*1000f,env.decayMs[layer],env.sustainPercent[layer],v);});
        }else if(page==3){
            // Desktop EFEITOS page: EDITAR buttons, PRESET row, EXPORTAR/IMPORTAR row, then the effect editor.
            final boolean nordEngine="NPNO".equals(engine);
            final String[] effects=nordEngine?new String[]{"REVERB","COMP","EQ","CHORUS"}:new String[]{"REVERB","COMP","CHORUS","EQ"};
            int shownIndex=Math.max(0,Math.min(effects.length-1,effectsInlineView[layer]));
            final String shownEffect=effects[shownIndex];
            LinearLayout picker=EditorUi.gridRow(body);
            for(int i=0;i<effects.length;i++){
                final int index=i;
                Button b=EditorUi.button(this,"EDITAR "+effects[i],()->{effectsInlineView[layer]=index;renderDesktopStylePage(layer,panel,3,items,selected,selection,secondaryLabel,secondaryAction);});
                b.setBackground(i==shownIndex?EditorUi.outlined(EditorUi.FIELD,EditorUi.ACCENT,2,this):EditorUi.outlined(EditorUi.SURFACE,EditorUi.BORDER,1,this));
                LinearLayout.LayoutParams p=new LinearLayout.LayoutParams(0,EditorUi.dp(this,44),1);p.setMargins(2,1,2,1);picker.addView(b,p);
            }
            final String[] presetNames=effectPresetNames(shownEffect);
            if(presetNames.length>0){
                String[] choices=new String[presetNames.length+1];choices[0]="ESCOLHA UM PRESET";System.arraycopy(presetNames,0,choices,1,presetNames.length);
                EditorUi.selector(body,"PRESET",choices,0,which->{if(which>0){applyEffectPreset(layer,shownEffect,which-1);renderDesktopStylePage(layer,panel,3,items,selected,selection,secondaryLabel,secondaryAction);}});
            }
            LinearLayout fileRow=EditorUi.gridRow(body);
            EditorUi.addButton(fileRow,"EXPORTAR PRESET",()->exportEffectPreset(layer,shownEffect));EditorUi.addButton(fileRow,"IMPORTAR PRESET",()->importEffectPreset(layer,shownEffect));
            LinearLayout host=EditorUi.column(this);host.setBackground(EditorUi.outlined(EditorUi.PANEL,EditorUi.ACCENT,1,this));host.setPadding(EditorUi.dp(this,8),EditorUi.dp(this,6),EditorUi.dp(this,8),EditorUi.dp(this,6));
            LinearLayout.LayoutParams hp=new LinearLayout.LayoutParams(-1,-2);hp.setMargins(2,EditorUi.dp(this,6),2,0);body.addView(host,hp);
            renderEffectEditorBody(layer,shownEffect,host,0,()->renderDesktopStylePage(layer,panel,3,items,selected,selection,secondaryLabel,secondaryAction),()->{});
        }else{
            // VELOCIDADE like the desktop: curve preset, shaped curve (MIN / MAX / INCLINAÇÃO), reset/save/load, timbre floor and last hit.
            final boolean nord="NPNO".equals(engine);final LayerVelocity lv=velocity();
            final EffectGraphs.VelocityDraw[] drawPadHolder=new EffectGraphs.VelocityDraw[1];
            final Runnable drawPadReset=()->{if(drawPadHolder[0]!=null)drawPadHolder[0].linear();};
            final String[] curveNames=nord?new String[]{"LINEAR","SUAVE","FORTE","ADAPTATIVA","AJUSTAR CURVA"}:new String[]{"LINEAR","SUAVE","FORTE","AJUSTAR CURVA"};
            final SharedPreferences velocityProfile=getSharedPreferences("nord_velocity",MODE_PRIVATE);final String velocityKey=nord?nordVelocityProfileKey():"";
            final int userCurve=nord?4:3;
            int currentCurve=screen.routeVelocity[layer];int currentIndex=currentCurve==4?userCurve:Math.min(currentCurve,curveNames.length-1);
            final EditorUi.VelocityGraph velocityGraph=new EditorUi.VelocityGraph(this,currentCurve,velocityProfile.getInt(velocityKey+"soft",0),velocityProfile.getInt(velocityKey+"mid",0),velocityProfile.getInt(velocityKey+"hard",0));
            final Runnable refreshGraph=()->velocityGraph.setCurve(screen.routeVelocity[layer],velocityProfile.getInt(velocityKey+"soft",0),velocityProfile.getInt(velocityKey+"mid",0),velocityProfile.getInt(velocityKey+"hard",0),lv.outMin[layer],lv.outMax[layer],lv.slope[layer]);
            refreshGraph.run();
            final Runnable commit=()->{lv.save(layer);lv.apply(audioEngine,layer);refreshGraph.run();};
            final Runnable useUserCurve=()->{screen.setLayerRouting(layer,screen.routeChannel[layer],screen.routeOctave[layer],4,screen.routeSustain[layer]);commit.run();};
            LinearLayout curveRow=EditorUi.gridRow(body);
            EditorUi.selectorCell(curveRow,"CURVAS / PRESETS",curveNames,currentIndex,i->{
                if(i==userCurve){useUserCurve.run();return;}
                if(nord&&i==3&&!velocityProfile.contains(velocityKey+"soft")){startNordVelocityCalibration(layer);return;}
                screen.setLayerRouting(layer,screen.routeChannel[layer],screen.routeOctave[layer],i,screen.routeSustain[layer]);commit.run();
            });
            Button useCurve=EditorUi.button(this,"USAR ESTA CURVA",useUserCurve);
            LinearLayout.LayoutParams ucp=new LinearLayout.LayoutParams(EditorUi.dp(this,170),EditorUi.dp(this,44));ucp.gravity=Gravity.BOTTOM;curveRow.addView(useCurve,ucp);
            body.addView(velocityGraph,new LinearLayout.LayoutParams(-1,EditorUi.dp(this,190)));
            // Hand-drawn curve, like the Windows/Mac version: whatever is drawn here becomes the layer's velocity curve.
            final EffectGraphs.VelocityDraw drawPad=new EffectGraphs.VelocityDraw(this);drawPad.set(lv.custom[layer]);drawPadHolder[0]=drawPad;
            drawPad.listener=table->{lv.setCustom(layer,table);screen.setLayerRouting(layer,screen.routeChannel[layer],screen.routeOctave[layer],4,screen.routeSustain[layer]);commit.run();};
            LinearLayout.LayoutParams drawParams=new LinearLayout.LayoutParams(-1,EditorUi.dp(this,230));drawParams.topMargin=EditorUi.dp(this,6);
            body.addView(drawPad,drawParams);
            addSeekRow(body,"MIN",1,127,lv.outMin[layer],v->{lv.setCustom(layer,null);drawPadReset.run();lv.outMin[layer]=Math.min(v,lv.outMax[layer]);if(screen.routeVelocity[layer]!=4)useUserCurve.run();else commit.run();});
            addSeekRow(body,"MAX",1,127,lv.outMax[layer],v->{lv.setCustom(layer,null);drawPadReset.run();lv.outMax[layer]=Math.max(v,lv.outMin[layer]);if(screen.routeVelocity[layer]!=4)useUserCurve.run();else commit.run();});
            addSeekRow(body,"INCLINAÇÃO",-100,100,Math.round(lv.slope[layer]),v->{lv.setCustom(layer,null);drawPadReset.run();lv.slope[layer]=v;if(screen.routeVelocity[layer]!=4)useUserCurve.run();else commit.run();});
            LinearLayout curveFiles=EditorUi.gridRow(body);
            EditorUi.addButton(curveFiles,"RESET LINEAR",()->{lv.resetCurve(layer);screen.setLayerRouting(layer,screen.routeChannel[layer],screen.routeOctave[layer],0,screen.routeSustain[layer]);commit.run();renderDesktopStylePage(layer,panel,4,items,selected,selection,secondaryLabel,secondaryAction);});
            EditorUi.addButton(curveFiles,"SALVAR CURVA",()->{getSharedPreferences("velocity_saved",MODE_PRIVATE).edit().putInt("min",lv.outMin[layer]).putInt("max",lv.outMax[layer]).putFloat("slope",lv.slope[layer]).apply();android.widget.Toast.makeText(this,"Curva salva",android.widget.Toast.LENGTH_SHORT).show();});
            EditorUi.addButton(curveFiles,"CARREGAR CURVA",()->{SharedPreferences saved=getSharedPreferences("velocity_saved",MODE_PRIVATE);
                if(!saved.contains("min")){android.widget.Toast.makeText(this,"Nenhuma curva salva",android.widget.Toast.LENGTH_SHORT).show();return;}
                lv.outMin[layer]=saved.getInt("min",1);lv.outMax[layer]=saved.getInt("max",127);lv.slope[layer]=saved.getFloat("slope",0f);useUserCurve.run();
                renderDesktopStylePage(layer,panel,4,items,selected,selection,secondaryLabel,secondaryAction);});
            if(nord){
                addSeekRow(body,"PISO DE TIMBRE (NPNO)",1,127,lv.timbreFloor[layer],v->{lv.timbreFloor[layer]=v;commit.run();});
                EditorUi.addButton(EditorUi.gridRow(body),"CALIBRAR VELOCIDADE DO TECLADO",()->startNordVelocityCalibration(layer));
            }
            final TextView lastHit=EditorUi.label(this,"ULTIMO TOQUE: toque uma nota para ver a velocity",11);lastHit.setGravity(Gravity.START|Gravity.CENTER_VERTICAL);
            body.addView(lastHit,new LinearLayout.LayoutParams(-1,EditorUi.dp(this,30)));
            final Runnable[] refreshHit={null};
            refreshHit[0]=()->{if(!lastHit.isAttachedToWindow())return;if(lastIncomingVelocity>0)lastHit.setText("ULTIMO TOQUE: velocity "+lastIncomingVelocity);lastHit.postDelayed(refreshHit[0],250);};
            lastHit.post(refreshHit[0]);
        }
        armKnobLearn(layer);
    }

    /** Labelled SeekBar with a numeric readout; amber like the other sliders. */
    private void addSeekRow(LinearLayout parent,String caption,int min,int max,int value,java.util.function.IntConsumer onChange){
        LinearLayout row=new LinearLayout(this);row.setGravity(Gravity.CENTER_VERTICAL);
        TextView title=EditorUi.label(this,caption,10);title.setGravity(Gravity.START|Gravity.CENTER_VERTICAL);row.addView(title,new LinearLayout.LayoutParams(EditorUi.dp(this,110),EditorUi.dp(this,40)));
        SeekBar bar=new SeekBar(this);bar.setMax(max-min);bar.setProgress(Math.max(0,Math.min(max-min,value-min)));
        bar.setProgressTintList(android.content.res.ColorStateList.valueOf(EditorUi.ACCENT));bar.setThumbTintList(android.content.res.ColorStateList.valueOf(EditorUi.ACCENT));
        row.addView(bar,new LinearLayout.LayoutParams(0,EditorUi.dp(this,40),1));
        final TextView readout=EditorUi.label(this,String.valueOf(value),11);readout.setBackground(EditorUi.background(EditorUi.FIELD));row.addView(readout,new LinearLayout.LayoutParams(EditorUi.dp(this,56),EditorUi.dp(this,32)));
        bar.setOnSeekBarChangeListener(new SeekBar.OnSeekBarChangeListener(){
            public void onProgressChanged(SeekBar b,int progress,boolean fromUser){readout.setText(String.valueOf(progress+min));if(fromUser)onChange.accept(progress+min);}
            public void onStartTrackingTouch(SeekBar b){}public void onStopTrackingTouch(SeekBar b){}});
        parent.addView(row,new LinearLayout.LayoutParams(-1,-2));
    }
    private void applyLayerEqFromScreen(int layer){
        screen.setLayerEq(layer,screen.eqLow[layer],screen.eqMid[layer],screen.eqHigh[layer],screen.eqLowFreq[layer],screen.eqMidFreq[layer],screen.eqHighFreq[layer],screen.eqLowQ[layer],screen.eqMidQ[layer],screen.eqHighQ[layer],screen.eqHighPass[layer],screen.eqLowPass[layer]);
    }
    /** Small caption + button cell, matching the compact selector cells. */
    private void buttonCell(LinearLayout row,String caption,String text,Runnable action){
        LinearLayout cell=EditorUi.column(this);cell.setPadding(EditorUi.dp(this,2),EditorUi.dp(this,1),EditorUi.dp(this,2),EditorUi.dp(this,1));
        TextView title=EditorUi.label(this,caption,8);title.setGravity(Gravity.START|Gravity.CENTER_VERTICAL);cell.addView(title,new LinearLayout.LayoutParams(-1,EditorUi.dp(this,14)));
        Button b=EditorUi.button(this,text,action);b.setTextSize(10);b.setMinHeight(EditorUi.dp(this,32));b.setMinimumHeight(EditorUi.dp(this,32));
        cell.addView(b,new LinearLayout.LayoutParams(-1,EditorUi.dp(this,32)));
        LinearLayout.LayoutParams cp=new LinearLayout.LayoutParams(0,-2,1);cp.setMargins(2,1,2,1);row.addView(cell,cp);
    }
    /** Desktop PARAMETROS GERAIS box: compact cells in rows of {@code columns}. */
    private void buildDockedGeneralParams(final int l,LinearLayout box,int columns){
        final LayerVelocity lv=velocity();final boolean nord="NPNO".equals(screen.engineName(l));
        final java.util.ArrayList<java.util.function.Consumer<LinearLayout>> cells=new java.util.ArrayList<>();
        final String[] modes={"POLI","MONO LEGATO","PORTAMENTO"};
        cells.add(r->EditorUi.selectorCell(r,"MODO",modes,screen.routeMode[l],i->screen.setLayerRouting(l,screen.routeChannel[l],screen.routeOctave[l],screen.routeVelocity[l],screen.routeSustain[l],i)));
        cells.add(r->EditorUi.selectorCell(r,"SUSTAIN",new String[]{"SUSTAIN ON","SUSTAIN OFF"},screen.routeSustain[l]?0:1,i->screen.setLayerRouting(l,screen.routeChannel[l],screen.routeOctave[l],screen.routeVelocity[l],i==0)));
        final String[] channels=new String[17];channels[0]="MIDI OMNI";for(int i=1;i<17;i++)channels[i]="MIDI CH "+i;
        cells.add(r->EditorUi.selectorCell(r,"CANAL MIDI",channels,screen.routeChannel[l]+1,i->screen.setLayerRouting(l,i-1,screen.routeOctave[l],screen.routeVelocity[l],screen.routeSustain[l])));
        cells.add(r->buttonCell(r,"ENTRADA MIDI",selectedMidiName==null||selectedMidiName.isEmpty()?"TODOS OS CONTROLADORES":selectedMidiName,this::showMidiDeviceChooser));
        final String[] octaves={"-4 OIT","-3 OIT","-2 OIT","-1 OIT","0 OIT","+1 OIT","+2 OIT","+3 OIT","+4 OIT"};
        cells.add(r->EditorUi.selectorCell(r,"OITAVA",octaves,screen.routeOctave[l]+4,i->screen.setLayerRouting(l,screen.routeChannel[l],i-4,screen.routeVelocity[l],screen.routeSustain[l])));
        final String[] curves=nord?new String[]{"LINEAR","SUAVE","FORTE","ADAPTATIVA","AJUSTAR CURVA"}:new String[]{"LINEAR","SUAVE","FORTE","AJUSTAR CURVA"};final int userIndex=nord?4:3;
        cells.add(r->EditorUi.selectorCell(r,"VELOCIDADE",curves,screen.routeVelocity[l]==4?userIndex:Math.min(screen.routeVelocity[l],curves.length-1),i->{
            if(nord&&i==3&&!getSharedPreferences("nord_velocity",MODE_PRIVATE).contains(nordVelocityProfileKey()+"soft")){startNordVelocityCalibration(l);return;}
            screen.setLayerRouting(l,screen.routeChannel[l],screen.routeOctave[l],i==userIndex?4:i,screen.routeSustain[l]);lv.apply(audioEngine,l);}));
        cells.add(r->buttonCell(r,"SENSIBILIDADE",lv.sensitivityOff[l]?"SENSIBILIDADE DESLIGADA":"DESLIGAR SENSIBILIDADE",()->{}));
        final String[] noteNames=new String[128];final String[] pitch={"C","C#","D","D#","E","F","F#","G","G#","A","A#","B"};
        for(int n=0;n<128;n++)noteNames[n]=pitch[n%12]+(n/12-1);
        cells.add(r->EditorUi.selectorCell(r,"NOTA BAIXA",noteNames,lv.noteLow[l],i->{lv.noteLow[l]=i;if(lv.noteHigh[l]<i)lv.noteHigh[l]=i;lv.save(l);screen.applyLayerRouting(l);}));
        cells.add(r->EditorUi.selectorCell(r,"NOTA ALTA",noteNames,lv.noteHigh[l],i->{lv.noteHigh[l]=i;if(lv.noteLow[l]>i)lv.noteLow[l]=i;lv.save(l);screen.applyLayerRouting(l);}));
        final String[] velValues=new String[127];for(int v=0;v<127;v++)velValues[v]=String.valueOf(v+1);
        final String[] polyNames={"16 VOZES","32 VOZES","64 VOZES","128 VOZES"};final int[] polyValues={16,32,64,128};
        cells.add(r->{int cur=getSharedPreferences("layers",MODE_PRIVATE).getInt("poly_"+l,128),idx=3;for(int i=0;i<polyValues.length;i++)if(polyValues[i]==cur)idx=i;
            EditorUi.selectorCell(r,"POLIFONIA",polyNames,idx,i->{getSharedPreferences("layers",MODE_PRIVATE).edit().putInt("poly_"+l,polyValues[i]).apply();applyLayerPolyphony(l);});});
        cells.add(r->EditorUi.selectorCell(r,"VEL. MIN",velValues,lv.low[l]-1,i->{lv.low[l]=i+1;if(lv.high[l]<lv.low[l])lv.high[l]=lv.low[l];lv.save(l);lv.apply(audioEngine,l);}));
        cells.add(r->EditorUi.selectorCell(r,"VEL. MAX",velValues,lv.high[l]-1,i->{lv.high[l]=i+1;if(lv.low[l]>lv.high[l])lv.low[l]=lv.high[l];lv.save(l);lv.apply(audioEngine,l);}));
        LinearLayout row=null;
        for(int i=0;i<cells.size();i++){
            if(i%columns==0)row=EditorUi.gridRow(box);
            cells.get(i).accept(row);
        }
        // The sensitivity cell is a toggle: wire its click after the button exists.
        for(int i=0;i<box.getChildCount();i++){
            View child=box.getChildAt(i);
            if(child instanceof LinearLayout)for(int j=0;j<((LinearLayout)child).getChildCount();j++){
                View cell=((LinearLayout)child).getChildAt(j);
                if(cell instanceof LinearLayout&&((LinearLayout)cell).getChildCount()==2&&((LinearLayout)cell).getChildAt(1) instanceof Button){
                    final Button b=(Button)((LinearLayout)cell).getChildAt(1);
                    CharSequence t=b.getText();
                    if(t!=null&&t.toString().contains("SENSIBILIDADE"))b.setOnClickListener(v->{lv.sensitivityOff[l]=!lv.sensitivityOff[l];lv.save(l);lv.apply(audioEngine,l);b.setText(lv.sensitivityOff[l]?"SENSIBILIDADE DESLIGADA":"DESLIGAR SENSIBILIDADE");});
                }
            }
        }
    }
    /** Rounded section box with a small caption, used by the docked inspector like the desktop panels. */
    private void buildDockedLayerBox(int layer,LinearLayout body){
        LinearLayout wrap=new LinearLayout(this);wrap.setOrientation(LinearLayout.HORIZONTAL);body.addView(wrap,new LinearLayout.LayoutParams(-1,-2));
        LinearLayout box=desktopBox("CONTROLES DA CAMADA",wrap);
        LinearLayout row=EditorUi.knobRow(box);
        layerMidiKnobs[layer][0]=EditorUi.knob(row,"VOLUME",screen.layerVolumes[layer]*100f,0,100," %",v->screen.setLearnedVolume(layer,v/100f));
        EditorUi.knob(row,"ATTACK ms",screen.layerAttack[layer]*1000f,.1f,100," ms",v->screen.setLayerEnvelope(layer,v/1000f,screen.layerRelease[layer]));
        EditorUi.knob(row,"RELEASE ms",screen.layerRelease[layer]*1000f,0f,2000," ms",v->screen.setLayerEnvelope(layer,screen.layerAttack[layer],v/1000f));
        layerMidiKnobs[layer][1]=EditorUi.knob(row,"CUTOFF",screen.layerCutoff[layer],0,100," %",v->screen.setLayerTone(layer,v,screen.layerReverb[layer],screen.layerCompMix[layer],screen.layerChorus[layer]));
        row=EditorUi.knobRow(box);
        layerMidiKnobs[layer][2]=EditorUi.knob(row,"REVERB",screen.layerReverb[layer]*100f,0,100," %",v->screen.setLayerTone(layer,screen.layerCutoff[layer],v/100f,screen.layerCompMix[layer],screen.layerChorus[layer]));
        layerMidiKnobs[layer][3]=EditorUi.knob(row,"COMP",screen.layerCompMix[layer]*100f,0,100," %",v->screen.setLayerTone(layer,screen.layerCutoff[layer],screen.layerReverb[layer],v/100f,screen.layerChorus[layer]));
        EditorUi.knob(row,"CHORUS",screen.layerChorus[layer]*100,0,100," %",v->screen.setLayerTone(layer,screen.layerCutoff[layer],screen.layerReverb[layer],screen.layerCompMix[layer],v/100));
        EditorUi.knob(row,"PAN",screen.layerPan[layer]*100,-100,100,"",v->screen.setLayerPan(layer,v/100));
        LinearLayout ms=EditorUi.gridRow(box);
        EditorUi.selectorCell(ms,"MUTE",new String[]{"SOM ATIVO","MUTE"},screen.silenced[layer]?1:0,i->setLayerSilenced(layer,i==1));
        EditorUi.selectorCell(ms,"SOLO",new String[]{"NORMAL","SOLO"},screen.solo[layer]?1:0,i->{screen.solo[layer]=i==1;getSharedPreferences("layers",MODE_PRIVATE).edit().putBoolean("solo_"+layer,screen.solo[layer]).apply();screen.applyLayerGains();screen.invalidate();});
    }
    private LinearLayout desktopBox(String title,LinearLayout parent){
        LinearLayout box=EditorUi.column(this);box.setBackground(EditorUi.background(EditorUi.SURFACE));
        int pad=EditorUi.dp(this,8);box.setPadding(pad,pad,pad,pad);
        TextView caption=EditorUi.label(this,title,10);caption.setGravity(Gravity.START);caption.setTypeface(android.graphics.Typeface.DEFAULT,android.graphics.Typeface.BOLD);
        if(!title.isEmpty())box.addView(caption,new LinearLayout.LayoutParams(-1,EditorUi.dp(this,24)));
        LinearLayout.LayoutParams lp=new LinearLayout.LayoutParams(0,-2,1);lp.setMargins(EditorUi.dp(this,3),EditorUi.dp(this,6),EditorUi.dp(this,3),EditorUi.dp(this,4));
        parent.addView(box,lp);return box;
    }
    private void buildRoutingControls(int layer,LinearLayout body){
        final int l=layer;final int channelSelection=screen.routeChannel[l]+1;LinearLayout row=EditorUi.gridRow(body);
        String[] channels=new String[17];channels[0]="OMNI";for(int i=1;i<17;i++)channels[i]="CH "+i;
        EditorUi.selectorCell(row,"CANAL MIDI",channels,channelSelection,i->screen.setLayerRouting(l,i-1,screen.routeOctave[l],screen.routeVelocity[l],screen.routeSustain[l]));
        String[] octaves={"−4","−3","−2","−1","0","+1","+2","+3","+4"};EditorUi.selectorCell(row,"OITAVA",octaves,screen.routeOctave[l]+4,i->screen.setLayerRouting(l,screen.routeChannel[l],i-4,screen.routeVelocity[l],screen.routeSustain[l]));
        row=EditorUi.gridRow(body);String[] modes={"POLIFÔNICO","MONO LEGATO","PORTAMENTO"};EditorUi.selectorCell(row,"MODO",modes,screen.routeMode[l],i->screen.setLayerRouting(l,screen.routeChannel[l],screen.routeOctave[l],screen.routeVelocity[l],screen.routeSustain[l],i));
        boolean nord="NPNO".equals(screen.engineName(l));
        String[] velocity=nord?new String[]{"LINEAR","SUAVE","FORTE","ADAPTATIVA","AJUSTAR CURVA"}:new String[]{"LINEAR","SUAVE","FORTE","AJUSTAR CURVA"};final int userCurveIndex=nord?4:3;
        EditorUi.selectorCell(row,"VELOCIDADE",velocity,screen.routeVelocity[l]==4?userCurveIndex:Math.min(screen.routeVelocity[l],velocity.length-1),i->{
            if(nord&&i==3&&!getSharedPreferences("nord_velocity",MODE_PRIVATE).contains(nordVelocityProfileKey()+"soft"))startNordVelocityCalibration(l);
            else{screen.setLayerRouting(l,screen.routeChannel[l],screen.routeOctave[l],i==userCurveIndex?4:i,screen.routeSustain[l]);velocity().apply(audioEngine,l);}
        });
        EditorUi.selectorCell(row,"SUSTAIN",new String[]{"LIGADO","DESLIGADO"},screen.routeSustain[l]?0:1,i->screen.setLayerRouting(l,screen.routeChannel[l],screen.routeOctave[l],screen.routeVelocity[l],i==0));
        // Desktop PARAMETROS GERAIS extras: sensitivity off, key split and the incoming velocity gate.
        final LayerVelocity lv=velocity();
        LinearLayout sensRow=EditorUi.gridRow(body);
        final Button sensitivity=EditorUi.button(this,lv.sensitivityOff[l]?"SENSIBILIDADE: DESLIGADA":"DESLIGAR SENSIBILIDADE",()->{});
        sensitivity.setOnClickListener(v->{lv.sensitivityOff[l]=!lv.sensitivityOff[l];lv.save(l);lv.apply(audioEngine,l);sensitivity.setText(lv.sensitivityOff[l]?"SENSIBILIDADE: DESLIGADA":"DESLIGAR SENSIBILIDADE");});
        sensRow.addView(sensitivity,new LinearLayout.LayoutParams(0,EditorUi.dp(this,44),1));
        String[] noteNames=new String[128];String[] pitch={"C","C#","D","D#","E","F","F#","G","G#","A","A#","B"};
        for(int n=0;n<128;n++)noteNames[n]=pitch[n%12]+(n/12-1);
        LinearLayout noteRow=EditorUi.gridRow(body);
        EditorUi.selectorCell(noteRow,"NOTA BAIXA",noteNames,lv.noteLow[l],i->{lv.noteLow[l]=i;if(lv.noteHigh[l]<i)lv.noteHigh[l]=i;lv.save(l);screen.applyLayerRouting(l);});
        EditorUi.selectorCell(noteRow,"NOTA ALTA",noteNames,lv.noteHigh[l],i->{lv.noteHigh[l]=i;if(lv.noteLow[l]>i)lv.noteLow[l]=i;lv.save(l);screen.applyLayerRouting(l);});
        String[] velValues=new String[127];for(int v=0;v<127;v++)velValues[v]=String.valueOf(v+1);
        LinearLayout gateRow=EditorUi.gridRow(body);
        EditorUi.selectorCell(gateRow,"VEL. MIN",velValues,lv.low[l]-1,i->{lv.low[l]=i+1;if(lv.high[l]<lv.low[l])lv.high[l]=lv.low[l];lv.save(l);lv.apply(audioEngine,l);});
        EditorUi.selectorCell(gateRow,"VEL. MAX",velValues,lv.high[l]-1,i->{lv.high[l]=i+1;if(lv.low[l]>lv.high[l])lv.low[l]=lv.high[l];lv.save(l);lv.apply(audioEngine,l);});
        if(nord)EditorUi.addButton(EditorUi.gridRow(body),"CALIBRAR VELOCIDADE DO TECLADO",()->startNordVelocityCalibration(l));
        row=EditorUi.gridRow(body);TextView device=EditorUi.label(this,screen.midiStatus,9);device.setTextColor(EditorUi.MUTED);device.setGravity(Gravity.CENTER_VERTICAL|Gravity.START);row.addView(device,new LinearLayout.LayoutParams(0,EditorUi.dp(this,32),2));EditorUi.addButton(row,"ESCOLHER ENTRADA MIDI",this::showMidiDeviceChooser);
        TextView selected=EditorUi.label(this,"ENTRADA: "+selectedMidiName+" · porta "+selectedMidiPort+" ("+selectedMidiPortName+")",9);selected.setGravity(Gravity.CENTER_VERTICAL|Gravity.START);selected.setSingleLine(true);selected.setEllipsize(android.text.TextUtils.TruncateAt.END);selected.setTextColor(EditorUi.MUTED);body.addView(selected,new LinearLayout.LayoutParams(-1,EditorUi.dp(this,23)));
        if(BuildConfig.DEBUG){
            LinearLayout diagnostics=EditorUi.gridRow(body);Button toggle=EditorUi.button(this,"DIAGNÓSTICO MIDI: "+(midiDiagnosticsEnabled?"ON":"OFF"),()->{});
            toggle.setOnClickListener(v->{midiDiagnosticsEnabled=!midiDiagnosticsEnabled;getSharedPreferences("midi_diagnostics",MODE_PRIVATE).edit().putBoolean("enabled",midiDiagnosticsEnabled).apply();toggle.setText("DIAGNÓSTICO MIDI: "+(midiDiagnosticsEnabled?"ON":"OFF"));screen.setMidiStatus(midiDiagnosticsEnabled?"MIDI diagnostic logging ON · Logcat tag ClassicMidi":"MIDI diagnostic logging OFF");});
            diagnostics.addView(toggle,new LinearLayout.LayoutParams(0,EditorUi.dp(this,44),1));
        }
    }

    /** Segmented buttons (selected = light), like the desktop LESLIE ROTOR / PERCUSSION controls. */
    private void segmented(LinearLayout parent,String caption,String[] options,int selected,java.util.function.IntConsumer onSelect){
        LinearLayout cell=EditorUi.column(this);TextView title=EditorUi.label(this,caption,8);title.setGravity(Gravity.START);cell.addView(title,new LinearLayout.LayoutParams(-1,EditorUi.dp(this,14)));
        LinearLayout row=new LinearLayout(this);final Button[] buttons=new Button[options.length];
        for(int i=0;i<options.length;i++){
            final int index=i;buttons[i]=EditorUi.button(this,options[i],()->{});
            buttons[i].setOnClickListener(v->{for(int j=0;j<buttons.length;j++){buttons[j].setBackground(EditorUi.background(j==index?EditorUi.TEXT:EditorUi.SURFACE));buttons[j].setTextColor(j==index?EditorUi.BACKGROUND:EditorUi.TEXT);}onSelect.accept(index);});
            buttons[i].setBackground(EditorUi.background(i==selected?EditorUi.TEXT:EditorUi.SURFACE));buttons[i].setTextColor(i==selected?EditorUi.BACKGROUND:EditorUi.TEXT);buttons[i].setTextSize(10);buttons[i].setMinHeight(EditorUi.dp(this,32));buttons[i].setMinimumHeight(EditorUi.dp(this,32));
            LinearLayout.LayoutParams bp=new LinearLayout.LayoutParams(0,EditorUi.dp(this,34),1);bp.setMargins(1,0,1,0);row.addView(buttons[i],bp);
        }
        cell.addView(row,new LinearLayout.LayoutParams(-1,-2));LinearLayout.LayoutParams cp=new LinearLayout.LayoutParams(0,-2,1);cp.setMargins(3,2,3,2);parent.addView(cell,cp);
    }
    /** Caption above a slider with a percentage box, for the organ extras. */
    private void sliderCell(LinearLayout parent,String caption,int value,java.util.function.IntConsumer onChange){
        LinearLayout cell=EditorUi.column(this);TextView title=EditorUi.label(this,caption,8);title.setGravity(Gravity.START);cell.addView(title,new LinearLayout.LayoutParams(-1,EditorUi.dp(this,14)));
        LinearLayout row=new LinearLayout(this);row.setGravity(Gravity.CENTER_VERTICAL);
        SeekBar bar=new SeekBar(this);bar.setMax(100);bar.setProgress(value);bar.setProgressTintList(android.content.res.ColorStateList.valueOf(EditorUi.ACCENT));bar.setThumbTintList(android.content.res.ColorStateList.valueOf(EditorUi.ACCENT));
        row.addView(bar,new LinearLayout.LayoutParams(0,EditorUi.dp(this,34),1));
        final TextView readout=EditorUi.label(this,value+" %",10);readout.setBackground(EditorUi.background(EditorUi.FIELD));row.addView(readout,new LinearLayout.LayoutParams(EditorUi.dp(this,50),EditorUi.dp(this,28)));
        bar.setOnSeekBarChangeListener(new SeekBar.OnSeekBarChangeListener(){public void onProgressChanged(SeekBar s,int v,boolean user){readout.setText(v+" %");if(user)onChange.accept(v);}public void onStartTrackingTouch(SeekBar s){}public void onStopTrackingTouch(SeekBar s){}});
        cell.addView(row,new LinearLayout.LayoutParams(-1,-2));LinearLayout.LayoutParams cp=new LinearLayout.LayoutParams(0,-2,1);cp.setMargins(3,2,3,2);parent.addView(cell,cp);
    }
    private static final int ORGAN_GOLD=0xffb59a5c;
    /** Gold section caption on a dark panel, like the desktop organ editor. */
    private LinearLayout organSection(LinearLayout parent,String title,float weight){
        LinearLayout box=EditorUi.column(this);box.setPadding(EditorUi.dp(this,6),EditorUi.dp(this,4),EditorUi.dp(this,6),EditorUi.dp(this,6));
        android.graphics.drawable.GradientDrawable bg=new android.graphics.drawable.GradientDrawable(android.graphics.drawable.GradientDrawable.Orientation.TOP_BOTTOM,new int[]{0xff2b2c30,0xff17181a});bg.setCornerRadius(EditorUi.dp(this,5));bg.setStroke(1,0xff4a3a22);box.setBackground(bg);
        TextView caption=EditorUi.label(this,title,9);caption.setTextColor(ORGAN_GOLD);caption.setTypeface(null,android.graphics.Typeface.BOLD);caption.setGravity(Gravity.CENTER);box.addView(caption,new LinearLayout.LayoutParams(-1,EditorUi.dp(this,18)));
        LinearLayout.LayoutParams lp=new LinearLayout.LayoutParams(0,-1,weight);lp.setMargins(EditorUi.dp(this,3),EditorUi.dp(this,3),EditorUi.dp(this,3),EditorUi.dp(this,3));parent.addView(box,lp);return box;
    }
    /** Two stacked toggle halves (top = on-state label) standing in for the desktop rocker switch. */
    private void organRocker(LinearLayout parent,String caption,String topLabel,String bottomLabel,boolean top,java.util.function.Consumer<Boolean> onChange){
        LinearLayout cell=EditorUi.column(this);cell.setGravity(Gravity.CENTER_HORIZONTAL);
        final Button up=EditorUi.button(this,topLabel,()->{}),down=EditorUi.button(this,bottomLabel,()->{});
        final boolean[] state={top};
        final Runnable[] refresh=new Runnable[1];
        refresh[0]=()->{up.setBackground(EditorUi.background(state[0]?EditorUi.TEXT:EditorUi.SURFACE));up.setTextColor(state[0]?EditorUi.BACKGROUND:EditorUi.TEXT);down.setBackground(EditorUi.background(state[0]?EditorUi.SURFACE:EditorUi.TEXT));down.setTextColor(state[0]?EditorUi.TEXT:EditorUi.BACKGROUND);};
        for(Button b:new Button[]{up,down}){b.setTextSize(10);b.setMinHeight(EditorUi.dp(this,30));b.setMinimumHeight(EditorUi.dp(this,30));b.setPadding(0,0,0,0);}
        up.setOnClickListener(v->{state[0]=true;refresh[0].run();onChange.accept(true);});
        down.setOnClickListener(v->{state[0]=false;refresh[0].run();onChange.accept(false);});
        refresh[0].run();
        cell.addView(up,new LinearLayout.LayoutParams(-1,EditorUi.dp(this,30)));cell.addView(down,new LinearLayout.LayoutParams(-1,EditorUi.dp(this,30)));
        TextView text=EditorUi.label(this,caption,8);text.setTextColor(EditorUi.MUTED);cell.addView(text,new LinearLayout.LayoutParams(-1,EditorUi.dp(this,14)));
        LinearLayout.LayoutParams cp=new LinearLayout.LayoutParams(0,-2,1);cp.setMargins(EditorUi.dp(this,2),0,EditorUi.dp(this,2),0);parent.addView(cell,cp);
    }
    private static final float[] B3_EXTRA_DEFAULT={1,0,.5f,.5f,.5f,.3f,0,.5f,.5f,.3f,.5f,.5f,.5f,.5f,.5f,.5f,.5f,0};
    private float[] b3Advanced(int layer){float[] v=B3_EXTRA_DEFAULT.clone();SharedPreferences p=getSharedPreferences("layers",MODE_PRIVATE);for(int i=0;i<v.length;i++)v[i]=p.getFloat("b3_extra_"+layer+"_"+i,i==4?1-screen.hammondBalance[layer]:v[i]);return v;}
    private void buildHammondControls(int layer,LinearLayout body){buildHammondControls(layer,body,null,0,null);}
    private void buildHammondControls(int layer,LinearLayout body,String[] presetItems,int presetSelected,PresetSelection presetSelection){
        InstrumentCanvas view=newHammondCanvas(layer,presetItems,presetSelected,presetSelection);instrumentViews[layer]=view;body.addView(view,new LinearLayout.LayoutParams(-1,-2));
    }
    private InstrumentCanvas newHammondCanvas(int layer,String[] presetItems,int presetSelected,PresetSelection presetSelection){
        InstrumentCanvas.Value[] bindings=new InstrumentCanvas.Value[38];
        for(int k=0;k<38;k++){final int id=k;bindings[k]=new InstrumentCanvas.Value(){
            public float get(){if(id>=20)return b3Advanced(layer)[id-20];if(id<9)return Math.max(0,screen.hammondBars[layer][id]);switch(id){case 9:return screen.hammondLeslie[layer];case 10:return screen.hammondVibrato[layer];case 11:return screen.hammondPercussion[layer]>0?1:0;case 12:return screen.hammondPercSoft[layer]?1:0;case 13:return screen.hammondPercSlow[layer]?1:0;case 14:return screen.hammondPercHarmonic[layer]==2?1:0;case 15:return screen.hammondExtras[layer][1];case 16:return screen.hammondExtras[layer][0];case 17:return screen.hammondExtras[layer][2];case 18:return screen.hammondExtras[layer][3];default:return screen.hammondBalance[layer];}}
            public void set(float v){if(id>=20){getSharedPreferences("layers",MODE_PRIVATE).edit().putFloat("b3_extra_"+layer+"_"+(id-20),v).apply();audioEngine.setHammondAdvanced(layer,b3Advanced(layer));return;}if(id<9){screen.setHammondBar(layer,id,Math.round(v));return;}switch(id){case 9:screen.setHammondOption(layer,true,Math.round(v));break;case 10:screen.setHammondVibrato(layer,v>0,Math.max(0,Math.round(v)-1));break;case 11:screen.setHammondPercussionOn(layer,v>.5f,screen.hammondPercHarmonic[layer]);break;case 12:screen.setHammondPercussionVoicing(layer,v>.5f,screen.hammondPercSlow[layer]);break;case 13:screen.setHammondPercussionVoicing(layer,screen.hammondPercSoft[layer],v>.5f);break;case 14:screen.setHammondPercussionOn(layer,screen.hammondPercussion[layer]>0,v>.5f?2:1);break;case 15:screen.setHammondExtra(layer,1,v);break;case 16:screen.setHammondExtra(layer,0,v);break;case 17:screen.setHammondExtra(layer,2,v);break;case 18:screen.setHammondExtra(layer,3,v);break;default:screen.setHammondBalance(layer,v);}}
        };}
        InstrumentCanvas.Hammond view=new InstrumentCanvas.Hammond(this,bindings,presetItems!=null&&presetSelected>=0&&presetSelected<presetItems.length?presetItems[presetSelected]:"Personalizado",()->{if(presetItems!=null)new AlertDialog.Builder(this).setTitle("PRESET").setSingleChoiceItems(presetItems,presetSelected,(dialog,which)->{dialog.dismiss();presetSelection.apply(which);}).show();});view.learn=canvasLearn(layer,"B3");return view;
    }

    private static float desktopAttackControl(float seconds){return seconds<=.05f?seconds*1000:50+50*(float)(Math.log(seconds/.05)/Math.log(40));}
    private static float desktopReleaseControl(float seconds){return seconds<=.005f?0:seconds<=.5f?seconds*100:50+50*(float)(Math.log(seconds/.5)/Math.log(20));}
    private static float desktopAttackSeconds(float control){return control<=50?control*.001f:.05f*(float)Math.pow(40,(control-50)/50);}
    private static float desktopReleaseSeconds(float control){return control==0?0:control<=50?Math.max(.005f,control*.01f):.5f*(float)Math.pow(20,(control-50)/50);}
    private void buildInstrumentLayerStrip(int l,LinearLayout body,boolean organ){
        InstrumentCanvas strip=newStripCanvas(l,organ);instrumentStrips[l]=strip;body.addView(strip,new LinearLayout.LayoutParams(-1,-2));
    }
    private InstrumentCanvas newStripCanvas(int l,boolean organ){
        InstrumentCanvas strip=new InstrumentCanvas(this,1140,100){
            void layoutControls(){String[] names=organ?new String[]{"VOLUME","ATTACK","RELEASE","CUTOFF","REVERB","COMP","GAIN MOTOR dB"}:new String[]{"VOLUME","RELEASE","CUTOFF","REVERB","COMP","GAIN MOTOR dB"};
                for(int i=0;i<names.length;i++){final String name=names[i];knob(i*1140f/names.length,0,1140f/names.length,100,name,name.equals("GAIN MOTOR dB")?-18:0,name.equals("GAIN MOTOR dB")?18:100,0,new Value(){
                    public float get(){switch(name){case "VOLUME":return screen.layerVolumes[l]*100;case "ATTACK":return desktopAttackControl(screen.layerAttack[l]);case "RELEASE":return desktopReleaseControl(screen.layerRelease[l]);case "CUTOFF":return screen.layerCutoff[l];case "REVERB":return screen.layerReverb[l]*100;case "COMP":return screen.layerCompMix[l]*100;default:return screen.layerPreGainDb[l];}}
                    public void set(float v){switch(name){case "VOLUME":screen.setLearnedVolume(l,v/100);break;case "ATTACK":screen.setLayerEnvelope(l,desktopAttackSeconds(v),screen.layerRelease[l]);break;case "RELEASE":screen.setLayerEnvelope(l,screen.layerAttack[l],desktopReleaseSeconds(v));break;case "CUTOFF":screen.setLayerTone(l,v,screen.layerReverb[l],screen.layerCompMix[l],screen.layerChorus[l]);break;case "REVERB":screen.setLayerTone(l,screen.layerCutoff[l],v/100,screen.layerCompMix[l],screen.layerChorus[l]);break;case "COMP":screen.setLayerTone(l,screen.layerCutoff[l],screen.layerReverb[l],v/100,screen.layerChorus[l]);break;default:screen.setLayerPreGain(l,v);}}
                });}}
            void face(android.graphics.Canvas c){box(c,0,0,1140,100,0xff14191c,10);}
        };strip.amberKnobs=true;strip.learn=canvasLearn(l,"STRIP");return strip;
    }

    private void buildAnalogOscillatorControls(int layer,LinearLayout body){
        final int l=layer;String[] shapes={"TRIANGLE","SAW","SQUARE","PULSE","SINE","REVERSE SAW"};
        LinearLayout waves=EditorUi.gridRow(body);for(int osc=0;osc<3;osc++){final int index=osc;EditorUi.selectorCell(waves,"OSC "+(osc+1)+" WAVE",shapes,screen.analogWaves[l][osc],v->screen.setAnalogWave(l,index,v));}
        LinearLayout enables=EditorUi.gridRow(body);for(int osc=0;osc<3;osc++){final int index=osc;EditorUi.selectorCell(enables,"OSC "+(osc+1),new String[]{"OFF","ON"},screen.analogOscillatorEnabled[l][osc]?1:0,v->screen.setAnalogOption(l,index,v==1));}
        LinearLayout levels=EditorUi.knobRow(body);for(int osc=0;osc<3;osc++){final int index=osc;EditorUi.knob(levels,"OSC "+(osc+1)+" LEVEL",screen.analogControls[l][osc],0,100," %",v->screen.setAnalogControl(l,index,v));}
        LinearLayout tuning=EditorUi.knobRow(body);EditorUi.knob(tuning,"OSC 1 TUNE",screen.analogOsc1Tune[l],-24,24," st",v->screen.setAnalogOsc1Tune(l,v));EditorUi.knob(tuning,"OSC 2 TUNE",screen.analogControls[l][3],-24,24," st",v->screen.setAnalogControl(l,3,v));EditorUi.knob(tuning,"OSC 3 TUNE",screen.analogControls[l][4],-24,24," st",v->screen.setAnalogControl(l,4,v));
        LinearLayout noise=EditorUi.knobRow(body);EditorUi.knob(noise,"NOISE",screen.analogControls[l][5],0,100," %",v->screen.setAnalogControl(l,5,v));
        LinearLayout options=EditorUi.gridRow(body);EditorUi.selectorCell(options,"NOISE COLOR",new String[]{"WHITE","PINK"},screen.analogPinkNoise[l]?1:0,v->screen.setAnalogOption(l,3,v==1));EditorUi.selectorCell(options,"VOICES",new String[]{"POLY","MONO"},screen.analogMonophonic[l]?1:0,v->screen.setAnalogOption(l,4,v==1));
    }

    private void buildAnalogFilterControls(int layer,LinearLayout body){
        final int l=layer;float[] mins={0,0,0,1,1,0,1,0,0,0,0,0,0},maxs={100,100,100,2000,5000,100,5000,20,12,100,100,100,100};
        String[] labels={"CUTOFF","EMPHASIS","FILTER ENV","AMP ATTACK ms","AMP DECAY ms","AMP SUSTAIN","AMP RELEASE ms","LFO RATE Hz","LFO PITCH","LFO FILTER","DRIVE","KEY TRACK","MOD WHEEL"};
        int[] ids={6,7,8,9,10,11,12,13,14,15,16,17,18};String[] units={" %"," %"," %"," ms"," ms"," %"," ms"," Hz"," st"," %"," %"," %"," %"};
        for(int start=0;start<ids.length;start+=3){LinearLayout row=EditorUi.knobRow(body);for(int pos=start;pos<Math.min(start+3,ids.length);pos++){final int control=ids[pos];EditorUi.knob(row,labels[pos],screen.analogControls[l][control],mins[pos],maxs[pos],units[pos],v->screen.setAnalogControl(l,control,v));}}
    }

    private void showEffectEditor(final int layer,String effect){
        final EditorUi.Panel panel=new EditorUi.Panel(this,effect+" · LAYER "+(layer+1),"Ajustes compactos · todos os valores afetam esta layer.");
        final String[] tabNames={"AJUSTAR","PRESETS","ARQUIVO"};
        class EffectNav { void show(int page){panel.setTabs(tabNames,page,this::show);renderEffectEditorPage(layer,effect,panel,page,()->show(0),()->show(1));} }
        new EffectNav().show(0);
        EditorUi.addButton(panel.footer,"VOLTAR À LAYER",panel.dialog::dismiss);panel.show();
    }

    private void renderEffectEditorPage(final int layer,final String effect,EditorUi.Panel panel,int page,Runnable showAdjustments,Runnable showPresets){
        renderEffectEditorBody(layer,effect,panel.body,page,showAdjustments,showPresets);
    }

    private void renderEffectEditorBody(final int layer,final String effect,LinearLayout body,int page,Runnable showAdjustments,Runnable showPresets){
        EditorUi.knobScope="CAMADA "+(layer+1)+" · "+effect;
        body.removeAllViews();
        if(page==2){
            TextView tip=EditorUi.label(this,"Presets portáteis do Android · formato JSON",10);tip.setTextColor(EditorUi.MUTED);body.addView(tip,new LinearLayout.LayoutParams(-1,EditorUi.dp(this,22)));
            LinearLayout row=EditorUi.gridRow(body);EditorUi.addButton(row,"EXPORTAR PRESET",()->exportEffectPreset(layer,effect));EditorUi.addButton(row,"IMPORTAR PRESET",()->importEffectPreset(layer,effect));return;
        }
        if(page==1){
            if(effect.equals("REVERB")){
                String[] names={"Piano Íntimo","Sala Clara","Worship Hall","Ambient Grande"};float[][] values={{32,55,70,14},{45,75,85,18},{72,68,100,28},{92,82,100,42}};
                for(int i=0;i<names.length;i+=2){LinearLayout row=EditorUi.gridRow(body);for(int j=i;j<Math.min(i+2,names.length);j++){
                    final int preset=j;
                    Button button=EditorUi.button(this,names[j],()->{applyReverbPreset(layer,values[preset]);showPresets.run();});
                    float[] v=values[j];
                    if(Math.abs(screen.reverbSize[layer]-v[0])<.01f&&Math.abs(screen.reverbDamping[layer]-(100-v[1]))<.01f
                            &&Math.abs(screen.reverbWidth[layer]-v[2])<.01f&&Math.abs(screen.layerReverb[layer]-v[3]/100f)<.001f)
                        button.setBackground(EditorUi.background(EditorUi.ACCENT));
                    LinearLayout.LayoutParams bp=new LinearLayout.LayoutParams(0,EditorUi.dp(this,44),1);bp.setMargins(2,1,2,1);row.addView(button,bp);
                }}
            }else if(effect.equals("COMP")){
                String[] names={"Piano Natural","Piano Presença","Worship Suave","Worship Sustentado"};float[][] values={{-9,2.5f,17,238,1,45},{-18,3.5f,7,180,4,55},{-14,2,25,260,2,50},{-22,4,35,360,4.5f,65}};
                for(int i=0;i<names.length;i+=2){LinearLayout row=EditorUi.gridRow(body);for(int j=i;j<Math.min(i+2,names.length);j++){final int preset=j;EditorUi.addButton(row,names[j],()->{applyCompressorPreset(layer,values[preset]);showAdjustments.run();android.widget.Toast.makeText(this,"Compressor: "+names[preset],android.widget.Toast.LENGTH_SHORT).show();});}}
            }else{
                TextView info=EditorUi.label(this,"O EQ é paramétrico; salve seus ajustes como preset para reutilizar.",10);info.setTextColor(EditorUi.MUTED);body.addView(info,new LinearLayout.LayoutParams(-1,EditorUi.dp(this,40)));
                LinearLayout row=EditorUi.gridRow(body);EditorUi.addButton(row,"SALVAR EQ…",()->exportEffectPreset(layer,effect));EditorUi.addButton(row,"CARREGAR EQ…",()->importEffectPreset(layer,effect));
            }
            return;
        }
        if(effect.equals("EQ")){
            final EditorUi.ResponseGraph graph=new EditorUi.ResponseGraph(this,false,screen.eqLow[layer],screen.eqMid[layer],screen.eqHigh[layer]);
            graph.setParametricValues(screen.eqLowFreq[layer],screen.eqMidFreq[layer],screen.eqHighFreq[layer],screen.eqLowQ[layer],screen.eqMidQ[layer],screen.eqHighQ[layer],screen.eqHighPass[layer],screen.eqLowPass[layer]);
            LinearLayout knobHost=body;
            if(EditorUi.compact){
                final EffectGraphs.EqGraph eq=new EffectGraphs.EqGraph(this);
                final EditorUi.Knob[] dragged=new EditorUi.Knob[6];
                eqKnobSlots=dragged;
                final Runnable pull=()->eq.set(new float[]{screen.eqLowFreq[layer],screen.eqMidFreq[layer],screen.eqHighFreq[layer]},new float[]{screen.eqLow[layer],screen.eqMid[layer],screen.eqHigh[layer]},new float[]{screen.eqLowQ[layer],screen.eqMidQ[layer],screen.eqHighQ[layer]},screen.eqHighPass[layer],screen.eqLowPass[layer]);
                pull.run();graph.onValues=pull;
                eq.listener=new EffectGraphs.EqGraph.Listener(){
                    public void changed(int band,float frequency,float gainDb){
                        float[] f={screen.eqLowFreq[layer],screen.eqMidFreq[layer],screen.eqHighFreq[layer]},g={screen.eqLow[layer],screen.eqMid[layer],screen.eqHigh[layer]};
                        f[band]=frequency;g[band]=gainDb;
                        screen.setLayerEq(layer,g[0],g[1],g[2],f[0],f[1],f[2],screen.eqLowQ[layer],screen.eqMidQ[layer],screen.eqHighQ[layer],screen.eqHighPass[layer],screen.eqLowPass[layer]);
                        if(dragged[band*2]!=null)dragged[band*2].show(frequency);
                        if(dragged[band*2+1]!=null)dragged[band*2+1].show(gainDb);
                    }
                    public void released(){}
                };
                LinearLayout split=new LinearLayout(this);split.setOrientation(LinearLayout.HORIZONTAL);body.addView(split,new LinearLayout.LayoutParams(-1,-2));
                LinearLayout.LayoutParams gp=new LinearLayout.LayoutParams(0,EditorUi.dp(this,330),2f);gp.setMargins(0,2,EditorUi.dp(this,6),3);split.addView(eq,gp);
                knobHost=EditorUi.column(this);split.addView(knobHost,new LinearLayout.LayoutParams(0,-2,1.45f));
            }else{LinearLayout.LayoutParams gp=new LinearLayout.LayoutParams(-1,EditorUi.dp(this,84));gp.setMargins(0,2,0,3);body.addView(graph,gp);}
            if(!EditorUi.compact)eqKnobSlots=null;
            LinearLayout row=EditorUi.knobRow(knobHost);addEqKnob(layer,row,graph,"LOW Hz",0);addEqKnob(layer,row,graph,"LOW dB",1);addEqKnob(layer,row,graph,"LOW Q",2);
            row=EditorUi.knobRow(knobHost);addEqKnob(layer,row,graph,"MID Hz",3);addEqKnob(layer,row,graph,"MID dB",4);addEqKnob(layer,row,graph,"MID Q",5);
            row=EditorUi.knobRow(knobHost);addEqKnob(layer,row,graph,"HIGH Hz",6);addEqKnob(layer,row,graph,"HIGH dB",7);addEqKnob(layer,row,graph,"HIGH Q",8);
            row=EditorUi.knobRow(knobHost);addEqKnob(layer,row,graph,"LOW CUT",9);addEqKnob(layer,row,graph,"HIGH CUT",10);
            if(!EditorUi.compact){LinearLayout files=EditorUi.gridRow(body);EditorUi.addButton(files,"EXPORTAR EQ",()->exportEffectPreset(layer,effect));EditorUi.addButton(files,"IMPORTAR EQ",()->importEffectPreset(layer,effect));}return;
        }
        if(effect.equals("COMP")){
            final EditorUi.ResponseGraph graph=new EditorUi.ResponseGraph(this,true,screen.compressorThreshold[layer],screen.compressorRatio[layer],0);
            LinearLayout knobHost=body;
            if(EditorUi.compact){
                final EffectGraphs.CompressorGraph comp=new EffectGraphs.CompressorGraph(this);
                final EditorUi.Knob[] dragged=new EditorUi.Knob[2];
                compKnobSlots=dragged;
                final Runnable pull=()->comp.set(screen.compressorThreshold[layer],screen.compressorRatio[layer],screen.compressorMakeupDb[layer]);
                pull.run();graph.onValues=pull;comp.mixSource=()->screen.layerCompMix[layer];comp.peakSource=()->audioEngine.layerPeak(layer);
                comp.listener=new EffectGraphs.CompressorGraph.Listener(){
                    public void changed(float thresholdDb,float ratio){screen.setLayerCompressor(layer,(float)Math.pow(10,thresholdDb/20f),ratio,screen.compressorAttackMs[layer],screen.compressorReleaseMs[layer],screen.compressorMakeupDb[layer]);
                        if(dragged[0]!=null)dragged[0].show(thresholdDb);
                        if(dragged[1]!=null)dragged[1].show(ratio);}
                    public void released(){}
                };
                LinearLayout split=new LinearLayout(this);split.setOrientation(LinearLayout.HORIZONTAL);body.addView(split,new LinearLayout.LayoutParams(-1,-2));
                LinearLayout.LayoutParams gp=new LinearLayout.LayoutParams(0,EditorUi.dp(this,300),2f);gp.setMargins(0,2,EditorUi.dp(this,6),3);split.addView(comp,gp);
                knobHost=EditorUi.column(this);split.addView(knobHost,new LinearLayout.LayoutParams(0,-2,1.45f));
            }else{LinearLayout.LayoutParams gp=new LinearLayout.LayoutParams(-1,EditorUi.dp(this,84));gp.setMargins(0,2,0,3);body.addView(graph,gp);}
            if(!EditorUi.compact)compKnobSlots=null;
            LinearLayout row=EditorUi.knobRow(knobHost);final EditorUi.Knob thresholdKnob=EditorUi.knob(row,"THRESHOLD dB",(float)(20*Math.log10(Math.max(.001f,screen.compressorThreshold[layer]))),-60,0," dB",v->{screen.setLayerCompressor(layer,(float)Math.pow(10,v/20f),screen.compressorRatio[layer],screen.compressorAttackMs[layer],screen.compressorReleaseMs[layer],screen.compressorMakeupDb[layer]);graph.setValues(screen.compressorThreshold[layer],screen.compressorRatio[layer],0);});
            final EditorUi.Knob ratioKnob=EditorUi.knob(row,"RATIO",screen.compressorRatio[layer],1,20,":1",v->{screen.setLayerCompressor(layer,screen.compressorThreshold[layer],v,screen.compressorAttackMs[layer],screen.compressorReleaseMs[layer],screen.compressorMakeupDb[layer]);graph.setValues(screen.compressorThreshold[layer],screen.compressorRatio[layer],0);});
            if(compKnobSlots!=null){compKnobSlots[0]=thresholdKnob;compKnobSlots[1]=ratioKnob;}
            EditorUi.knob(row,"MIX",screen.layerCompMix[layer]*100,0,100," %",v->screen.setLayerTone(layer,screen.layerCutoff[layer],screen.layerReverb[layer],v/100,screen.layerChorus[layer]));
            row=EditorUi.knobRow(knobHost);EditorUi.knob(row,"ATTACK ms",screen.compressorAttackMs[layer],.1f,100," ms",v->screen.setLayerCompressor(layer,screen.compressorThreshold[layer],screen.compressorRatio[layer],v,screen.compressorReleaseMs[layer],screen.compressorMakeupDb[layer]));
            EditorUi.knob(row,"RELEASE ms",screen.compressorReleaseMs[layer],5,1000," ms",v->screen.setLayerCompressor(layer,screen.compressorThreshold[layer],screen.compressorRatio[layer],screen.compressorAttackMs[layer],v,screen.compressorMakeupDb[layer]));
            EditorUi.knob(row,"MAKEUP dB",screen.compressorMakeupDb[layer],0,24," dB",v->screen.setLayerCompressor(layer,screen.compressorThreshold[layer],screen.compressorRatio[layer],screen.compressorAttackMs[layer],screen.compressorReleaseMs[layer],v));
            if(!EditorUi.compact){LinearLayout files=EditorUi.gridRow(body);EditorUi.addButton(files,"EXPORTAR COMP",()->exportEffectPreset(layer,effect));EditorUi.addButton(files,"IMPORTAR COMP",()->importEffectPreset(layer,effect));}return;
        }
        if(effect.equals("REVERB")){
            LinearLayout reverbHost=body;
            if(EditorUi.compact){
                // Desktop: instrument picture on the left, knob box on the right.
                LinearLayout split=new LinearLayout(this);split.setOrientation(LinearLayout.HORIZONTAL);split.setGravity(Gravity.CENTER_VERTICAL);body.addView(split,new LinearLayout.LayoutParams(-1,-2));
                android.widget.ImageView art=new android.widget.ImageView(this);art.setScaleType(android.widget.ImageView.ScaleType.CENTER_CROP);art.setImageResource(screen.artworkResourceForLayer(layer));art.setBackground(EditorUi.outlined(EditorUi.PANEL,EditorUi.CYAN_OUTLINE,1,this));art.setClipToOutline(true);
                LinearLayout.LayoutParams ap=new LinearLayout.LayoutParams(EditorUi.dp(this,170),EditorUi.dp(this,170));ap.setMargins(0,0,EditorUi.dp(this,10),0);split.addView(art,ap);
                reverbHost=EditorUi.column(this);split.addView(reverbHost,new LinearLayout.LayoutParams(0,-2,1));
            }
            LinearLayout row=EditorUi.knobRow(reverbHost);EditorUi.knob(row,"TEMPO",screen.reverbSize[layer],0,100," %",v->screen.setLayerReverb(layer,v,screen.reverbDamping[layer],screen.reverbWidth[layer]));
            EditorUi.knob(row,"DIFUSÃO",100-screen.reverbDamping[layer],0,100," %",v->screen.setLayerReverb(layer,screen.reverbSize[layer],100-v,screen.reverbWidth[layer]));
            EditorUi.knob(row,"LARGURA",screen.reverbWidth[layer],0,100," %",v->screen.setLayerReverb(layer,screen.reverbSize[layer],screen.reverbDamping[layer],v));
            EditorUi.knob(row,"MIX",screen.layerReverb[layer]*100,0,100," %",v->screen.setLayerTone(layer,screen.layerCutoff[layer],v/100,screen.layerCompMix[layer],screen.layerChorus[layer]));
            if(!EditorUi.knobDocked()){LinearLayout files=EditorUi.gridRow(body);EditorUi.addButton(files,"EXPORTAR REVERB",()->exportEffectPreset(layer,effect));EditorUi.addButton(files,"IMPORTAR REVERB",()->importEffectPreset(layer,effect));}return;
        }
        LinearLayout row=EditorUi.knobRow(body);EditorUi.knob(row,"CHORUS MIX",screen.layerChorus[layer]*100,0,100," %",v->screen.setLayerTone(layer,screen.layerCutoff[layer],screen.layerReverb[layer],screen.layerCompMix[layer],v/100));
    }

    /** Frequency and gain knobs (low, mid, high) of the EQ editor being built, so a graph drag can move them. */
    private EditorUi.Knob[] eqKnobSlots,compKnobSlots;
    private void addEqKnob(final int layer,LinearLayout row,EditorUi.ResponseGraph graph,String label,int control){
        float value;float min;float max;String unit="";
        switch(control){case 0:value=screen.eqLowFreq[layer];min=40;max=2000;unit=" Hz";break;case 1:value=screen.eqLow[layer];min=-18;max=18;unit=" dB";break;case 2:value=screen.eqLowQ[layer];min=.1f;max=4;break;
            case 3:value=screen.eqMidFreq[layer];min=60;max=12000;unit=" Hz";break;case 4:value=screen.eqMid[layer];min=-18;max=18;unit=" dB";break;case 5:value=screen.eqMidQ[layer];min=.1f;max=20;break;
            case 6:value=screen.eqHighFreq[layer];min=1000;max=20000;unit=" Hz";break;case 7:value=screen.eqHigh[layer];min=-18;max=18;unit=" dB";break;case 8:value=screen.eqHighQ[layer];min=.1f;max=4;break;case 9:value=screen.eqHighPass[layer];min=20;max=250;unit=" Hz";break;default:value=screen.eqLowPass[layer];min=2000;max=20000;unit=" Hz";}
        final float initial=value,lower=min,upper=max;final EditorUi.Knob made=EditorUi.knob(row,label,initial,lower,upper,unit,v->{float low=screen.eqLow[layer],mid=screen.eqMid[layer],high=screen.eqHigh[layer],lf=screen.eqLowFreq[layer],mf=screen.eqMidFreq[layer],hf=screen.eqHighFreq[layer],lq=screen.eqLowQ[layer],mq=screen.eqMidQ[layer],hq=screen.eqHighQ[layer],hp=screen.eqHighPass[layer],lp=screen.eqLowPass[layer];switch(control){case 0:lf=v;break;case 1:low=v;break;case 2:lq=v;break;case 3:mf=v;break;case 4:mid=v;break;case 5:mq=v;break;case 6:hf=v;break;case 7:high=v;break;case 8:hq=v;break;case 9:hp=v;break;default:lp=v;}screen.setLayerEq(layer,low,mid,high,lf,mf,hf,lq,mq,hq,hp,lp);graph.setValues(low,mid,high);graph.setParametricValues(lf,mf,hf,lq,mq,hq,hp,lp);});
        if(eqKnobSlots!=null&&control<9&&control%3!=2)eqKnobSlots[control/3*2+control%3]=made;
    }

    private static final String[] REVERB_PRESET_NAMES={"Piano Íntimo","Sala Clara","Worship Hall","Ambient Grande"};
    private static final float[][] REVERB_PRESET_VALUES={{32,55,70,14},{45,75,85,18},{72,68,100,28},{92,82,100,42}};
    private static final String[] COMP_PRESET_NAMES={"Piano Natural","Piano Presença","Worship Suave","Worship Sustentado"};
    private static final float[][] COMP_PRESET_VALUES={{-9,2.5f,17,238,1,45},{-18,3.5f,7,180,4,55},{-14,2,25,260,2,50},{-22,4,35,360,4.5f,65}};
    private String[] effectPresetNames(String effect){return effect.equals("REVERB")?REVERB_PRESET_NAMES:effect.equals("COMP")?COMP_PRESET_NAMES:new String[0];}
    private void applyEffectPreset(int layer,String effect,int index){
        if(effect.equals("REVERB"))applyReverbPreset(layer,REVERB_PRESET_VALUES[index]);else if(effect.equals("COMP"))applyCompressorPreset(layer,COMP_PRESET_VALUES[index]);
    }
    private void applyReverbPreset(int layer,float[] preset){screen.setLayerReverb(layer,preset[0],100-preset[1],preset[2]);screen.setLayerTone(layer,screen.layerCutoff[layer],preset[3]/100f,screen.layerCompMix[layer],screen.layerChorus[layer]);}
    private void applyCompressorPreset(int layer,float[] preset){screen.setLayerCompressor(layer,(float)Math.pow(10,preset[0]/20f),preset[1],preset[2],preset[3],preset[4]);screen.setLayerTone(layer,screen.layerCutoff[layer],screen.layerReverb[layer],preset[5]/100f,screen.layerChorus[layer]);}

    private void exportEffectPreset(int layer,String effect){
        try{
            JSONObject json=new JSONObject();json.put("format","ClassicPlayerAndroidEffectPreset");json.put("version",1);json.put("effect",effect);
            if(effect.equals("EQ")){json.put("lowGainDb",screen.eqLow[layer]);json.put("midGainDb",screen.eqMid[layer]);json.put("highGainDb",screen.eqHigh[layer]);json.put("lowFrequency",screen.eqLowFreq[layer]);json.put("midFrequency",screen.eqMidFreq[layer]);json.put("highFrequency",screen.eqHighFreq[layer]);json.put("lowQ",screen.eqLowQ[layer]);json.put("midQ",screen.eqMidQ[layer]);json.put("highQ",screen.eqHighQ[layer]);json.put("highPassHz",screen.eqHighPass[layer]);json.put("lowPassHz",screen.eqLowPass[layer]);}
            else if(effect.equals("COMP")){json.put("thresholdDb",20*Math.log10(Math.max(.001f,screen.compressorThreshold[layer])));json.put("ratio",screen.compressorRatio[layer]);json.put("attackMs",screen.compressorAttackMs[layer]);json.put("releaseMs",screen.compressorReleaseMs[layer]);json.put("makeupDb",screen.compressorMakeupDb[layer]);json.put("mix",screen.layerCompMix[layer]);}
            else if(effect.equals("REVERB")){json.put("size",screen.reverbSize[layer]);json.put("diffusion",100-screen.reverbDamping[layer]);json.put("width",screen.reverbWidth[layer]);json.put("mix",screen.layerReverb[layer]);}
            else json.put("mix",screen.layerChorus[layer]);
            pendingEffectPresetJson=json.toString(2);pendingEffectPresetLayer=layer;pendingEffectPresetType=effect;
            Intent intent=new Intent(Intent.ACTION_CREATE_DOCUMENT).addCategory(Intent.CATEGORY_OPENABLE).setType("application/json").putExtra(Intent.EXTRA_TITLE,"Classic Player "+effect+".json");startActivityForResult(intent,720);
        }catch(Exception ignored){new EditorUi.Alert(this).setMessage("Não foi possível preparar o preset.").setPositiveButton("OK",null).show();}
    }

    private void importEffectPreset(int layer,String effect){pendingEffectPresetLayer=layer;pendingEffectPresetType=effect;Intent intent=new Intent(Intent.ACTION_OPEN_DOCUMENT).addCategory(Intent.CATEGORY_OPENABLE).setType("application/json");startActivityForResult(intent,721);}

    private void applyEffectPresetJson(int layer,String effect,JSONObject json)throws Exception{
        if(layer<0||layer>=6)throw new IOException("Layer inválida.");
        if(effect.equals("EQ")){
            screen.setLayerEq(layer,(float)json.getDouble("lowGainDb"),(float)json.getDouble("midGainDb"),(float)json.getDouble("highGainDb"),(float)json.getDouble("lowFrequency"),(float)json.getDouble("midFrequency"),(float)json.getDouble("highFrequency"),(float)json.getDouble("lowQ"),(float)json.getDouble("midQ"),(float)json.getDouble("highQ"),(float)json.getDouble("highPassHz"),(float)json.getDouble("lowPassHz"));
        }else if(effect.equals("COMP")){
            float db=(float)json.getDouble("thresholdDb"),mix=(float)json.getDouble("mix");screen.setLayerCompressor(layer,(float)Math.pow(10,Math.max(-60,Math.min(0,db))/20f),(float)json.getDouble("ratio"),(float)json.getDouble("attackMs"),(float)json.getDouble("releaseMs"),(float)json.getDouble("makeupDb"));screen.setLayerTone(layer,screen.layerCutoff[layer],screen.layerReverb[layer],Math.max(0,Math.min(1,mix)),screen.layerChorus[layer]);
        }else if(effect.equals("REVERB")){
            screen.setLayerReverb(layer,(float)json.getDouble("size"),100-(float)json.getDouble("diffusion"),(float)json.getDouble("width"));screen.setLayerTone(layer,screen.layerCutoff[layer],(float)json.getDouble("mix"),screen.layerCompMix[layer],screen.layerChorus[layer]);
        }else screen.setLayerTone(layer,screen.layerCutoff[layer],screen.layerReverb[layer],screen.layerCompMix[layer],(float)json.getDouble("mix"));
    }

    private void exportLayerPreset(int layer){
        try{
            SharedPreferences prefs=getSharedPreferences("layers",MODE_PRIVATE);JSONObject json=new JSONObject();json.put("format","ClassicPlayerAndroidLayerPreset");json.put("version",4);json.put("engine",screen.engineName(layer));json.put("sourceName",screen.layerNames[layer]);json.put("sourcePath",prefs.getString("npno_"+layer,prefs.getString("sf2_"+layer,prefs.getString("dx7_"+layer,""))));json.put("modulationEnabled",screen.modulationEnabled[layer]);
            if("NPNO".equals(screen.engineName(layer)))json.put("nordCategory",prefs.getString("nord_category_"+layer,NORD_CATEGORIES[0])).put("nordEq",prefs.getInt("nord_eq_mode_"+layer,-1));
            String presetKey=screen.engineName(layer).equals("SF2")?"preset_":screen.engineName(layer).equals("DX7")?"dx7_patch_":screen.engineName(layer).equals("ANALOG")?"analog_preset_":screen.engineName(layer).equals("RHODES")?"ep_preset_":"hammond_preset_";json.put("preset",prefs.getInt(presetKey+layer,0));
            if("RHODES".equals(screen.engineName(layer)))for(int k=0;k<EP_COUNT;k++)json.put("epControl"+k,electricPianoControls(layer)[k]);
            json.put("volume",screen.layerVolumes[layer]).put("pan",screen.layerPan[layer]).put("attack",screen.layerAttack[layer]).put("release",screen.layerRelease[layer]).put("cutoff",screen.layerCutoff[layer]).put("reverbSend",screen.layerReverb[layer]).put("compMix",screen.layerCompMix[layer]).put("chorus",screen.layerChorus[layer]).put("mute",screen.muted[layer]).put("solo",screen.solo[layer]);
            json.put("sf2Original",screen.sf2OriginalSound[layer]);
            json.put("eqLow",screen.eqLow[layer]).put("eqMid",screen.eqMid[layer]).put("eqHigh",screen.eqHigh[layer]).put("eqLowFreq",screen.eqLowFreq[layer]).put("eqMidFreq",screen.eqMidFreq[layer]).put("eqHighFreq",screen.eqHighFreq[layer]).put("eqLowQ",screen.eqLowQ[layer]).put("eqMidQ",screen.eqMidQ[layer]).put("eqHighQ",screen.eqHighQ[layer]).put("eqHighPass",screen.eqHighPass[layer]).put("eqLowPass",screen.eqLowPass[layer]);
            json.put("compThreshold",screen.compressorThreshold[layer]).put("compRatio",screen.compressorRatio[layer]).put("compAttack",screen.compressorAttackMs[layer]).put("compRelease",screen.compressorReleaseMs[layer]).put("compMakeup",screen.compressorMakeupDb[layer]).put("reverbSize",screen.reverbSize[layer]).put("reverbDamping",screen.reverbDamping[layer]).put("reverbWidth",screen.reverbWidth[layer]);
            json.put("routeChannel",screen.routeChannel[layer]).put("routeOctave",screen.routeOctave[layer]).put("routeVelocity",screen.routeVelocity[layer]).put("routeMode",screen.routeMode[layer]).put("routeSustain",screen.routeSustain[layer]);
            json.put("hammondLeslie",screen.hammondLeslie[layer]).put("hammondPercussion",screen.hammondPercussion[layer]);for(int i=0;i<9;i++)json.put("hammondBar"+i,screen.hammondBars[layer][i]);for(int i=0;i<4;i++)json.put("hammondExtra"+i,screen.hammondExtras[layer][i]);json.put("hammondVibrato",screen.hammondVibrato[layer]).put("hammondVibratoType",screen.hammondVibratoType[layer]).put("hammondPercSoft",screen.hammondPercSoft[layer]).put("hammondPercSlow",screen.hammondPercSlow[layer]).put("hammondBalance",(double)screen.hammondBalance[layer]);for(int a=0;a<18;a++)json.put("b3Extra"+a,b3Advanced(layer)[a]);
            json.put("analogPink",screen.analogPinkNoise[layer]).put("analogMono",screen.analogMonophonic[layer]).put("analogOsc1Tune",screen.analogOsc1Tune[layer]);for(int i=0;i<19;i++)json.put("analogControl"+i,screen.analogControls[layer][i]);for(int i=0;i<3;i++)json.put("analogWave"+i,screen.analogWaves[layer][i]).put("analogEnabled"+i,screen.analogOscillatorEnabled[layer][i]);
            JSONObject learn=new JSONObject();SharedPreferences cc=getSharedPreferences("midi_learn",MODE_PRIVATE);for(int i=0;i<7;i++){String key=layerLearnKey(layer,i);learn.put("cc"+i,cc.getInt(key,-1)).put("channel"+i,cc.getInt(key+"_channel",-1));}json.put("midiLearn",learn);
            pendingLayerPresetJson=json.toString(2);pendingLayerPresetLayer=layer;Intent intent=new Intent(Intent.ACTION_CREATE_DOCUMENT).addCategory(Intent.CATEGORY_OPENABLE).setType("application/json").putExtra(Intent.EXTRA_TITLE,"Classic Player Layer "+(layer+1)+".json");startActivityForResult(intent,722);
        }catch(Exception ignored){new EditorUi.Alert(this).setMessage("Não foi possível preparar o preset da layer.").setPositiveButton("OK",null).show();}
    }
    private void importLayerPreset(int layer){pendingLayerPresetLayer=layer;Intent intent=new Intent(Intent.ACTION_OPEN_DOCUMENT).addCategory(Intent.CATEGORY_OPENABLE).setType("application/json");startActivityForResult(intent,723);}
    private void applyLayerPresetJson(int layer,JSONObject json)throws Exception{
        if(layer<0||layer>=6||!"ClassicPlayerAndroidLayerPreset".equals(json.optString("format")))throw new IOException("Arquivo inválido: não é um preset de layer Classic Player Android.");
        if(!screen.engineName(layer).equals(json.optString("engine")))throw new IOException("Este preset é do motor "+json.optString("engine")+". Troque o motor da layer antes de importar.");
        SharedPreferences prefs=getSharedPreferences("layers",MODE_PRIVATE);String engine=screen.engineName(layer);int preset=json.optInt("preset",0);boolean legacySf2Effects=engine.equals("SF2")&&json.optInt("version",1)<2;
        screen.setLayerModulationEnabled(layer,json.optBoolean("modulationEnabled",engine.equals("HAMMOND")));
        if(engine.equals("NPNO")){
            String path=json.optString("sourcePath","");
            String current=prefs.getString("npno_"+layer,"");
            if(!path.isEmpty()&&!path.equals(current))throw new IOException("Este preset usa outro NPNO. Escolha o timbre na biblioteca antes de importar seus controles.");
            String category=json.optString("nordCategory",prefs.getString("nord_category_"+layer,NORD_CATEGORIES[0]));
            int mode=Math.max(-1,Math.min(2,json.optInt("nordEq",-1)));
            prefs.edit().putString("nord_category_"+layer,category).putInt("nord_eq_mode_"+layer,mode).apply();
            if(audioEngine!=null)audioEngine.setNordEqMode(layer,mode);
        }
        if(engine.equals("SF2")){
            String sourcePath=json.optString("sourcePath","");String sourceName=json.optString("sourceName","");String currentPath=prefs.getString("sf2_"+layer,"");
            if(!sourcePath.isEmpty()&&!sourcePath.equals(currentPath)){
                File sourceFile=new File(sourcePath);
                if(sourceFile.isFile()){
                    if(audioEngine==null||!audioEngine.loadLayer(layer,sourcePath))throw new IOException("Não foi possível carregar o SoundFont indicado neste preset.");
                    String loadedName=displaySafeSoundFontName(sourceName.isEmpty()?sourceFile.getName():sourceName);
                    sf2Uris[layer]=sourcePath;soundFontLayers[layer].load(Uri.fromFile(sourceFile),loadedName);screen.setLayerName(layer,loadedName);
                    prefs.edit().putString("sf2_"+layer,sourcePath).putString("name_"+layer,loadedName).apply();screen.applyLoadedEditorState(layer);
                }else if(!sourceName.isEmpty()&&!sourceName.equals(screen.layerNames[layer])){
                    throw new IOException("O preset informa o SoundFont '"+sourceName+"', mas não contém o arquivo SF2. Carregue esse SF2 na layer e importe o preset novamente.");
                }
            }
            if(audioEngine!=null&&audioEngine.setPreset(layer,preset)){soundFontLayers[layer].setPreset(preset);screen.setPresetName(layer,audioEngine.presetName(layer,preset));prefs.edit().putInt("preset_"+layer,preset).apply();}
        }
        else if(engine.equals("DX7")){if(audioEngine!=null&&audioEngine.setDx7Patch(layer,preset)){screen.setPresetName(layer,audioEngine.dx7PatchName(layer,preset));prefs.edit().putInt("dx7_patch_"+layer,preset).apply();}}
        else if(engine.equals("ANALOG")){if(audioEngine!=null&&audioEngine.setAnalogPreset(layer,preset)){screen.setPresetName(layer,audioEngine.analogPresetName(preset));screen.setAnalogPresetDefaults(layer,preset);}}
        else if(engine.equals("RHODES")){
            electricPianoPreset(layer,preset);float[] values=electricPianoControls(layer);SharedPreferences.Editor e=prefs.edit();
            for(int k=0;k<EP_COUNT;k++){values[k]=(float)json.optDouble("epControl"+k,k<6?values[k]:EP_PANEL_DEFAULT[k-6]);e.putFloat("ep_control_"+layer+"_"+k,values[k]);}e.apply();audioEngine.setElectricPianoControls(layer,values);
        }
        else if(engine.equals("HAMMOND")){if(audioEngine!=null)audioEngine.setHammondPreset(layer,preset);prefs.edit().putInt("hammond_preset_"+layer,preset).apply();screen.setPresetName(layer,audioEngine==null?"Hammond":audioEngine.hammondPresetName(preset));}
        if(engine.equals("SF2"))screen.setSf2OriginalSound(layer,false);
        if(legacySf2Effects)screen.resetSf2Processing(layer);
        else{
            screen.setLayerEnvelope(layer,(float)json.optDouble("attack",screen.layerAttack[layer]),(float)json.optDouble("release",screen.layerRelease[layer]));screen.setLayerTone(layer,(float)json.optDouble("cutoff",screen.layerCutoff[layer]),(float)json.optDouble("reverbSend",screen.layerReverb[layer]),(float)json.optDouble("compMix",screen.layerCompMix[layer]),(float)json.optDouble("chorus",screen.layerChorus[layer]));
            screen.setLayerEq(layer,(float)json.optDouble("eqLow",screen.eqLow[layer]),(float)json.optDouble("eqMid",screen.eqMid[layer]),(float)json.optDouble("eqHigh",screen.eqHigh[layer]),(float)json.optDouble("eqLowFreq",screen.eqLowFreq[layer]),(float)json.optDouble("eqMidFreq",screen.eqMidFreq[layer]),(float)json.optDouble("eqHighFreq",screen.eqHighFreq[layer]),(float)json.optDouble("eqLowQ",screen.eqLowQ[layer]),(float)json.optDouble("eqMidQ",screen.eqMidQ[layer]),(float)json.optDouble("eqHighQ",screen.eqHighQ[layer]),(float)json.optDouble("eqHighPass",screen.eqHighPass[layer]),(float)json.optDouble("eqLowPass",screen.eqLowPass[layer]));
            screen.setLayerCompressor(layer,(float)json.optDouble("compThreshold",screen.compressorThreshold[layer]),(float)json.optDouble("compRatio",screen.compressorRatio[layer]),(float)json.optDouble("compAttack",screen.compressorAttackMs[layer]),(float)json.optDouble("compRelease",screen.compressorReleaseMs[layer]),(float)json.optDouble("compMakeup",screen.compressorMakeupDb[layer]));screen.setLayerReverb(layer,(float)json.optDouble("reverbSize",screen.reverbSize[layer]),(float)json.optDouble("reverbDamping",screen.reverbDamping[layer]),(float)json.optDouble("reverbWidth",screen.reverbWidth[layer]));
        }
        screen.setLearnedVolume(layer,(float)json.optDouble("volume",screen.layerVolumes[layer]));screen.setLayerPan(layer,(float)json.optDouble("pan",screen.layerPan[layer]));
        screen.setLayerRouting(layer,json.optInt("routeChannel",screen.routeChannel[layer]),json.optInt("routeOctave",screen.routeOctave[layer]),json.optInt("routeVelocity",screen.routeVelocity[layer]),json.optBoolean("routeSustain",screen.routeSustain[layer]),json.optInt("routeMode",screen.routeMode[layer]));
        boolean requestedMute=json.optBoolean("mute",false);screen.solo[layer]=json.optBoolean("solo",false);prefs.edit().putBoolean("solo_"+layer,screen.solo[layer]).apply();
        if(engine.equals("HAMMOND")){screen.hammondLeslie[layer]=json.optInt("hammondLeslie",screen.hammondLeslie[layer]);screen.hammondPercussion[layer]=json.optInt("hammondPercussion",screen.hammondPercussion[layer]);for(int i=0;i<9;i++)screen.hammondBars[layer][i]=json.optInt("hammondBar"+i,screen.hammondBars[layer][i]);for(int i=0;i<4;i++)screen.hammondExtras[layer][i]=(float)json.optDouble("hammondExtra"+i,screen.hammondExtras[layer][i]);screen.hammondVibrato[layer]=json.optInt("hammondVibrato",0);screen.hammondVibratoType[layer]=json.optInt("hammondVibratoType",0);screen.hammondPercSoft[layer]=json.optBoolean("hammondPercSoft",false);screen.hammondPercSlow[layer]=json.optBoolean("hammondPercSlow",false);screen.hammondBalance[layer]=(float)json.optDouble("hammondBalance",.5);for(int a=0;a<18;a++)getSharedPreferences("layers",MODE_PRIVATE).edit().putFloat("b3_extra_"+layer+"_"+a,(float)json.optDouble("b3Extra"+a,a==4?1-screen.hammondBalance[layer]:B3_EXTRA_DEFAULT[a])).apply();screen.persistHammond(layer);screen.applyHammond(layer,true);}
        if(engine.equals("ANALOG")){screen.setAnalogOsc1Tune(layer,(float)json.optDouble("analogOsc1Tune",screen.analogOsc1Tune[layer]));for(int i=0;i<19;i++)screen.setAnalogControl(layer,i,(float)json.optDouble("analogControl"+i,screen.analogControls[layer][i]));for(int i=0;i<3;i++){screen.setAnalogWave(layer,i,json.optInt("analogWave"+i,screen.analogWaves[layer][i]));screen.setAnalogOption(layer,i,json.optBoolean("analogEnabled"+i,screen.analogOscillatorEnabled[layer][i]));}screen.setAnalogOption(layer,3,json.optBoolean("analogPink",screen.analogPinkNoise[layer]));screen.setAnalogOption(layer,4,json.optBoolean("analogMono",screen.analogMonophonic[layer]));}
        JSONObject learn=json.optJSONObject("midiLearn");if(learn!=null){SharedPreferences.Editor cc=getSharedPreferences("midi_learn",MODE_PRIVATE).edit();for(int i=0;i<7;i++){String key=layerLearnKey(layer,i);int value=learn.optInt("cc"+i,-1);if(value<0){cc.remove(key).remove(key+"_channel");}else{cc.putInt(key,value).putInt(key+"_channel",learn.optInt("channel"+i,-1));}cc.putBoolean(key+"_relative",false);}cc.apply();}
        setLayerMuted(layer,requestedMute);screen.applyLayerGains();screen.invalidate();
    }

    private final class ClassicPlayerView extends View {
        private final Paint paint = new Paint(Paint.ANTI_ALIAS_FLAG);
        private final String[] names = new String[8];
        private String midiStatus = "MIDI USB: procurando...";
        private String audioStatus = "ÁUDIO: procurando...";
        private String account = "";
        private boolean midiSignal;
        private int lastNoteOff = -1;
        private String lastMidiControl = "",lastMidiName="",lastMidiDetail="";private long lastMidiControlAt;
        // Desktop builds open directly on the mixer; keep the same workflow on Android.
        private boolean liveSet = false;
        private boolean padsMode = false;
        boolean padsOn(){return padsMode&&!liveSet&&!settings;}
        private int stripPad=-1;private float padVolume=.8f,padCutoff=1f;private int stripDrag=0;
        private float cardFrac(){return padsMode&&!liveSet&&!settings?.60f:.76f;}
        private final int[] STRIP_COLOURS={0xff1e90ff,0xffb44cff,0xffff4d6d,0xffffa033,0xff1ec88a,0xffffd23f,0xff1bd0e0,0xfff0559a,0xff7a8cff,0xffff7a50,0xff7ed957,0xffa77be8};
        private final String[] STRIP_NAMES={"C","C#","D","D#","E","F","F#","G","G#","A","A#","B"};
        private float[] stripGeom(float mw,float h){float top=h*.795f,bottom=h*.925f,left=18,right=mw-18;float padsRight=left+(right-left)*.72f;return new float[]{left,top,padsRight,bottom,padsRight+14,right};}
        private void applyPadStripAudio(){if(padEngine==null)return;padEngine.setGain(padVolume,true);float hz=(float)(20*Math.pow(1000,padCutoff));padEngine.setEq(0,0,0,220,1200,4200,.707f,1,.707f,20,hz,true);}
        private void drawPadStrip(Canvas canvas,float mw,float h,int text){
            float[] g=stripGeom(mw,h);float gap=EditorUi.dp(getContext(),6);float cw=(g[2]-g[0]-11*gap)/12f;
            for(int i=0;i<12;i++){float x=g[0]+i*(cw+gap);paint.setStyle(Paint.Style.FILL);paint.setColor(i==stripPad?0xffffffff:STRIP_COLOURS[i]);
                canvas.drawRoundRect(x,g[1],x+cw,g[3],EditorUi.dp(getContext(),6),EditorUi.dp(getContext(),6),paint);
                boolean ok=padEngine!=null&&padEngine.loaded(i,true);
                text(canvas,STRIP_NAMES[i],x+cw*.5f-EditorUi.dp(getContext(),6),(g[1]+g[3])*.5f+h*.008f,h*.022f,ok?0xff10131a:0x66000000);}
            float cx=g[4],cr=g[5],mid=(g[1]+g[3])*.5f;
            button(canvas,"PARAR",cx,g[1],cx+(cr-cx)*.46f,mid-4,false);
            button(canvas,"EDITAR PADS",cx,mid+4,cx+(cr-cx)*.46f,g[3],false);
            float sx=cx+(cr-cx)*.50f;
            text(canvas,"VOLUME "+Math.round(padVolume*100),sx,g[1]+h*.018f,h*.014f,EditorUi.MUTED);
            paint.setStyle(Paint.Style.FILL);paint.setColor(EditorUi.BORDER);canvas.drawRoundRect(sx,g[1]+h*.03f,cr,g[1]+h*.046f,8,8,paint);
            paint.setColor(EditorUi.ACCENT);canvas.drawRoundRect(sx,g[1]+h*.03f,sx+(cr-sx)*padVolume,g[1]+h*.046f,8,8,paint);
            text(canvas,"CUTOFF "+Math.round(padCutoff*100)+"%",sx,mid+h*.018f,h*.014f,EditorUi.MUTED);
            paint.setColor(EditorUi.BORDER);canvas.drawRoundRect(sx,mid+h*.03f,cr,mid+h*.046f,8,8,paint);
            paint.setColor(EditorUi.ACCENT);canvas.drawRoundRect(sx,mid+h*.03f,sx+(cr-sx)*padCutoff,mid+h*.046f,8,8,paint);
        }
        private boolean stripGesture;
        private boolean stripTouch(MotionEvent e,float mw,float h){
            int a=e.getActionMasked();float[] g=stripGeom(mw,h);float x=e.getX(),y=e.getY();float mid=(g[1]+g[3])*.5f;float cx=g[4],cr=g[5],sx=cx+(cr-cx)*.50f;
            if(a==MotionEvent.ACTION_DOWN){
                if(y<g[1]||y>g[3]+h*.01f)return false;
                stripGesture=true;
                if(x>=g[0]&&x<=g[2]){float gap=EditorUi.dp(getContext(),6);float cw=(g[2]-g[0]-11*gap)/12f;int i=(int)((x-g[0])/(cw+gap));if(i>=0&&i<12){stripPad=i;padEngine.trigger(i,true);invalidate();}return true;}
                if(x>=cx&&x<cx+(cr-cx)*.46f){if(y<mid){padEngine.stopAll(true);stripPad=-1;}else if(padLayerActive&&continuousPadActive&&padLayerIndex>=0)openPadEditor(padLayerIndex,true);else android.widget.Toast.makeText(getContext(),"Pads de fábrica carregados. Para trocar os áudios, adicione uma layer Pads Contínuos.",android.widget.Toast.LENGTH_LONG).show();invalidate();return true;}
                if(x>=sx){stripDrag=y<mid?1:2;}else return true;
            }
            if(stripDrag!=0&&(a==MotionEvent.ACTION_DOWN||a==MotionEvent.ACTION_MOVE)){float f=Math.max(0f,Math.min(1f,(x-sx)/(cr-sx)));if(stripDrag==1)padVolume=f;else padCutoff=f;applyPadStripAudio();invalidate();return true;}
            if(stripDrag!=0&&(a==MotionEvent.ACTION_UP||a==MotionEvent.ACTION_CANCEL)){stripDrag=0;stripGesture=false;return true;}
            // The rest of a gesture that started on the pad strip belongs to it: letting the
            // finger-up reach the mixer cards opened the layer editor above the pads.
            if(stripGesture){if(a==MotionEvent.ACTION_UP||a==MotionEvent.ACTION_CANCEL)stripGesture=false;return true;}
            return false;
        }
        private boolean settings = false;
        private int selected = 0;
        private boolean savingLiveSlot;
        private int liveBank;
        private int focusedLayer=-1;
        void focusLayer(int layer){focusedLayer=layer;invalidate();}
        private float layerScrollX;
        private float mixerDownX,mixerDownY,mixerScrollStart;
        private boolean mixerScrollCandidate,mixerScrollGesture,mixerScrollbarDrag;
        private final android.util.SparseArray<Bitmap> artworkCache=new android.util.SparseArray<>();
        private int flashingPadLayer=-1,flashingPad=-1;
        private long padFlashExpires;
        private final int[] layerOrder={0,1,2,3,4,5};
        private final float[] layerVolumes = {0.8f, 0.8f, 0.8f, 0.8f, 0.8f, 0.8f};
        private final float[] layerPan={0,0,0,0,0,0};
        private final float[] layerPreGainDb={0,0,0,0,0,0};
        void setLayerPreGain(int layer,float db){if(layer<0||layer>=6)return;layerPreGainDb[layer]=Math.max(-18,Math.min(18,db));getSharedPreferences("layers",MODE_PRIVATE).edit().putFloat("pregain_db_"+layer,layerPreGainDb[layer]).apply();applyLayerGains();}
        private float preGainLin(int layer){return (float)Math.pow(10.0,layerPreGainDb[layer]/20.0);}
        private final float[] layerAttack = {0.005f,0.005f,0.005f,0.005f,0.005f,0.005f};
        private final float[] layerRelease = {0.05f,0.05f,0.05f,0.05f,0.05f,0.05f};
        private final boolean[] sf2OriginalSound={false,false,false,false,false,false};
        private final float[] layerCutoff={100,100,100,100,100,100},layerReverb={0,0,0,0,0,0},layerCompMix={0,0,0,0,0,0},layerChorus={0,0,0,0,0,0};
        private final float[] reverbSize={55,55,55,55,55,55},reverbDamping={45,45,45,45,45,45},reverbWidth={100,100,100,100,100,100};
        private final float[] compressorAttackMs={10,10,10,10,10,10},compressorReleaseMs={120,120,120,120,120,120},compressorMakeupDb={0,0,0,0,0,0};
        private final float[] eqLow = {0,0,0,0,0,0}, eqMid = {0,0,0,0,0,0}, eqHigh = {0,0,0,0,0,0};
        private final float[] eqLowFreq={220,220,220,220,220,220},eqMidFreq={1200,1200,1200,1200,1200,1200},eqHighFreq={4200,4200,4200,4200,4200,4200};
        private final float[] eqLowQ={.707f,.707f,.707f,.707f,.707f,.707f},eqMidQ={1,1,1,1,1,1},eqHighQ={.707f,.707f,.707f,.707f,.707f,.707f},eqHighPass={20,20,20,20,20,20},eqLowPass={20000,20000,20000,20000,20000,20000};
        private final float[] compressorThreshold = {.1259f,.1259f,.1259f,.1259f,.1259f,.1259f}, compressorRatio = {4f,4f,4f,4f,4f,4f};
        private final int[] routeChannel={-1,-1,-1,-1,-1,-1},routeOctave={0,0,0,0,0,0},routeVelocity={0,0,0,0,0,0},routeMode={0,0,0,0,0,0};
        private final boolean[] routeSustain={true,true,true,true,true,true};
        private final int[][] hammondBars=new int[6][9];private final int[] hammondLeslie=new int[6],hammondPercussion=new int[6];
        private final float[][] hammondExtras=new float[6][4];
        private final int[] hammondVibrato=new int[6],hammondVibratoType=new int[6],hammondPercHarmonic=new int[6];private final boolean[] hammondPercSoft=new boolean[6],hammondPercSlow=new boolean[6];private final float[] hammondBalance=new float[6];
        private final boolean[] modulationEnabled=new boolean[6];
        // Analog editor: the same 19 desktop parameters plus oscillator
        // waveforms/enables, pink noise, and mono/poly mode.
        private final float[][] analogControls=new float[6][19];
        /** Filter attack ms, filter decay ms (0 = automatic), filter sustain %, glide ms. */
        final float[][] analogExtra=new float[6][4];
        private final float[] analogOsc1Tune=new float[6];
        private final int[][] analogWaves=new int[6][3];
        private final boolean[][] analogOscillatorEnabled=new boolean[6][3];
        private final boolean[] analogPinkNoise=new boolean[6],analogMonophonic=new boolean[6];
        private float masterReverb, masterChorus;
        private final boolean[] muted = new boolean[6];
        /** MUTE: only silences the layer. OFF (muted[]) also stops the motor and frees its voices. */
        private final boolean[] silenced = new boolean[6];
        private final boolean[] solo = new boolean[6];
        private float masterVolume = 0.8f;
        private final String[] layerNames = {"SEM SOUNDFONT", "SEM SOUNDFONT", "SEM SOUNDFONT", "SEM SOUNDFONT", "SEM SOUNDFONT", "SEM SOUNDFONT"};
        private final String[] presetNames = {"", "", "", "", "", ""};
        private final String[] engineNames = {"VAZIA", "VAZIA", "VAZIA", "VAZIA", "VAZIA", "VAZIA"};

        ClassicPlayerView(Context context) { super(context); paint.setTypeface(android.graphics.Typeface.create("sans", 1)); loadLayerOrder();loadLayerPreferences();loadLiveNames(); }
        private void loadLayerOrder(){
            SharedPreferences prefs=getSharedPreferences("layers",MODE_PRIVATE);boolean[] seen=new boolean[6];
            for(int position=0;position<layerOrder.length;position++){
                int layer=prefs.getInt("layer_order_"+position,position);
                if(layer<0||layer>=layerOrder.length||seen[layer]){
                    for(int i=0;i<layerOrder.length;i++)layerOrder[i]=i;
                    return;
                }
                seen[layer]=true;layerOrder[position]=layer;
            }
        }
        private int orderPosition(int layer){for(int i=0;i<layerOrder.length;i++)if(layerOrder[i]==layer)return i;return -1;}
        boolean canMoveLayer(int layer,int direction){
            int position=orderPosition(layer);
            if(position<0||"VAZIA".equals(engineNames[layer]))return false;
            for(int i=position+direction;i>=0&&i<layerOrder.length;i+=direction)
                if(!"VAZIA".equals(engineNames[layerOrder[i]]))return true;
            return false;
        }
        void moveLayer(int layer,int direction){
            if(!canMoveLayer(layer,direction))return;
            int position=orderPosition(layer),other=position+direction;
            while("VAZIA".equals(engineNames[layerOrder[other]]))other+=direction;
            int moved=layerOrder[position];layerOrder[position]=layerOrder[other];layerOrder[other]=moved;
            SharedPreferences.Editor prefs=getSharedPreferences("layers",MODE_PRIVATE).edit();
            for(int i=0;i<layerOrder.length;i++)prefs.putInt("layer_order_"+i,layerOrder[i]);
            prefs.apply();invalidate();
        }
        private void loadLayerPreferences(){SharedPreferences p=getSharedPreferences("layers",MODE_PRIVATE);
            masterVolume=p.getFloat("master_volume",masterVolume);masterReverb=p.getFloat("master_reverb",masterReverb);masterChorus=p.getFloat("master_chorus",masterChorus);
            for(int i=0;i<6;i++){
            int engine=p.getInt("engine_"+i,0);
            modulationEnabled[i]=p.getBoolean("modulation_enabled_"+i,engine==4);
            setAnalogPresetValues(i,p.getInt("analog_preset_"+i,0));
            for(int c=0;c<19;c++)analogControls[i][c]=p.getFloat("analog_control_"+i+"_"+c,analogControls[i][c]);
            analogOsc1Tune[i]=p.getFloat("analog_osc1_tune_"+i,analogOsc1Tune[i]);
            for(int x=0;x<4;x++)analogExtra[i][x]=p.getFloat("analog_extra_"+i+"_"+x,0f);
            for(int osc=0;osc<3;osc++){analogWaves[i][osc]=p.getInt("analog_wave_"+i+"_"+osc,analogWaves[i][osc]);analogOscillatorEnabled[i][osc]=p.getBoolean("analog_enabled_"+i+"_"+osc,true);}
            analogPinkNoise[i]=p.getBoolean("analog_pink_"+i,analogPinkNoise[i]);analogMonophonic[i]=p.getBoolean("analog_mono_"+i,analogMonophonic[i]);
            routeChannel[i]=p.getInt("route_channel_"+i,-1);routeOctave[i]=p.getInt("route_octave_"+i,0);routeVelocity[i]=p.getInt("route_velocity_"+i,0);routeSustain[i]=p.getBoolean("route_sustain_"+i,true);routeMode[i]=p.getInt("route_mode_"+i,0);
            layerAttack[i]=p.getFloat("control_attack_"+i,layerAttack[i]);layerRelease[i]=p.getFloat("control_release_"+i,layerRelease[i]);
            sf2OriginalSound[i]=false;
            eqLow[i]=p.contains("eq_low_db_"+i)?p.getFloat("eq_low_db_"+i,0):(float)(20*Math.log10(Math.max(.125f,p.getFloat("eq_low_"+i,1))));eqMid[i]=p.contains("eq_mid_db_"+i)?p.getFloat("eq_mid_db_"+i,0):(float)(20*Math.log10(Math.max(.125f,p.getFloat("eq_mid_"+i,1))));eqHigh[i]=p.contains("eq_high_db_"+i)?p.getFloat("eq_high_db_"+i,0):(float)(20*Math.log10(Math.max(.125f,p.getFloat("eq_high_"+i,1))));
            eqLowFreq[i]=p.getFloat("eq_low_freq_"+i,220);eqMidFreq[i]=p.getFloat("eq_mid_freq_"+i,1200);eqHighFreq[i]=p.getFloat("eq_high_freq_"+i,4200);eqLowQ[i]=p.getFloat("eq_low_q_"+i,.707f);eqMidQ[i]=p.getFloat("eq_mid_q_"+i,1);eqHighQ[i]=p.getFloat("eq_high_q_"+i,.707f);eqHighPass[i]=p.getFloat("eq_highpass_"+i,20);eqLowPass[i]=p.getFloat("eq_lowpass_"+i,20000);
            compressorThreshold[i]=p.getFloat("comp_threshold_"+i,compressorThreshold[i]);compressorRatio[i]=p.getFloat("comp_ratio_"+i,compressorRatio[i]);layerVolumes[i]=p.getFloat("control_volume_"+i,layerVolumes[i]);layerPan[i]=p.getFloat("control_pan_"+i,0);layerPreGainDb[i]=p.getFloat("pregain_db_"+i,0);muted[i]=p.getBoolean("muted_"+i,false);silenced[i]=p.getBoolean("silenced_"+i,false);solo[i]=p.getBoolean("solo_"+i,false);
            layerCutoff[i]=p.getFloat("control_cutoff_"+i,100);layerReverb[i]=p.getFloat("control_reverb_"+i,0);layerCompMix[i]=p.getFloat("control_comp_"+i,0);layerChorus[i]=p.getFloat("control_chorus_"+i,0);reverbSize[i]=p.getFloat("reverb_size_"+i,55);reverbDamping[i]=p.getFloat("reverb_damping_"+i,45);reverbWidth[i]=p.getFloat("reverb_width_"+i,100);compressorAttackMs[i]=p.getFloat("comp_attack_"+i,10);compressorReleaseMs[i]=p.getFloat("comp_release_"+i,120);compressorMakeupDb[i]=p.getFloat("comp_makeup_"+i,0);
            int preset=p.getInt("hammond_preset_"+i,0);for(int b=0;b<9;b++)hammondBars[i][b]=p.getInt("hammond_bar_"+i+"_"+b,-1);hammondLeslie[i]=p.getInt("hammond_leslie_"+i,preset==28?2:1);hammondPercussion[i]=p.getInt("hammond_percussion_"+i,preset==3||preset==29?2:0);hammondExtras[i][0]=p.getFloat("hammond_click_"+i,.1f);hammondExtras[i][1]=p.getFloat("hammond_leakage_"+i,.12f);hammondExtras[i][2]=p.getFloat("hammond_drive_"+i,.12f);hammondExtras[i][3]=p.getFloat("hammond_level_"+i,.8f);hammondVibrato[i]=p.getInt("hammond_vibrato_"+i,0);hammondVibratoType[i]=Math.max(0,Math.min(5,p.getInt("hammond_vibrato_type_"+i,Math.max(0,hammondVibrato[i]-1))));hammondPercSoft[i]=p.getBoolean("hammond_perc_soft_"+i,false);hammondPercSlow[i]=p.getBoolean("hammond_perc_slow_"+i,false);hammondBalance[i]=p.getFloat("hammond_balance_"+i,.5f);hammondPercHarmonic[i]=hammondPercussion[i]==1?1:2;
        }}
        private void loadLiveNames(){SharedPreferences live=getSharedPreferences("live_set",MODE_PRIVATE);for(int i=0;i<8;i++)names[i]=live.getString("bank_"+liveBank+"_slot_"+i+"_name","VAZIO");postInvalidate();}
        void setMidiStatus(String value) { midiStatus = value; postInvalidate(); }
        void setAudioStatus(String value) { audioStatus = value; postInvalidate(); }
        void setAccount(String value) { account = value == null ? "" : value; postInvalidate(); }
        void setMidiSignal() { midiSignal = true; postInvalidateDelayed(180); }
        void setLastNoteOff(int note) { lastNoteOff = note; postInvalidate(); }
        void setLastMidiControl(int cc,int channel,int value,String name){lastMidiName=name==null||name.isEmpty()?"SEM FUNÇÃO ATRIBUÍDA":name;lastMidiDetail="CC "+cc+" · CH "+(channel+1)+" · "+value;lastMidiControl=(name==null||name.isEmpty()?"":name+" · ")+lastMidiDetail;lastMidiControlAt=android.os.SystemClock.uptimeMillis();postInvalidate();postInvalidateDelayed(1900);}
        void setLayerModulationEnabled(int layer,boolean enabled){if(layer<0||layer>=6)return;modulationEnabled[layer]=enabled;getSharedPreferences("layers",MODE_PRIVATE).edit().putBoolean("modulation_enabled_"+layer,enabled).apply();if(audioEngine!=null)audioEngine.setLayerModulationEnabled(layer,enabled);postInvalidate();}
        void setLayerName(int layer, String name) { if (layer >= 0 && layer < layerNames.length) { layerNames[layer] = name; postInvalidate(); } }
        void setPresetName(int layer, String name) { if (layer >= 0 && layer < presetNames.length) { presetNames[layer] = name == null ? "" : name; postInvalidate(); } }
        void setEngineName(int layer, String name) { if (layer >= 0 && layer < engineNames.length) { engineNames[layer] = name == null ? "VAZIA" : name; if("SF2".equals(engineNames[layer]))setSf2OriginalSound(layer,false); postInvalidate(); } }
        String engineName(int layer) { return layer >= 0 && layer < engineNames.length ? engineNames[layer] : "VAZIA"; }
        void setLiveName(int slot,String name){if(slot>=0&&slot<names.length){names[slot]=name;postInvalidate();}}
        void setLearnedVolume(int target,float value){if(target<6){layerVolumes[target]=value;getSharedPreferences("layers",MODE_PRIVATE).edit().putFloat("control_volume_"+target,value).apply();applyLayerGains();}else{masterVolume=value;getSharedPreferences("layers",MODE_PRIVATE).edit().putFloat("master_volume",value).apply();if(audioEngine!=null)audioEngine.setMaster(faderGain(value));if(padEngine!=null)padEngine.setMaster(faderGain(value));}postInvalidate();}
        void setLayerEnvelope(int layer,float attack,float release){if(layer<0||layer>=6)return;if("SF2".equals(engineNames[layer])){attack=Math.max(0f,attack);release=Math.max(0f,release);}layerAttack[layer]=attack;layerRelease[layer]=release;getSharedPreferences("layers",MODE_PRIVATE).edit().putFloat("control_attack_"+layer,attack).putFloat("control_release_"+layer,release).apply();if(audioEngine!=null)audioEngine.setLayerEnvelope(layer,attack,release);refreshInstrument(layer);}
        void resetSf2Processing(int layer){
            if(layer<0||layer>=6)return;
            setLayerEnvelope(layer,0f,0f);
            setLayerTone(layer,100f,0f,0f,0f);
            setLayerEq(layer,0f,0f,0f,220f,1200f,4200f,.707f,1f,.707f,20f,20000f);
            setLayerCompressor(layer,.1259f,4f,10f,120f,0f);
        }
        void setSf2OriginalSound(int layer,boolean original){if(layer<0||layer>=6)return;sf2OriginalSound[layer]=original;getSharedPreferences("layers",MODE_PRIVATE).edit().putBoolean("sf2_original_"+layer,original).apply();if(audioEngine!=null)audioEngine.setSf2OriginalSound(layer,original);}
        void setLayerPan(int layer,float value){if(layer<0||layer>=6)return;layerPan[layer]=Math.max(-1,Math.min(1,value));getSharedPreferences("layers",MODE_PRIVATE).edit().putFloat("control_pan_"+layer,layerPan[layer]).apply();if(audioEngine!=null)audioEngine.setLayerPan(layer,layerPan[layer]);if(isPadEngine(layer)&&padEngine!=null)padEngine.setPan(layerPan[layer],engineNames[layer].startsWith("CONT"));}
        void setLayerEq(int layer,float low,float mid,float high,float lowFreq,float midFreq,float highFreq,float lowQValue,float midQValue,float highQValue,float highPassValue,float lowPassValue){if(layer<0||layer>=6)return;eqLow[layer]=low;eqMid[layer]=mid;eqHigh[layer]=high;eqLowFreq[layer]=lowFreq;eqMidFreq[layer]=midFreq;eqHighFreq[layer]=highFreq;eqLowQ[layer]=lowQValue;eqMidQ[layer]=midQValue;eqHighQ[layer]=highQValue;eqHighPass[layer]=highPassValue;eqLowPass[layer]=lowPassValue;SharedPreferences.Editor p=getSharedPreferences("layers",MODE_PRIVATE).edit();p.putFloat("eq_low_db_"+layer,low).putFloat("eq_mid_db_"+layer,mid).putFloat("eq_high_db_"+layer,high).putFloat("eq_low_freq_"+layer,lowFreq).putFloat("eq_mid_freq_"+layer,midFreq).putFloat("eq_high_freq_"+layer,highFreq).putFloat("eq_low_q_"+layer,lowQValue).putFloat("eq_mid_q_"+layer,midQValue).putFloat("eq_high_q_"+layer,highQValue).putFloat("eq_highpass_"+layer,highPassValue).putFloat("eq_lowpass_"+layer,lowPassValue).apply();if(audioEngine!=null)audioEngine.setLayerEq(layer,low,mid,high,lowFreq,midFreq,highFreq,lowQValue,midQValue,highQValue,highPassValue,lowPassValue);if(isPadEngine(layer)&&padEngine!=null)padEngine.setEq(low,mid,high,lowFreq,midFreq,highFreq,lowQValue,midQValue,highQValue,highPassValue,lowPassValue,engineNames[layer].startsWith("CONT"));}
        void setLayerCompressor(int layer,float threshold,float ratio,float attack,float release,float makeup){if(layer<0||layer>=6)return;compressorThreshold[layer]=threshold;compressorRatio[layer]=ratio;compressorAttackMs[layer]=attack;compressorReleaseMs[layer]=release;compressorMakeupDb[layer]=makeup;getSharedPreferences("layers",MODE_PRIVATE).edit().putFloat("comp_threshold_"+layer,threshold).putFloat("comp_ratio_"+layer,ratio).putFloat("comp_attack_"+layer,attack).putFloat("comp_release_"+layer,release).putFloat("comp_makeup_"+layer,makeup).apply();if(audioEngine!=null)audioEngine.setLayerCompressor(layer,threshold,ratio,attack,release,makeup);}
        void setLayerTone(int layer,float cutoff,float reverb,float compMix,float chorus){if(layer<0||layer>=6)return;layerCutoff[layer]=cutoff;layerReverb[layer]=reverb;layerCompMix[layer]=compMix;layerChorus[layer]=chorus;getSharedPreferences("layers",MODE_PRIVATE).edit().putFloat("control_cutoff_"+layer,cutoff).putFloat("control_reverb_"+layer,reverb).putFloat("control_comp_"+layer,compMix).putFloat("control_chorus_"+layer,chorus).apply();if(audioEngine!=null)audioEngine.setLayerTone(layer,cutoff,reverb,compMix,chorus);refreshInstrument(layer);}
        void setLayerReverb(int layer,float size,float damping,float width){if(layer<0||layer>=6)return;reverbSize[layer]=size;reverbDamping[layer]=damping;reverbWidth[layer]=width;getSharedPreferences("layers",MODE_PRIVATE).edit().putFloat("reverb_size_"+layer,size).putFloat("reverb_damping_"+layer,damping).putFloat("reverb_width_"+layer,width).apply();if(audioEngine!=null)audioEngine.setLayerReverb(layer,size,damping,width);}
        void setMasterEffects(float reverb,float chorus){masterReverb=reverb;masterChorus=chorus;getSharedPreferences("layers",MODE_PRIVATE).edit().putFloat("master_reverb",reverb).putFloat("master_chorus",chorus).apply();if(audioEngine!=null)audioEngine.setMasterEffects(reverb,chorus);postInvalidate();}
        void setLayerRouting(int layer,int channel,int octave,int velocity,boolean sustain){setLayerRouting(layer,channel,octave,velocity,sustain,layer>=0&&layer<6?routeMode[layer]:0);}
        void setLayerRouting(int layer,int channel,int octave,int velocity,boolean sustain,int mode){if(layer<0||layer>=6)return;routeChannel[layer]=channel;routeOctave[layer]=octave;routeVelocity[layer]=velocity;routeSustain[layer]=sustain;routeMode[layer]=mode;getSharedPreferences("layers",MODE_PRIVATE).edit().putInt("route_channel_"+layer,channel).putInt("route_octave_"+layer,octave).remove("route_low_"+layer).remove("route_high_"+layer).putInt("route_velocity_"+layer,velocity).putBoolean("route_sustain_"+layer,sustain).putInt("route_mode_"+layer,mode).apply();if(audioEngine!=null){audioEngine.setLayerRouting(layer,channel,octave,velocity().noteLow[layer],velocity().noteHigh[layer],velocity,sustain,mode);velocity().apply(audioEngine,layer);}}
        void applyLayerRouting(int layer){if(audioEngine!=null){audioEngine.setLayerRouting(layer,routeChannel[layer],routeOctave[layer],velocity().noteLow[layer],velocity().noteHigh[layer],routeVelocity[layer],routeSustain[layer],routeMode[layer]);velocity().apply(audioEngine,layer);}}
        private void setAnalogPresetValues(int layer,int preset){
            boolean[] pink={false},mono={false};float[] osc1Tune={0};
            AnalogPresetBank.apply(preset,analogControls[layer],analogWaves[layer],analogOscillatorEnabled[layer],pink,mono,osc1Tune);
            analogOsc1Tune[layer]=osc1Tune[0];analogPinkNoise[layer]=pink[0];analogMonophonic[layer]=mono[0];
        }
        void setAnalogExtra(int layer,int index,float value){if(layer<0||layer>=6||index<0||index>=4)return;analogExtra[layer][index]=value;getSharedPreferences("layers",MODE_PRIVATE).edit().putFloat("analog_extra_"+layer+"_"+index,value).apply();applyAnalog(layer);}
        void setAnalogPresetDefaults(int layer,int preset){if(layer<0||layer>=6)return;java.util.Arrays.fill(analogExtra[layer],0f);SharedPreferences.Editor ex=getSharedPreferences("layers",MODE_PRIVATE).edit();for(int x=0;x<4;x++)ex.putFloat("analog_extra_"+layer+"_"+x,0f);ex.apply();setAnalogPresetValues(layer,preset);SharedPreferences.Editor p=getSharedPreferences("layers",MODE_PRIVATE).edit().putInt("analog_preset_"+layer,preset).putFloat("analog_osc1_tune_"+layer,analogOsc1Tune[layer]).putBoolean("analog_pink_"+layer,analogPinkNoise[layer]).putBoolean("analog_mono_"+layer,analogMonophonic[layer]);for(int c=0;c<19;c++)p.putFloat("analog_control_"+layer+"_"+c,analogControls[layer][c]);for(int osc=0;osc<3;osc++)p.putInt("analog_wave_"+layer+"_"+osc,analogWaves[layer][osc]).putBoolean("analog_enabled_"+layer+"_"+osc,analogOscillatorEnabled[layer][osc]);p.apply();applyAnalog(layer);}
        void setAnalogOsc1Tune(int layer,float value){if(layer<0||layer>=6)return;analogOsc1Tune[layer]=Math.max(-24,Math.min(24,value));getSharedPreferences("layers",MODE_PRIVATE).edit().putFloat("analog_osc1_tune_"+layer,analogOsc1Tune[layer]).apply();applyAnalog(layer);}
        void setAnalogControl(int layer,int control,float value){if(layer<0||layer>=6||control<0||control>=19)return;analogControls[layer][control]=value;getSharedPreferences("layers",MODE_PRIVATE).edit().putFloat("analog_control_"+layer+"_"+control,value).apply();applyAnalog(layer);}
        void setAnalogWave(int layer,int oscillator,int value){if(layer<0||layer>=6||oscillator<0||oscillator>=3)return;analogWaves[layer][oscillator]=value;getSharedPreferences("layers",MODE_PRIVATE).edit().putInt("analog_wave_"+layer+"_"+oscillator,value).apply();applyAnalog(layer);}
        void setAnalogOption(int layer,int option,boolean value){if(layer<0||layer>=6)return;SharedPreferences.Editor p=getSharedPreferences("layers",MODE_PRIVATE).edit();if(option<3){analogOscillatorEnabled[layer][option]=value;p.putBoolean("analog_enabled_"+layer+"_"+option,value);}else if(option==3){analogPinkNoise[layer]=value;p.putBoolean("analog_pink_"+layer,value);}else{analogMonophonic[layer]=value;p.putBoolean("analog_mono_"+layer,value);}p.apply();applyAnalog(layer);}
        private void applyAnalog(int layer){if(audioEngine!=null&&layer>=0&&layer<6){int[] flags=new int[8];for(int i=0;i<3;i++){flags[i]=analogWaves[layer][i];flags[i+3]=analogOscillatorEnabled[layer][i]?1:0;}flags[6]=analogPinkNoise[layer]?1:0;flags[7]=analogMonophonic[layer]?1:0;float[] controls=new float[24];System.arraycopy(analogControls[layer],0,controls,0,19);controls[19]=analogOsc1Tune[layer];System.arraycopy(analogExtra[layer],0,controls,20,4);audioEngine.setAnalogControls(layer,controls,flags);}}
        void setHammondPresetDefaults(int layer,int preset){
            preset=Math.max(0,Math.min(B3Factory.BARS.length-1,preset));System.arraycopy(B3Factory.BARS[preset],0,hammondBars[layer],0,9);float[] f=B3Factory.VALUES[preset];
            for(int i=0;i<4;i++)hammondExtras[layer][i]=f[i];hammondVibrato[layer]=(int)f[4];hammondVibratoType[layer]=Math.max(0,(int)f[4]-1);hammondLeslie[layer]=(int)f[5];hammondBalance[layer]=f[6];
            SharedPreferences.Editor e=getSharedPreferences("layers",MODE_PRIVATE).edit();for(int i=0;i<18;i++)e.putFloat("b3_extra_"+layer+"_"+i,f[7+i]);e.apply();
            hammondPercussion[layer]=0;hammondPercHarmonic[layer]=2;hammondPercSoft[layer]=hammondPercSlow[layer]=false;persistHammond(layer);applyHammond(layer,true);
        }
        void setHammondBar(int layer,int bar,int value){hammondBars[layer][bar]=value;persistHammond(layer);applyHammond(layer);}
        void setHammondOption(int layer,boolean leslie,int value){if(leslie)hammondLeslie[layer]=value;else hammondPercussion[layer]=value;persistHammond(layer);applyHammond(layer,leslie);}
        void setHammondVibrato(int layer,boolean on,int type){hammondVibratoType[layer]=type;hammondVibrato[layer]=on?type+1:0;persistHammond(layer);applyHammond(layer);}
        void setHammondPercussionOn(int layer,boolean on,int harmonicIndex){hammondPercHarmonic[layer]=harmonicIndex;hammondPercussion[layer]=on?harmonicIndex:0;persistHammond(layer);applyHammond(layer);}
        void setHammondPercussionVoicing(int layer,boolean soft,boolean slow){hammondPercSoft[layer]=soft;hammondPercSlow[layer]=slow;persistHammond(layer);applyHammond(layer);}
        void setHammondBalance(int layer,float value){hammondBalance[layer]=value;getSharedPreferences("layers",MODE_PRIVATE).edit().putFloat("b3_extra_"+layer+"_4",1-value).apply();persistHammond(layer);applyHammond(layer);}
        void setHammondExtra(int layer,int index,float value){hammondExtras[layer][index]=value;persistHammond(layer);applyHammond(layer,false);}
        private void persistHammond(int layer){SharedPreferences.Editor p=getSharedPreferences("layers",MODE_PRIVATE).edit();for(int b=0;b<9;b++)p.putInt("hammond_bar_"+layer+"_"+b,hammondBars[layer][b]);p.putInt("hammond_leslie_"+layer,hammondLeslie[layer]).putInt("hammond_percussion_"+layer,hammondPercussion[layer]).putFloat("hammond_click_"+layer,hammondExtras[layer][0]).putFloat("hammond_leakage_"+layer,hammondExtras[layer][1]).putFloat("hammond_drive_"+layer,hammondExtras[layer][2]).putFloat("hammond_level_"+layer,hammondExtras[layer][3]).putInt("hammond_vibrato_"+layer,hammondVibrato[layer]).putInt("hammond_vibrato_type_"+layer,hammondVibratoType[layer]).putBoolean("hammond_perc_soft_"+layer,hammondPercSoft[layer]).putBoolean("hammond_perc_slow_"+layer,hammondPercSlow[layer]).putFloat("hammond_balance_"+layer,hammondBalance[layer]).apply();}
        private void applyHammond(int layer){applyHammond(layer,false);}
        private void applyHammond(int layer,boolean updateLeslie){if(audioEngine!=null){int[] bars=hammondBars[layer].clone();for(int b=0;b<9;b++)if(bars[b]<0)bars[b]=6;audioEngine.setHammondControls(layer,bars,hammondLeslie[layer],updateLeslie,hammondPercussion[layer]==0?0:hammondPercussion[layer]+1,hammondExtras[layer][0],hammondExtras[layer][1],hammondExtras[layer][2],hammondExtras[layer][3],hammondVibrato[layer],hammondPercSoft[layer],hammondPercSlow[layer],hammondBalance[layer]);audioEngine.setHammondAdvanced(layer,b3Advanced(layer));}refreshInstrument(layer);}
        void applyLoadedEditorState(int layer){SharedPreferences p=getSharedPreferences("layers",MODE_PRIVATE);layerVolumes[layer]=p.getFloat("control_volume_"+layer,layerVolumes[layer]);layerPan[layer]=p.getFloat("control_pan_"+layer,0);layerPreGainDb[layer]=p.getFloat("pregain_db_"+layer,0);int storedEngine=p.getInt("engine_"+layer,0);modulationEnabled[layer]=p.getBoolean("modulation_enabled_"+layer,storedEngine==4);muted[layer]=p.getBoolean("muted_"+layer,false);silenced[layer]=p.getBoolean("silenced_"+layer,false);solo[layer]=p.getBoolean("solo_"+layer,false);applyLayerGains();
            // Earlier builds saved 0 dB at 1:1, which left the COMP knob with nothing to do: use the desktop defaults.
            if(compressorThreshold[layer]>=.999f&&compressorRatio[layer]<=1.001f){compressorThreshold[layer]=.1259f;compressorRatio[layer]=4f;if(compressorAttackMs[layer]<=.11f&&compressorReleaseMs[layer]<=5.01f){compressorAttackMs[layer]=10f;compressorReleaseMs[layer]=120f;}}
            if(audioEngine!=null){audioEngine.setLayerGain(layer,faderGain(layerVolumes[layer])*preGainLin(layer));audioEngine.setLayerPan(layer,layerPan[layer]);audioEngine.setLayerModulationEnabled(layer,modulationEnabled[layer]);audioEngine.setLayerEnvelope(layer,layerAttack[layer],layerRelease[layer]);audioEngine.setLayerEq(layer,eqLow[layer],eqMid[layer],eqHigh[layer],eqLowFreq[layer],eqMidFreq[layer],eqHighFreq[layer],eqLowQ[layer],eqMidQ[layer],eqHighQ[layer],eqHighPass[layer],eqLowPass[layer]);audioEngine.setLayerCompressor(layer,compressorThreshold[layer],compressorRatio[layer],compressorAttackMs[layer],compressorReleaseMs[layer],compressorMakeupDb[layer]);audioEngine.setLayerTone(layer,layerCutoff[layer],layerReverb[layer],layerCompMix[layer],layerChorus[layer]);audioEngine.setLayerReverb(layer,reverbSize[layer],reverbDamping[layer],reverbWidth[layer]);applyLayerRouting(layer);if("ANALOG".equals(engineName(layer)))applyAnalog(layer);if("HAMMOND".equals(engineName(layer)))applyHammond(layer,true);}if(isPadEngine(layer)&&padEngine!=null){boolean continuous=engineName(layer).startsWith("CONT");padEngine.setGain(faderGain(layerVolumes[layer]),continuous);padEngine.setPan(layerPan[layer],continuous);padEngine.setEq(eqLow[layer],eqMid[layer],eqHigh[layer],eqLowFreq[layer],eqMidFreq[layer],eqHighFreq[layer],eqLowQ[layer],eqMidQ[layer],eqHighQ[layer],eqHighPass[layer],eqLowPass[layer],continuous);}}

        private void text(Canvas canvas, String value, float x, float y, float size, int colour) {
            paint.setStyle(Paint.Style.FILL); paint.setColor(colour); paint.setTextSize(size);
            canvas.drawText(value, x, y, paint);
        }
        private void fittedText(Canvas canvas, String value, float left, float right, float y, float size, int colour) {
            if (value == null || value.isEmpty() || right <= left) return;
            paint.setStyle(Paint.Style.FILL); paint.setColor(colour); paint.setTextAlign(Paint.Align.LEFT);
            float fittedSize = size;
            paint.setTextSize(fittedSize);
            float maxWidth = right - left;
            float measured = paint.measureText(value);
            if (measured > maxWidth) {
                fittedSize *= maxWidth / measured;
                fittedSize = Math.max(size * .72f, fittedSize);
                paint.setTextSize(fittedSize);
            }
            String visible = value;
            while (visible.length() > 1 && paint.measureText(visible) > maxWidth) {
                visible = visible.substring(0, visible.length() - 1);
            }
            if (!visible.equals(value) && visible.length() > 1) visible = visible.substring(0, visible.length() - 1) + "…";
            canvas.drawText(visible, left, y, paint);
        }
        private void fittedCenteredText(Canvas canvas,String value,float left,float right,float y,float size,int colour){
            if(value==null||value.isEmpty()||right<=left)return;
            paint.setStyle(Paint.Style.FILL);paint.setColor(colour);paint.setTextSize(size);
            float width=right-left;
            if(paint.measureText(value)>width)paint.setTextSize(Math.max(size*.65f,size*width/paint.measureText(value)));
            String visible=value;
            while(visible.length()>1&&paint.measureText(visible)>width)visible=visible.substring(0,visible.length()-1);
            if(!visible.equals(value)&&visible.length()>1)visible=visible.substring(0,visible.length()-1)+"…";
            paint.setTextAlign(Paint.Align.CENTER);canvas.drawText(visible,(left+right)*.5f,y,paint);paint.setTextAlign(Paint.Align.LEFT);
        }
        private void box(Canvas canvas, float left, float top, float right, float bottom, int colour, boolean outline) {
            paint.setShader(null);paint.setColor(colour);paint.setStyle(Paint.Style.FILL);
            canvas.drawRoundRect(left, top, right, bottom, 10f, 10f, paint);
            if(outline){paint.setColor(EditorUi.BORDER);paint.setStyle(Paint.Style.STROKE);paint.setStrokeWidth(EditorUi.dp(getContext(),1));canvas.drawRoundRect(left,top,right,bottom,10f,10f,paint);paint.setStyle(Paint.Style.FILL);}
        }
        private void button(Canvas canvas, String label, float left, float top, float right, float bottom, boolean active) {
            button(canvas,label,left,top,right,bottom,active,EditorUi.ACCENT);
        }
        private void button(Canvas canvas, String label, float left, float top, float right, float bottom, boolean active,int activeColour) {
            box(canvas, left, top, right, bottom, active ? activeColour : EditorUi.SURFACE, false);
            paint.setStyle(Paint.Style.STROKE);paint.setColor(EditorUi.BORDER);paint.setStrokeWidth(EditorUi.dp(getContext(),1));canvas.drawRoundRect(left,top,right,bottom,EditorUi.dp(getContext(),7),EditorUi.dp(getContext(),7),paint);paint.setStyle(Paint.Style.FILL);
            paint.setTextAlign(Paint.Align.CENTER);
            float fontSize = (bottom - top) * .40f;
            paint.setTextSize(fontSize);
            float available = Math.max(1f, right - left - 18f);
            float measured = paint.measureText(label);
            if (measured > available) fontSize *= available / measured;
            text(canvas, label, (left + right) * .5f, top + (bottom - top) * .66f, fontSize,
                    active ? EditorUi.ACCENT_TEXT : EditorUi.TEXT);
            paint.setTextAlign(Paint.Align.LEFT);
        }
        private void drawLogo(Canvas canvas, float cx, float cy, float radius) {
            Drawable logo = getDrawable(R.drawable.classic_keys_samples_logo);
            int r = Math.round(radius);
            logo.setBounds(Math.round(cx) - r, Math.round(cy) - r, Math.round(cx) + r, Math.round(cy) + r);
            logo.draw(canvas);
        }
        private void drawMeter(Canvas canvas, float x, float top, float width, float bottom, float peak) {
            paint.setColor(EditorUi.FIELD); canvas.drawRoundRect(x, top, x + width, bottom, 4, 4, paint);
            float clamped = Math.max(0f, Math.min(1f, peak));
            float meterTop = bottom - (bottom - top) * clamped;
            if (clamped > .001f) {
                paint.setColor(clamped > .85f ? Color.rgb(245,92,72) : clamped > .66f ? Color.rgb(230,196,55) : Color.rgb(50,210,148));
                canvas.drawRoundRect(x + 3, meterTop, x + width - 3, bottom - 3, 3, 3, paint);
            }
        }
        private void drawFader(Canvas canvas, float x, float top, float bottom, float cardW, float value) {
            float railHalf=EditorUi.dp(getContext(),7);
            paint.setColor(EditorUi.FIELD); canvas.drawRoundRect(x - railHalf, top, x + railHalf, bottom, 5, 5, paint);
            paint.setColor(EditorUi.BORDER); canvas.drawRoundRect(x - EditorUi.dp(getContext(),2), top + 4, x + EditorUi.dp(getContext(),2), bottom - 4, 2, 2, paint);
            float knobY = bottom - (bottom - top) * value;
            // Desktop fader grip is narrow even on the wider pad strips.
            float thumbHalfWidth=Math.min(cardW*.24f,EditorUi.dp(getContext(),38));
            float thumbHalfHeight=EditorUi.dp(getContext(),9);
            paint.setColor(0xffd2dbdf); canvas.drawRoundRect(x-thumbHalfWidth, knobY-thumbHalfHeight, x+thumbHalfWidth, knobY+thumbHalfHeight, 4, 4, paint);
            paint.setColor(0xff5f6b71);
            for (int line = -EditorUi.dp(getContext(),5); line <= EditorUi.dp(getContext(),5); line += EditorUi.dp(getContext(),4)) canvas.drawRect(x-thumbHalfWidth*.83f, knobY+line, x+thumbHalfWidth*.83f, knobY+line+EditorUi.dp(getContext(),1), paint);
        }
        // The physical position follows the desktop mixer: unity is at 80%,
        // with extra travel for +3/+6 dB and finer control below 0 dB.
        private float faderDb(float value) {
            final float[] positions = {0f, .05f, .25f, .50f, .67f, .80f, .90f, 1f};
            final float[] decibels = {-60f, -40f, -20f, -10f, -5f, 0f, 3f, 6f};
            float v = Math.max(0f, Math.min(1f, value));
            for (int i = 1; i < positions.length; i++) {
                if (v <= positions[i]) {
                    float amount = (v - positions[i - 1]) / (positions[i] - positions[i - 1]);
                    return decibels[i - 1] + amount * (decibels[i] - decibels[i - 1]);
                }
            }
            return 6f;
        }
        private float faderGain(float value) {
            if (value <= 0f) return 0f;
            return (float) Math.pow(10.0, faderDb(value) / 20.0);
        }
        private String faderLabel(float value) {
            if (value <= 0f) return "−∞ dB";
            int db = Math.round(faderDb(value));
            return (db > 0 ? "+" : "") + db + " dB";
        }
        private boolean hasSolo() { for (boolean value : solo) if (value) return true; return false; }
        private void applyLayerGains() {
            for(int l=0;l<6;l++)refreshInstrument(l);
            boolean anySolo = hasSolo();
            for (int i = 0; i < 6; i++) {
                float gain=(!muted[i] && !silenced[i] && (!anySolo || solo[i])) ? faderGain(layerVolumes[i])*preGainLin(i) : 0f;
                if(audioEngine!=null)audioEngine.setLayerGain(i,gain);
                if(isPadLayer(i)&&padEngine!=null){boolean continuous=engineNames[i].startsWith("CONT");padEngine.setEnabled(gain>0f,continuous);padEngine.setGain(gain,continuous);}
            }
            if(padEngine!=null)padEngine.setMaster(faderGain(masterVolume));
        }

        /** On-screen CC readout: the function a controller just moved, its CC, channel and value. */
        private void drawCcHud(Canvas canvas){
            if(lastMidiName.isEmpty()||android.os.SystemClock.uptimeMillis()-lastMidiControlAt>1800)return;
            float w=getWidth(),h=getHeight();
            box(canvas,w*.22f,h*.17f,w*.78f,h*.27f,EditorUi.PANEL,true);
            fittedText(canvas,lastMidiName,w*.24f,w*.76f,h*.222f,h*.036f,EditorUi.ACCENT);
            fittedText(canvas,lastMidiDetail,w*.24f,w*.76f,h*.255f,h*.019f,EditorUi.MUTED);
        }
        @Override protected void onDraw(Canvas canvas) {drawContent(canvas);drawCcHud(canvas);}
        private void drawContent(Canvas canvas) {
            final float w = getWidth(), h = getHeight();
            canvas.drawColor(EditorUi.BACKGROUND);
            final int teal = EditorUi.ACCENT, text = EditorUi.TEXT, panel = EditorUi.PANEL;
            box(canvas, 0, 0, w, h * .145f, EditorUi.BACKGROUND, false);
            drawLogo(canvas, 52, h*.065f, h*.045f);
            text(canvas, "CLASSIC KEYS", 94, h * .05f, h * .023f, teal);
            text(canvas, "CLASSIC PLAYER", 94, h * .095f, h * .047f, text);
            if (!account.isEmpty()) text(canvas, account, 94, h * .125f, h * .015f, EditorUi.ACCENT);
            // With the inspector docked the view is narrow: drop the centred
            // title instead of letting it print over the product name.
            paint.setTextSize(h * .047f);paint.setFakeBoldText(true);
            final float nameEnd=94+paint.measureText("CLASSIC PLAYER");paint.setFakeBoldText(false);
            if(w*.38f>nameEnd+EditorUi.dp(getContext(),16))fittedText(canvas, liveSet ? "LIVE SET" : settings ? "ÁUDIO / MIDI" : "MIXER",
                    w * .38f, w * .57f, h * .078f, h * .052f, text);
            float statusLeft = w * .61f, statusRight = w * .99f;
            fittedText(canvas, midiStatus, statusLeft, statusRight, h * .05f, h * .018f, EditorUi.MUTED);
            if (!lastMidiControl.isEmpty()) fittedText(canvas,lastMidiControl,statusLeft,statusRight,h*.069f,h*.013f,teal);
            else if (lastNoteOff >= 0) fittedText(canvas, "NOTE OFF " + lastNoteOff, statusLeft, statusRight, h * .069f, h * .013f, teal);
            fittedText(canvas, audioStatus, statusLeft, statusRight, h * .087f, h * .015f, EditorUi.MUTED);
            paint.setColor(midiSignal ? EditorUi.ACCENT : EditorUi.BORDER);
            canvas.drawCircle(w * .595f, h * .05f, h * .011f, paint);
            midiSignal = false;
            if (!liveSet && !settings && firstEmptyLayer() >= 0)
                button(canvas, "+ LAYER", w*.59f, h*.101f, w*.69f, h*.139f, false);
            // Keep all navigation inside the header so it never covers Layer 6.
            button(canvas, "MIXER", w*.695f, h*.101f, w*.765f, h*.139f, !liveSet && !settings && !padsMode);
            button(canvas, "PADS", w*.77f, h*.101f, w*.835f, h*.139f, !liveSet && !settings && padsMode);
            button(canvas, "LIVE SET", w*.84f, h*.101f, w*.91f, h*.139f, liveSet);
            button(canvas, "ÁUDIO/MIDI", w*.915f, h*.101f, w*.995f, h*.139f, settings);

            if (settings) {
                box(canvas, 28, h * .17f, w - 28, h * .86f, panel, true);
                text(canvas, "ÁUDIO / MIDI", 52, h * .25f, h * .04f, text);
                text(canvas, routedAudioLabel(), 52, h * .34f, h * .026f, EditorUi.MUTED);
                text(canvas, midiStatus, 52, h * .42f, h * .026f, EditorUi.MUTED);
                fittedText(canvas,audioCapabilityStatus,52,w-52,h*.465f,h*.016f,EditorUi.MUTED);
                float actionRight = Math.min(w - 52, 430);
                float midX=(52+actionRight)/2f;
                int gt=audioEngine.globalTranspose();
                button(canvas,"TRANSPOSE · "+(gt>0?"+"+gt:String.valueOf(gt)),52,h*.475f,midX-6,h*.51f,gt!=0);
                button(canvas,"PEDAL · "+(audioEngine.sustainInverted()?"INVERTIDO":"NORMAL"),midX+6,h*.475f,actionRight,h*.51f,audioEngine.sustainInverted());
                int padChannel=getSharedPreferences("pads",MODE_PRIVATE).getInt("pad_midi_channel",-1);
                button(canvas,"PADS · CANAL "+(padChannel<0?"TODOS":String.valueOf(padChannel+1)),52,h*.515f,midX-6,h*.55f,padChannel>=0);
                button(canvas,"TROCA · "+getSharedPreferences("audio",MODE_PRIVATE).getInt("switch_out_ms",35)+" ms",midX+6,h*.515f,actionRight,h*.55f,false);
                fittedText(canvas,audioEngine.nordVoiceStatus(),52,w*.46f,h*.575f,h*.02f,teal);
                button(canvas, "MIDI LEARN · VOLUME", 52, h*.59f, actionRight, h*.66f, pendingLearnTarget>=0);
                button(canvas, "PARAR TODAS AS NOTAS", 52, h*.69f, actionRight, h*.76f, false);
                button(canvas, "VOLTAR AO MIXER", 52, h*.79f, actionRight, h*.86f, false);
                button(canvas,"MOTOR · "+audioEngine.outputMode(),w*.48f,h*.50f,w-52,h*.555f,false);
                button(canvas,"TAXA · "+(audioEngine.sampleRateMode()==0?"NATIVA":audioEngine.sampleRateMode()==2?"48 kHz":"44,1 kHz"),w*.48f,h*.56f,w-52,h*.615f,false);
                button(canvas, "AJUSTAR BUFFER · "+audioEngine.bufferFrames()+" FRAMES",w*.48f,h*.62f,w-52,h*.67f,false);
                fittedText(canvas,audioEngine.outputStatus(),w*.48f,w-52,h*.70f,h*.017f,text);
                fittedText(canvas,audioEngine.outputDspStatus(),w*.48f,w-52,h*.74f,h*.015f,text);
                fittedText(canvas,audioEngine.outputLatency(),w*.48f,w-52,h*.78f,h*.015f,text);
                button(canvas,"REINICIAR ÁUDIO",w*.48f,h*.81f,w-52,h*.86f,false);
                return;
            }

            if (!liveSet) {
                drawMixer(canvas, w-dockInset, h, text, teal, panel);
                if(padsMode&&!settings)drawPadStrip(canvas,w,h,text);
                return;
            }
            final float tabTop = h * .14f, tabs = w / 8f;
            for (int i = 0; i < 8; i++) {
                if (i == liveBank) box(canvas, i * tabs + 4, tabTop, (i + 1) * tabs - 4, tabTop + h * .065f, teal, false);
                text(canvas, "BANCO " + (i + 1), i * tabs + tabs * .18f, tabTop + h * .043f, h * .025f, i == liveBank ? EditorUi.BACKGROUND : text);
            }
            final float margin = 22, top = h * .235f, gap = 14;
            final float cardW = (w - margin * 2 - gap * 3) / 4f, cardH = (h * .69f - top - gap) / 2f;
            for (int i = 0; i < 8; i++) {
                int col = i % 4, row = i / 4;
                float x = margin + col * (cardW + gap), y = top + row * (cardH + gap);
                box(canvas, x, y, x + cardW, y + cardH, EditorUi.SURFACE, true);
                paint.setStyle(Paint.Style.STROKE);paint.setStrokeWidth(i==selected?EditorUi.dp(getContext(),3):EditorUi.dp(getContext(),1));paint.setColor(i==selected?teal:EditorUi.BORDER);canvas.drawRoundRect(x,y,x+cardW,y+cardH,EditorUi.dp(getContext(),7),EditorUi.dp(getContext(),7),paint);paint.setStyle(Paint.Style.FILL);
                text(canvas, String.format("%02d", i + 1), x + cardW * .40f, y + cardH * .29f, cardH * .28f, teal);
                paint.setColor(teal); canvas.drawRect(x + 18, y + cardH * .40f, x + cardW - 18, y + cardH * .407f, paint);
                text(canvas, names[i], x + 20, y + cardH * .67f, cardH * .15f, text);
                text(canvas, names[i].equals("VAZIO") ? "TOQUE PARA CONFIGURAR" : "PROGRAMA SALVO", x + 20, y + cardH * .84f, cardH * .09f, EditorUi.MUTED);
            }
            button(canvas, savingLiveSlot?"CANCELAR SALVAMENTO":"SALVAR SLOT", margin, h*.915f, margin+260, h*.975f, savingLiveSlot);
        }

        /** While the inspector is docked only the selected layer strip stays in the mixer, like the desktop. */
        private int onlyLayer=-1;
        private int dockInset=0;
        void setDockInset(int px){if(dockInset!=px){dockInset=px;layerScrollX=0;invalidate();}}
        void setOnlyLayer(int layer){onlyLayer=layer;layerScrollX=0;if(layer>=0)focusedLayer=layer;invalidate();}
        private int allLayerCount(){int count=0;for(String engine:engineNames)if(!"VAZIA".equals(engine))count++;return count;}
        private int activeLayerCount() {
            if(onlyLayer>=0&&onlyLayer<engineNames.length&&!"VAZIA".equals(engineNames[onlyLayer]))return 1;
            int count = 0;
            for (String engine : engineNames) if (!"VAZIA".equals(engine)) count++;
            return count;
        }
        private int activeLayerAt(int position) {
            if(onlyLayer>=0&&onlyLayer<engineNames.length&&!"VAZIA".equals(engineNames[onlyLayer]))return position==0?onlyLayer:-1;
            for (int i : layerOrder) {
                if (!"VAZIA".equals(engineNames[i]) && position-- == 0) return i;
            }
            return -1;
        }
        private int firstEmptyLayer() {
            for (int i = 0; i < engineNames.length; i++) if ("VAZIA".equals(engineNames[i])) return i;
            return -1;
        }
        private boolean isPadLayer(int layer){return engineNames[layer].contains("PADS");}
        private float mixerCardWidth(int layer,float w) {
            return EditorUi.dp(getContext(),isPadLayer(layer)?300:142);
        }
        private float mixerCardX(int position,float w){
            float gap=EditorUi.dp(getContext(),8),x=EditorUi.dp(getContext(),18);
            for(int p=0;p<position;p++)x+=mixerCardWidth(activeLayerAt(p),w)+gap;
            return x;
        }
        private float mixerMasterWidth(){return dockInset!=0?0f:EditorUi.dp(getContext(),104);}
        private float mixerViewportRight(float w){return dockInset!=0?w-EditorUi.dp(getContext(),3):w-EditorUi.dp(getContext(),18)-mixerMasterWidth()-EditorUi.dp(getContext(),10);}
        private float mixerContentWidth(float w){int count=activeLayerCount();if(count==0)return 0;float width=0,gap=EditorUi.dp(getContext(),8);for(int p=0;p<count;p++)width+=mixerCardWidth(activeLayerAt(p),w);return width+gap*(count-1);}
        private float mixerMaxScroll(float w){return Math.max(0,mixerContentWidth(w)-(mixerViewportRight(w)-EditorUi.dp(getContext(),18)));}
        int artworkResourceForLayer(int layer){
            String engine=engineNames[layer]==null?"":engineNames[layer].toUpperCase(java.util.Locale.ROOT);
            String name=layerNames[layer]==null?"":layerNames[layer].toLowerCase(java.util.Locale.ROOT);
            if(engine.startsWith("CONT")||engine.contains("DRUM"))return R.drawable.category_pad;
            if(engine.equals("RHODES"))return R.drawable.rhodes_stage;
            if(engine.equals("DX7"))return R.drawable.category_piano_dx;
            if(engine.equals("NPNO"))return R.drawable.category_piano_nord;
            if(engine.equals("HAMMOND"))return R.drawable.category_organ;
            if(engine.equals("ANALOG"))return R.drawable.category_synth;
            // The Nord artwork identifies the NPNO engine only. A SoundFont
            // may have "Nord" in its filename/preset name, but its artwork
            // must still follow the instrument category rather than the brand.
            if(name.contains("eletric")||name.contains("electric")||name.contains("rhodes"))return R.drawable.category_piano_eletrico;
            if(name.contains("string")||name.contains("corda"))return R.drawable.category_strings;
            if(name.contains("pad"))return R.drawable.category_pad;
            if(name.contains("brass")||name.contains("sopro"))return R.drawable.category_brass;
            if(name.contains("organ")||name.contains("órgão")||name.contains("orgao"))return R.drawable.category_organ;
            if(name.contains("guitar")||name.contains("guitarra"))return R.drawable.category_guitar;
            if(name.contains("bass")||name.contains("baixo"))return R.drawable.category_bass;
            if(name.contains("bell")||name.contains("sino"))return R.drawable.category_bells;
            if(name.contains("synth")||name.contains("sintet"))return R.drawable.category_synth;
            return R.drawable.category_piano_acustico;
        }
        @Override public void onWindowFocusChanged(boolean focused){super.onWindowFocusChanged(focused);if(focused)invalidate();}
        private Bitmap layerArtwork(int resource){
            Bitmap image=artworkCache.get(resource);if(image!=null)return image;
            BitmapFactory.Options options=new BitmapFactory.Options();options.inSampleSize=2;options.inScaled=false;
            image=BitmapFactory.decodeResource(getResources(),resource,options);if(image!=null)artworkCache.put(resource,image);return image;
        }
        private void drawLayerArtwork(Canvas canvas,int layer,float left,float top,float right,float bottom,int accent){
            RectF bounds=new RectF(left,top,right,bottom);Bitmap image=layerArtwork(artworkResourceForLayer(layer));
            paint.setShader(null);paint.setStyle(Paint.Style.FILL);paint.setColor(EditorUi.PANEL);canvas.drawRoundRect(bounds,EditorUi.dp(getContext(),4),EditorUi.dp(getContext(),4),paint);
            if(image!=null){
                float sourceRatio=image.getWidth()/(float)image.getHeight(),targetRatio=bounds.width()/Math.max(1,bounds.height());
                Rect source;
                if(sourceRatio>targetRatio){int crop=Math.round(image.getHeight()*targetRatio),leftCrop=(image.getWidth()-crop)/2;source=new Rect(leftCrop,0,leftCrop+crop,image.getHeight());}
                else{int crop=Math.round(image.getWidth()/targetRatio),topCrop=(image.getHeight()-crop)/2;source=new Rect(0,topCrop,image.getWidth(),topCrop+crop);}
                Path clip=new Path();clip.addRoundRect(bounds,EditorUi.dp(getContext(),4),EditorUi.dp(getContext(),4),Path.Direction.CW);canvas.save();canvas.clipPath(clip);paint.setFilterBitmap(true);canvas.drawBitmap(image,source,bounds,paint);paint.setFilterBitmap(false);canvas.restore();
            }
            paint.setStyle(Paint.Style.STROKE);paint.setStrokeWidth(EditorUi.dp(getContext(),1));paint.setColor(accent);canvas.drawRoundRect(bounds,EditorUi.dp(getContext(),4),EditorUi.dp(getContext(),4),paint);paint.setStyle(Paint.Style.FILL);
        }
        private void drawMixer(Canvas canvas, float w, float h, int textColour, int teal, int panel) {
            final float left = 18, top = h * .17f, gap = 10;
            final float cardH = h * cardFrac();
            int activeCount = activeLayerCount();
            if(focusedLayer<0&&activeCount>0)focusedLayer=activeLayerAt(0);
            layerScrollX=Math.max(0,Math.min(mixerMaxScroll(w),layerScrollX));
            String focusText=focusedLayer>=0&&focusedLayer<6&&!"VAZIA".equals(engineNames[focusedLayer])?" · FOCO LAYER "+(focusedLayer+1):"";
            fittedText(canvas, "MIXER · " + allLayerCount() + " / 6 LAYERS"+focusText, left, w-EditorUi.dp(getContext(),18), h * .16f, h * .024f, EditorUi.MUTED);
            if(dockInset==0&&audioEngine!=null){
                float[] load=audioEngine.renderLoad();
                int peak=Math.round(load[1]);
                int colour=peak>=70?EditorUi.HIGHLIGHT:EditorUi.MUTED;
                paint.setTextAlign(Paint.Align.RIGHT);
                text(canvas,"ÁUDIO CPU "+Math.round(load[0])+"% · PICO "+peak+"%",w-EditorUi.dp(getContext(),180),h*.16f,h*.02f,colour);
                paint.setTextAlign(Paint.Align.LEFT);
            }
            setContentDescription("Mixer, "+activeCount+" layers. Deslize horizontalmente para percorrer as layers; master permanece fixo à direita.");
            if (activeCount == 0)
                text(canvas, "TOQUE EM + LAYER PARA ADICIONAR UM MOTOR", left + 12, h * .36f, h * .024f, EditorUi.MUTED);
            float viewRight=mixerViewportRight(w),viewLeft=EditorUi.dp(getContext(),18);
            canvas.save();canvas.clipRect(viewLeft,top,viewRight,top+cardH);canvas.translate(-layerScrollX,0);
            for (int position = 0; position < activeCount; position++) {
                int i = activeLayerAt(position);
                float cardW=mixerCardWidth(i,w);
                float x=mixerCardX(position,w);
                int accent=EditorUi.LAYER_ACCENTS[i];
                box(canvas,x,top,x+cardW,top+cardH,EditorUi.PANEL,false);
                paint.setStyle(Paint.Style.STROKE);paint.setStrokeWidth(EditorUi.dp(getContext(),focusedLayer==i?3:1));paint.setColor(accent);canvas.drawRoundRect(x,top,x+cardW,top+cardH,EditorUi.dp(getContext(),7),EditorUi.dp(getContext(),7),paint);paint.setStyle(Paint.Style.FILL);
                text(canvas, "LAYER " + (i + 1), x + EditorUi.dp(getContext(),10), top + h * .045f, h * .022f, textColour);
                text(canvas, engineNames[i], x+EditorUi.dp(getContext(),10), top+h*.065f, h*.012f, accent);
                button(canvas, "M", x + cardW*.54f, top+h*.016f, x+cardW*.70f, top+h*.063f, silenced[i]);
                button(canvas, "S", x + cardW*.74f, top+h*.016f, x+cardW*.90f, top+h*.063f, solo[i],EditorUi.HIGHLIGHT);
                String source = presetNames[i].isEmpty() ? layerNames[i] : presetNames[i];
                fittedText(canvas, source, x + EditorUi.dp(getContext(),10), x + cardW - EditorUi.dp(getContext(),10), top + h * .086f, h * .015f, EditorUi.MUTED);
                button(canvas, muted[i]?"OFF":"ON", x+EditorUi.dp(getContext(),10), top+h*.098f, x+cardW*.72f, top+h*.15f, !muted[i], 0xff2bbf6e);
                button(canvas, "⋯", x+cardW*.74f, top+h*.098f, x+cardW-EditorUi.dp(getContext(),10), top+h*.15f, false);
                if(isPadLayer(i)){
                    boolean continuous=engineNames[i].startsWith("CONT");
                    int columns=continuous?3:2,count=continuous?12:8;
                    float gridLeft=x+EditorUi.dp(getContext(),10),gridRight=x+cardW*.78f;
                    float gridTop=top+h*.185f,gridBottom=top+cardH-h*(continuous?.12f:.06f);
                    float padGap=EditorUi.dp(getContext(),5);
                    float cellW=(gridRight-gridLeft-(columns-1)*padGap)/columns;
                    float cellH=(gridBottom-gridTop-3*EditorUi.dp(getContext(),7))/4;
                    for(int pad=0;pad<count;pad++){
                        int column=pad%columns,row=pad/columns;
                        float px=gridLeft+column*(cellW+padGap),py=gridTop+row*(cellH+EditorUi.dp(getContext(),7));
                        boolean loaded=padEngine.loaded(pad,continuous);
                        boolean flashing=loaded&&flashingPadLayer==i&&flashingPad==pad&&android.os.SystemClock.uptimeMillis()<padFlashExpires;
                        int padFill=flashing?EditorUi.HIGHLIGHT:loaded?padColour(pad):EditorUi.SURFACE;
                        paint.setShader(null);paint.setStyle(Paint.Style.FILL);paint.setColor(padFill);
                        canvas.drawRoundRect(px,py,px+cellW,py+cellH,EditorUi.dp(getContext(),6),EditorUi.dp(getContext(),6),paint);
                        paint.setStyle(Paint.Style.STROKE);paint.setStrokeWidth(EditorUi.dp(getContext(),1));paint.setColor(loaded?EditorUi.LAYER_ACCENTS[i]:EditorUi.BORDER);
                        canvas.drawRoundRect(px,py,px+cellW,py+cellH,EditorUi.dp(getContext(),6),EditorUi.dp(getContext(),6),paint);paint.setStyle(Paint.Style.FILL);
                        fittedCenteredText(canvas,loaded?padEngine.name(pad,continuous):"PAD "+(pad+1),px+EditorUi.dp(getContext(),5),px+cellW-EditorUi.dp(getContext(),5),py+cellH*.55f,h*.015f,loaded?0xff14273b:textColour);
                    }
                    if(continuous)button(canvas,"STOP",gridLeft,top+cardH-h*.085f,gridRight,top+cardH-h*.027f,false);
                    float railTop=top+h*.185f,railBottom=top+cardH-h*.09f;
                    drawMeter(canvas,x+cardW*.81f,railTop,EditorUi.dp(getContext(),5),railBottom,0f);
                    drawFader(canvas,x+cardW*.91f,railTop,railBottom,cardW,layerVolumes[i]);
                    paint.setTextAlign(Paint.Align.CENTER);
                    text(canvas,faderLabel(layerVolumes[i]),x+cardW*.89f,top+cardH-h*.027f,h*.016f,textColour);
                    paint.setTextAlign(Paint.Align.LEFT);
                    continue;
                }
                float artTop=top+h*.16f,artBottom=artTop+EditorUi.dp(getContext(),48);
                button(canvas,"◀",x+EditorUi.dp(getContext(),5),artTop,x+cardW*.23f,artBottom,false);
                button(canvas,"▶",x+cardW*.77f,artTop,x+cardW-EditorUi.dp(getContext(),5),artBottom,false);
                drawLayerArtwork(canvas,i,x+cardW*.25f,artTop,x+cardW*.75f,artBottom,accent);
                float railTop = artBottom + EditorUi.dp(getContext(),10), railBottom = top + cardH - h * .09f;
                drawMeter(canvas, x+cardW*.12f, railTop, cardW*.105f, railBottom,
                        audioEngine == null ? 0f : audioEngine.layerPeak(i));
                float railX = x + cardW * .49f;
                drawFader(canvas, railX, railTop, railBottom, cardW, layerVolumes[i]);
                final String[] ticks = {"+6", "+3", "0", "−5", "−10", "−20", "−40"};
                for (int tick = 0; tick < ticks.length; tick++) {
                    float y = railTop + (railBottom-railTop)*tick/(ticks.length-1);
                    text(canvas, ticks[tick], x+cardW*.67f, y+4, h*.012f, EditorUi.MUTED);
                }
                float panX=x+cardW*.83f,panY=top+cardH-h*.035f,panR=h*.022f;
                paint.setColor(EditorUi.SURFACE);canvas.drawCircle(panX,panY,panR,paint);
                paint.setColor(accent);paint.setStrokeWidth(EditorUi.dp(getContext(),2));
                double angle=(-90+layerPan[i]*135)*Math.PI/180;
                canvas.drawLine(panX,panY,panX+(float)Math.cos(angle)*panR*.8f,panY+(float)Math.sin(angle)*panR*.8f,paint);
                paint.setTextAlign(Paint.Align.CENTER);text(canvas,"PAN",panX,panY-panR-h*.008f,h*.012f,EditorUi.MUTED);
                paint.setTextAlign(Paint.Align.CENTER);
                text(canvas, faderLabel(layerVolumes[i]), x + cardW*.49f, top + cardH - h*.027f, h*.016f, textColour);
                paint.setTextAlign(Paint.Align.LEFT);
            }
            canvas.restore();
            if(dockInset==0){
            float masterW=mixerMasterWidth(),masterX = w - EditorUi.dp(getContext(),18) - masterW;
            box(canvas, masterX, top, masterX+masterW, top+cardH, EditorUi.PANEL, false);
            paint.setStyle(Paint.Style.STROKE);paint.setStrokeWidth(EditorUi.dp(getContext(),1));paint.setColor(EditorUi.BORDER);canvas.drawRoundRect(masterX,top,masterX+masterW,top+cardH,EditorUi.dp(getContext(),7),EditorUi.dp(getContext(),7),paint);paint.setStyle(Paint.Style.FILL);
            paint.setTextAlign(Paint.Align.CENTER); text(canvas, "MASTER", masterX+masterW/2f, top+h*.05f, h*.019f, textColour); paint.setTextAlign(Paint.Align.LEFT);
            float masterTop = top+h*.12f, masterBottom = top+cardH-h*.09f;
            drawMeter(canvas, masterX+EditorUi.dp(getContext(),15), masterTop, EditorUi.dp(getContext(),13), masterBottom, audioEngine == null ? 0f : audioEngine.masterPeak());
            drawFader(canvas, masterX+masterW*.60f, masterTop, masterBottom, masterW, masterVolume);
            paint.setTextAlign(Paint.Align.CENTER); text(canvas, faderLabel(masterVolume), masterX+masterW*.55f, top+cardH-h*.027f, h*.016f, textColour); paint.setTextAlign(Paint.Align.LEFT);
            }
            float scrollMax=mixerMaxScroll(w);
            if(scrollMax>0){
                float trackTop=h*.938f,trackBottom=trackTop+EditorUi.dp(getContext(),4),trackWidth=viewRight-viewLeft;
                float thumbWidth=Math.max(EditorUi.dp(getContext(),28),trackWidth*trackWidth/Math.max(trackWidth,mixerContentWidth(w)));
                float thumbLeft=viewLeft+(trackWidth-thumbWidth)*(layerScrollX/scrollMax);
                paint.setStyle(Paint.Style.FILL);paint.setColor(EditorUi.PANEL);canvas.drawRoundRect(viewLeft,trackTop,viewRight,trackBottom,trackBottom-trackTop,trackBottom-trackTop,paint);
                paint.setColor(teal);canvas.drawRoundRect(thumbLeft,trackTop,thumbLeft+thumbWidth,trackBottom,trackBottom-trackTop,trackBottom-trackTop,paint);
            }
            if(dockInset==0)button(canvas,"TEMA · "+EditorUi.THEME_NAMES[EditorUi.themeIndex],left,h*.943f,Math.min(w*.34f,EditorUi.dp(getContext(),185)),h*.991f,false);
            if(dockInset==0){float zl=Math.min(w*.34f,EditorUi.dp(getContext(),185))+EditorUi.dp(getContext(),12);button(canvas,"ZERAR MIXER",zl,h*.943f,zl+EditorUi.dp(getContext(),170),h*.991f,false);}
            if(dockInset==0)button(canvas, "SALVAR PERFORMANCE", Math.max(w*.40f,w*.88f-EditorUi.dp(getContext(),230)), h*.943f, w*.88f-EditorUi.dp(getContext(),12), h*.991f, false);
            if(dockInset!=0)button(canvas, "PANIC", left, h*.943f, w-left, h*.991f, false);
            else button(canvas, "PANIC", w*.88f, h*.943f, w-left, h*.991f, false);
            if(isShown()&&hasWindowFocus())postInvalidateDelayed(70);
        }

        // Long-press on a mixer fader or M button assigns a MIDI CC (MIDI Learn).
        private int[] pendingLearnHit;private boolean learnFired;private float learnDownX,learnDownY;
        private final Runnable longLearnTask=()->{
            if(pendingLearnHit==null)return;
            learnFired=true;performHapticFeedback(android.view.HapticFeedbackConstants.LONG_PRESS);
            if(pendingLearnHit[1]>=100)showPadLearnMenu(pendingLearnHit[1]-100,engineNames[pendingLearnHit[0]].startsWith("CONT"));
            else showKnobLearnMenu(pendingLearnHit[0],pendingLearnHit[1]);
        };
        /** Returns {layer,target} (target 0 volume, 4 mute) under the finger, or null. */
        private int[] learnHit(float x,float y){
            final float w=getWidth(),h=getHeight(),mw=w-dockInset;
            if(liveSet||settings||y<=h*.17f||y>=h*.93f)return null;
            float masterW=mixerMasterWidth(),masterX=mw-EditorUi.dp(getContext(),18)-masterW;
            if(x>=masterX)return null;
            float tx=x+layerScrollX;
            for(int p=0;p<activeLayerCount();p++){
                int layer=activeLayerAt(p);float cardX=mixerCardX(p,mw),cardW=mixerCardWidth(layer,mw);
                if(tx<cardX||tx>cardX+cardW)continue;
                if(y>=h*.17f+h*.016f&&y<=h*.17f+h*.063f)return tx>=cardX+cardW*.54f&&tx<=cardX+cardW*.70f?new int[]{layer,4}:null;
                float artTop=h*.17f+h*.16f,artBottom=artTop+EditorUi.dp(getContext(),48);
                if(!isPadLayer(layer)&&y>=artTop&&y<=artBottom){
                    if(tx<=cardX+cardW*.23f)return new int[]{layer,5};
                    if(tx>=cardX+cardW*.77f)return new int[]{layer,6};
                }
                if(isPadLayer(layer)){
                    boolean continuous=engineNames[layer].startsWith("CONT");int columns=continuous?3:2;
                    float gridLeft=cardX+EditorUi.dp(getContext(),10),gridRight=cardX+cardW*.78f;
                    float gridTop=h*.17f+h*.185f,gridBottom=h*.17f+h*cardFrac()-h*(continuous?.12f:.06f);
                    if(tx>=gridLeft&&tx<=gridRight&&y>=gridTop&&y<=gridBottom){
                        float padGap=EditorUi.dp(getContext(),5),cellW=(gridRight-gridLeft-(columns-1)*padGap)/columns,cellH=(gridBottom-gridTop-3*EditorUi.dp(getContext(),7))/4;
                        int column=(int)((tx-gridLeft)/(cellW+padGap)),row=(int)((y-gridTop)/(cellH+EditorUi.dp(getContext(),7)));
                        int pad=row*columns+column;
                        if(column<columns&&row<4&&pad<(continuous?12:8))return new int[]{layer,100+pad};
                    }
                    float railTop=h*.17f+h*.185f,railBottom=h*.17f+h*cardFrac()-h*.09f;
                    return tx>=cardX+cardW*.82f&&y>=railTop-h*.035f&&y<=railBottom+h*.035f?new int[]{layer,0}:null;
                }
                float railTop=h*.17f+h*.16f+EditorUi.dp(getContext(),48)+EditorUi.dp(getContext(),10),railBottom=h*.17f+h*cardFrac()-h*.09f;
                return y>=railTop-h*.035f&&y<=railBottom+h*.035f?new int[]{layer,0}:null;
            }
            return null;
        }
        private int panDragLayer=-1,lastPanTapLayer=-1;
        private float panDragY,panDragStart;private long lastPanTap;
        private boolean handlePanTouch(MotionEvent event){
            if(liveSet||settings)return false;
            int action=event.getActionMasked();float h=getHeight(),mw=getWidth()-dockInset;
            if(action==MotionEvent.ACTION_DOWN){
                float tx=event.getX()+layerScrollX;
                for(int p=0;p<activeLayerCount();p++){
                    int layer=activeLayerAt(p);if(isPadLayer(layer))continue;
                    float x=mixerCardX(p,mw),cw=mixerCardWidth(layer,mw),cy=h*.17f+h*cardFrac()-h*.035f;
                    if(Math.abs(tx-(x+cw*.83f))>cw*.17f||Math.abs(event.getY()-cy)>h*.04f)continue;
                    panDragLayer=layer;panDragY=event.getY();panDragStart=layerPan[layer];
                    long now=android.os.SystemClock.uptimeMillis();
                    if(lastPanTapLayer==layer&&now-lastPanTap<ViewConfiguration.getDoubleTapTimeout()){
                        setLayerPan(layer,0);panDragStart=0;lastPanTap=0;
                    }else{lastPanTap=now;lastPanTapLayer=layer;}
                    return true;
                }
            }
            if(panDragLayer<0)return false;
            if(action==MotionEvent.ACTION_MOVE)setLayerPan(panDragLayer,Math.max(-1,Math.min(1,panDragStart+(panDragY-event.getY())/EditorUi.dp(getContext(),80))));
            if(action==MotionEvent.ACTION_UP||action==MotionEvent.ACTION_CANCEL)panDragLayer=-1;
            invalidate();return true;
        }
        @Override public boolean onTouchEvent(MotionEvent event) {
            if(handlePanTouch(event))return true;
            final int action = event.getActionMasked();
            final boolean tap = action == MotionEvent.ACTION_UP;
            final float w = getWidth(), h = getHeight(), mw = w - dockInset;
            if(action==MotionEvent.ACTION_DOWN){
                learnFired=false;removeCallbacks(longLearnTask);pendingLearnHit=learnHit(event.getX(),event.getY());
                if(pendingLearnHit!=null){learnDownX=event.getX();learnDownY=event.getY();postDelayed(longLearnTask,ViewConfiguration.getLongPressTimeout());}
            }else if(action==MotionEvent.ACTION_MOVE&&pendingLearnHit!=null&&!learnFired){
                float slop=ViewConfiguration.get(getContext()).getScaledTouchSlop();
                if(Math.abs(event.getX()-learnDownX)>slop||Math.abs(event.getY()-learnDownY)>slop){removeCallbacks(longLearnTask);pendingLearnHit=null;}
            }
            if(action==MotionEvent.ACTION_UP||action==MotionEvent.ACTION_CANCEL){
                removeCallbacks(longLearnTask);pendingLearnHit=null;
                if(learnFired){learnFired=false;mixerScrollCandidate=false;mixerScrollGesture=false;return true;}
            }
            if(learnFired)return true;
            if(action==MotionEvent.ACTION_CANCEL){mixerScrollCandidate=false;mixerScrollGesture=false;mixerScrollbarDrag=false;return true;}
            float viewportLeft=EditorUi.dp(getContext(),18),viewportRight=mixerViewportRight(mw);
            if(action==MotionEvent.ACTION_DOWN&&!liveSet&&!settings&&mixerMaxScroll(mw)>0
                    &&event.getX()>=viewportLeft&&event.getX()<=viewportRight
                    &&event.getY()>=h*.924f&&event.getY()<=h*.955f){
                mixerScrollbarDrag=true;
            }
            if(mixerScrollbarDrag){
                float viewportWidth=viewportRight-viewportLeft;
                float thumbWidth=Math.max(EditorUi.dp(getContext(),28),viewportWidth*viewportWidth/Math.max(viewportWidth,mixerContentWidth(mw)));
                float fraction=(event.getX()-viewportLeft-thumbWidth*.5f)/Math.max(1f,viewportWidth-thumbWidth);
                layerScrollX=Math.max(0f,Math.min(mixerMaxScroll(mw),fraction*mixerMaxScroll(mw)));
                if(tap)mixerScrollbarDrag=false;
                invalidate();return true;
            }
            if(action==MotionEvent.ACTION_DOWN&&!liveSet&&!settings&&event.getX()>=viewportLeft&&event.getX()<=viewportRight&&event.getY()>=h*.17f&&event.getY()<=h*.93f){
                mixerDownX=event.getX();mixerDownY=event.getY();mixerScrollStart=layerScrollX;mixerScrollCandidate=true;mixerScrollGesture=false;
            }else if(action==MotionEvent.ACTION_MOVE&&mixerScrollCandidate){
                float dx=event.getX()-mixerDownX,dy=event.getY()-mixerDownY;
                if(!mixerScrollGesture&&Math.abs(dx)>EditorUi.dp(getContext(),8)&&Math.abs(dx)>Math.abs(dy)*1.2f)mixerScrollGesture=true;
                if(mixerScrollGesture){layerScrollX=Math.max(0,Math.min(mixerMaxScroll(mw),mixerScrollStart-dx));invalidate();return true;}
                if(Math.abs(dx)<EditorUi.dp(getContext(),8)&&Math.abs(dy)<EditorUi.dp(getContext(),8))return true;
            }
            if(tap&&mixerScrollGesture){mixerScrollCandidate=false;mixerScrollGesture=false;return true;}
            if(tap)mixerScrollCandidate=false;
            if(padsMode&&!liveSet&&!settings&&padEngine!=null&&stripTouch(event,w,h))return true;
            final boolean dragging=action==MotionEvent.ACTION_MOVE||tap;
            if (tap && !liveSet && !settings && event.getY() > h*.09f && event.getY() < h*.145f
                    && event.getX() >= w*.59f && event.getX() < w*.69f) {
                int empty = firstEmptyLayer();
                if (empty >= 0) chooseLayerSource(empty);
                return true;
            }
            if (tap && event.getY() > h*.09f && event.getY() < h*.145f && event.getX() > w*.69f) {
                if (event.getX() < w*.768f) { liveSet = false; settings = false; padsMode = false; }
                else if (event.getX() < w*.837f) { liveSet = false; settings = false; padsMode = true; MainActivity.this.closeDockedInspector(); MainActivity.this.ensureFactoryPads(); if(!continuousPadActive&&padEngine!=null){padEngine.setEnabled(true,true);}applyPadStripAudio(); }
                else if (event.getX() < w*.912f) { liveSet = true; settings = false; }
                else { settings = true; liveSet = false; }
                invalidate(); return true;
            }
            if (settings && tap) {
                if(event.getY()>=h*.475f&&event.getY()<h*.55f&&event.getX()<w*.48f){
                    float actionRightTap=Math.min(w-52,430);
                    boolean leftColumn=event.getX()<(52+actionRightTap)/2f,topRow=event.getY()<h*.512f;
                    if(topRow){if(leftColumn)onTransposeTap();else toggleSustainPolarity();}
                    else if(leftColumn)showPadChannelChooser();else showSwitchTimeChooser();
                    return true;
                }
                if(event.getX()>w*.48f&&event.getY()>h*.50f){
                    if(event.getY()>=h*.50f&&event.getY()<h*.555f)showAudioEngineChooser();
                    else if(event.getY()>=h*.56f&&event.getY()<h*.615f)showAudioSampleRateChooser();
                    else if(event.getY()>=h*.62f&&event.getY()<h*.67f)showAudioBufferChooser();
                    else if(event.getY()>h*.81f&&event.getY()<h*.87f){audioEngine.stop();audioEngine.start();invalidate();}
                    return true;
                }
                if (event.getY() > h * .28f && event.getY() < h * .40f && audioOutputManager != null) {
                    showAudioOutputChooser();
                    return true;
                }
                if (event.getY() > h * .40f && event.getY() < h * .52f && midiManager != null) {
                    showMidiDeviceChooser();return true;
                }
                if(event.getY()>h*.57f&&event.getY()<h*.67f){showMidiLearnChooser();return true;}
                if (event.getY() > h*.67f && event.getY() < h*.77f) {
                    if (audioEngine != null) audioEngine.allNotesOff();
                    invalidate(); return true;
                }
                if (event.getY() > h*.77f && event.getY() < h*.88f) { settings=false; invalidate(); }
                return true;
            }
            if (liveSet && tap && event.getY() > h * .235f && event.getY() < h * .90f) {
                float cardW = (w - 44 - 42) / 4f;
                int col = (int) ((event.getX() - 22) / (cardW + 14));
                int row = event.getY() > h * .55f ? 1 : 0;
                if (col >= 0 && col < 4) { selected = row * 4 + col; if(savingLiveSlot){savingLiveSlot=false;saveLiveSlot(liveBank,selected);}else loadLiveSlot(liveBank,selected);invalidate(); }
            }
            if(liveSet&&tap&&event.getY()>h*.14f&&event.getY()<h*.22f){liveBank=Math.max(0,Math.min(7,(int)(event.getX()/(w/8f))));selected=0;loadLiveNames();return true;}
            if(liveSet&&tap&&event.getY()>h*.90f&&event.getX()<300){savingLiveSlot=!savingLiveSlot;invalidate();return true;}
            if (!liveSet && !settings && tap && event.getY() >= h*.943f && event.getY() <= h*.991f) {
                if(dockInset!=0){if(event.getX()>=18&&event.getX()<=mw-18){panicMidiState();invalidate();}return true;}
                {float zl=Math.min(w*.34f,EditorUi.dp(getContext(),185))+EditorUi.dp(getContext(),12);
                 if(event.getX()>=zl&&event.getX()<=zl+EditorUi.dp(getContext(),170)){confirmResetMixer();return true;}}
                if(event.getX()>=18&&event.getX()<=Math.min(w*.34f,EditorUi.dp(getContext(),185))){showThemeChooser();return true;}
                if(dockInset==0&&event.getX()>=Math.max(w*.40f,w*.88f-EditorUi.dp(getContext(),230))&&event.getX()<=w*.88f-EditorUi.dp(getContext(),12)){choosePerformanceSlot();return true;}
                if (event.getX() >= w*.88f && event.getX() <= w-18) { panicMidiState(); invalidate(); return true; }
            }
            if (!liveSet && dragging && event.getY() > h * .17f && event.getY() < h * .93f) {
                float masterW=mixerMasterWidth(),masterX=mw-EditorUi.dp(getContext(),18)-masterW;
                if (event.getX() >= masterX && event.getX() <= masterX+masterW) {
                    float railTop = h*.17f+h*.12f, railBottom = h*.17f+h*cardFrac()-h*.09f;
                    if (event.getY() >= railTop-h*.035f && event.getY() <= railBottom+h*.035f) {
                        masterVolume = Math.max(0f, Math.min(1f, (railBottom - event.getY()) / (railBottom - railTop)));
                        getSharedPreferences("layers",MODE_PRIVATE).edit().putFloat("master_volume",masterVolume).apply();
                        if (audioEngine != null) audioEngine.setMaster(faderGain(masterVolume));
                        if (padEngine != null) padEngine.setMaster(faderGain(masterVolume));
                        invalidate(); return true;
                    }
                }
                int position=-1,layer=-1;
                float layerTouchX=event.getX()+layerScrollX;
                for(int p=0;p<activeLayerCount();p++){
                    int candidate=activeLayerAt(p);float cardX=mixerCardX(p,mw),cardW=mixerCardWidth(candidate,mw);
                    if(layerTouchX>=cardX&&layerTouchX<=cardX+cardW){position=p;layer=candidate;break;}
                }
                if (layer >= 0) {
                    focusedLayer=layer;
                    float cardX=mixerCardX(position,mw),cardW=mixerCardWidth(layer,mw);
                    if (tap && event.getY() >= h*.17f+h*.016f && event.getY() <= h*.17f+h*.063f) {
                        if (layerTouchX >= cardX+cardW*.54f && layerTouchX <= cardX+cardW*.70f) { setLayerSilenced(layer,!silenced[layer]); return true; }
                        else if (layerTouchX >= cardX+cardW*.74f && layerTouchX <= cardX+cardW*.90f) solo[layer] = !solo[layer];
                        applyLayerGains(); invalidate(); return true;
                    }
                    if (tap && event.getY() >= h*.17f+h*.098f && event.getY() <= h*.17f+h*.16f) {
                        if(layerTouchX >= cardX+cardW*.74f)showLayerActions(layer);
                        else{setLayerMuted(layer,!muted[layer]);applyLayerGains();invalidate();}
                        return true;
                    }
                    float navTop=h*.17f+h*.16f,navBottom=navTop+EditorUi.dp(getContext(),48);
                    if(tap&&!isPadLayer(layer)&&event.getY()>=navTop&&event.getY()<=navBottom){
                        if(layerTouchX<=cardX+cardW*.23f){stepLayerPreset(layer,-1);return true;}
                        if(layerTouchX>=cardX+cardW*.77f){stepLayerPreset(layer,1);return true;}
                    }
                    if(isPadLayer(layer)){
                        boolean continuous=engineNames[layer].startsWith("CONT");
                        int columns=continuous?3:2;
                        float gridLeft=cardX+EditorUi.dp(getContext(),10),gridRight=cardX+cardW*.78f;
                        float gridTop=h*.17f+h*.185f,gridBottom=h*.17f+h*cardFrac()-h*(continuous?.12f:.06f);
                        if(tap&&continuous&&layerTouchX>=gridLeft&&layerTouchX<=gridRight&&event.getY()>=h*.17f+h*cardFrac()-h*.085f&&event.getY()<=h*.17f+h*cardFrac()-h*.027f){padEngine.stopAll(true);invalidate();return true;}
                        if(tap&&layerTouchX>=gridLeft&&layerTouchX<=gridRight&&event.getY()>=gridTop&&event.getY()<=gridBottom){
                            float padGap=EditorUi.dp(getContext(),5),cellW=(gridRight-gridLeft-(columns-1)*padGap)/columns,cellH=(gridBottom-gridTop-3*EditorUi.dp(getContext(),7))/4;
                            int column=(int)((layerTouchX-gridLeft)/(cellW+padGap)),row=(int)((event.getY()-gridTop)/(cellH+EditorUi.dp(getContext(),7)));
                            int pad=row*columns+column;
                            if(column<columns&&row<4&&pad<(continuous?12:8)&&layerTouchX<=gridLeft+column*(cellW+padGap)+cellW&&event.getY()<=gridTop+row*(cellH+EditorUi.dp(getContext(),7))+cellH){
                                if(padEngine.loaded(pad,continuous)){padEngine.trigger(pad,continuous);flashingPadLayer=layer;flashingPad=pad;padFlashExpires=android.os.SystemClock.uptimeMillis()+180;postInvalidateDelayed(190);}else openPadPicker(pad,continuous);
                                invalidate();return true;
                            }
                        }
                        float railTop=h*.17f+h*.185f,railBottom=h*.17f+h*cardFrac()-h*.09f;
                        if(layerTouchX>=cardX+cardW*.82f&&event.getY()>=railTop-h*.035f&&event.getY()<=railBottom+h*.035f){
                            layerVolumes[layer]=Math.max(0f,Math.min(1f,(railBottom-event.getY())/(railBottom-railTop)));
                            applyLayerGains();invalidate();return true;
                        }
                        invalidate();
                        return true;
                    }
                    float railTop = h*.17f+h*.16f+EditorUi.dp(getContext(),48)+EditorUi.dp(getContext(),10), railBottom = h*.17f+h*cardFrac()-h*.09f;
                    // Handle the whole drag gesture, not only ACTION_UP. The
                    // wider hit area makes the fader usable on touchscreens.
                    if (event.getY() >= railTop - h*.035f && event.getY() <= railBottom + h*.035f) {
                        layerVolumes[layer] = Math.max(0f, Math.min(1f, (railBottom - event.getY()) / (railBottom - railTop)));
                        applyLayerGains();
                        invalidate();
                        return true;
                    }
                    float artTop=h*.17f+h*.16f,artBottom=artTop+EditorUi.dp(getContext(),48);
                    if(tap){openLayerEditor(layer);return true;}
                }
            }
            return true;
        }
    }
}
