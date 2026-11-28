package org.bioshock.port;

import android.os.Handler;
import android.os.SystemClock;
import android.view.InputDevice;
import android.view.KeyEvent;
import android.view.MotionEvent;
import android.view.PointerIcon;
import android.view.View;
import java.util.function.BooleanSupplier;

/** Routes Android's two mouse streams to the original PC input path. */
final class PhysicalMouse {
    private final View view;
    private final Handler handler;
    private final BooleanSupplier running;
    private final PointerIcon hidden;
    private final int[] viewLocation = new int[2];
    private boolean present, requested;
    private int observedDevice = -1;
    private float lastX = Float.NaN, lastY = Float.NaN;
    private long retryAt, context;
    private int buttons, buttonsHeldAcrossContext;
    private long mouseBackAt = -1;
    private float wheelRemainder;
    private final Runnable poll = this::update;

    PhysicalMouse(View view, Handler handler, BooleanSupplier running) {
        this.view = view;
        this.handler = handler;
        this.running = running;
        hidden = PointerIcon.getSystemIcon(view.getContext(), PointerIcon.TYPE_NULL);
        view.setOnCapturedPointerListener((target, event) -> motion(event, true));
    }

    private static boolean mouseSource(int source) {
        return (source & InputDevice.SOURCE_MOUSE) == InputDevice.SOURCE_MOUSE ||
            (source & InputDevice.SOURCE_MOUSE_RELATIVE) == InputDevice.SOURCE_MOUSE_RELATIVE ||
            (source & InputDevice.SOURCE_TOUCHPAD) == InputDevice.SOURCE_TOUCHPAD;
    }

    private static boolean isMouse(MotionEvent event) {
        if (event.getPointerCount() == 0) return false;
        int tool = event.getToolType(0);
        return tool == MotionEvent.TOOL_TYPE_MOUSE || (mouseSource(event.getSource()) &&
            tool != MotionEvent.TOOL_TYPE_STYLUS && tool != MotionEvent.TOOL_TYPE_ERASER);
    }

    /** InputReader also sends Back/Forward keys for a mouse's side buttons. */
    static boolean isMouseNavigation(KeyEvent event) {
        int key = event.getKeyCode();
        return (key == KeyEvent.KEYCODE_BACK || key == KeyEvent.KEYCODE_FORWARD) && mouseSource(event.getSource());
    }

    boolean consumeSystemBack() {
        // Android's predictive Back callback has no KeyEvent or source.
        boolean fromMouse = (buttons & MotionEvent.BUTTON_BACK) != 0 ||
            (mouseBackAt >= 0 && SystemClock.uptimeMillis() - mouseBackAt < 150);
        mouseBackAt = -1;
        return fromMouse;
    }

    void devicesChanged() {
        InputDevice observed = observedDevice >= 0 ? InputDevice.getDevice(observedDevice) : null;
        boolean attached = observed != null && !observed.isVirtual();
        for (int id : InputDevice.getDeviceIds()) {
            InputDevice device = InputDevice.getDevice(id);
            if (device != null && !device.isVirtual() && mouseSource(device.getSources())) {
                attached = true;
                break;
            }
        }
        if (present && !attached) release(false);
        present = attached;
        update();
    }

    static boolean wantsCapture(boolean attached, boolean running, long context) {
        return attached && running && (context & 3) == 2;
    }

    void update() {
        handler.removeCallbacks(poll);
        boolean ready = running.getAsBoolean();
        long next = GameActivity.nativeTouchContext();
        syncContext(next);
        boolean want = wantsCapture(present, ready, next);
        boolean captured = view.hasPointerCapture();
        // The original Flash movie draws its own menu cursor.
        view.setPointerIcon(ready && (next & 3) >= 2 ? hidden : null);
        if (!want) {
            releaseCapture();
        } else if (!captured && SystemClock.uptimeMillis() >= retryAt) {
            if (!view.hasFocus()) view.requestFocus();
            requested = true;
            retryAt = SystemClock.uptimeMillis() + 500;
            GameActivity.nativeCaptureState(true, false, next);
            view.requestPointerCapture();
        }
        if (present && ready) handler.postDelayed(poll, 32);
    }

    private void syncContext(long next) {
        if (next != context) {
            buttonsHeldAcrossContext |= buttons;
            wheelRemainder = 0;
            lastX = lastY = Float.NaN;
            context = next;
        }
    }

    void captureChanged(boolean captured) {
        lastX = lastY = Float.NaN;
        GameActivity.nativeCaptureState(requested, captured, GameActivity.nativeTouchContext());
        if (!captured && requested && (GameActivity.nativeTouchContext() & 3) == 2) {
            buttons = 0;
            wheelRemainder = 0;
            GameActivity.nativePhysicalRelease(false);
        }
        update();
    }

    private void releaseCapture() {
        if (requested || view.hasPointerCapture()) {
            requested = false;
            retryAt = 0;
            view.releasePointerCapture();
            GameActivity.nativeCaptureState(false, view.hasPointerCapture(), context);
        }
    }

    void release(boolean keyboard) {
        handler.removeCallbacks(poll);
        releaseCapture();
        lastX = lastY = Float.NaN;
        view.setPointerIcon(null);
        buttons = 0;
        buttonsHeldAcrossContext = 0;
        mouseBackAt = -1;
        wheelRemainder = 0;
        GameActivity.nativePhysicalRelease(keyboard);
    }

    /** Android's five mouse button bits match DirectInput's left-to-X2 order. */
    static int buttonState(MotionEvent event, int previous, boolean captured) {
        int state = event.getButtonState() & 31, action = event.getActionMasked();
        if (action == MotionEvent.ACTION_CANCEL) return 0;
        if (action == MotionEvent.ACTION_BUTTON_PRESS) return state | (event.getActionButton() & 31);
        if (action == MotionEvent.ACTION_BUTTON_RELEASE) return state & ~event.getActionButton();
        // Android's shell-injected tap has a touch-style DOWN/UP with no button state.
        if (action == MotionEvent.ACTION_DOWN && state == 0 && !captured && previous == 0)
            return MotionEvent.BUTTON_PRIMARY;
        if (action == MotionEvent.ACTION_MOVE && !captured && state == 0 && event.getPressure() > 0)
            return previous & MotionEvent.BUTTON_PRIMARY;
        return state;
    }

    private static float sample(MotionEvent event, int index, int axis) {
        return index == event.getHistorySize() ? event.getAxisValue(axis) : event.getHistoricalAxisValue(axis, index);
    }

    static float relative(MotionEvent event, int index, int axis, int fallback) {
        float delta = sample(event, index, axis);
        // Captured touchpads retain absolute X/Y alongside their relative axes.
        if (delta != 0 || event.isFromSource(InputDevice.SOURCE_TOUCHPAD)) return delta;
        return sample(event, index, fallback);
    }

    static float uncapturedDelta(float relative, boolean hasRelative, float absolute, float previous) {
        if (hasRelative) return relative;
        return Float.isFinite(previous) ? absolute - previous : 0;
    }

    boolean motion(MotionEvent event, boolean captured) {
        if (!isMouse(event) || !running.getAsBoolean()) return false;
        long next = GameActivity.nativeTouchContext();
        syncContext(next);
        int mode = (int)(next & 3);
        captured |= event.isFromSource(InputDevice.SOURCE_MOUSE_RELATIVE);
        if (observedDevice != event.getDeviceId()) {
            lastX = lastY = Float.NaN;
            observedDevice = event.getDeviceId();
        }
        if (!present && observedDevice >= 0 && event.getDevice() != null && !event.getDevice().isVirtual()) {
            present = true;
            update();
        }
        if (captured && mode != 2) {
            update();
            return true;
        }
        int action = event.getActionMasked();
        if (action == MotionEvent.ACTION_HOVER_ENTER || action == MotionEvent.ACTION_HOVER_EXIT ||
            action == MotionEvent.ACTION_CANCEL) lastX = lastY = Float.NaN;
        if (mode < 2 || action == MotionEvent.ACTION_HOVER_EXIT) return true;
        int previousButtons = buttons;
        buttons = buttonState(event, previousButtons, captured);
        if (((buttons ^ previousButtons) & MotionEvent.BUTTON_BACK) != 0)
            mouseBackAt = SystemClock.uptimeMillis();
        buttonsHeldAcrossContext &= buttons;
        int gameButtons = buttons & ~buttonsHeldAcrossContext;
        int wheel = 0;
        if (action == MotionEvent.ACTION_SCROLL) {
            float steps = event.getAxisValue(MotionEvent.AXIS_VSCROLL);
            if (Float.isFinite(steps)) {
                wheelRemainder += Math.max(-64, Math.min(64, steps));
                int detents = (int)wheelRemainder;
                wheelRemainder -= detents;
                wheel = 120 * detents;
            }
        }
        if (mode == 3) {
            if (view.getWidth() == 0 || view.getHeight() == 0) return true;
            view.setPointerIcon(hidden);
            view.getLocationInWindow(viewLocation);
            GameActivity.nativeMouse(event.getX() - viewLocation[0], event.getY() - viewLocation[1],
                view.getWidth(), view.getHeight(), gameButtons, wheel, next, action == MotionEvent.ACTION_HOVER_MOVE);
        } else {
            float dx = 0, dy = 0;
            if (action == MotionEvent.ACTION_MOVE || action == MotionEvent.ACTION_HOVER_MOVE) {
                for (int i = 0; i <= event.getHistorySize(); ++i) {
                    if (captured) {
                        dx += relative(event, i, MotionEvent.AXIS_RELATIVE_X, MotionEvent.AXIS_X);
                        dy += relative(event, i, MotionEvent.AXIS_RELATIVE_Y, MotionEvent.AXIS_Y);
                    } else {
                        // A desktop shell or OEM may refuse capture. Prefer raw axes even at the
                        // screen edge, then fall back to displacement between absolute hover samples.
                        float x = sample(event, i, MotionEvent.AXIS_X), y = sample(event, i, MotionEvent.AXIS_Y);
                        float rx = sample(event, i, MotionEvent.AXIS_RELATIVE_X), ry = sample(event, i, MotionEvent.AXIS_RELATIVE_Y);
                        boolean hasRelative = rx != 0 || ry != 0;
                        dx += uncapturedDelta(rx, hasRelative, x, lastX);
                        dy += uncapturedDelta(ry, hasRelative, y, lastY);
                        lastX = x;
                        lastY = y;
                    }
                }
            }
            GameActivity.nativeMouse(dx, dy, 0, 0, gameButtons, wheel, next, false);
            if (!captured) update();
        }
        return true;
    }
}
