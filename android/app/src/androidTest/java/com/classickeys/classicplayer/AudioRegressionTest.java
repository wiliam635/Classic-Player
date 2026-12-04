package com.classickeys.classicplayer;

import android.content.Context;
import android.content.Intent;
import android.graphics.Bitmap;
import android.util.Log;
import androidx.test.ext.junit.runners.AndroidJUnit4;
import androidx.test.platform.app.InstrumentationRegistry;
import org.junit.After;
import org.junit.Before;
import org.junit.Test;
import org.junit.runner.RunWith;
import java.io.*;
import java.lang.reflect.Method;
import java.util.Arrays;
import static org.junit.Assert.*;

/** Offline PCM tests call the actual APK renderer, not a mock DSP. No AudioTrack
 * is started: emulator timings are diagnostic, not tablet latency guarantees. */
@RunWith(AndroidJUnit4.class)
public class AudioRegressionTest {
    private static final int RATE = 44100, BLOCK = 256;
    private PolySynthEngine engine;
    private Context context;
    private File reports, sf2, dx7;
    private Method render;

    @Before public void prepare() throws Exception {
        context = InstrumentationRegistry.getInstrumentation().getTargetContext();
        // AGP pulls this directory BEFORE uninstalling the target APK. Ordinary
        // external-files output disappears when connected tests clean up.
        String additionalOutput = InstrumentationRegistry.getArguments().getString("additionalTestOutputDir");
        reports = additionalOutput == null
                ? new File(context.getExternalFilesDir(null), "audio-regression")
                : new File(additionalOutput, "audio-regression");
        assertTrue(reports.isDirectory() || reports.mkdirs());
        engine = new PolySynthEngine();
        for (int i = 0; i < 6; i++) engine.clearLayer(i);
        engine.allNotesOff();
        engine.setMaster(.7f);
        engine.setMasterEffects(0, 0);
        render = PolySynthEngine.class.getDeclaredMethod("nativeRender", short[].class, int.class);
        render.setAccessible(true);
        sf2 = new File(context.getCacheDir(), "regression-sine.sf2");
        SoundFontFixture.write(sf2);
        dx7 = new File(context.getCacheDir(), "regression-dx7.syx");
        try (InputStream in = context.getResources().openRawResource(R.raw.dx7_bank_1);
             OutputStream out = new FileOutputStream(dx7)) {
            byte[] buf = new byte[8192]; int n;
            while ((n = in.read(buf)) != -1) out.write(buf, 0, n);
        }
    }

    @After public void cleanup() { if (engine != null) engine.close(); }

    @Test public void sustainedRetriggersReleaseEveryVoice() throws Exception {
        activate(1,0);activate(2,1);activate(1,2);
        for(int cycle=0;cycle<4;cycle++){
            engine.setSustain(0,true);
            for(int n=0;n<300;n++){
                int note=48+n%24;engine.noteOn(note,70,0);pcm(1024);engine.noteOff(note,0);
                for(int layer=0;layer<3;layer++)assertTrue(engine.activeVoices(layer)<=engine.voiceBudget(layer));
            }
            engine.setSustain(0,false);pcm(RATE*5);
            for(int layer=0;layer<3;layer++)assertEquals("Leaked voices, layer "+layer,0,engine.activeVoices(layer));
            engine.noteOn(72,100,0);assertTrue(rms(pcm(RATE/10))>.0001);engine.noteOff(72,0);pcm(RATE*3);
        }
    }

    /** Measures the additional DECAY / SUSTAIN stage: held-note level must fall to about the sustain percentage, and 0 ms decay must change nothing. */
    private double heldLevelAfterOneSecond(int type, float decayMs, float sustainPercent) throws Exception {
        for (int i = 0; i < 6; i++) engine.clearLayer(i);
        activate(type, 0);
        engine.setLayerAdsr(0, decayMs, sustainPercent);
        engine.noteOn(60, 100, 0);
        pcm(RATE);                       // let attack and decay finish
        double level = rms(pcm(RATE / 4));
        engine.noteOff(60, 0); pcm(RATE * 2);
        return level;
    }
    private void assertAdsrStage(int type, String name) throws Exception {
        double plain = heldLevelAfterOneSecond(type, 0f, 100f);
        double neutral = heldLevelAfterOneSecond(type, 0f, 20f);        // 0 ms decay bypasses the stage even with 20 %
        double shaped = heldLevelAfterOneSecond(type, 300f, 20f);
        try (FileWriter w = new FileWriter(new File(reports, "adsr-" + name + ".json"))) {
            w.write("{\"plain\":" + plain + ",\"neutral\":" + neutral + ",\"shaped\":" + shaped + ",\"ratio\":" + (shaped / plain) + "}");
        }
        assertEquals(name + " 0 ms decay must be a bypass", plain, neutral, plain * 0.02);
        double ratio = shaped / plain;
        assertTrue(name + " decay to 20 % sustain, got ratio " + ratio, ratio > 0.12 && ratio < 0.32);
    }
    @Test public void sf2DecaySustainStage() throws Exception { assertAdsrStage(1, "sf2"); }
    @Test public void dx7DecaySustainStage() throws Exception { assertAdsrStage(2, "dx7"); }

    /** The same key struck again under the pedal must not stack a new voice on top of every held copy. */
    @Test public void nordPianoRestrikeUnderPedalDoesNotPileUpVoices() throws Exception {
        File npno = new File(context.getCacheDir(), "regression-royal.npno");
        try (InputStream in = androidx.test.platform.app.InstrumentationRegistry.getInstrumentation().getContext().getAssets().open("fixture-royal-grand.npno");
             OutputStream out = new FileOutputStream(npno)) {
            byte[] buf = new byte[1 << 16]; int n; while ((n = in.read(buf)) > 0) out.write(buf, 0, n);
        }
        String result = engine.loadNord(0, npno.getAbsolutePath(), 512L << 20, true);
        engine.setLayerGain(0, .5f);
        engine.setLayerRouting(0, -1, 0, 0, 127, 0, true, 0);
        engine.setSustain(0, true);
        int maxActive = 0;
        for (int i = 0; i < 40; i++) {
            engine.noteOn(60, 100, 0); pcm(RATE / 20);
            engine.noteOff(60, 0); pcm(RATE / 20);
            maxActive = Math.max(maxActive, engine.activeVoices(0));
        }
        assertTrue("NPNO fixture did not load: " + result, maxActive > 0);
        assertTrue("Re-struck key piled up " + maxActive + " voices", maxActive <= 6);
        engine.setSustain(0, false); pcm(RATE * 2);
    }

    /** Reverb send at 100% must leave an audible tail after the key is released, on every engine. */
    private double reverbTailRms(int type, float send) throws Exception {
        for (int i = 0; i < 6; i++) engine.clearLayer(i);
        engine.allNotesOff(); pcm(RATE / 2);
        if (type == 5) {
            engine.loadNsmpTestTone(0);
            engine.setLayerGain(0, .5f);
            engine.setLayerRouting(0, -1, 0, 0, 127, 0, true, 0);
        } else if (type == 6) {
            File npno = new File(context.getCacheDir(), "regression-royal.npno");
            try (InputStream in = androidx.test.platform.app.InstrumentationRegistry.getInstrumentation().getContext().getAssets().open("fixture-royal-grand.npno");
                 OutputStream out = new FileOutputStream(npno)) {
                byte[] buf = new byte[1 << 16]; int n; while ((n = in.read(buf)) > 0) out.write(buf, 0, n);
            }
            engine.loadNord(0, npno.getAbsolutePath(), 512L << 20, true);
            engine.setLayerGain(0, .5f);
            engine.setLayerRouting(0, -1, 0, 0, 127, 0, true, 0);
        } else activate(type, 0);
        if (type == 1) engine.setSf2OriginalSound(0, false);
        engine.setLayerReverb(0, 80, 30, 100);
        engine.setLayerTone(0, 100, send, 0, 0);
        engine.noteOn(60, 100, 0); pcm(RATE / 5);
        engine.noteOff(60, 0);
        pcm(RATE / 10);                       // let the dry release finish
        short[] tail = pcm(RATE / 2);
        double r = rms(tail);
        Log.i("AudioRegression", "reverbTail type=" + type + " send=" + send + " rms=" + r);
        return r;
    }
    private void assertReverbAudible(int type, String name) throws Exception {
        double dry = reverbTailRms(type, 0f), wet = reverbTailRms(type, 1f);
        assertTrue(name + " reverb gave no tail (dry " + dry + ", wet " + wet + ")", wet > dry * 3 + 0.0002);
    }
    @Test public void sf2ReverbHasTail() throws Exception { assertReverbAudible(1, "sf2"); }
    @Test public void dx7ReverbHasTail() throws Exception { assertReverbAudible(2, "dx7"); }
    @Test public void analogReverbHasTail() throws Exception { assertReverbAudible(3, "analog"); }
    @Test public void hammondReverbHasTail() throws Exception { assertReverbAudible(4, "hammond"); }
    @Test public void nsmpReverbHasTail() throws Exception { assertReverbAudible(5, "nsmp"); }
    @Test public void nordPianoReverbHasTail() throws Exception { assertReverbAudible(6, "npno"); }

    /** Compressor, EQ and chorus must each change what is heard, on every engine. */
    private short[] effectNote(int type, int effect) throws Exception {
        for (int i = 0; i < 6; i++) engine.clearLayer(i);
        engine.allNotesOff(); pcm(RATE);
        if (type == 5) {
            engine.loadNsmpTestTone(0);
        } else if (type == 6) {
            File npno = new File(context.getCacheDir(), "regression-royal.npno");
            try (InputStream in = androidx.test.platform.app.InstrumentationRegistry.getInstrumentation().getContext().getAssets().open("fixture-royal-grand.npno");
                 OutputStream out = new FileOutputStream(npno)) {
                byte[] buf = new byte[1 << 16]; int n; while ((n = in.read(buf)) > 0) out.write(buf, 0, n);
            }
            engine.loadNord(0, npno.getAbsolutePath(), 512L << 20, true);
        } else activate(type, 0);
        if (type == 1) engine.setSf2OriginalSound(0, false);
        engine.setLayerGain(0, .5f);
        engine.setLayerRouting(0, -1, 0, 0, 127, 0, true, 0);
        engine.setLayerEq(0, 0, 0, 0, 220, 1200, 4200, .707f, 1, .707f, 20, 20000);
        // The three bands are peaking filters: cut around the note's fundamental and across its harmonics.
        if (effect == 2) engine.setLayerEq(0, -18, -18, -18, 262, 900, 3500, .3f, .3f, .3f, 20, 20000);
        // A very low threshold so the quietest test instrument is compressed too.
        engine.setLayerCompressor(0, .001f, 20f, .1f, 50f, 0f);
        engine.setLayerTone(0, 100, 0, effect == 1 ? 1f : 0f, effect == 3 ? 1f : 0f);
        engine.noteOn(60, 100, 0);
        short[] out = pcm(RATE / 2);
        engine.noteOff(60, 0); pcm(RATE * 3);
        return out;
    }
    private void assertEffectsAudible(int type, String name) throws Exception {
        short[] dry = effectNote(type, 0);
        double plain = rms(dry);
        assertTrue(name + " produced no sound", plain > .0005);
        double compressed = rms(effectNote(type, 1)), equalized = rms(effectNote(type, 2));
        // With the chorus fully wet the first 8 ms come from an empty delay line.
        short[] wet = effectNote(type, 3);
        double dryStart = rms(Arrays.copyOfRange(dry, 0, 700)), wetStart = rms(Arrays.copyOfRange(wet, 0, 700));
        report("effects-" + name, "{\"dry\":" + plain + ",\"comp\":" + compressed + ",\"eqCut\":" + equalized
                + ",\"dryStart\":" + dryStart + ",\"chorusStart\":" + wetStart + "}");
        assertTrue(name + " compressor changed nothing: " + plain + " -> " + compressed, compressed < plain * .7);
        assertTrue(name + " EQ changed nothing: " + plain + " -> " + equalized, equalized < plain * .6);
        int different = 0;
        for (int i = 0; i < dry.length; i++) if (Math.abs(dry[i] - wet[i]) > 8) different++;
        assertTrue(name + " chorus changed nothing (" + different + " samples)", different > dry.length / 20);
    }
    @Test public void sf2EffectsAreAudible() throws Exception { assertEffectsAudible(1, "sf2"); }
    @Test public void dx7EffectsAreAudible() throws Exception { assertEffectsAudible(2, "dx7"); }
    @Test public void analogEffectsAreAudible() throws Exception { assertEffectsAudible(3, "analog"); }
    @Test public void hammondEffectsAreAudible() throws Exception { assertEffectsAudible(4, "hammond"); }
    @Test public void nsmpEffectsAreAudible() throws Exception { assertEffectsAudible(5, "nsmp"); }
    @Test public void nordPianoEffectsAreAudible() throws Exception { assertEffectsAudible(6, "npno"); }

    /** Same key struck 40 times under the pedal: the held voices must not stack (any engine). */
    private int maxVoicesRestruckUnderPedal(int type) throws Exception {
        activate(type, 0);
        engine.setSustain(0, true);
        int maxActive = 0;
        for (int i = 0; i < 40; i++) {
            engine.noteOn(60, 100, 0); pcm(RATE / 20);
            engine.noteOff(60, 0); pcm(RATE / 20);
            maxActive = Math.max(maxActive, engine.activeVoices(0));
        }
        engine.setSustain(0, false); pcm(RATE * 4);
        return maxActive;
    }
    @Test public void dx7RestrikeUnderPedalDoesNotPileUpVoices() throws Exception {
        int max = maxVoicesRestruckUnderPedal(2);
        assertTrue("DX7 re-struck key piled up " + max + " voices", max <= 8);
    }
    @Test public void analogRestrikeUnderPedalDoesNotPileUpVoices() throws Exception {
        int max = maxVoicesRestruckUnderPedal(3);
        assertTrue("Analog re-struck key piled up " + max + " voices", max <= 8);
    }
    @Test public void hammondRestrikeUnderPedalDoesNotPileUpVoices() throws Exception {
        int max = maxVoicesRestruckUnderPedal(4);
        assertTrue("Hammond re-struck key piled up " + max + " voices", max <= 8);
    }

    /** SF2: the same key struck again under the pedal fades the voice the pedal was holding instead of stacking. */
    @Test public void sf2RestrikeUnderPedalDoesNotPileUpVoices() throws Exception {
        activate(1, 0);
        engine.setSustain(0, true);
        int maxActive = 0;
        for (int i = 0; i < 40; i++) {
            engine.noteOn(60, 100, 0); pcm(RATE / 20);
            engine.noteOff(60, 0); pcm(RATE / 20);
            maxActive = Math.max(maxActive, engine.activeVoices(0));
        }
        assertTrue("SF2 re-struck key piled up " + maxActive + " voices", maxActive <= 12);
        engine.setSustain(0, false); pcm(RATE * 3);
        assertEquals("SF2 voices leaked after pedal up", 0, engine.activeVoices(0));
    }

    /** NSMP engine: audible note, clean release, and a re-struck key under the pedal does not stack voices. */
    @Test public void nsmpEngineNoteReleaseAndRestrike() throws Exception {
        engine.loadNsmpTestTone(0);
        engine.setLayerGain(0, .5f);
        engine.setLayerRouting(0, -1, 0, 0, 127, 0, true, 0);
        engine.noteOn(60, 100, 0);
        assertTrue("NSMP note was silent", rms(pcm(RATE / 4)) > .001);
        assertEquals(1, engine.activeVoices(0));
        engine.noteOff(60, 0); pcm(RATE * 2);
        assertEquals("NSMP voice survived its release", 0, engine.activeVoices(0));
        engine.setSustain(0, true);
        int maxActive = 0;
        for (int i = 0; i < 40; i++) {
            engine.noteOn(64, 100, 0); pcm(RATE / 20);
            engine.noteOff(64, 0); pcm(RATE / 20);
            maxActive = Math.max(maxActive, engine.activeVoices(0));
        }
        assertTrue("NSMP re-struck key piled up " + maxActive + " voices", maxActive <= 6);
        engine.setSustain(0, false); pcm(RATE * 2);
        assertEquals("NSMP voices leaked after pedal up", 0, engine.activeVoices(0));
    }

    @Test public void fullSustainedPoolAcceptsNewKey() throws Exception {
        activate(1,0);engine.setSustain(0,true);
        assertEquals("A single active layer is capped at 128 voices",128,engine.voiceBudget(0));
        // Distinct keys: striking the same key again under the pedal now fades its held voice instead of stacking.
        for(int n=0;n<300;n++){int key=n%128;engine.noteOn(key,60,0);pcm(256);engine.noteOff(key,0);}
        assertEquals(128,engine.activeVoices(0));
        engine.noteOn(84,100,0);engine.setSustain(0,false);pcm(RATE*3);
        assertEquals("Newest held key must survive voice stealing",1,engine.activeVoices(0));
        assertTrue(rms(pcm(RATE/10))>.0001);
        engine.noteOff(84,0);pcm(RATE*3);assertEquals(0,engine.activeVoices(0));
    }

    @Test public void midiQueueOverflowIsVisibleAndSafetyPanicStillWorks() throws Exception {
        for(int i=0;i<64&&engine.midiQueueDiagnostics()[0]>0;i++)pcm(BLOCK);
        activate(3,0);
        int overflowsBefore=engine.midiQueueDiagnostics()[2];
        for(int i=0;i<2100;i++)engine.noteOn(48+i%24,80,0);
        int[] saturated=engine.midiQueueDiagnostics();
        assertTrue("MIDI queue overflow must be reported",saturated[2]>overflowsBefore);
        assertTrue("Queue depth cannot exceed its fixed capacity",saturated[0]<=2047);
        assertTrue("High-water mark must include the saturation point",saturated[1]>=2046);
        assertTrue("Diagnostics must include queue wait and PCM clipping activity",saturated.length>=7);
        assertTrue("Queue wait must be a non-negative duration",saturated[5]>=0);
        assertTrue("PCM clipping block count must not be negative",saturated[6]>=0);

        engine.allNotesOff();
        pcm(BLOCK);
        assertEquals("The final panic must drain after overflow",0,engine.midiQueueDiagnostics()[0]);
        assertEquals("Safety panic must clear the active analog voices",0,engine.activeVoices(0));
    }

    @Test public void soundFontPedalIsIsolatedByMidiChannel() throws Exception {
        activate(1,0);engine.setSustain(0,true);
        engine.noteOn(60,90,0);engine.noteOn(60,90,1);pcm(256);
        engine.noteOff(60,0);engine.noteOff(60,1);pcm(RATE*3);
        assertEquals(1,engine.activeVoices(0));
        engine.setSustain(0,false);pcm(RATE*3);assertEquals(0,engine.activeVoices(0));
    }

    @Test public void threeEnginesOutputSurvivesLiveBufferChanges() throws Exception {
        activate(1,0);activate(2,1);activate(1,2);
        int smallestTrackBuffer=-1,largestTrackBuffer=-1;
        engine.start();
        for(int frames:new int[]{128,256,512,1024,2048,4800,512}){
            engine.setBufferFrames(frames);
            engine.noteOn(60,80,0);
            android.os.SystemClock.sleep(150);
            assertTrue(engine.outputStatus(),engine.isRunning());
            int[] info=engine.outputInfo();
            assertTrue("Expected Android Media AudioTrack primary or native fallback",
                engine.outputMode().startsWith("AudioTrack · Android Media") || info[0]==44100);
            assertTrue("Selected buffer must be shown",engine.outputStatus().contains("pedido "+frames));
            if(engine.outputMode().startsWith("AudioTrack · Android Media")) {
                assertTrue("AudioTrack must honor the synth sample rate",
                    engine.outputStatus().startsWith("44.1 kHz"));
                int active=engine.activeBufferFrames(),capacity=engine.bufferCapacityFrames();
                assertTrue("AudioTrack must report an active buffer",active>0);
                assertTrue("Active buffer cannot exceed capacity",capacity>=active);
                if(frames==128)smallestTrackBuffer=active;
                if(frames==4800)largestTrackBuffer=active;
            } else {
                assertEquals("Fallback callback must use the synth sample rate",44100,info[0]);
                assertTrue("Peak callback duration must include the most recent callback",info[13]>=info[11]);
                assertTrue("Output buffer must be negotiated",info[1]>0);
                assertTrue("Device burst must be known",info[2]>0);
                assertTrue("Buffer capacity must be reported",info[10]>=info[2]);
                assertTrue("Buffer must retain at least one device burst when capacity allows",
                    info[1]>=Math.min(info[10],info[2]));
            }
            report("output-"+frames,"{\"mode\":\""+engine.outputMode()+"\",\"status\":\""+
                engine.outputStatus()+"\",\"info\":"+Arrays.toString(info)+",\"outputLatencyMs\":"+
                engine.outputLatencyMillis()+"}");
            assertTrue("Renderer stopped producing audio",engine.masterPeak()>0);
            engine.noteOff(60,0);
        }
        if(smallestTrackBuffer>0&&largestTrackBuffer>0)
            assertTrue("Maximum buffer must differ from minimum on AudioTrack",
                largestTrackBuffer>smallestTrackBuffer);
        engine.stop();assertFalse(engine.isRunning());
    }

    @Test public void loadingDx7WhilePlayingKeepsExistingAudioRunning() throws Exception {
        activate(1,0);
        engine.setBufferFrames(512);
        engine.start();
        assertTrue(engine.outputStatus(),engine.isRunning());
        engine.noteOn(60,100,0);
        android.os.SystemClock.sleep(100);
        activate(2,1);
        assertTrue("Loading DX7 must not stop the existing output",engine.isRunning());
        assertEquals(2,engine.engineType(1));
        engine.noteOn(64,100,0);
        android.os.SystemClock.sleep(2200);
        assertTrue("Mixed SF2/DX7 output must remain active",engine.masterPeak()>0);
        if(engine.outputMode().startsWith("AudioTrack · Android Media"))
            assertTrue("Audio screen must report the render deadline and peak",
                engine.outputDspStatus().contains("DSP pico/2s"));
    }

    @Test public void oboeExperimentCanReturnToStableAudioTrack() throws Exception {
        activate(1,0);
        engine.setBufferFrames(512);
        engine.setOboePreferred(true);
        engine.start();
        android.os.SystemClock.sleep(300);
        assertTrue("Oboe or explicit AudioTrack fallback must keep audio running: "+engine.outputStatus(),engine.isRunning());
        assertTrue("The selected backend must be identifiable",engine.outputMode().startsWith("Oboe /")
                ||engine.outputMode().contains("Oboe indisponível"));
        engine.noteOn(60,90,0);
        android.os.SystemClock.sleep(150);
        assertTrue("Output stopped after a note",engine.isRunning());
        for(boolean nativeRate:new boolean[]{false,true}){
            engine.setNativeRatePreferred(nativeRate);
            assertTrue("Changing Oboe's SRC mode must keep output running",engine.isRunning());
            assertTrue("Sample-rate mode must not change the 44.1 kHz synth pitch reference",
                    engine.outputStatus().contains("44.1 kHz"));
        }
        engine.setSampleRateMode(2);
        assertTrue("48 kHz selection must keep output running",engine.isRunning());
        if(engine.outputMode().startsWith("Oboe /")){
            assertEquals("The 48 kHz output must actually open at 48 kHz",48000,engine.outputInfo()[0]);
            assertTrue("The 44.1 kHz sound engine must retain its pitch reference",engine.outputStatus().contains("Motor 44.1 kHz"));
        }
        engine.setOboePreferred(false);
        assertTrue("AudioTrack must restart after returning from Oboe",engine.isRunning());
        assertTrue("Stable route must be restored",engine.outputMode().startsWith("AudioTrack"));
    }

    private void activate(int type, int layer) {
        if (type == 1) assertTrue(engine.loadLayer(layer, sf2.getAbsolutePath()));
        if (type == 2) assertTrue(engine.loadDx7(layer, dx7.getAbsolutePath()));
        if (type == 3) engine.activateAnalog(layer);
        if (type == 4) engine.activateHammond(layer);
        engine.setLayerGain(layer, .5f);
        engine.setLayerEnvelope(layer, type == 1 ? 0f : .005f, type == 1 ? 0f : .05f);
        engine.setLayerTone(layer, 100, 0, 0, 0);
        engine.setLayerEq(layer, 0, 0, 0, 220, 1200, 4200, .707f, 1, .707f, 20, 20000);
        engine.setLayerRouting(layer, -1, 0, 0, 127, 0, true, 0);
    }

    private short[] pcm(int frames) throws Exception {
        short[] out = new short[frames * 2];
        for (int offset = 0; offset < frames; offset += BLOCK) {
            int count = Math.min(BLOCK, frames - offset);
            short[] block = new short[count * 2];
            render.invoke(null, block, count);
            System.arraycopy(block, 0, out, offset * 2, block.length);
        }
        return out;
    }

    private static double rms(short[] pcm) {
        double sum = 0;
        for (short sample : pcm) sum += (double) sample * sample;
        return Math.sqrt(sum / Math.max(1, pcm.length)) / 32768.0;
    }

    private void report(String name, String data) throws Exception {
        Log.i("AudioRegression", name + " " + data);
        try (Writer out = new OutputStreamWriter(new FileOutputStream(new File(reports, name + ".json")), "UTF-8")) {
            out.write(data);
        }
    }

    private void noteLifecycle(int type, boolean sustain) throws Exception {
        activate(type, 0);
        engine.noteOn(60, 100, 0);
        short[] held = pcm(RATE / 4);
        if (sustain) engine.setSustain(0, true);
        engine.noteOff(60, 0);
        short[] afterKey = pcm(RATE / 4);
        if (sustain) engine.setSustain(0, false);
        short[] release = pcm(RATE * 3);
        short[] tail = Arrays.copyOfRange(release, release.length - RATE / 2, release.length);
        String name = "engine-" + type + (sustain ? "-sustain" : "-noteoff");
        SoundFontFixture.wav(new File(reports, name + ".wav"), held, afterKey, release);
        report(name, "{\"heldRms\":" + rms(held) + ",\"afterKeyRms\":" + rms(afterKey)
                + ",\"tailRms\":" + rms(tail) + ",\"tailLimit\":0.0005}");
        assertTrue(name + " produced no sound", rms(held) > .0005);
        if (sustain) assertTrue(name + " pedal did not hold note", rms(afterKey) > .0005);
        assertTrue(name + " note remains sounding after release", rms(tail) < .0005);
    }

    @Test public void sf2NoteOff() throws Exception { noteLifecycle(1, false); }
    @Test public void dx7NoteOff() throws Exception { noteLifecycle(2, false); }
    @Test public void analogNoteOff() throws Exception { noteLifecycle(3, false); }
    @Test public void hammondNoteOff() throws Exception { noteLifecycle(4, false); }
    @Test public void sf2Sustain() throws Exception { noteLifecycle(1, true); }
    @Test public void dx7Sustain() throws Exception { noteLifecycle(2, true); }
    @Test public void analogSustain() throws Exception { noteLifecycle(3, true); }
    @Test public void hammondSustain() throws Exception { noteLifecycle(4, true); }

    @Test public void soundFontLoadAndPreset() throws Exception {
        long start = System.nanoTime(); activate(1, 0);
        long elapsed = System.nanoTime() - start;
        assertEquals(1, engine.presetCount(0));
        assertTrue(engine.setPreset(0, 0));
        engine.noteOn(60, 100, 0);
        assertTrue(rms(pcm(RATE / 4)) > .0005);
        report("sf2-load", "{\"syntheticFixture\":true,\"bytes\":" + sf2.length()
                + ",\"loadMs\":" + elapsed / 1e6 + "}");
    }

    @Test public void soundFont24BitLowBytesAffectRenderedPcm() throws Exception {
        File lowZero = new File(context.getCacheDir(), "regression-24bit-low-zero.sf2");
        File lowFull = new File(context.getCacheDir(), "regression-24bit-low-full.sf2");
        SoundFontFixture.write24(lowZero, 0);
        SoundFontFixture.write24(lowFull, 255);

        short[] zeroOutput = renderSoundFont(lowZero);
        short[] fullOutput = renderSoundFont(lowFull);
        int differingSamples = 0;
        for (int i = 0; i < zeroOutput.length; i++) {
            if (zeroOutput[i] != fullOutput[i]) differingSamples++;
        }
        assertTrue("SF2.04 sm24 low bytes were ignored", differingSamples > 0);
        report("sf2-24bit", "{\"lowByteVariants\":2,\"differingPcmSamples\":" + differingSamples + "}");
    }

    private short[] renderSoundFont(File font) throws Exception {
        engine.allNotesOff();
        engine.clearLayer(0);
        assertTrue("Could not load test SoundFont " + font.getName(), engine.loadLayer(0, font.getAbsolutePath()));
        engine.setMaster(1.0f);
        engine.setMasterEffects(0, 0);
        engine.setLayerGain(0, 1.0f);
        engine.setLayerEnvelope(0, 0f, 0f);
        engine.setLayerTone(0, 100, 0, 0, 0);
        engine.setLayerEq(0, 0, 0, 0, 220, 1200, 4200, .707f, 1, .707f, 20, 20000);
        engine.setLayerRouting(0, -1, 0, 0, 127, 0, true, 0);
        assertTrue(engine.setPreset(0, 0));
        engine.noteOn(60, 127, 0);
        short[] output = pcm(4096);
        engine.noteOff(60, 0);
        pcm(RATE * 2);
        return output;
    }

    @Test public void originalSoundFontBypassesSavedLayerCutoff() throws Exception {
        activate(1, 0);
        engine.setLayerGain(0, 1.0f);
        engine.setLayerTone(0, 0, 0, 1, 0);
        engine.setSf2OriginalSound(0, true);
        engine.noteOn(60, 100, 0);
        double original = rms(pcm(RATE / 20));
        engine.noteOff(60, 0);
        pcm(RATE);
        engine.setSf2OriginalSound(0, false);
        engine.noteOn(60, 100, 0);
        double processed = rms(pcm(RATE / 20));
        engine.noteOff(60, 0);
        assertTrue("Original SF2 should bypass an old layer cutoff", original > processed * 2);
    }

    @Test public void neutralProcessedSoundFontKeepsPresetToneAndEnvelope() throws Exception {
        activate(1, 0);
        engine.setLayerGain(0, 1.0f);
        // A zero additive offset means the exact per-region SF2 envelope, not
        // a zero-duration envelope and not a subtraction from the SF2 values.
        engine.setLayerEnvelope(0, 0f, 0f);
        engine.setLayerTone(0, 100, 0, 0, 0);
        engine.setLayerEq(0, 0, 0, 0, 220, 1200, 4200, .707f, 1, .707f, 20, 20000);
        engine.setLayerCompressor(0, 1f, 1f, .1f, 5f, 0f);
        engine.setSf2OriginalSound(0, true);
        engine.noteOn(60, 100, 0);
        short[] originalAttack = pcm(RATE / 10);
        engine.noteOff(60, 0);
        short[] originalRelease = pcm(RATE / 2);
        engine.allNotesOff();
        pcm(RATE);
        engine.setSf2OriginalSound(0, false);
        engine.noteOn(60, 100, 0);
        short[] neutralAttack = pcm(RATE / 10);
        engine.noteOff(60, 0);
        short[] neutralRelease = pcm(RATE / 2);
        double original = rms(originalAttack), neutralProcessed = rms(neutralAttack);
        assertTrue("Zero SF2 offsets changed the preset tone or attack envelope",
                Math.abs(original-neutralProcessed) < original*.02);
        double originalTail = rms(originalRelease), neutralTail = rms(neutralRelease);
        assertTrue("Zero SF2 offsets shortened the preset's own release envelope",
                Math.abs(originalTail-neutralTail) < Math.max(originalTail*.02, .00001));
    }

    @Test public void failedSoundFontImportPreservesLayer() throws Exception {
        activate(1, 0);
        assertFalse(engine.loadLayer(0, new File(context.getCacheDir(), "missing-font.sf2").getAbsolutePath()));
        assertEquals(1, engine.engineType(0));
        assertEquals(1, engine.presetCount(0));
        engine.noteOn(60, 100, 0);
        assertTrue(rms(pcm(RATE / 4)) > .0005);
    }

    @Test public void sixLayers128InputNotesAndFaders() throws Exception {
        // Stress traffic, NOT proof of 128 surviving DSP voices: layered SF2
        // regions and voice-stealing require separate voice-count diagnostics.
        for (int layer = 0; layer < 6; layer++) activate(1 + layer % 4, layer);
        for (int note = 0; note < 128; note++) engine.noteOn(note, 80, 0);
        int blocks = 256, clipped = 0, maxJump = 0;
        long total = 0, max = 0;
        short[] audio = new short[blocks * BLOCK * 2];
        short[] block = new short[BLOCK * 2];
        for (int b = 0; b < blocks; b++) {
            for (int layer = 0; layer < 6; layer++) engine.setLayerGain(layer, .1f + .4f * (b % 64) / 63f);
            long start = System.nanoTime(); render.invoke(null, block, BLOCK);
            long ns = System.nanoTime() - start; total += ns; max = Math.max(max, ns);
            System.arraycopy(block, 0, audio, b * block.length, block.length);
        }
        for (int i = 0; i < audio.length; i++) {
            if (Math.abs((int)audio[i]) >= 32760) clipped++;
            if (i >= 2) maxJump = Math.max(maxJump, Math.abs((int)audio[i] - audio[i - 2]));
        }
        SoundFontFixture.wav(new File(reports, "six-layers-faders.wav"), audio);
        report("stress", "{\"inputNotesPerLayer\":128,\"layers\":6,\"emulatorOnly\":true,"
                + "\"meanRenderMs\":" + total / (blocks * 1e6) + ",\"maxRenderMs\":" + max / 1e6
                + ",\"blockBudgetMs\":" + BLOCK * 1000.0 / RATE + ",\"clippedSamples\":" + clipped
                + ",\"maxAdjacentSampleJump\":" + maxJump + "}");
        assertTrue("Stress test produced silence", rms(audio) > .0005);
        for (int note = 0; note < 128; note++) engine.noteOff(note, 0);
        pcm(RATE * 3);
    }

    @Test public void globalVoiceBudgetCapsSynthLayersAndRedistributesToSoundFonts() throws Exception {
        int[] types={1,2,3,4,1,2};
        int budgetTotal=0;
        for(int layer=0;layer<types.length;layer++)activate(types[layer],layer);
        for(int layer=0;layer<types.length;layer++){
            int budget=engine.voiceBudget(layer);
            int expected=types[layer]==1?64:32;
            assertEquals("DX7, Hammond and Moog-style layers are capped; SoundFonts receive the remainder",
                    expected,budget);
            budgetTotal+=budget;
        }
        assertEquals(256,budgetTotal);

        // Fill each pool with sustained, distinct notes, then assert that the
        // actual renderer never exceeds its per-layer share.
        engine.setSustain(0,true);
        for(int note=0;note<64;note++){
            engine.noteOn(note,90,0);
            pcm(128);
        }
        int activeTotal=0;
        for(int layer=0;layer<types.length;layer++){
            int active=engine.activeVoices(layer);
            // Classic B3 tonewheels cost the same for any number of held keys.
            if(types[layer]!=4)assertTrue("Layer "+layer+" exceeded budget",active<=engine.voiceBudget(layer));
            activeTotal+=active;
        }
        assertTrue("Combined active voice count exceeded app limit",activeTotal<=256+64);

        engine.clearLayer(5);
        budgetTotal=0;
        for(int layer=0;layer<5;layer++){
            int expected=(layer==0||layer==4)?80:32;
            assertEquals("Removing a layer redistributes the budget",expected,engine.voiceBudget(layer));
            if(types[layer]!=4)assertTrue("Active voices must be trimmed after redistribution",
                    engine.activeVoices(layer)<=engine.voiceBudget(layer));
            budgetTotal+=engine.voiceBudget(layer);
        }
        assertEquals(256,budgetTotal);
        assertEquals(0,engine.voiceBudget(5));
        engine.allNotesOff();
        pcm(RATE*3);
    }

    @Test public void twoSoundFontsThenDx7LayerLoadsAndRenders() throws Exception {
        activate(1,0);
        activate(1,1);
        activate(2,2);
        assertEquals(112,engine.voiceBudget(0));
        assertEquals(112,engine.voiceBudget(1));
        assertEquals(32,engine.voiceBudget(2));
        assertEquals(1,engine.engineType(0));
        assertEquals(1,engine.engineType(1));
        assertEquals(2,engine.engineType(2));
        engine.noteOn(60,100,0);
        assertTrue("SF2 + DX7 stack produced silence",rms(pcm(RATE/4))>.0005);
        engine.noteOff(60,0);
        pcm(RATE*3);
    }

    @Test public void threeSoundFontsThenFourthDx7LayerLoadsAndRenders() throws Exception {
        activate(1,0);
        activate(1,1);
        activate(1,2);
        activate(2,3);
        // The production UI selects the default patch immediately after
        // loading DX7. This must be safe before the first note initializes
        // the preallocated DX7 voice envelopes.
        assertTrue("Selecting the first DX7 patch before any note must be safe", engine.setDx7Patch(3,0));
        // Exercise the monophonic/legato cleanup path on the first note too;
        // it also walks the preallocated but still inactive voices.
        engine.setLayerRouting(3,-1,1,0,127,0,true,0);
        assertEquals(75,engine.voiceBudget(0));
        assertEquals(75,engine.voiceBudget(1));
        assertEquals(74,engine.voiceBudget(2));
        assertEquals(32,engine.voiceBudget(3));
        assertEquals(1,engine.engineType(0));
        assertEquals(1,engine.engineType(1));
        assertEquals(1,engine.engineType(2));
        assertEquals(2,engine.engineType(3));
        engine.noteOn(60,100,0);
        assertTrue("Three SF2 layers plus DX7 must keep rendering",rms(pcm(RATE/4))>.0005);
        engine.noteOff(60,0);
        pcm(RATE*3);
    }

    @Test public void activityLaunchScreenshot() throws Exception {
        android.app.Instrumentation instrumentation = InstrumentationRegistry.getInstrumentation();
        android.app.Activity activity = instrumentation.startActivitySync(
                new Intent(context, MainActivity.class).addFlags(Intent.FLAG_ACTIVITY_NEW_TASK));
        try {
            instrumentation.waitForIdleSync();
            Bitmap screenshot = instrumentation.getUiAutomation().takeScreenshot();
            assertNotNull(screenshot);
            try (OutputStream out = new FileOutputStream(new File(reports, "mixer.png"))) {
                assertTrue(screenshot.compress(Bitmap.CompressFormat.PNG, 100, out));
            }
            screenshot.recycle();
        } finally { instrumentation.runOnMainSync(activity::finish); instrumentation.waitForIdleSync(); }
    }
    @Test public void electricPianoPedalRoutingAndEffectsUseTheRealMixer() throws Exception {
        engine.activateElectricPiano(0);assertEquals(9,engine.engineType(0));assertEquals(64,engine.voiceBudget(0));
        engine.setElectricPianoControls(0,new float[]{.75f,0,.65f,0,.2173913f,0});
        engine.setLayerGain(0,.8f);engine.setLayerEnvelope(0,0,0);engine.setLayerRouting(0,2,1,0,127,0,true,0);
        engine.noteOn(60,100,1);assertEquals(0,engine.activeVoices(0));assertTrue(rms(pcm(RATE/10))<.0001);
        engine.setSustain(2,true);engine.noteOn(60,100,2);engine.noteOff(60,2);
        assertTrue(rms(pcm(RATE/10))>.0001);assertEquals(1,engine.activeVoices(0));
        engine.setSustain(2,false);pcm(RATE*2);assertEquals(0,engine.activeVoices(0));
        engine.setLayerPan(0,-1);engine.noteOn(64,100,2);pcm(1024);short[] left=pcm(RATE/10);
        double l=0,r=0;for(int n=0;n<left.length;n+=2){l+=Math.abs((int)left[n]);r+=Math.abs((int)left[n+1]);}
        assertTrue("Rhodes must use the layer pan",l>r*10);engine.allNotesOff();pcm(RATE);
        engine.setLayerPan(0,0);engine.setLayerTone(0,100,1,0,0);engine.noteOn(60,100,2);pcm(RATE/10);engine.noteOff(60,2);
        assertTrue("Rhodes must feed the shared reverb",rms(pcm(RATE/4))>.00001);
        engine.allNotesOff();pcm(RATE*3);assertEquals(0,engine.activeVoices(0));
    }

    @Test public void cancelledSampleDecodeCannotReplaceANewerMotor() throws Exception {
        File source=new File(context.getCacheDir(),"cancelled-royal.npno");
        try(InputStream in=InstrumentationRegistry.getInstrumentation().getContext().getAssets().open("fixture-royal-grand.npno");OutputStream out=new FileOutputStream(source)){
            byte[] bytes=new byte[65536];int n;while((n=in.read(bytes))>0)out.write(bytes,0,n);
        }
        int stale=engine.beginLayerLoad(0);engine.activateElectricPiano(0);
        String result=engine.loadNord(0,source.getAbsolutePath(),256L*1024*1024,true,stale);
        assertEquals("Pedido substituído",result);assertEquals(9,engine.engineType(0));
    }
}
