package com.gillaredux.xbox;

import android.app.Activity;
import android.content.Context;
import android.hardware.input.InputManager;
import android.view.InputDevice;
import android.view.KeyEvent;
import android.view.MotionEvent;
import android.view.View;
import android.view.ViewGroup;
import android.widget.FrameLayout;
import android.graphics.Canvas;
import android.graphics.Paint;
import android.graphics.Color;
import java.lang.ref.WeakReference;
import android.util.SparseIntArray;
import android.util.SparseArray;
import java.util.Locale;

/** Local input only. Never modifies networking or the original APK's resources. */
public final class PadBridge {
    private static boolean loaded;
    private static final String BUILD="XBOX CONTROL 17 ANALOG STABILITY";
    private static final SparseIntArray keyStates=new SparseIntArray();
    private static final SparseArray<float[]> motionStates=new SparseArray<>();
    private static final SparseIntArray hats=new SparseIntArray();
    private static final SparseIntArray knownKeys=new SparseIntArray();
    private static final int[] axisDevices={-1,-1,-1,-1};
    // Evidence per device: left primary/alias, right primary/alias.
    private static final SparseIntArray analogSeen=new SparseIntArray();
    private static final int[] triggerSources={0,0};
    private static final int[] triggerAxes={-1,-1};
    private static volatile int keyCount=0,motionCount=0;
    private static long lastPressureLog=0;
    private static final int L2=32768,R2=65536;
    private static volatile String lastKey="none",lastRawName="none";
    private static volatile int rawBit=0;
    private static int engineSequence=0;
    private static String engineReport="Engine: waiting for Unity update";
    private static boolean reportPosted=false;
    private static long lastEngineReport=0;
    private static final android.os.Handler uiHandler=new android.os.Handler(android.os.Looper.getMainLooper());
    private static final Runnable watchdog=new Runnable(){public void run(){
        Activity a=activity.get();if(a==null||a.isFinishing()||a.isDestroyed())return;
        if(diagnostic==null||diagnostic.getVisibility()==View.VISIBLE)scheduleDiagnostic();
        uiHandler.postDelayed(this,500);
    }};
    private static DiagnosticOverlay diagnostic;
    private static final int SHARE=1024, UP=2048, DOWN=4096, LEFT=8192, RIGHT=16384;
    private static volatile WeakReference<Activity> activity = new WeakReference<>(null);
    private static MenuOverlay overlay;
    // Keep only the most recent menu HUD state while the Android UI is busy.
    private static final Object menuLock=new Object();
    private static boolean menuPosted,menuEnabled;
    private static float menuX,menuY,menuW,menuH;
    private static final Runnable menuUpdate=()->{
        final boolean enabled;final float x,y,w,h;final Activity a;
        synchronized(menuLock){
            menuPosted=false;enabled=menuEnabled;x=menuX;y=menuY;w=menuW;h=menuH;a=activity.get();
        }
        if(a==null||a.isFinishing()||a.isDestroyed()||activity.get()!=a)return;
        if(!enabled){if(overlay!=null&&overlay.getContext()==a)overlay.setVisibility(View.GONE);return;}
        ViewGroup root=a.findViewById(android.R.id.content);if(root==null)return;
        if(overlay==null||overlay.getContext()!=a){overlay=new MenuOverlay(a);root.addView(overlay,new ViewGroup.LayoutParams(-1,-1));}
        overlay.x=x;overlay.y=y;overlay.w=w;overlay.h=h;
        if(overlay.getVisibility()!=View.VISIBLE)overlay.setVisibility(View.VISIBLE);
        overlay.invalidate();
    };
    private static native void nativeUiInit();
    private static InputManager manager;
    private static native void nativeState(float x,float y,float rx,float ry,float lt,float rt,int axes,int bits,int known,int sequence,int rawBit,boolean modeChord);
    private static native void nativeClear();
    private PadBridge() {}
    public static synchronized void init(Activity a) {
        if (!loaded) {
            try { System.loadLibrary("XboxControl"); loaded = true; }
            catch (Throwable e) { android.util.Log.e("GillaXbox","Native load failed",e); return; }
        }
        if(activity.get()!=a){
            // Static views otherwise retain a destroyed Activity and stale held input.
            overlay=null;diagnostic=null;
            activity = new WeakReference<>(a);
            clear();
        }
        nativeUiInit();
        lastEngineReport=0;engineReport="Engine: waiting for Unity update";
        uiHandler.removeCallbacks(watchdog); // diagnostic panel intentionally disabled
        // Keep the previously working onCreate injection. Only show the
        // version once Android has finished constructing the activity.
        uiHandler.postDelayed(()->{
            Activity current=activity.get();
            if(current!=a||a.isFinishing()||a.isDestroyed())return;
            try{android.widget.Toast.makeText(a,BUILD,android.widget.Toast.LENGTH_LONG).show();}
            catch(RuntimeException e){android.util.Log.w("GillaXbox","Version toast unavailable",e);}
        },2500);
        android.util.Log.i("GillaXbox",BUILD+" initialized");
        if (manager == null) {
            manager = (InputManager)a.getSystemService(Context.INPUT_SERVICE);
            if (manager != null) manager.registerInputDeviceListener(new InputManager.InputDeviceListener() {
                public void onInputDeviceAdded(int id) {}
                public void onInputDeviceChanged(int id) { removeDevice(id); }
                public void onInputDeviceRemoved(int id) { removeDevice(id); }
            },null);
        }
    }
    public static synchronized void clear() {
        keyStates.clear();hats.clear();motionStates.clear();knownKeys.clear();analogSeen.clear();java.util.Arrays.fill(axisDevices,-1);java.util.Arrays.fill(triggerSources,0);java.util.Arrays.fill(triggerAxes,-1);
        sentValid=false;if (loaded) nativeClear(); menuHud(false,-1,-1,0,0);
    }
    private static synchronized void removeDevice(int id) {
        // Unrelated device changes (keyboard/touchscreen) must not reset the pad.
        if(keyStates.indexOfKey(id)<0&&hats.indexOfKey(id)<0&&motionStates.indexOfKey(id)<0&&knownKeys.indexOfKey(id)<0&&analogSeen.indexOfKey(id)<0)return;
        keyStates.delete(id); hats.delete(id); motionStates.remove(id);knownKeys.delete(id);analogSeen.delete(id);
        if(keyStates.size()==0&&motionStates.size()==0){clear();return;}
        // Never resurrect a disconnected device's replacement from an old sample.
        // The next live event acquires the channel.
        for(int i=0;i<4;i++)if(axisDevices[i]==id){axisDevices[i]=-1;if(i>=2){triggerSources[i-2]=0;triggerAxes[i-2]=-1;}}
        sentValid=false;
        publishButtons();
    }
    private static int combined(SparseIntArray values){
        int bits=0;for(int i=0;i<values.size();i++)bits|=values.valueAt(i);return bits;
    }
    private static final float[] sentAxes=new float[6];
    private static int sentFlags,sentButtons,sentKnown,sentSequence,sentRaw;
    private static boolean sentValid,sentModeChord;
    private static void publishButtons(){
        // All axes, held buttons and the raw sequence enter native code as one snapshot.
        float[] l=motionStates.get(axisDevices[0]),r=motionStates.get(axisDevices[1]),lt=motionStates.get(axisDevices[2]),rt=motionStates.get(axisDevices[3]);
        int b=combined(keyStates),knownBits=combined(knownKeys);
        // A key-down is not a measurement of trigger travel. Only motion
        // samples own trigger channels; key events remain in bits/known.
        int flags=(l!=null?1:0)|(r!=null?2:0)|(lt!=null?4:0)|(rt!=null?8:0);
        if(lt!=null&&triggerAxes[0]>=0)flags|=16;
        if(rt!=null&&triggerAxes[1]>=0)flags|=32;
        float x=l==null?0:l[0],y=l==null?0:l[1],rx=r==null?0:r[2],ry=r==null?0:r[3];
        float left=lt==null?0:lt[4],right=rt==null?0:rt[5];
        int bits=b|combined(hats);
        boolean modeChord=false;
        for(int i=0;i<keyStates.size();i++)if((keyStates.valueAt(i)&768)==768){modeChord=true;break;}
        if(sentValid&&sentModeChord==modeChord&&sentFlags==flags&&sentButtons==bits&&sentKnown==knownBits&&sentSequence==keyCount&&sentRaw==rawBit&&
           sentAxes[0]==x&&sentAxes[1]==y&&sentAxes[2]==rx&&sentAxes[3]==ry&&sentAxes[4]==left&&sentAxes[5]==right)return;
        nativeState(x,y,rx,ry,left,right,flags,bits,knownBits,keyCount,rawBit,modeChord);
        sentValid=true;sentModeChord=modeChord;sentFlags=flags;sentButtons=bits;sentKnown=knownBits;sentSequence=keyCount;sentRaw=rawBit;
        sentAxes[0]=x;sentAxes[1]=y;sentAxes[2]=rx;sentAxes[3]=ry;sentAxes[4]=left;sentAxes[5]=right;
    }
    // Pure helpers covered by the host-side regression test.
    static boolean fractionalTrigger(float value){
        return value>.001f&&value<.999f;
    }
    // Primary trigger and brake/gas alias may be different representations
    // of one control. Never take their maximum: one can be a digital 1.
    // Prefer a channel proven to transmit partial travel, then the primary.
    // Negative means no valid sample; it is never published as a pressure.
    static float selectTriggerAxis(float primary,float alias,int evidence){
        if(primary>=0&&((evidence&1)!=0||alias<0||(evidence&2)==0))return primary;
        if(alias>=0)return alias;
        return -1f;
    }
    // A proven physical axis remains authoritative through release. No
    // binary source or unrelated MotionEvent may replace it.
    static boolean acceptTriggerSource(int owner,int source,int lockedAxis,int candidate,int candidateSource){
        return owner==candidate&&source==candidateSource&&lockedAxis>=0;
    }
    private static void captureTrigger(int hand,int device,int source,float primary,float alias,float[] sample){
        int slot=hand+2,index=hand+4;
        int owner=axisDevices[slot],axis=triggerAxes[hand];
        if(acceptTriggerSource(owner,triggerSources[hand],axis,device,source)){
            float v=axis==0?primary:alias;
            if(v>=0)sample[index]=v; // absent axis is not release
            return;
        }
        if(axis>=0)return; // locked until controller removal or activity clear
        // Require real fractional travel, not a digital 0/1 endpoint.
        int selected=fractionalTrigger(primary)?0:fractionalTrigger(alias)?1:-1;
        if(selected>=0){
            triggerAxes[hand]=selected;triggerSources[hand]=source;axisDevices[slot]=device;
            sample[index]=selected==0?primary:alias;
            android.util.Log.i("GillaXbox","TRIGGER_LOCK hand="+hand+" device="+device+" source="+source+" axis="+selected);
            return;
        }
        // Endpoint-only input is valid but unproven. Do not disable the
        // entire trigger while waiting for its first fractional sample.
        float observed=primary>=0?primary:alias;
        if(observed>=0&&(owner<0||owner==device)){
            axisDevices[slot]=device;sample[index]=observed;
        }
    }
    static int chooseAxisOwner(int owner,int candidate,boolean valid,float oldLevel,float newLevel){
        if(!valid)return owner==candidate?-1:owner;
        if(owner<0||owner==candidate)return candidate;
        // A neutral event from another/virtual device must never zero a held stick.
        // Keep an active owner until its own release or explicit removal.
        return oldLevel<=.12f&&newLevel>.16f?candidate:owner;
    }
    private static float level(float[] sample,int channel){
        if(sample==null)return 0;
        if(channel==0)return Math.max(Math.abs(sample[0]),Math.abs(sample[1]));
        if(channel==1)return Math.max(Math.abs(sample[2]),Math.abs(sample[3]));
        return sample[channel+2];
    }
    private static boolean pad(int source) {
        return (source & InputDevice.SOURCE_GAMEPAD)==InputDevice.SOURCE_GAMEPAD ||
               (source & InputDevice.SOURCE_JOYSTICK)==InputDevice.SOURCE_JOYSTICK;
    }
    private static float axis(MotionEvent e,int a) {
        InputDevice d=e.getDevice();
        if(d==null)return 0;
        InputDevice.MotionRange range=d.getMotionRange(a,e.getSource());
        if(range==null)return 0;
        float v=e.getAxisValue(a);
        if(Float.isNaN(v)||Float.isInfinite(v))return 0;
        // Normalize to the actual reported positive/negative travel.
        float max=v>=0?range.getMax():-range.getMin();
        return max<=0||Math.abs(v)<=range.getFlat()?0:Math.max(-1,Math.min(1,v/max));
    }
    private static float trigger(MotionEvent e,int a){
        InputDevice d=e.getDevice();if(d==null)return -1f;
        // Do not read an axis belonging to a different event source: Android
        // returns zero for missing axes, which could normalize to 0.5 or 1.
        InputDevice.MotionRange range=d.getMotionRange(a,e.getSource());
        if(range==null&&(e.getSource()&InputDevice.SOURCE_JOYSTICK)==InputDevice.SOURCE_JOYSTICK)
            range=d.getMotionRange(a); // restore the original joystick-compatible range fallback
        if(range==null||range.getMax()<=range.getMin())return -1f;
        float raw=e.getAxisValue(a),value=(raw-range.getMin())/(range.getMax()-range.getMin());
        return Float.isNaN(value)||Float.isInfinite(value)?-1f:Math.max(0,Math.min(1,value));
    }
    private static boolean has(MotionEvent e,int a) {
        InputDevice d=e.getDevice(); return d!=null && d.getMotionRange(a,e.getSource())!=null;
    }
    public static synchronized boolean motion(MotionEvent e) {
        if(!loaded || !pad(e.getSource()) || e.getActionMasked()!=MotionEvent.ACTION_MOVE)return false;
        int motionDevice=e.getDeviceId();motionCount++;
        int rx=has(e,MotionEvent.AXIS_Z)&&has(e,MotionEvent.AXIS_RZ)?MotionEvent.AXIS_Z:MotionEvent.AXIS_RX;
        int ry=rx==MotionEvent.AXIS_Z?MotionEvent.AXIS_RZ:MotionEvent.AXIS_RY;
        int flags=(has(e,MotionEvent.AXIS_X)&&has(e,MotionEvent.AXIS_Y)?1:0)|(has(e,rx)&&has(e,ry)?2:0);
        float lp=trigger(e,MotionEvent.AXIS_LTRIGGER),la=trigger(e,MotionEvent.AXIS_BRAKE);
        float rp=trigger(e,MotionEvent.AXIS_RTRIGGER),ra=trigger(e,MotionEvent.AXIS_GAS);
        int seen=analogSeen.get(motionDevice);
        if(fractionalTrigger(lp))seen|=1;if(fractionalTrigger(la))seen|=2;
        if(fractionalTrigger(rp))seen|=4;if(fractionalTrigger(ra))seen|=8;
        analogSeen.put(motionDevice,seen);
        float leftPressure=selectTriggerAxis(lp,la,seen&3);
        float rightPressure=selectTriggerAxis(rp,ra,(seen>>2)&3);
        if(leftPressure>=0)flags|=4;if(rightPressure>=0)flags|=8;
        // Reuse the device's existing sample instead of allocating a new array
        // for every high-frequency stick/trigger event.
        float[] sample=motionStates.get(motionDevice);
        if(sample==null){sample=new float[7];motionStates.put(motionDevice,sample);}
        // A motion event from another source is a partial snapshot, not
        // a release of axes that are absent from that source.
        if((flags&1)!=0){sample[0]=axis(e,MotionEvent.AXIS_X);sample[1]=-axis(e,MotionEvent.AXIS_Y);}
        if((flags&2)!=0){sample[2]=axis(e,rx);sample[3]=-axis(e,ry);}
        captureTrigger(0,motionDevice,e.getSource(),lp,la,sample);
        captureTrigger(1,motionDevice,e.getSource(),rp,ra,sample);
        sample[6]=((int)sample[6])|flags;
        for(int i=0;i<2;i++){
            int owner=axisDevices[i];boolean valid=(flags&(1<<i))!=0;
            if(valid)axisDevices[i]=chooseAxisOwner(owner,motionDevice,true,level(motionStates.get(owner),i),level(sample,i));
        }
        float hx=axis(e,MotionEvent.AXIS_HAT_X), hy=axis(e,MotionEvent.AXIS_HAT_Y);
        int next=(hx<-.5f?LEFT:0)|(hx>.5f?RIGHT:0)|(hy<-.5f?UP:0)|(hy>.5f?DOWN:0);
        if(has(e,MotionEvent.AXIS_HAT_X)&&has(e,MotionEvent.AXIS_HAT_Y)){knownKeys.put(motionDevice,knownKeys.get(motionDevice)|UP|DOWN|LEFT|RIGHT);hats.put(motionDevice,next);}
        long now=android.os.SystemClock.elapsedRealtime();
        if(now-lastPressureLog>=1000){
            lastPressureLog=now;
            android.util.Log.i("GillaXbox",String.format(Locale.US,"PRESSURE_ANDROID device=%d source=%x L=(%.3f,%.3f)->%.3f R=(%.3f,%.3f)->%.3f proof=%x owners=%d/%d stick=%.3f/%.3f flags=%x",motionDevice,e.getSource(),lp,la,leftPressure,rp,ra,rightPressure,seen,axisDevices[2],axisDevices[3],sample[0],sample[1],flags));
        }
        publishButtons();
        return false; // preserve Android/XR event delivery
    }
    public static synchronized boolean key(KeyEvent e) {
        if(!loaded)return false;
        InputDevice src=e.getDevice();
        boolean controller=pad(e.getSource())||(src!=null&&pad(src.getSources()));
        boolean standard=KeyEvent.isGamepadButton(e.getKeyCode());
        if(!controller&&!standard)return false;
        // These buttons have no custom action. Do not log, queue or publish them.
        int code=e.getKeyCode();
        if(code==KeyEvent.KEYCODE_BUTTON_X||code==KeyEvent.KEYCODE_BUTTON_Y||code==KeyEvent.KEYCODE_BUTTON_THUMBR)return false;
        boolean fresh=e.getAction()==KeyEvent.ACTION_DOWN&&e.getRepeatCount()==0;
        if(fresh){
            keyCount++;lastKey=KeyEvent.keyCodeToString(e.getKeyCode())+" scan="+e.getScanCode()+" id="+e.getDeviceId();
            android.util.Log.i("GillaXbox",BUILD+" raw #"+keyCount+" "+lastKey+" source="+Integer.toHexString(e.getSource()));
        }
        int bit;
        switch(e.getKeyCode()) {
            case KeyEvent.KEYCODE_BUTTON_A: bit=1;break;
            case KeyEvent.KEYCODE_BUTTON_B: bit=2;break;
            case KeyEvent.KEYCODE_BUTTON_L1: bit=16;break;
            case KeyEvent.KEYCODE_BUTTON_R1: bit=32;break;
            case KeyEvent.KEYCODE_BUTTON_L2: bit=L2;break;
            case KeyEvent.KEYCODE_BUTTON_R2: bit=R2;break;
            case KeyEvent.KEYCODE_BUTTON_THUMBL: bit=64;break;
            case KeyEvent.KEYCODE_BUTTON_START: bit=256;break;
            case KeyEvent.KEYCODE_BUTTON_SELECT: bit=512;break;
            case KeyEvent.KEYCODE_DPAD_UP: bit=UP;break;
            case KeyEvent.KEYCODE_DPAD_DOWN: bit=DOWN;break;
            case KeyEvent.KEYCODE_DPAD_LEFT: bit=LEFT;break;
            case KeyEvent.KEYCODE_DPAD_RIGHT: bit=RIGHT;break;
            // Capture/Share mappings seen on Android gamepad transports.
            // Unknown scan codes are logged rather than stealing another button.
            case KeyEvent.KEYCODE_MEDIA_RECORD:
            case KeyEvent.KEYCODE_BUTTON_1:
            case KeyEvent.KEYCODE_F12: bit=SHARE;break;
            default:
                if(fresh){
                    rawBit=0;lastRawName=KeyEvent.keyCodeToString(e.getKeyCode());
                    android.util.Log.i("GillaXbox","Unmapped pad key="+e.getKeyCode()+" scan="+e.getScanCode());
                    publishButtons();
                }
                return false;
        }
        if(fresh){rawBit=bit;lastRawName=buttonName(bit);}
        int id=e.getDeviceId(),buttons=keyStates.get(id,0);
        if(e.getAction()==KeyEvent.ACTION_DOWN&&!e.isCanceled())buttons|=bit;
        else if(e.getAction()==KeyEvent.ACTION_UP||e.isCanceled())buttons&=~bit;
        else return false;
        knownKeys.put(id,knownKeys.get(id)|bit);keyStates.put(id,buttons);publishButtons();
        // No invisible diagnostic panel refresh.
        return false;
    }
    // Called from the Unity thread; Android draws only a noninteractive status overlay.
    public static void menuHud(boolean enabled,float x,float y,float w,float h) {
        synchronized(menuLock){
            menuEnabled=enabled;menuX=x;menuY=y;menuW=w;menuH=h;
            if(menuPosted)return;
            menuPosted=true;
            if(!uiHandler.post(menuUpdate))menuPosted=false;
        }
    }
    // Read-only, low-frequency diagnostics; tap the small panel to hide it.
    // A new activity recreates it. No input interception outside the panel.
    private static String buttonName(int bit){
        String[] names={"A","B","X","Y","LB","RB","L3","R3","Menu","View","Share","Up","Down","Left","Right","LT","RT"};
        int index=Integer.numberOfTrailingZeros(bit);
        return index<names.length?names[index]:"unknown";
    }
    private static String lastViewStatus="FIRST PERSON";
    public static synchronized void inputHud(int sequence,String report){
        engineSequence=sequence;engineReport=report;lastEngineReport=android.os.SystemClock.elapsedRealtime();scheduleDiagnostic();
        int at=report.lastIndexOf("\nView: ");
        if(at>=0){
            String state=report.substring(at+7).trim();
            if(!state.equals(lastViewStatus)){
                lastViewStatus=state;
                Activity a=activity.get();
                if(a!=null)uiHandler.post(()->{
                    if(!a.isFinishing()&&!a.isDestroyed()){
                        try{android.widget.Toast.makeText(a,"View: "+state,android.widget.Toast.LENGTH_LONG).show();}
                        catch(RuntimeException ignored){}
                    }
                });
            }
        }
    }
    private static synchronized void scheduleDiagnostic(){
        Activity a=activity.get();if(a==null||reportPosted)return;
        reportPosted=true;
        // Post even on the main thread, coalescing multiple fast reports.
        uiHandler.post(()->{
            String report;int seq,raw,count,motion;String key,name;long last;
            synchronized(PadBridge.class){
                reportPosted=false;report=engineReport;seq=engineSequence;raw=rawBit;
                count=keyCount;motion=motionCount;key=lastKey;name=lastRawName;last=lastEngineReport;
            }
            if(a.isFinishing()||a.isDestroyed()||activity.get()!=a)return;
            ViewGroup root=a.findViewById(android.R.id.content);if(root==null)return;
            if(diagnostic==null||diagnostic.getContext()!=a){
                diagnostic=new DiagnosticOverlay(a);
                FrameLayout.LayoutParams lp=new FrameLayout.LayoutParams(-2,-2,android.view.Gravity.TOP|android.view.Gravity.LEFT);
                lp.topMargin=(int)(8*a.getResources().getDisplayMetrics().density);
                lp.leftMargin=(int)(8*a.getResources().getDisplayMetrics().density);
                root.addView(diagnostic,lp);
            }
            String status=count==0?"Android: no key yet":raw==0?"Android: UNMAPPED "+name:
                "Android: "+name+" RECEIVED #"+count;
            String body=BUILD+"\n"+status+"\n"+key+"\n";
            if(count>seq&&raw!=0)body+="Engine: waiting for Android #"+count+"\n";
            long age=last==0?0:android.os.SystemClock.elapsedRealtime()-last;
            String health=!a.hasWindowFocus()?"PAUSED / NO FOCUS":last==0?"WAITING":age>1500?"STALLED / "+age+" ms":age>750?"SLOW / "+age+" ms":"RUNNING";
            body+="Heartbeat: "+health+"\n"+report+"\nAndroid keys "+count+" | motion "+motion;
            if(!body.contentEquals(diagnostic.getText()))diagnostic.setText(body);
        });
    }
    private static final class DiagnosticOverlay extends android.widget.TextView {
        DiagnosticOverlay(Context c){super(c);setTextSize(11);setTextColor(Color.WHITE);
            setBackgroundColor(0xC0000000);setPadding(9,5,9,5);
            setOnClickListener(v->setVisibility(View.GONE));}
    }
    private static final class MenuOverlay extends View {
        private final Paint paint=new Paint(Paint.ANTI_ALIAS_FLAG);
        float x=-1,y=-1,w,h;
        MenuOverlay(Context context){super(context);setClickable(false);setFocusable(false);setImportantForAccessibility(View.IMPORTANT_FOR_ACCESSIBILITY_NO);}
        @Override protected void onDraw(Canvas c){
            float d=getResources().getDisplayMetrics().density;
            paint.setStyle(Paint.Style.FILL);paint.setColor(0xB8000000);
            paint.setTextSize(12*d);paint.setTextAlign(Paint.Align.CENTER);
            String text=x>=0?"MENU MODE":"MENU MODE  |  LOOK AT A MENU";
            float cx=getWidth()*.5f,top=16*d,half=paint.measureText(text)*.5f+10*d;
            c.drawRoundRect(cx-half,top,cx+half,top+27*d,6*d,6*d,paint);
            paint.setColor(0xFFFFD95A);c.drawText(text,cx,top+18*d,paint);
            if(x>=0&&y>=0){
                float px=x*getWidth(),py=y*getHeight();
                float rw=Math.max(12*d,w*getHeight()),rh=Math.max(12*d,h*getHeight());
                paint.setStyle(Paint.Style.STROKE);paint.setStrokeWidth(3*d);
                c.drawRoundRect(px-rw*.5f,py-rh*.5f,px+rw*.5f,py+rh*.5f,3*d,3*d,paint);
                paint.setStyle(Paint.Style.FILL);
            }
        }
    }
}
