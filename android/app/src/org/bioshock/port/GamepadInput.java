package org.bioshock.port;

import android.os.Build;
import android.os.CombinedVibration;
import android.os.Handler;
import android.os.SystemClock;
import android.os.VibrationEffect;
import android.os.Vibrator;
import android.os.VibratorManager;
import android.util.Log;
import android.view.InputDevice;
import android.view.InputEvent;
import android.view.KeyEvent;
import android.view.MotionEvent;

/**
 * A physical gamepad as the game's original XInput controller 0 (input.c pad_set). Android key and
 * joystick events become one XINPUT_GAMEPAD state; the original User.ini XENON_* bindings act in
 * gameplay. The PC Pause movie also receives native menu commands. Consuming the events keeps
 * Android's fallbacks away from the game: Generic.kcm turns an unused B into BACK, X into DEL, Y into
 * SPACE and A/Start into DPAD_CENTER, and ViewRootImpl turns an unused stick or hat into DPAD keys.
 */
final class GamepadInput {
    private static final String TAG = "BioShock";
    private static final int PAD_UP = 0x0001, PAD_DOWN = 0x0002, PAD_LEFT = 0x0004, PAD_RIGHT = 0x0008;
    /** The original force feedback sets motor speeds every tick; a one-shot outlasts the poll. */
    private static final long RUMBLE_POLL_MS = 40, RUMBLE_MS = 1000, RUMBLE_RENEW_MS = 800;
    private final Handler handler;
    private final Runnable connectionChanged;
    private int keys, hat, device = -1, logged = Integer.MIN_VALUE, rumbleMotors, rumbleLogged;
    private float leftX, leftY, rightX, rightY, leftTrigger, rightTrigger, keyLeftTrigger, keyRightTrigger;
    private boolean present, playStation, focused = true, rumblePolling;
    private long rumbleSince, openerDownTime;
    private boolean lookAcceleration, virtualActive;
    private final Runnable rumblePoll = new Runnable() {
        @Override public void run() {
            rumble(present && focused ? GameActivity.nativeRumble() : 0);
            if (present) handler.postDelayed(this, RUMBLE_POLL_MS);
            else rumblePolling = false;
        }
    };

    GamepadInput(Handler handler, Runnable connectionChanged) {
        this.handler = handler;
        this.connectionChanged = connectionChanged;
    }

    static boolean systemKeys(InputDevice device) {
        if (device == null) return false;
        String name = device.getName();
        name = name == null ? "" : name.toLowerCase(java.util.Locale.ROOT);
        return name.contains("fingerprint") || name.startsWith("uinput-fpc") ||
            name.startsWith("uinput-goodix") || name.contains("gpio-keys") || name.contains("gpio_keys");
    }

    /** Built-in keys and composite keyboards can advertise GAMEPAD without any pad controls. */
    static boolean hasPadControls(InputDevice device) {
        if (device == null || device.isVirtual() || systemKeys(device)) return false;
        if (device.supportsSource(InputDevice.SOURCE_JOYSTICK) &&
            device.getMotionRange(MotionEvent.AXIS_X, InputDevice.SOURCE_JOYSTICK) != null &&
            device.getMotionRange(MotionEvent.AXIS_Y, InputDevice.SOURCE_JOYSTICK) != null) return true;
        if (!device.supportsSource(InputDevice.SOURCE_GAMEPAD)) return false;
        for (boolean supported : device.hasKeys(KeyEvent.KEYCODE_BUTTON_A, KeyEvent.KEYCODE_BUTTON_B,
                KeyEvent.KEYCODE_BUTTON_X, KeyEvent.KEYCODE_BUTTON_Y, KeyEvent.KEYCODE_BUTTON_START))
            if (supported) return true;
        return false;
    }

    static boolean isGamepad(InputDevice device) {
        // A keyboard with a controller collection becomes a controller on an actual pad event.
        return hasPadControls(device) && !KeyboardBindings.alphabeticDevice(device);
    }

    /** Sony's USB vendor ID is reliable on real pads; Android HID bridges may expose only their own ID. */
    static boolean isPlayStation(InputDevice device) {
        if (device == null) return false;
        if (device.getVendorId() == 0x054c) return true;
        String name = device.getName();
        if (name == null) return false;
        name = name.toLowerCase(java.util.Locale.ROOT);
        return name.contains("dualsense") || name.contains("dualshock") || name.contains("playstation");
    }

    boolean present() { return present; }
    long openerDownTime() { return openerDownTime; }

    private static boolean realController(KeyEvent event) {
        InputDevice info = event.getDevice();
        return info != null && !info.isVirtual() && event.getDeviceId() > 0 &&
            (event.isFromSource(InputDevice.SOURCE_GAMEPAD) || event.isFromSource(InputDevice.SOURCE_JOYSTICK) ||
             info.supportsSource(InputDevice.SOURCE_GAMEPAD) || info.supportsSource(InputDevice.SOURCE_JOYSTICK));
    }

    void lookAcceleration(boolean enabled) {
        if (lookAcceleration == enabled) return;
        lookAcceleration = enabled;
        if (present && (rightX != 0 || rightY != 0)) submit();
    }

    /** Android may tag a pad's arrows DPAD, or a keyboard's arrows with composite source bits. */
    private static boolean padDirection(KeyEvent event) {
        InputDevice info = event.getDevice();
        if (KeyboardBindings.alphabeticDevice(info)) {
            int scan = event.getScanCode();
            if (scan == 103 || scan == 105 || scan == 106 || scan == 108) return false; // evdev keyboard arrows
            if (!event.isFromSource(InputDevice.SOURCE_GAMEPAD) && !event.isFromSource(InputDevice.SOURCE_JOYSTICK))
                return false;
        }
        boolean padSource = event.isFromSource(InputDevice.SOURCE_GAMEPAD) || event.isFromSource(InputDevice.SOURCE_JOYSTICK);
        if (info == null || info.isVirtual()) return padSource;
        return (padSource || event.isFromSource(InputDevice.SOURCE_DPAD)) && hasPadControls(info);
    }

    /** The XINPUT_GAMEPAD wButtons bit of a gamepad key; L2 and R2 are the triggers. */
    private static int button(int key) {
        switch (key) {
        case KeyEvent.KEYCODE_DPAD_UP: return PAD_UP;
        case KeyEvent.KEYCODE_DPAD_DOWN: return PAD_DOWN;
        case KeyEvent.KEYCODE_DPAD_LEFT: return PAD_LEFT;
        case KeyEvent.KEYCODE_DPAD_RIGHT: return PAD_RIGHT;
        case KeyEvent.KEYCODE_BUTTON_START: return 0x0010;
        case KeyEvent.KEYCODE_BUTTON_SELECT: return 0x0020;
        case KeyEvent.KEYCODE_BUTTON_THUMBL: return 0x0040;
        case KeyEvent.KEYCODE_BUTTON_THUMBR: return 0x0080;
        case KeyEvent.KEYCODE_BUTTON_L1: return 0x0100;
        case KeyEvent.KEYCODE_BUTTON_R1: return 0x0200;
        case KeyEvent.KEYCODE_BUTTON_A: return 0x1000;
        case KeyEvent.KEYCODE_BUTTON_B: return 0x2000;
        case KeyEvent.KEYCODE_BUTTON_X: return 0x4000;
        case KeyEvent.KEYCODE_BUTTON_Y: return 0x8000;
        default: return 0;
        }
    }

    /** An axis as Android reports it, -1..1: the game's bindings apply their own dead zones. */
    private static float raw(MotionEvent event, int axis) {
        float value = event.getAxisValue(axis);
        return Float.isFinite(value) ? Math.max(-1, Math.min(1, value)) : 0;
    }

    private static int stick(float value) { return Math.round(Math.max(-1, Math.min(1, value)) * 32767); }

    private void note(InputEvent event) {
        device = event.getDeviceId();
        if (logged == device) return;
        logged = device;
        InputDevice info = event.getDevice();
        playStation = isPlayStation(info);
        Log.i(TAG, "[pad] input from device " + device + (info == null ? "" : " \"" + info.getName() +
            "\" vid=" + Integer.toHexString(info.getVendorId()) + " pid=" + Integer.toHexString(info.getProductId()) +
            " sources=0x" + Integer.toHexString(info.getSources()) + " controller=" + info.getControllerNumber()));
    }

    private void submit() {
        int left = Math.round(255 * Math.max(leftTrigger, keyLeftTrigger));
        int right = Math.round(255 * Math.max(rightTrigger, keyRightTrigger));
        // Android Y grows downwards; XInput's thumb Y is up positive.
        float gain = lookAcceleration ? TouchInput.accelerationGain(2.5f * Math.min(1, (float)Math.hypot(rightX, rightY))) : 1;
        GameActivity.nativeGamepad(present || virtualActive, playStation, keys | hat, left, right,
            stick(leftX), stick(-leftY), stick(rightX * gain), stick(-rightY * gain));
        if (present && !rumblePolling) { rumblePolling = true; handler.postDelayed(rumblePoll, RUMBLE_POLL_MS); }
    }

    /** A gamepad button: true when used. BACK stays the activity's Escape; MODE, volume and media stay Android's. */
    boolean key(KeyEvent event) {
        int code = event.getKeyCode(), action = event.getAction();
        if (action != KeyEvent.ACTION_DOWN && action != KeyEvent.ACTION_UP) return false;
        int bit = button(code);
        boolean trigger = code == KeyEvent.KEYCODE_BUTTON_L2 || code == KeyEvent.KEYCODE_BUTTON_R2;
        if (bit == 0 && !trigger) return false;
        if (systemKeys(event.getDevice()) || KeyboardBindings.mislabeledVk(event) != 0) return false;
        if ((bit & 15) != 0 && !padDirection(event)) return false;
        if (event.getRepeatCount() > 0) return true;
        boolean down = action == KeyEvent.ACTION_DOWN && (event.getFlags() & KeyEvent.FLAG_CANCELED) == 0;
        if (code == KeyEvent.KEYCODE_BUTTON_L2) keyLeftTrigger = down ? 1 : 0;
        else if (code == KeyEvent.KEYCODE_BUTTON_R2) keyRightTrigger = down ? 1 : 0;
        else keys = down ? keys | bit : keys & ~bit;
        if (realController(event)) {
            note(event);
            if (!present && down) openerDownTime = event.getDownTime();
            submitConnected();
        } else if (present) submit();
        else {
            // A virtual key must reach XInput but must not trigger the device dialog.
            virtualActive = true;
            submit();
            handler.removeCallbacks(dropVirtual);
            if (keys == 0 && keyLeftTrigger == 0 && keyRightTrigger == 0)
                handler.postDelayed(dropVirtual, 800);
        }
        return true;
    }

    private final Runnable dropVirtual = () -> {
        if (virtualActive && !present) release(false);
    };

    /** Sticks, analog triggers and a hat D-pad: true when used, so no DPAD key synthesis follows. */
    boolean motion(MotionEvent event) {
        if ((event.getSource() & InputDevice.SOURCE_JOYSTICK) != InputDevice.SOURCE_JOYSTICK ||
            event.getActionMasked() != MotionEvent.ACTION_MOVE || !hasPadControls(event.getDevice())) return false;
        leftX = raw(event, MotionEvent.AXIS_X); leftY = raw(event, MotionEvent.AXIS_Y);
        boolean standard = event.getDevice().getMotionRange(MotionEvent.AXIS_Z, InputDevice.SOURCE_JOYSTICK) != null &&
            event.getDevice().getMotionRange(MotionEvent.AXIS_RZ, InputDevice.SOURCE_JOYSTICK) != null;
        rightX = raw(event, standard ? MotionEvent.AXIS_Z : MotionEvent.AXIS_RX);
        rightY = raw(event, standard ? MotionEvent.AXIS_RZ : MotionEvent.AXIS_RY);
        leftTrigger = Math.max(0, Math.max(raw(event, MotionEvent.AXIS_LTRIGGER), raw(event, MotionEvent.AXIS_BRAKE)));
        rightTrigger = Math.max(0, Math.max(raw(event, MotionEvent.AXIS_RTRIGGER), raw(event, MotionEvent.AXIS_GAS)));
        float hatX = event.getAxisValue(MotionEvent.AXIS_HAT_X), hatY = event.getAxisValue(MotionEvent.AXIS_HAT_Y);
        hat = (hatX < -.5f ? PAD_LEFT : hatX > .5f ? PAD_RIGHT : 0) | (hatY < -.5f ? PAD_UP : hatY > .5f ? PAD_DOWN : 0);
        // A newly registered joystick collection can send a neutral report while its keyboard is typing.
        if (!present && hat == 0 && Math.abs(leftX) < .1f && Math.abs(leftY) < .1f &&
            Math.abs(rightX) < .1f && Math.abs(rightY) < .1f && leftTrigger < .1f && rightTrigger < .1f) return true;
        note(event);
        submitConnected();
        return true;
    }

    private void submitConnected() {
        boolean arrived = !present;
        virtualActive = false;
        present = true;
        submit();
        if (arrived) handler.post(connectionChanged);
    }

    void rescan() {
        if (present && (device < 0 || InputDevice.getDevice(device) == null)) release(false);
        for (int id : InputDevice.getDeviceIds()) attach(id);
    }

    void deviceRemoved(int id) {
        if (present && device == id) release(false);
        rescan();
    }

    /** A gamepad attached before its first event: the game sees a connected, neutral controller 0. */
    void attach(int id) {
        InputDevice info = InputDevice.getDevice(id);
        if (present || !isGamepad(info)) return;
        Log.i(TAG, "[pad] attached device " + id + " \"" + info.getName() + "\"");
        device = id;
        playStation = isPlayStation(info);
        submitConnected();
    }

    /** Focus, the surface or the device is gone: Android sends no further edges, so neutral. */
    void release(boolean stillAttached) {
        rumble(0);
        keys = hat = 0;
        leftX = leftY = rightX = rightY = leftTrigger = rightTrigger = keyLeftTrigger = keyRightTrigger = 0;
        if (!stillAttached) openerDownTime = 0;
        if (present || stillAttached || virtualActive) {
            virtualActive = false;
            present = stillAttached;
            GameActivity.nativeGamepad(present, playStation, 0, 0, 0, 0, 0, 0, 0);
        }
    }

    void focus(boolean value) {
        focused = value;
        if (!value) release(present);
    }

    /** Left (strong, low-frequency) motor in the high 16 bits, right in the low 16, as XInput has them. */
    private void rumble(int motors) {
        long now = SystemClock.uptimeMillis();
        if (motors == rumbleMotors && (motors == 0 || now - rumbleSince < RUMBLE_RENEW_MS)) return;
        rumbleMotors = motors;
        rumbleSince = now;
        InputDevice info = device >= 0 ? InputDevice.getDevice(device) : null;
        int left = motors >>> 16, right = motors & 0xFFFF;
        if (motors != 0 && rumbleLogged < 3) {
            ++rumbleLogged;
            Log.i(TAG, "[pad] rumble " + left + "/" + right + " on " + (info == null ? "no device" : info.getName()));
        }
        if (info == null) return;
        try {
            if (Build.VERSION.SDK_INT >= 31) {
                VibratorManager manager = info.getVibratorManager();
                int[] ids = manager.getVibratorIds();
                if (ids.length == 0) return;
                if (motors == 0) { manager.cancel(); return; }
                CombinedVibration.ParallelCombination all = CombinedVibration.startParallel();
                if (ids.length >= 2) {
                    if (left > 0) all.addVibrator(ids[0], shot(left));
                    if (right > 0) all.addVibrator(ids[1], shot(right));
                } else all.addVibrator(ids[0], shot(Math.max(left, right)));
                manager.vibrate(all.combine());
            } else {
                Vibrator pad = info.getVibrator();
                if (!pad.hasVibrator()) return;
                if (motors == 0) pad.cancel();
                else pad.vibrate(shot(Math.max(left, right)));
            }
        } catch (RuntimeException error) {
            Log.w(TAG, "[pad] rumble: " + error);
        }
    }

    private static VibrationEffect shot(int speed) {
        return VibrationEffect.createOneShot(RUMBLE_MS, Math.max(1, Math.min(255, Math.round(speed * 255f / 65535f))));
    }
}
