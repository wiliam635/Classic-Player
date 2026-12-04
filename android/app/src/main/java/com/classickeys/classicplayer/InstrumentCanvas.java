package com.classickeys.classicplayer;

import android.content.Context;
import android.graphics.*;
import android.view.*;
import java.util.ArrayList;
import java.util.Locale;

/** Desktop design-space panels. No bitmaps, animation loop or nested knob Views. */
abstract class InstrumentCanvas extends View {
    interface Value { float get(); void set(float value); }
    static class Control {
        RectF rect; String name; float min,max,step; Value value; Runnable click; boolean drawbar,toggle,tablet,lever; int colour; String unit="";float displayScale=1;String[] choices;
        Control(float x,float y,float w,float h,String n){rect=new RectF(x,y,x+w,y+h);name=n;}
    }
    final Paint p=new Paint(3);final ArrayList<Control> controls=new ArrayList<>();
    final float designW,designH;float scale=1,offset;Control dragging;float downY,start;int page;boolean amberKnobs;
    /** Long press on any control asks for its MIDI assignment: (page, x, y, name) identify it. */
    interface Learn { void assign(int page,int x,int y,String name); }
    Learn learn;private float pressX,pressY;
    private final Runnable longPress=()->{Control k=dragging;if(k==null||learn==null)return;dragging=null;EditorUi.disallowIntercept(this,false);
        performHapticFeedback(HapticFeedbackConstants.LONG_PRESS);learn.assign(page,(int)k.rect.left,(int)k.rect.top,k.name);};
    /** Applies a CC (0..127) to the control at that place, also when its page is not showing or the view is off screen. */
    boolean midi(int targetPage,int x,int y,int cc){
        int shown=page;page=targetPage;controls.clear();layoutControls();Control found=null;
        for(Control k:controls)if((int)k.rect.left==x&&(int)k.rect.top==y)found=k;
        page=shown;rebuild();if(found==null)return false;
        if(found.click!=null){if(cc>=64)found.click.run();}
        else if(found.toggle)found.value.set(cc>=64?1:0);
        else if(found.lever)found.value.set(Math.round(cc/127f*2));
        else{float v=found.min+(found.max-found.min)*cc/127f;if(found.step>0)v=Math.round(v/found.step)*found.step;if(v!=found.value.get())found.value.set(v);}
        invalidate();return true;
    }
    InstrumentCanvas(Context c,float w,float h){super(c);designW=w;designH=h;setFocusable(true);}
    abstract void layoutControls();abstract void face(Canvas c);
    void box(Canvas c,float x,float y,float w,float h,int color,float radius){p.setColor(color);p.setStyle(Paint.Style.FILL);c.drawRoundRect(x,y,x+w,y+h,radius,radius,p);}
    void text(Canvas c,String s,float x,float y,float size,int color){p.setColor(color);p.setTypeface(Typeface.create("sans-serif",Typeface.BOLD));p.setTextSize(size);p.setTextAlign(Paint.Align.CENTER);c.drawText(s,x,y,p);}
    void button(float x,float y,float w,float h,String name,Runnable action){Control k=new Control(x,y,w,h,name);k.click=action;controls.add(k);}
    void knob(float x,float y,float w,float h,String name,float lo,float hi,float step,Value value){Control k=new Control(x,y,w,h,name);k.min=lo;k.max=hi;k.step=step;k.value=value;controls.add(k);}
    void tablet(float x,float y,String name,Value value){toggle(x,y,52,116,name,value);controls.get(controls.size()-1).tablet=true;}
    void toggle(float x,float y,float w,float h,String name,Value value){knob(x,y,w,h,name,0,1,1,value);controls.get(controls.size()-1).toggle=true;}
    void rebuild(){controls.clear();layoutControls();invalidate();}
    @Override protected void onMeasure(int ws,int hs){int w=MeasureSpec.getSize(ws);int h=Math.round(w*designH/designW);if(MeasureSpec.getMode(hs)!=MeasureSpec.UNSPECIFIED)h=Math.min(h,MeasureSpec.getSize(hs));setMeasuredDimension(w,h);}
    @Override protected void onSizeChanged(int w,int h,int ow,int oh){scale=Math.min(w/designW,h/designH);offset=(w-designW*scale)*.5f;rebuild();}
    @Override protected void onDraw(Canvas canvas){super.onDraw(canvas);canvas.save();canvas.translate(offset,0);canvas.scale(scale,scale);face(canvas);
        for(Control k:controls){RectF r=k.rect;float cx=r.centerX();
            if(k.lever){float position=k.value.get()/2; p.setColor(0xff898b84);p.setStrokeWidth(6);canvas.drawLine(r.left+18,r.top+20,r.right-18,r.top+20,p);p.setColor(0xffc8c9c2);canvas.drawCircle(r.left+18+position*(r.width()-36),r.top+20,13,p);text(canvas,"OFF",r.left+18,r.bottom-2,12,position==0?0xffffffff:0xff88877e);text(canvas,"SLOW",cx,r.bottom-2,12,position==.5f?0xffffffff:0xff88877e);text(canvas,"FAST",r.right-18,r.bottom-2,12,position==1?0xffffffff:0xff88877e);continue;}
            if(k.tablet){boolean on=k.value.get()>.5f;box(canvas,r.left,r.top,r.width(),r.height(),0xff050503,5);box(canvas,r.left+4,r.top+4,r.width()-8,r.height()-8,0xffd8d1b2,3);box(canvas,r.left+5,on?r.top+6:r.bottom-18,r.width()-10,12,0xffeee8d0,2);String[] labels=k.name.split("/");text(canvas,labels[0],cx,r.top+22,9,on?0xff16160f:0xff8a8876);if(labels.length>2)text(canvas,labels[1],cx,r.centerY()+3,7,0xff25251c);text(canvas,labels[labels.length-1],cx,r.bottom-12,9,on?0xff8a8876:0xff16160f);continue;}
            if(k.click!=null||k.toggle){boolean on=k.value!=null&&k.value.get()>.5f;box(canvas,r.left,r.top,r.width(),r.height(),on?0xffee7027:k.colour!=0?k.colour:0xff34383b,4);text(canvas,k.name,cx,r.centerY()+4,12,0xfff1eee6);continue;}
            float value=k.value.get(),t=Math.max(0,Math.min(1,(value-k.min)/(k.max-k.min)));
            if(k.drawbar){box(canvas,cx-13,r.top,26,r.height()-20,0xff141414,0);p.setColor(0xffeeeae0);canvas.drawRect(cx-14,r.top,cx-11,r.bottom-20,p);canvas.drawRect(cx+11,r.top,cx+14,r.bottom-20,p);
                for(int i=1;i<=8;i++)text(canvas,""+i,cx,r.top+11+(8-i)*17,11,0xfff6f3ec);
                float y=r.top+34+t*153;box(canvas,cx-20,y,40,56,k.colour,4);box(canvas,cx-16,y+38,32,13,0x44757568,2);text(canvas,k.name,cx,r.bottom,10,0xffd1ccc0);continue;}
            boolean silver=this instanceof Rhodes;int ink=silver?0xff161919:0xffdad7ca;// name uses the top 14 units and value the bottom 13: the dial only gets what is left between them
            float radius=Math.min(r.width()*(silver?.30f:.43f),(r.height()-27)*.5f-6),cy=r.top+14+(r.height()-27)*.5f;
            text(canvas,k.name,cx,r.top+10,10,ink);
            for(int tick=0;tick<11;tick++){double angle=Math.toRadians(135+tick*27);p.setColor(silver?0xff666c68:0xff777970);p.setStrokeWidth(1);canvas.drawLine(cx+(float)Math.cos(angle)*(radius+6),cy+(float)Math.sin(angle)*(radius+6),cx+(float)Math.cos(angle)*(radius+9),cy+(float)Math.sin(angle)*(radius+9),p);}
            p.setColor(silver?0xff777c7d:0xff0c0e0f);canvas.drawCircle(cx,cy,radius+3,p);
            p.setShader(new LinearGradient(cx-radius,cy-radius,cx+radius,cy+radius,silver?0xffc7c9c6:0xff484a47,silver?0xff888c88:0xff11130f,Shader.TileMode.CLAMP));canvas.drawCircle(cx,cy,radius,p);p.setShader(null);
            p.setColor(silver?0xff222827:0xff242720);canvas.drawCircle(cx,cy,radius*.63f,p);
            if(amberKnobs){p.setColor(0xffffaa16);p.setStrokeWidth(2);p.setStyle(Paint.Style.STROKE);canvas.drawArc(cx-radius-3,cy-radius-3,cx+radius+3,cy+radius+3,135,270*t,false,p);p.setStyle(Paint.Style.FILL);}
            double angle=Math.toRadians(135+270*t);p.setColor(silver?0xfffa782b:0xffe4dfd0);p.setStrokeWidth(3);canvas.drawLine(cx+(float)Math.cos(angle)*radius*.42f,cy+(float)Math.sin(angle)*radius*.42f,cx+(float)Math.cos(angle)*radius*.84f,cy+(float)Math.sin(angle)*radius*.84f,p);
            text(canvas,k.choices!=null?k.choices[Math.max(0,Math.min(k.choices.length-1,Math.round(value)))]:String.format(Locale.US,"%.1f%s",value*k.displayScale,k.unit),cx,r.bottom-2,10,ink);
        }canvas.restore();}
    @Override public boolean onTouchEvent(MotionEvent e){float x=(e.getX()-offset)/scale,y=e.getY()/scale;
        switch(e.getActionMasked()){
            case MotionEvent.ACTION_DOWN:
                for(int i=controls.size()-1;i>=0;i--){Control k=controls.get(i);if(k.rect.contains(x,y)){dragging=k;downY=y;pressX=e.getX();pressY=e.getY();start=k.value==null?0:k.value.get();EditorUi.disallowIntercept(this,true);removeCallbacks(longPress);if(learn!=null)postDelayed(longPress,ViewConfiguration.getLongPressTimeout());return true;}}return false;
            case MotionEvent.ACTION_MOVE:
                {float slop=ViewConfiguration.get(getContext()).getScaledTouchSlop();if(Math.abs(e.getX()-pressX)<=slop&&Math.abs(e.getY()-pressY)<=slop)return true;removeCallbacks(longPress);pressX=pressY=-10000;}
                if(dragging!=null&&dragging.value!=null&&!dragging.toggle&&!dragging.lever){Control k=dragging;float v=k.drawbar?k.min+(y-k.rect.top-34)/153*(k.max-k.min):start+(downY-y)*(k.max-k.min)/160;
                    v=Math.max(k.min,Math.min(k.max,v));if(k.step>0)v=Math.round(v/k.step)*k.step;if(v!=k.value.get()){k.value.set(v);invalidate();}}return true;
            case MotionEvent.ACTION_UP:
                removeCallbacks(longPress);
                if(dragging!=null){Control k=dragging;dragging=null;if(k.rect.contains(x,y)){if(k.lever)k.value.set(Math.max(0,Math.min(2,Math.round((x-k.rect.left)/k.rect.width()*2))));else if(k.click!=null)k.click.run();else if(k.toggle)k.value.set(k.value.get()>.5f?0:1);performClick();}EditorUi.disallowIntercept(this,false);invalidate();}return true;
            case MotionEvent.ACTION_CANCEL:removeCallbacks(longPress);dragging=null;EditorUi.disallowIntercept(this,false);return true;
        }return true;
    }
    @Override public boolean performClick(){super.performClick();return true;}

    static final class Rhodes extends InstrumentCanvas {
        final Value[] values;final float[] min,max,step;final java.util.function.IntConsumer preset;final String[] names;int selectedPreset;
        Rhodes(Context c,Value[] v,float[] lo,float[] hi,float[] st,String[] names,int selectedPreset,java.util.function.IntConsumer preset){super(c,1036,420);values=v;min=lo;max=hi;step=st;this.names=names;this.selectedPreset=selectedPreset;this.preset=preset;setContentDescription("Classic Rhodes");}
        void param(int id,String title,float x,float y,float w,float h){knob(x,y,w,h,title,id<6?0:min[id-6],id<6?1:max[id-6],id<6?0:step[id-6],values[id]);Control k=controls.get(controls.size()-1);if(id==0||id==7||id==8||id==17||id==19||id==22||id==27||id==29||id==33||id==35||id==39||id==40){k.displayScale=100;k.unit=" %";}if(id==10||id==11||id==13||id==21||id==23||id==51)k.unit=" dB";if(id==12||id==16||id==26||id==32)k.unit=" Hz";if(id==28||id==38)k.unit=" ms";}
        void row(float x,float y,int[] ids,String[] names){for(int i=0;i<ids.length;i++)param(ids[i],names[i],x+i*70,y,66,98);}
        void block(float x,float y,float w,float h,String name,int on){if(on>=0)toggle(x+8,y+4,34,20,"ON",values[on]);}
        @Override void layoutControls(){
            for(int i=0;i<7;i++){final int n=i;button(8+i*145,4,142,24,names[i],()->{preset.accept(n);selectedPreset=n;rebuild();});controls.get(controls.size()-1).colour=i==selectedPreset?0xffef7025:0xff292d2e;}
            button(470,74,100,30,"EFFECTS",()->{page=0;rebuild();});button(572,74,100,30,"DETAILS",()->{page=1;rebuild();});
            param(10,"BASS BOOST",738,40,104,98);param(0,"VOLUME",872,40,104,98);
            if(page==0){
                block(8,146,368,132,"EQ / DRIVE",9);row(18,172,new int[]{11,12,13,8,7},new String[]{"MID","MID FREQ","TREBLE","DRIVE","ENVELOPE"});
                block(382,146,320,132,"CHORUS",24);toggle(640,150,54,20,"SYNC",values[25]);row(398,172,new int[]{26,27,28,29},new String[]{"RATE","DEPTH","DELAY","STEREO"});
                block(708,146,320,132,"PHASER",30);toggle(966,150,54,20,"SYNC",values[31]);row(724,172,new int[]{32,33,34,35},new String[]{"RATE","DEPTH","COLOR","STEREO"});
                block(8,282,508,134,"VARI-PAN",14);toggle(454,286,54,20,"SYNC",values[15]);row(18,308,new int[]{16,17,19},new String[]{"RATE (MOD)","INTENSITY","SMOOTH"});button(230,336,66,28,new String[]{"SINE","TRI","SQUARE","SOFT"}[Math.max(0,Math.min(3,Math.round(values[18].get())))],()->{values[18].set((values[18].get()+1)%4);rebuild();});
                block(522,282,232,134,"COMP",20);row(533,308,new int[]{22,23,21},new String[]{"AMOUNT","THRESHOLD","MAKEUP"});
                block(760,282,268,134,"DELAY",36);toggle(908,286,54,20,"PING",values[41]);toggle(966,286,54,20,"SYNC",values[37]);row(789,308,new int[]{38,39,40},new String[]{"TIME","FEEDBACK","MIX"});
            }else{
                row(122,176,new int[]{44,45,46},new String[]{"TINE","HAMMER","STRIKE"});row(22,300,new int[]{47,43,50,42},new String[]{"DAMPER","MECH NOISE","PEDAL NOISE","TUNE"});
                button(22,204,86,30,"MODEL",()->values[54].set((values[54].get()+1)%6));row(449,176,new int[]{2,3,1},new String[]{"TIMBRE","BARK","RELEASE"});row(498,300,new int[]{48,49},new String[]{"VEL CURVE","VEL DEPTH"});
                button(782,204,106,30,"AMP",()->values[52].set((values[52].get()+1)%3));toggle(904,204,106,30,"MIC",values[53]);row(798,300,new int[]{6,51},new String[]{"AMP VOL","LEVEL"});
            }
        }
        void panel(Canvas c,int x,int y,int w,int h,String title){box(c,x,y,w,h,0xffbfc2c4,5);box(c,x+2,y+2,w-4,h-4,0xffd9dcde,4);text(c,title,x+90,y+19,12,0xff171a1b);}
        @Override void face(Canvas c){box(c,8,34,1020,106,0xffbabdbc,4);for(int y=38;y<137;y+=4){p.setColor(0xffe0e1df);c.drawLine(12,y,1024,y,p);p.setColor(0xff8d9290);c.drawLine(12,y+2,1024,y+2,p);}box(c,26,50,300,74,0xff171a18,5);p.setTypeface(Typeface.create("serif",Typeface.BOLD));p.setTextSize(31);p.setColor(0xffeeeae2);p.setTextAlign(Paint.Align.LEFT);c.drawText("Classic Rhodes",40,88,p);text(c,"CLASSIC KEYS / ELECTRIC PIANO",159,111,10,0xffeeeae2);box(c,724,36,266,100,0xffededed,6);
            if(page==0){panel(c,8,146,368,132,"EQ / DRIVE");panel(c,382,146,320,132,"CHORUS");panel(c,708,146,320,132,"PHASER");panel(c,8,282,508,134,"VARI-PAN");panel(c,522,282,232,134,"COMP");panel(c,760,282,268,134,"DELAY");}
            else{panel(c,8,146,420,270,"MODEL");panel(c,436,146,320,270,"SOUND / TOUCH");panel(c,764,146,264,270,"AMP / MIC");}
        }
    }

    static final class Hammond extends InstrumentCanvas {
        final Value[] v;final Runnable presets;final String presetName;
        Hammond(Context c,Value[] values,String presetName,Runnable presets){super(c,1140,330);v=values;this.presets=presets;this.presetName=presetName;setContentDescription("Classic B3");}
        @Override void layoutControls(){
            String[] tabs={"CONSOLE","ROTARY","AJUSTES"};for(int i=0;i<3;i++){final int n=i;button(8+i*86,3,86,24,tabs[i],()->{page=n;rebuild();});}button(882,3,250,24,presetName+" ▾",presets);
            if(page==0){
                knob(32,74,200,50,"ROTARY",0,2,1,v[9]);controls.get(controls.size()-1).lever=true;knob(56,154,154,120,"VIBRATO / CHORUS",0,6,1,v[10]);controls.get(controls.size()-1).choices=new String[]{"OFF","V1","V2","V3","C1","C2","C3"};
                String[] names={"16","5 1/3","8","4","2 2/3","2","1 3/5","1 1/3","1"};for(int i=0;i<9;i++){Control k=new Control(254+i*50,46,44,266,names[i]);k.min=0;k.max=8;k.step=1;k.value=v[i];k.drawbar=true;k.colour=i<2?0xff7f4333:(i==4||i==6||i==7)?0xff383936:0xffddd7c0;controls.add(k);}
                tablet(722,78,"ON/PERC/OFF",v[11]);tablet(779,78,"SOFT/PERC VOL/NORM",v[12]);tablet(836,78,"SLOW/PERC DECAY/FAST",v[13]);tablet(893,78,"THIRD/HARM SEL/SECOND",v[14]);knob(720,206,56,84,"LEAK",0,1,0,v[15]);knob(807,206,56,84,"CLICK",0,1,0,v[16]);knob(894,206,56,84,"DRIVE",0,1,0,v[17]);knob(974,78,136,142,"VOLUME",0,1,0,v[18]);
            }else if(page==1){
                toggle(70,60,110,80,"POWER",v[20]);knob(45,182,160,60,"MICS",0,2,1,v[21]);button(32,266,210,44,"OFF    SLOW    FAST",()->v[9].set((v[9].get()+1)%3));
                knob(560,58,120,96,"DRUM GAIN",0,1,0,v[24]);knob(730,58,120,96,"REFLECTIONS",0,1,0,v[26]);knob(900,58,120,96,"DISTANCE",0,1,0,v[25]);
                knob(560,194,120,96,"HORN SPEED",0,1,0,v[22]);knob(730,194,120,96,"DRUM SPEED",0,1,0,v[23]);knob(900,194,120,96,"ACCELERATION",0,1,0,v[27]);
            }else{String[] names={"TUNE","CLICK OFF","PERC LEVEL","PERC DECAY","VIB RATE","VIB AMOUNT","HORN WIDTH","DRUM WIDTH","DRY LEVEL"};int[] ids={28,29,30,31,32,33,34,35,37};for(int i=0;i<9;i++)knob(60+(i%5)*215,58+(i/5)*136,120,96,names[i],0,1,0,v[ids[i]]);}
        }
        @Override void face(Canvas c){box(c,0,30,1140,300,0xff784322,15);for(int y=34;y<326;y+=5){p.setColor(0xff91532d);c.drawLine(5,y,1135,y,p);}box(c,12,42,1116,276,0xff22221f,8);
            if(page==0){text(c,"ROTARY",132,63,12,0xffcbc6b9);text(c,"Classic B3",128,305,28,0xffe3d9bc);text(c,"PERCUSSION",836,65,12,0xffcbc6b9);}

        }
    }
}
