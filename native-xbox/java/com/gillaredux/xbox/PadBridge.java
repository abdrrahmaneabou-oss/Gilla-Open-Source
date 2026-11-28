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

/** Local input only. Never modifies networking or the original APK's resources. */
public final class PadBridge {
    private static boolean loaded;
    private static int buttons, hatBits;
    private static final int SHARE=1024, UP=2048, DOWN=4096, LEFT=8192, RIGHT=16384;
    private static WeakReference<Activity> activity = new WeakReference<>(null);
    private static MenuOverlay overlay;
    private static native void nativeUiInit();
    private static int device = -1;
    private static InputManager manager;
    private static native void nativeMotion(float x,float y,float rx,float ry,float lt,float rt);
    private static native void nativeButtons(int bits);
    private static native void nativeClear();
    private PadBridge() {}
    public static synchronized void init(Activity a) {
        if (!loaded) {
            try { System.loadLibrary("XboxControl"); loaded = true; }
            catch (Throwable e) { android.util.Log.e("GillaXbox","Native load failed",e); return; }
        }
        activity = new WeakReference<>(a);
        nativeUiInit();
        if (manager == null) {
            manager = (InputManager)a.getSystemService(Context.INPUT_SERVICE);
            if (manager != null) manager.registerInputDeviceListener(new InputManager.InputDeviceListener() {
                public void onInputDeviceAdded(int id) {}
                public void onInputDeviceChanged(int id) {}
                public void onInputDeviceRemoved(int id) { if (id == device) clear(); }
            },null);
        }
    }
    public static synchronized void clear() {
        buttons=0; hatBits=0; device=-1; if (loaded) nativeClear(); menuHud(false,-1,-1,0,0);
    }
    private static boolean pad(int source) {
        return (source & InputDevice.SOURCE_GAMEPAD)==InputDevice.SOURCE_GAMEPAD ||
               (source & InputDevice.SOURCE_JOYSTICK)==InputDevice.SOURCE_JOYSTICK;
    }
    private static float axis(MotionEvent e,int a) {
        InputDevice d=e.getDevice();
        if(d==null)return 0;
        InputDevice.MotionRange range=d.getMotionRange(a,e.getSource());
        if(range==null)range=d.getMotionRange(a);
        if(range==null)return 0;
        float v=e.getAxisValue(a);
        return Math.abs(v)<=range.getFlat()?0:v;
    }
    private static boolean has(MotionEvent e,int a) {
        InputDevice d=e.getDevice(); return d!=null && d.getMotionRange(a)!=null;
    }
    public static synchronized boolean motion(MotionEvent e) {
        if(!loaded || !pad(e.getSource()) || e.getActionMasked()!=MotionEvent.ACTION_MOVE)return false;
        if(device!=-1 && device!=e.getDeviceId())clear();
        device=e.getDeviceId();
        int rx=has(e,MotionEvent.AXIS_Z)&&has(e,MotionEvent.AXIS_RZ)?MotionEvent.AXIS_Z:MotionEvent.AXIS_RX;
        int ry=rx==MotionEvent.AXIS_Z?MotionEvent.AXIS_RZ:MotionEvent.AXIS_RY;
        nativeMotion(axis(e,MotionEvent.AXIS_X),-axis(e,MotionEvent.AXIS_Y),axis(e,rx),-axis(e,ry),
            Math.max(axis(e,MotionEvent.AXIS_LTRIGGER),axis(e,MotionEvent.AXIS_BRAKE)),
            Math.max(axis(e,MotionEvent.AXIS_RTRIGGER),axis(e,MotionEvent.AXIS_GAS)));
        float hx=axis(e,MotionEvent.AXIS_HAT_X), hy=axis(e,MotionEvent.AXIS_HAT_Y);
        int next=(hx<-.5f?LEFT:0)|(hx>.5f?RIGHT:0)|(hy<-.5f?UP:0)|(hy>.5f?DOWN:0);
        if(next!=hatBits){hatBits=next;nativeButtons(buttons|hatBits);}
        return false; // preserve Android/XR event delivery
    }
    public static synchronized boolean key(KeyEvent e) {
        if(!loaded)return false;
        InputDevice src=e.getDevice();
        if(!pad(e.getSource())&&(src==null||!pad(src.getSources())))return false;
        int bit;
        switch(e.getKeyCode()) {
            case KeyEvent.KEYCODE_BUTTON_A: bit=1;break;
            case KeyEvent.KEYCODE_BUTTON_B: bit=2;break;
            case KeyEvent.KEYCODE_BUTTON_X: bit=4;break;
            case KeyEvent.KEYCODE_BUTTON_Y: bit=8;break;
            case KeyEvent.KEYCODE_BUTTON_L1: bit=16;break;
            case KeyEvent.KEYCODE_BUTTON_R1: bit=32;break;
            case KeyEvent.KEYCODE_BUTTON_THUMBL: bit=64;break;
            case KeyEvent.KEYCODE_BUTTON_THUMBR: bit=128;break;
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
                if(e.getAction()==KeyEvent.ACTION_DOWN)
                    android.util.Log.i("GillaXbox","Unmapped pad key="+e.getKeyCode()+" scan="+e.getScanCode());
                return false;
        }
        if(device!=-1 && device!=e.getDeviceId())clear();
        device=e.getDeviceId();
        if(e.getAction()==KeyEvent.ACTION_DOWN)buttons|=bit;
        else if(e.getAction()==KeyEvent.ACTION_UP)buttons&=~bit;
        else return false;
        nativeButtons(buttons|hatBits);
        return false;
    }
    // Called from the Unity thread; Android draws only a noninteractive status overlay.
    public static void menuHud(boolean enabled,float x,float y,float w,float h) {
        Activity a=activity.get();
        if(a==null)return;
        a.runOnUiThread(() -> {
            if(a.isFinishing()||a.isDestroyed())return;
            if(!enabled){if(overlay!=null){overlay.setVisibility(View.GONE);}return;}
            ViewGroup root=a.findViewById(android.R.id.content);
            if(root==null)return;
            if(overlay==null||overlay.getContext()!=a){
                overlay=new MenuOverlay(a);
                root.addView(overlay,new ViewGroup.LayoutParams(-1,-1));
            }
            overlay.x=x;overlay.y=y;overlay.w=w;overlay.h=h;
            overlay.setVisibility(View.VISIBLE);overlay.bringToFront();overlay.invalidate();
        });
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
