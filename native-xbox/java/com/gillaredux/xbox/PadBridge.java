package com.gillaredux.xbox;

import android.app.Activity;
import android.content.Context;
import android.hardware.input.InputManager;
import android.view.InputDevice;
import android.view.KeyEvent;
import android.view.MotionEvent;

/** Local input only. Never modifies networking or the original APK's resources. */
public final class PadBridge {
    private static boolean loaded;
    private static int buttons;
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
        buttons=0; device=-1; if (loaded) nativeClear();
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
        return false; // preserve Android/XR event delivery
    }
    public static synchronized boolean key(KeyEvent e) {
        if(!loaded || !pad(e.getSource()))return false;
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
            default:return false;
        }
        if(device!=-1 && device!=e.getDeviceId())clear();
        device=e.getDeviceId();
        if(e.getAction()==KeyEvent.ACTION_DOWN)buttons|=bit;
        else if(e.getAction()==KeyEvent.ACTION_UP)buttons&=~bit;
        else return false;
        nativeButtons(buttons);
        return false;
    }
}
