package com.classickeys.classicplayer;

import android.media.AudioAttributes;
import android.media.AudioDeviceInfo;
import android.media.AudioFormat;
import android.media.AudioTrack;
import android.media.AudioManager;
import android.content.Context;
import android.os.Build;
import android.os.Process;

/** Native SoundFont renderer used by all six Android mixer layers. */
final class PolySynthEngine {
    private static final int RATE = 44100;
    // Also use a 128-frame render quantum in the compatibility backend.
    private static final int FRAMES = 128;
    private volatile AudioTrack track;
    private Thread renderThread;
    private volatile boolean running;
    private static final int MAX_BUFFER_FRAMES = 4800;
    private volatile int bufferFrames = 512;
    private volatile AudioDeviceInfo preferredDevice;
    private volatile String outputError = "";
    private volatile boolean nativeOutputActive;
    private volatile boolean oboePreferred;
    // 0: native endpoint, 1: fixed 44.1 kHz, 2: fixed 48 kHz output.
    // The synth itself remains at 44.1 kHz in all modes.
    private volatile int sampleRateMode = 0;
    private Thread outputMonitor;
    private final android.os.Handler recoveryHandler=new android.os.Handler(android.os.Looper.getMainLooper());
    private volatile boolean outputWanted,settlingChecked;
    private volatile int recoveryAttempts;
    private volatile boolean settlingRecovery;
    private boolean automaticRecovery;
    private final Runnable recoverOutput=()->{
        synchronized(this){
            if(!outputWanted||(!settlingRecovery&&recoveryAttempts>=3))return;
            boolean settling=settlingRecovery;settlingRecovery=false;
            if(!settling)recoveryAttempts++;
            android.util.Log.w("ClassicAudio","Automatic reopen "+recoveryAttempts+" settling="+settling+" buffer="+bufferFrames);
            automaticRecovery=true;
            try{stop();nativeAllNotesOff();start();}finally{automaticRecovery=false;}
        }
    };
    synchronized void reopenForRouteChange(){
        if(!outputWanted)return;
        recoveryAttempts=0;recoveryHandler.removeCallbacks(recoverOutput);
        recoveryHandler.postDelayed(recoverOutput,180);
    }
    private void requestRecovery(){recoveryHandler.removeCallbacks(recoverOutput);recoveryHandler.postDelayed(recoverOutput,180);}
    private boolean excessiveLatency(int effective,int burst,double measured){
        int expected=((bufferFrames+Math.max(1,burst)-1)/Math.max(1,burst))*Math.max(1,burst);
        return effective>expected+Math.max(1,burst)||measured>1000.0*(expected+2*Math.max(1,burst))/RATE+8;
    }

    // Experimental direct USB driver (see UsbDirectAudio). Wanted = the user's choice; Active = running now.
    private Context appContext;
    private final UsbDirectAudio usbDirect=new UsbDirectAudio();
    private volatile boolean usbDirectWanted,usbDirectActive,usbDirectFallingBack;
    private volatile String usbDirectMessage="";
    private AudioManager audioManager;
    private int hardwareBurst=FRAMES;
    private volatile long lastTrackWrite;
    private volatile int renderPeakMicros;
    private volatile int renderSlowBlocks;
    private volatile int renderMeasuredBlocks;

    PolySynthEngine() { }
    PolySynthEngine(Context context) {
        appContext=context.getApplicationContext();
        audioManager=(AudioManager)context.getSystemService(Context.AUDIO_SERVICE);
        if(audioManager!=null)try {
            int burst=Integer.parseInt(audioManager.getProperty(AudioManager.PROPERTY_OUTPUT_FRAMES_PER_BUFFER));
            hardwareBurst=Math.max(1,burst);nativeSetOutputDefaults(RATE,burst);
        }catch(NumberFormatException ignored){ }
    }

    int bufferFrames() { return bufferFrames; }
    boolean oboePreferred() { return oboePreferred; }
    boolean nativeRatePreferred() { return sampleRateMode==0; }
    int sampleRateMode() { return sampleRateMode; }
    synchronized void setSampleRateMode(int mode) {
        mode=Math.max(0,Math.min(2,mode));
        if(sampleRateMode==mode)return;
        boolean restart=running&&nativeOutputActive;
        if(restart)stop();
        sampleRateMode=mode;
        if(restart)start();
    }
    synchronized void setNativeRatePreferred(boolean preferred) {
        setSampleRateMode(preferred?0:1);
    }
    synchronized void setOboePreferred(boolean preferred) {
        if(oboePreferred==preferred)return;
        boolean restart=running;
        stop();
        oboePreferred=preferred;
        if(restart)start();
    }
    int activeBufferFrames() {
        if(nativeOutputActive)return nativeOutputInfo()[1];
        AudioTrack current=track;
        try{return current==null?0:current.getBufferSizeInFrames();}
        catch(IllegalStateException e){return 0;}
    }
    int bufferCapacityFrames() {
        if(nativeOutputActive)return nativeOutputInfo()[10];
        AudioTrack current=track;
        try{return current==null?0:Build.VERSION.SDK_INT>=24
            ?current.getBufferCapacityInFrames():current.getBufferSizeInFrames();}
        catch(IllegalStateException e){return 0;}
    }
    synchronized void setBufferFrames(int frames) {
        if(frames!=128&&frames!=256&&frames!=512&&frames!=1024&&frames!=2048&&frames!=4800)
            throw new IllegalArgumentException("Invalid buffer size");
        if(bufferFrames==frames&&(!running||nativeOutputActive))return;
        bufferFrames=frames;
        AudioTrack current=track;
        if(running&&!nativeOutputActive&&current!=null&&Build.VERSION.SDK_INT>=24){
            try {
                int applied=current.setBufferSizeInFrames(frames);
                if(applied>0)return;
                android.util.Log.w("ClassicAudio","AudioTrack rejected buffer request "+frames+" (error "+applied+")");
            } catch(IllegalStateException e) {
                android.util.Log.w("ClassicAudio","AudioTrack buffer change requires restart",e);
            }
        }
        boolean restart=running;
        stop();
        if(restart)start();
    }
    boolean usbDirectWanted() { return usbDirectWanted; }
    boolean usbDirectActive() { return usbDirectActive; }
    String usbDirectMessage() { return usbDirectMessage; }
    synchronized void setUsbDirectWanted(boolean wanted) {
        if(usbDirectWanted==wanted)return;
        boolean restart=running;
        stop();
        usbDirectWanted=wanted;usbDirectMessage="";
        if(restart)start();
    }
    /** The USB driver stopped by itself (cable pulled): go back to the normal output. */
    private void usbDirectLost() {
        if(usbDirectFallingBack)return;
        usbDirectFallingBack=true;
        new Thread(()->{
            synchronized(PolySynthEngine.this){
                usbDirectWanted=false;
                stop();usbDirectMessage="USB direto parou (cabo removido?) · voltou para a saída normal";
                start();
            }
            usbDirectFallingBack=false;
        },"classic-usb-fallback").start();
    }
    String outputStatus() {
        if(usbDirectActive){
            if(!usbDirect.isRunning())usbDirectLost();
            return usbDirect.status();
        }
        if(nativeOutputActive){
            int[] info=nativeOutputInfo();
            return String.format(java.util.Locale.US,
                "Motor 44.1 kHz · saída %.1f kHz · "+(sampleRateMode==0?"nativa via SRC Oboe":sampleRateMode==2?"48 kHz via SRC":"44,1 fixa")+" · buffer %d/%d (pedido %d) · burst %d · xruns %d · busy %d · cb %.1f/max %.1f/prazo %.1f ms",
                info[0]/1000.0,info[1],info[10],bufferFrames,info[2],info[7],info[9],
                info[11]/1000.0,info[13]/1000.0,info[0]>0?info[12]*1000.0/info[0]:0.0);
        }
        AudioTrack current=track;
        try {
            if(current==null)return "Áudio parado "+outputError;
            int activeFrames=activeBufferFrames();
            int capacityFrames=bufferCapacityFrames();
            return String.format(java.util.Locale.US,"%.1f kHz · pedido %d · ativo %d/%d frames",
                current.getSampleRate()/1000.0,bufferFrames,activeFrames,capacityFrames)+
            (sampleRateMode!=1?(oboePreferred?" · Oboe indisponível; taxa solicitada não aplicada":" · taxa solicitada requer Oboe"):
                " · 44,1 kHz fixos")+
            (Build.VERSION.SDK_INT>=24?" · underruns: "+current.getUnderrunCount():"");
        } catch(IllegalStateException e) { return "Reconectando áudio"; }
    }
    String nordVoiceStatus() {
        int[] m=nativeMidiQueueDiagnostics();
        return String.format(java.util.Locale.US,"NPNO: vozes %d · teclas seguras %d · presas pelo pedal %d · pedal %s",m[7],m[8],m[9],m[10]!=0?"ON":"off");
    }
    String outputDspStatus() {
        int[] midi=nativeMidiQueueDiagnostics();
        if(usbDirectActive)return String.format(java.util.Locale.US,"DSP: driver USB próprio · MIDI→app %.1f/máx %.1f ms · fila %d/pico %d · estouros %d",midiAppLagLastMs,midiAppLagMaxMs,midi[0],midi[1],midi[2]);
        String queue=String.format(java.util.Locale.US,
            "MIDI→app %.1f/máx %.1f ms · fila %d/pico %d · estouros %d · locks fila/synth %d/%d · espera máx %.1f ms · clipping PCM em %d blocos ",
            midiAppLagLastMs,midiAppLagMaxMs,midi[0],midi[1],midi[2],midi[3],midi[4],midi[5]/1000.0,midi[6]);
        if(nativeOutputActive)return sampleRateMode==1
            ?"DSP: Oboe SRC desligado · motor e fluxo 44,1 kHz · "+queue
            :"DSP: conversão de taxa · motor 44,1 kHz · "+queue;
        if(renderMeasuredBlocks==0)return "DSP: medindo blocos de áudio... · "+queue;
        return String.format(java.util.Locale.US,
            "DSP pico/2s %.2f/%.2f ms · blocos lentos %d/%d · %s",
            renderPeakMicros/1000.0,FRAMES*1000.0/RATE,renderSlowBlocks,renderMeasuredBlocks,queue);
    }
    boolean isRunning() { return running; }
    String outputMode() {
        if(usbDirectActive)return "USB DIRETO · driver próprio (experimental)";
        if(!nativeOutputActive)return "AudioTrack · Android Media · PCM 16-bit"+
            (oboePreferred?" · Oboe indisponível nesta rota":"");
        int[] info=nativeOutputInfo();
        return "Oboe / "+(info[4]==2?"AAudio":"OpenSL ES")+" · "+(info[5]==12?"baixa latência":"modo padrão")+
            " · "+(info[6]==0?"exclusivo":"compartilhado");
    }
    String outputLatency() {
        if(usbDirectActive)return String.format(java.util.Locale.US,"Fila USB: cerca de %.0f ms + o buffer da própria interface",usbDirect.queuedMillis());
        if(!usbDirectMessage.isEmpty())return usbDirectMessage;
        double millis=outputLatencyMillis();
        return nativeOutputActive
            ?millis<0?"Latência Oboe indisponível · medir com loopback"
                :String.format(java.util.Locale.US,"Saída nativa estimada: %.1f ms · sem MIDI/loopback",millis)
            :String.format(java.util.Locale.US,"Limite da fila: %.1f ms · latência total depende da interface",
                activeBufferFrames()*1000.0/RATE);
    }
    double outputLatencyMillis() { return nativeOutputActive?nativeOutputLatency():-1; }
    int[] outputInfo() { return nativeOutputActive?nativeOutputInfo():new int[14]; }
    int[] midiQueueDiagnostics() { return nativeMidiQueueDiagnostics(); }

    static { System.loadLibrary("classic_player_native"); }

    private static native boolean nativeLoadLayer(int layer, String absolutePath);
    private static native boolean nativeLoadDx7(int layer, String absolutePath);
    private static native String nativeNordLoadInfo();
    String nordLoadInfo() { return nativeNordLoadInfo(); }
    private static native String nativeLoadNord(int layer, String absolutePath, long decodedBudgetBytes, boolean finitePiano,int request);
    private static native String nativeLoadNsmp(int layer, String absolutePath, long decodedBudgetBytes,int request);
    private static native String nativeNsmpLoadInfo();
    private static native void nativeLoadNsmpTestTone(int layer);
    private static native void nativeSetNordEqMode(int layer, int mode);
    private static native void nativeSetLayerPolyphony(int layer, int cap);
    private static native void nativeSetNordOptions(int layer, int dynamic, boolean soft, boolean reflections, float decaySeconds);
    private static native void nativeSetNordVelocityCalibration(int layer, int soft, int mid, int hard);
    private static native int nativeEngineType(int layer);
    private static native int nativeDx7PatchCount(int layer);
    private static native String nativeDx7PatchName(int layer, int patch);
    private static native boolean nativeSetDx7Patch(int layer, int patch);
    private static native void nativeActivateAnalog(int layer);
    private static native int nativeAnalogPresetCount();
    private static native String nativeAnalogPresetName(int preset);
    private static native boolean nativeSetAnalogPreset(int layer, int preset);
    private static native void nativeSetAnalogControls(int layer,float[] values,int[] flags);
    private static native void nativeActivateHammond(int layer);
    private static native int nativeHammondPresetCount();
    private static native String nativeHammondPresetName(int preset);
    private static native void nativeHammondAdvanced(int layer,float[] values);
    void setHammondAdvanced(int layer,float[] values){nativeHammondAdvanced(layer,values);}
    private static native boolean nativeSetHammondPreset(int layer, int preset);
    private static native void nativeSetHammondControls(int layer, int[] bars, int leslie, boolean updateLeslie, int percussion, float click, float leakage, float drive, float level, int vibrato, boolean percussionSoft, boolean percussionSlow, float leslieBalance);
    private static native void nativeUnloadAll();
    private static native void nativeClearLayer(int layer);
    private static native void nativeSetMaster(float value);
    private static native void nativeSetLayerGain(int layer, float value);
    private static native void nativeSetLayerPan(int layer,float value);
    private static native void nativeSetLayerEnvelope(int layer, float attack, float release);
    private static native void nativeSetSf2OriginalSound(int layer, boolean original);
    private static native void nativeSetLayerTone(int layer,float cutoff,float reverb,float compMix,float chorus);
    private static native void nativeSetLayerEq(int layer,float lowDb,float midDb,float highDb,float lowFrequency,float midFrequency,float highFrequency,float lowQ,float midQ,float highQ,float highPassHz,float lowPassHz);
    private static native void nativeSetLayerCompressor(int layer,float threshold,float ratio,float attackMs,float releaseMs,float makeupDb);
    private static native void nativeSetLayerReverb(int layer,float size,float damping,float width);
    private static native void nativeSetLayerAdsr(int layer,float decayMs,float sustainPercent);
    private static native void nativeSetLayerVelocity(int layer,int low,int high,boolean sensitivityOff,int outMin,int outMax,float slope,int timbreFloor);
    private static native void nativeSetLayerRouting(int layer,int channel,int octave,int lowNote,int highNote,int velocityCurve,boolean sustainEnabled,int mode);
    private static native void nativeSetLayerModulationEnabled(int layer,boolean enabled);
    private static native void nativeSetMasterEffects(float reverb, float chorus);
    private static native int nativePresetCount(int layer);
    private static native String nativePresetName(int layer, int preset);
    private static native boolean nativeSetPreset(int layer, int preset);
    private static native void nativeNoteOn(int note, int velocity,int channel);
    private static native void nativeNoteOff(int note,int channel);
    private static native void nativeControl(int controller, int value,int channel);
    private static native void nativeAllNotesOff();
    private static native void nativeSetNordExtras(int layer, boolean longRelease, boolean stringRes);
    private static native void nativePitchBend(int value14, int channel);
    private static native void nativeSwitchFade(int mode, int milliseconds);
    private static native void nativeSetVelocityTable(int layer, int[] values);
    private static native void nativeSetGlobalTranspose(int semitones);
    private static native void nativeSetSustainInverted(boolean inverted);
    private static native void nativeRender(short[] output, int frames);
    private static native float nativeLayerPeak(int layer);
    private static native float nativeMasterPeak();
    private static native float nativeRenderLoadAverage();
    private static native float nativeRenderLoadPeak();
    /** Audio callback load in percent of its time budget: {average, recent peak}. */
    float[] renderLoad() { return new float[]{nativeRenderLoadAverage(), nativeRenderLoadPeak()}; }
    private static native int nativeActiveVoices(int layer);
    private static native int nativeVoiceBudget(int layer);
    private static native boolean nativeStartOutput(int deviceId,int bufferFrames,int sampleRateMode);
    private static native void nativeStopOutput();
    private static native int[] nativeOutputInfo();
    private static native int[] nativeMidiQueueDiagnostics();
    private static native double nativeOutputLatency();
    private static native boolean nativeActivateElectricPiano(int layer,int request);
    private static native void nativeElectricPianoControls(int layer,float[] controls);
    boolean activateElectricPiano(int layer){return nativeActivateElectricPiano(layer,beginLayerLoad(layer));}
    boolean activateElectricPiano(int layer,int request){return nativeActivateElectricPiano(layer,request);}
    void setElectricPianoControls(int layer,float[] controls){nativeElectricPianoControls(layer,controls);}
    private static native void nativeSetOutputDefaults(int sampleRate,int framesPerBurst);
    int activeVoices(int layer) { return nativeActiveVoices(layer); }
    int voiceBudget(int layer) { return nativeVoiceBudget(layer); }

    /** Time from the MIDI device timestamp to the app handling it (USB/MIDI stack plus our receiver thread). */
    static volatile double midiAppLagLastMs=0,midiAppLagMaxMs=0;

    synchronized void start() {
        if (running) return;
        if(!automaticRecovery)recoveryAttempts=0;
        stop();
        outputWanted=true;outputError="";
        if(usbDirectWanted&&appContext!=null){
            android.hardware.usb.UsbDevice device=UsbDirectAudio.findCandidate((android.hardware.usb.UsbManager)appContext.getSystemService(Context.USB_SERVICE));
            String error=usbDirect.open(appContext,device,Math.max(4,bufferFrames*1000/RATE));
            if(error==null){usbDirectActive=true;usbDirectMessage="";running=true;return;}
            usbDirectMessage=error;   // keep going: Oboe / AudioTrack below
        }
        if(oboePreferred&&nativeStartOutput(preferredDevice==null?0:preferredDevice.getId(),bufferFrames,sampleRateMode)){
            nativeOutputActive=true;running=true;
            outputMonitor=new Thread(this::monitorOutput,"classic-output-monitor");
            outputMonitor.start();return;
        }
        // Keep the stable v0.3.4 AudioTrack MEDIA route as the default. In
        // the explicit Oboe experiment, fall back only if native output fails.
        try{track=createTrack();}catch(RuntimeException e){android.util.Log.w("ClassicAudio","AudioTrack open failed",e);track=null;}
        if(track==null){
            // Retain Oboe as a compatibility fallback for devices where the
            // framework cannot initialize AudioTrack in the requested format.
            if(nativeStartOutput(preferredDevice==null?0:preferredDevice.getId(),bufferFrames,sampleRateMode)){
                nativeOutputActive=true;running=true;
                outputMonitor=new Thread(this::monitorOutput,"classic-output-monitor");
                outputMonitor.start();return;
            }
            outputError=preferredDevice==null?"Falha ao abrir saída de áudio":"Interface de áudio indisponível";
            requestRecovery();return;
        }
        nativeOutputActive=false;
        outputError="";
        renderPeakMicros=0;renderSlowBlocks=0;renderMeasuredBlocks=0;
        running = true;
        renderThread = new Thread(this::render, "classic-sf2-audio");
        renderThread.setPriority(Thread.MAX_PRIORITY);
        lastTrackWrite=android.os.SystemClock.uptimeMillis();
        renderThread.start();
        outputMonitor=new Thread(this::monitorOutput,"classic-output-monitor");outputMonitor.start();
    }

    private AudioTrack createTrack() {
        int min = AudioTrack.getMinBufferSize(RATE, AudioFormat.CHANNEL_OUT_STEREO, AudioFormat.ENCODING_PCM_16BIT);
        if(min<=0)return null;
        AudioTrack.Builder builder = new AudioTrack.Builder()
                // MEDIA is routed to USB Audio Class interfaces by Android's
                // normal media policy; GAME can remain pinned to the speaker
                // on several devices even when setPreferredDevice succeeds.
                .setAudioAttributes(new AudioAttributes.Builder().setUsage(AudioAttributes.USAGE_MEDIA)
                        .setContentType(AudioAttributes.CONTENT_TYPE_MUSIC).build())
                .setAudioFormat(new AudioFormat.Builder().setSampleRate(RATE)
                        .setEncoding(AudioFormat.ENCODING_PCM_16BIT)
                        .setChannelMask(AudioFormat.CHANNEL_OUT_STEREO).build())
                // Reserve enough capacity for the largest choice. The live
                // buffer limit below controls how much audio may queue.
                .setBufferSizeInBytes(Math.max(min,
                    (Build.VERSION.SDK_INT>=24?MAX_BUFFER_FRAMES:bufferFrames)*4))
                .setTransferMode(AudioTrack.MODE_STREAM);
        if (Build.VERSION.SDK_INT >= 26)
            builder.setPerformanceMode(AudioTrack.PERFORMANCE_MODE_LOW_LATENCY);
        AudioTrack result = builder.build();
        if(result.getState()!=AudioTrack.STATE_INITIALIZED){result.release();return null;}
        if(preferredDevice!=null&&!result.setPreferredDevice(preferredDevice)){
            result.release();return null;
        }
        // getMinBufferSize() is the minimum capacity for creating a track,
        // not the minimum write queue. Let Android report the effective
        // value for each requested buffer size.
        if(Build.VERSION.SDK_INT>=24){
            int appliedFrames=result.setBufferSizeInFrames(bufferFrames);
            if(appliedFrames<0)android.util.Log.w("ClassicAudio",
                "AudioTrack rejected buffer request "+bufferFrames+" frames (error "+appliedFrames+")");
        }
        android.util.Log.i("ClassicAudio","AudioTrack open requested="+bufferFrames+" effective="+(Build.VERSION.SDK_INT>=24?result.getBufferSizeInFrames():-1)+" burst="+hardwareBurst+" performance="+(Build.VERSION.SDK_INT>=26?result.getPerformanceMode():-1));
        return result;
    }

    synchronized void stop() {
        outputWanted=false;settlingRecovery=false;recoveryHandler.removeCallbacks(recoverOutput);
        running = false;
        boolean interrupted=false;
        if(outputMonitor!=null){
            outputMonitor.interrupt();
            while(outputMonitor.isAlive())try{outputMonitor.join();}catch(InterruptedException e){interrupted=true;}
            outputMonitor=null;
        }
        if(usbDirectActive){usbDirect.close();usbDirectActive=false;}
        if(nativeOutputActive){nativeStopOutput();nativeOutputActive=false;}
        // Unblock WRITE_BLOCKING before joining. Never release a track while
        // its writer is still alive, nor let an old writer join a new session.
        AudioTrack current=track;
        if(current!=null)try { current.pause(); } catch(IllegalStateException ignored) { }
        if(renderThread!=null)while(renderThread.isAlive())try { renderThread.join(); }
            catch(InterruptedException e){interrupted=true;}
        renderThread = null;
        if(interrupted)Thread.currentThread().interrupt();
    }

    boolean loadLayer(int layer, String absolutePath) { return absolutePath != null && nativeLoadLayer(layer, absolutePath); }
    boolean loadDx7(int layer, String absolutePath) { return absolutePath != null && nativeLoadDx7(layer, absolutePath); }
    String loadNord(int layer, String path, long decodedBudgetBytes, boolean finitePiano) {
        return path == null ? "Arquivo NPNO indisponível" : nativeLoadNord(layer, path, decodedBudgetBytes, finitePiano,beginLayerLoad(layer));
    }
    String loadNsmp(int layer, String path, long decodedBudgetBytes) {
        return path == null ? "Arquivo NSMP indisponível" : nativeLoadNsmp(layer, path, decodedBudgetBytes,beginLayerLoad(layer));
    }
    private static native int nativeBeginLayerLoad(int layer);
    private static native boolean nativeLayerLoadCurrent(int layer,int request);
    int beginLayerLoad(int layer){return nativeBeginLayerLoad(layer);}
    boolean layerLoadCurrent(int layer,int request){return nativeLayerLoadCurrent(layer,request);}
    String loadNord(int layer,String path,long budget,boolean finite,int request){return nativeLoadNord(layer,path,budget,finite,request);}
    String loadNsmp(int layer,String path,long budget,int request){return nativeLoadNsmp(layer,path,budget,request);}
    String nsmpLoadInfo() { return nativeNsmpLoadInfo(); }
    /** Generated looping sine instrument for the instrumented regression test. */
    void loadNsmpTestTone(int layer) { nativeLoadNsmpTestTone(layer); }
    void setNordEqMode(int layer, int mode) { nativeSetNordEqMode(layer, mode); }
    void setLayerPolyphony(int layer, int cap) { nativeSetLayerPolyphony(layer, cap); }
    void setNordOptions(int layer, int dynamic, boolean soft, boolean reflections, float decaySeconds) { nativeSetNordOptions(layer, dynamic, soft, reflections, decaySeconds); }
    void setNordVelocityCalibration(int layer,int soft,int mid,int hard){nativeSetNordVelocityCalibration(layer,soft,mid,hard);}
    int engineType(int layer) { return nativeEngineType(layer); }
    int dx7PatchCount(int layer) { return nativeDx7PatchCount(layer); }
    String dx7PatchName(int layer, int patch) { return nativeDx7PatchName(layer, patch); }
    boolean setDx7Patch(int layer, int patch) { return nativeSetDx7Patch(layer, patch); }
    void activateAnalog(int layer) { nativeActivateAnalog(layer); }
    int analogPresetCount() { return nativeAnalogPresetCount(); }
    String analogPresetName(int preset) { return nativeAnalogPresetName(preset); }
    boolean setAnalogPreset(int layer, int preset) { return nativeSetAnalogPreset(layer, preset); }
    void setAnalogControls(int layer,float[] values,int[] flags){nativeSetAnalogControls(layer,values,flags);}
    void activateHammond(int layer) { nativeActivateHammond(layer); }
    int hammondPresetCount() { return nativeHammondPresetCount(); }
    String hammondPresetName(int preset) { return nativeHammondPresetName(preset); }
    boolean setHammondPreset(int layer, int preset) { return nativeSetHammondPreset(layer, preset); }
    void setHammondControls(int layer,int[] bars,int leslie,boolean updateLeslie,int percussion,float click,float leakage,float drive,float level,int vibrato,boolean percussionSoft,boolean percussionSlow,float leslieBalance){nativeSetHammondControls(layer,bars,leslie,updateLeslie,percussion,click,leakage,drive,level,vibrato,percussionSoft,percussionSlow,leslieBalance);}
    void setMaster(float value) { nativeSetMaster(value); }
    void clearLayer(int layer) { nativeClearLayer(layer); }
    void setLayerGain(int layer, float value) { nativeSetLayerGain(layer, value); }
    void setLayerPan(int layer,float value){nativeSetLayerPan(layer,value);}
    void setLayerEnvelope(int layer, float attack, float release) { nativeSetLayerEnvelope(layer, attack, release); }
    void setSf2OriginalSound(int layer, boolean original) { nativeSetSf2OriginalSound(layer, original); }
    void setLayerTone(int layer,float cutoff,float reverb,float compMix,float chorus){nativeSetLayerTone(layer,cutoff,reverb,compMix,chorus);}
    void setLayerEq(int layer,float low,float mid,float high,float lowFrequency,float midFrequency,float highFrequency,float lowQ,float midQ,float highQ,float highPassHz,float lowPassHz){nativeSetLayerEq(layer,low,mid,high,lowFrequency,midFrequency,highFrequency,lowQ,midQ,highQ,highPassHz,lowPassHz);}
    void setLayerCompressor(int layer,float threshold,float ratio,float attack,float release,float makeup){nativeSetLayerCompressor(layer,threshold,ratio,attack,release,makeup);}
    void setLayerReverb(int layer,float size,float damping,float width){nativeSetLayerReverb(layer,size,damping,width);}
    void setLayerAdsr(int layer,float decayMs,float sustainPercent){nativeSetLayerAdsr(layer,decayMs,sustainPercent);}
    void setLayerVelocity(int layer,int low,int high,boolean sensitivityOff,int outMin,int outMax,float slope,int timbreFloor){nativeSetLayerVelocity(layer,low,high,sensitivityOff,outMin,outMax,slope,timbreFloor);}
    void setLayerRouting(int layer,int channel,int octave,int low,int high,int velocityCurve,boolean sustain,int mode){nativeSetLayerRouting(layer,channel,octave,low,high,velocityCurve,sustain,mode);}
    void setLayerModulationEnabled(int layer,boolean enabled){nativeSetLayerModulationEnabled(layer,enabled);}
    void setMasterEffects(float reverb, float chorus) { nativeSetMasterEffects(reverb, chorus); }
    int presetCount(int layer) { return nativePresetCount(layer); }
    String presetName(int layer, int preset) { return nativePresetName(layer, preset); }
    boolean setPreset(int layer, int preset) { return nativeSetPreset(layer, preset); }
    synchronized boolean setPreferredDevice(AudioDeviceInfo device) {
        if(running&&((preferredDevice==null&&device==null)||(preferredDevice!=null&&device!=null&&preferredDevice.getId()==device.getId())))return true;
        if(nativeOutputActive){
            if(preferredDevice!=null&&device!=null&&preferredDevice.getId()==device.getId())return true;
            AudioDeviceInfo previous=preferredDevice;
            stop();preferredDevice=device;start();
            if(running)return true;
            preferredDevice=previous;
            start();
            return false;
        }
        AudioDeviceInfo previous=preferredDevice;
        preferredDevice=device;
        AudioTrack current=track;
        try{
            if(current==null){
                if(outputWanted&&!running){recoveryAttempts=0;start();return running;}
                return true; // retain a fresh device ID for the next start/reconnect
            }
            if(current.setPreferredDevice(device)){
                if(Build.VERSION.SDK_INT>=24)current.setBufferSizeInFrames(bufferFrames);
                return true;
            }
        }catch(IllegalStateException ignored){ }
        preferredDevice=previous;
        return false;
    }
    AudioDeviceInfo routedDevice() {
        if(nativeOutputActive&&audioManager!=null){
            int id=nativeOutputInfo()[3];
            for(AudioDeviceInfo device:audioManager.getDevices(AudioManager.GET_DEVICES_OUTPUTS))
                if(device.getId()==id)return device;
            return null;
        }
        AudioTrack current=track;
        try{return current==null?null:current.getRoutedDevice();}catch(IllegalStateException e){return null;}
    }
    void noteOn(int note, int velocity,int channel) { nativeNoteOn(note, velocity,channel); }
    void noteOff(int note,int channel) { nativeNoteOff(note,channel); }
    void control(int controller,int value,int channel){nativeControl(controller,value,channel);}
    void setSustain(int channel,boolean on) { nativeControl(64, on ? 127 : 0,channel); }
    void allNotesOff() { nativeAllNotesOff(); }
    void setNordExtras(int layer, boolean longRelease, boolean stringRes) { nativeSetNordExtras(layer, longRelease, stringRes); }
    void pitchBend(int value14, int channel) { nativePitchBend(value14, channel); }
    /** mode 0 fade out, 1 fade in, 2 start silent then fade in. */
    static void switchFade(int mode, int milliseconds) { nativeSwitchFade(mode, milliseconds); }
    /** Drawn velocity curve (128 outputs for inputs 0..127), or null to go back to the shaped curve. */
    void setVelocityTable(int layer, int[] values) { nativeSetVelocityTable(layer, values); }
    private volatile int globalTranspose;
    private volatile boolean sustainInverted;
    void setGlobalTranspose(int semitones) { globalTranspose=Math.max(-12,Math.min(12,semitones)); nativeSetGlobalTranspose(globalTranspose); }
    int globalTranspose() { return globalTranspose; }
    void setSustainInverted(boolean inverted) { sustainInverted=inverted; nativeSetSustainInverted(inverted); }
    boolean sustainInverted() { return sustainInverted; }
    float layerPeak(int layer) { return nativeLayerPeak(layer); }
    float masterPeak() { return nativeMasterPeak(); }
    void close() { stop(); nativeUnloadAll(); }

    private void monitorOutput() {
        long opened=android.os.SystemClock.uptimeMillis(),stable=0;
        try {
            while(running){
                Thread.sleep(100);if(!running)break;
                if(!nativeOutputActive){
                    long now=android.os.SystemClock.uptimeMillis();AudioTrack current=track;
                    if(current==null||now-lastTrackWrite>1000){if(now-opened>2000)recoveryAttempts=0;requestRecovery();break;}
                    if(now-opened>=400&&recoveryAttempts<3&&Build.VERSION.SDK_INT>=26&&
                            (current.getPerformanceMode()!=AudioTrack.PERFORMANCE_MODE_LOW_LATENCY||excessiveLatency(current.getBufferSizeInFrames(),hardwareBurst,-1))){requestRecovery();break;}
                    if(!settlingChecked&&now-opened>=1000){
                        settlingChecked=true;
                        if(Build.VERSION.SDK_INT>=24&&excessiveLatency(current.getBufferSizeInFrames(),hardwareBurst,-1)){settlingRecovery=true;requestRecovery();break;}
                    }
                    continue;
                }
                int[] info=nativeOutputInfo();long now=android.os.SystemClock.uptimeMillis();
                boolean dead=now-opened>1000&&(info.length<15||info[14]<0||info[14]>750);
                if(info[8]!=0||dead){
                    if(stable>0&&now-stable>2000)recoveryAttempts=0;
                    android.util.Log.w("ClassicAudio","Recover error="+info[8]+" dead="+dead);
                    requestRecovery();break;
                }
                if(info[12]>0&&stable==0)stable=now;
                if(!settlingChecked&&stable>0&&now-stable>=1000){
                    settlingChecked=true;
                    if(excessiveLatency(info[1],info[2],nativeOutputLatency())){settlingRecovery=true;requestRecovery();break;}
                }
            }
        } catch(InterruptedException ignored){ }
        catch(RuntimeException e){android.util.Log.w("ClassicAudio","Output monitor failed",e);if(outputWanted)requestRecovery();}
    }

    private void render() {
        Process.setThreadPriority(Process.THREAD_PRIORITY_URGENT_AUDIO);
        short[] output = new short[FRAMES * 2];
        AudioTrack current=track;
        int failures=0;
        long windowStarted=System.nanoTime();
        int windowPeak=0,windowSlow=0,windowBlocks=0;
        final long blockDeadlineNanos=FRAMES*1000000000L/RATE;
        try {
        current.play();
        while (running) {
            long renderStarted=System.nanoTime();
            nativeRender(output, FRAMES);
            long renderElapsed=System.nanoTime()-renderStarted;
            windowPeak=Math.max(windowPeak,(int)Math.min(Integer.MAX_VALUE,renderElapsed/1000));
            if(renderElapsed>blockDeadlineNanos)windowSlow++;
            windowBlocks++;
            if(renderStarted-windowStarted>=2000000000L){
                renderPeakMicros=windowPeak;renderSlowBlocks=windowSlow;renderMeasuredBlocks=windowBlocks;
                windowStarted=renderStarted;windowPeak=0;windowSlow=0;windowBlocks=0;
            }
            if (current != null) {
                int offset = 0;
                while (running && offset < output.length) {
                    int written = current.write(output, offset, output.length - offset, AudioTrack.WRITE_BLOCKING);
                    if (written <= 0) {
                        if(!running)break;
                        android.util.Log.e("ClassicAudio", "AudioTrack write failed: " + written);
                        if(++failures>3)throw new IllegalStateException("AudioTrack error "+written);
                        current.release(); current=null; track=null;
                        if(!running)break;
                        current=createTrack();track=current;current.play();
                        break;
                    }
                    lastTrackWrite=android.os.SystemClock.uptimeMillis();
                    failures=0;
                    offset += written;
                }
            }
        }
        } catch(RuntimeException e) {
            outputError=e.toString();android.util.Log.e("ClassicAudio","Output stopped",e);
        } finally {
            running=false;
            if(current!=null)current.release();
            track=null;
            if(outputWanted)requestRecovery();
        }
    }
}
