package com.gillaredux.xbox;

import android.app.Activity;
import android.content.Context;
import android.hardware.input.InputManager;
import android.view.InputDevice;
import android.view.KeyEvent;
import android.view.MotionEvent;
import android.util.Log;

/** Stage 1: exactly one physical controller, two sticks and B. */
public final class PadBridge {
    private static final String TAG = "GillaXbox";
    private static boolean loaded;
    private static int owner = -1;
    private static float x, y, rx, ry;
    private static boolean jump;
    private static InputManager manager;
    private static native void nativeState(float x, float y, float rx, float ry, boolean jump);
    private static native void nativeClear();
    private PadBridge() {}

    public static synchronized void init(Activity activity) {
        if (!loaded) {
            try {
                System.loadLibrary("XboxControl");
                loaded = true;
            } catch (Throwable failure) {
                Log.e(TAG, "Stage 1 load failed", failure);
                return;
            }
        }
        clear();
        if (manager == null) {
            manager = (InputManager) activity.getSystemService(Context.INPUT_SERVICE);
            if (manager != null) manager.registerInputDeviceListener(new InputManager.InputDeviceListener() {
                public void onInputDeviceAdded(int id) {}
                public void onInputDeviceChanged(int id) { forget(id); }
                public void onInputDeviceRemoved(int id) { forget(id); }
            }, null);
        }
        Log.i(TAG, "REWRITE 01: left stick, right stick, B only");
    }

    public static synchronized void clear() {
        owner = -1;
        x = y = rx = ry = 0;
        jump = false;
        if (loaded) nativeClear();
    }

    private static synchronized void forget(int id) {
        if (id == owner) clear();
    }

    private static boolean controller(int source) {
        return (source & InputDevice.SOURCE_GAMEPAD) == InputDevice.SOURCE_GAMEPAD ||
               (source & InputDevice.SOURCE_JOYSTICK) == InputDevice.SOURCE_JOYSTICK;
    }

    private static boolean has(MotionEvent event, int axis) {
        InputDevice device = event.getDevice();
        return device != null && device.getMotionRange(axis, event.getSource()) != null;
    }

    private static float read(MotionEvent event, int axis) {
        InputDevice device = event.getDevice();
        InputDevice.MotionRange range = device == null ? null : device.getMotionRange(axis, event.getSource());
        if (range == null) return 0;
        float value = event.getAxisValue(axis);
        if (!Float.isFinite(value) || Math.abs(value) <= range.getFlat()) return 0;
        float limit = value < 0 ? -range.getMin() : range.getMax();
        return limit > 0 ? Math.max(-1f, Math.min(1f, value / limit)) : 0;
    }

    private static boolean acquire(int id, boolean intentional) {
        if (owner == -1 && intentional) {
            owner = id;
            Log.i(TAG, "Stage 1 controller " + id);
        }
        return owner == id;
    }

    public static synchronized boolean motion(MotionEvent event) {
        if (!loaded || !controller(event.getSource()) || event.getActionMasked() != MotionEvent.ACTION_MOVE) return false;
        boolean left = has(event, MotionEvent.AXIS_X) && has(event, MotionEvent.AXIS_Y);
        int horizontal = has(event, MotionEvent.AXIS_Z) && has(event, MotionEvent.AXIS_RZ)
                ? MotionEvent.AXIS_Z : MotionEvent.AXIS_RX;
        int vertical = horizontal == MotionEvent.AXIS_Z ? MotionEvent.AXIS_RZ : MotionEvent.AXIS_RY;
        boolean right = has(event, horizontal) && has(event, vertical);
        if (!left && !right) return false;
        float lx = left ? read(event, MotionEvent.AXIS_X) : 0;
        float ly = left ? -read(event, MotionEvent.AXIS_Y) : 0;
        float ax = right ? read(event, horizontal) : 0;
        float ay = right ? -read(event, vertical) : 0;
        if (!acquire(event.getDeviceId(), Math.max(Math.max(Math.abs(lx), Math.abs(ly)), Math.max(Math.abs(ax), Math.abs(ay))) > .20f)) return false;
        if (left) { x = lx; y = ly; }
        if (right) { rx = ax; ry = ay; }
        nativeState(x, y, rx, ry, jump);
        return false;
    }

    public static synchronized boolean key(KeyEvent event) {
        if (!loaded || event.getKeyCode() != KeyEvent.KEYCODE_BUTTON_B) return false;
        InputDevice device = event.getDevice();
        if (!controller(event.getSource()) && (device == null || !controller(device.getSources()))) return false;
        boolean down = event.getAction() == KeyEvent.ACTION_DOWN && !event.isCanceled();
        if (!down && event.getAction() != KeyEvent.ACTION_UP && !event.isCanceled()) return false;
        if (!acquire(event.getDeviceId(), down)) return false;
        if (jump != down) {
            Log.i(TAG, "JUMP Android B " + (down ? "down" : "up"));
            jump = down;
            nativeState(x, y, rx, ry, jump);
        }
        return false;
    }
}
