package org.bioshock.port;

/** Reload button: a tap reloads, an optional double tap toggles hands, an optional hold opens the radial. */
final class ReloadGesture {
    static final long HOLD_MS = 220;
    static final long DOUBLE_MS = 280;
    static final float DEAD_ZONE = 0.32f;
    static final float RADIUS_DP = 116f;
    static final int IDLE = 0, HELD = 1, OPEN = 2;
    static final int RELOAD = 1, TOGGLE = 2, OPENED = 4, CLOSED = 8, COMMIT = 16;
    /** 0 selects the weapon wheel, 1 the plasmid wheel. -1 follows the equipped hands. */
    static final int WEAPON = 0, PLASMID = 1;

    boolean radial, doubleTap;
    private int state = IDLE;
    private long downAt, lastUp = Long.MIN_VALUE;
    private float originX, originY, x, y, stickX, stickY, travel;
    private int mode = -1;
    private int swipeRow = -1, swipeStep;
    private boolean aimed, paused;

    int down(float x, float y, long time) {
        int extra = state == IDLE ? 0 : exit();
        state = HELD;
        downAt = time;
        this.x = originX = x;
        this.y = originY = y;
        stickX = stickY = 0;
        travel = 0;
        mode = -1;
        swipeRow = -1;
        swipeStep = 0;
        aimed = false;
        return extra;
    }

    boolean wantsHold() { return radial && state == HELD && swipeRow < 0; }
    boolean open() { return state == OPEN; }
    boolean paused() { return paused; }
    int state() { return state; }
    int mode() { return mode; }
    float stickX() { return stickX; }
    float stickY() { return stickY; }
    boolean aimed() { return aimed; }
    int swipeRow() { return swipeRow; }
    int swipeStep() { return swipeStep; }

    /** Lock the first clear axis. A long jump between motion events still crosses every 60 dp step. */
    boolean swipe(float x, float y, float density) {
        if (state != HELD || !(density > 0)) return false;
        float dx = (x - originX) / density, dy = (originY - y) / density;
        if (swipeRow < 0) {
            if (Math.abs(dx) >= 36 && Math.abs(dx) >= 1.4f * Math.abs(dy)) swipeRow = WEAPON;
            else if (Math.abs(dy) >= 36 && Math.abs(dy) >= 1.4f * Math.abs(dx)) swipeRow = PLASMID;
            else return false;
        }
        float distance = swipeRow == WEAPON ? dx : dy;
        int next = Math.abs(distance) < 36 ? 0 : (distance > 0 ? 1 : -1) * (1 + (int)((Math.abs(distance) - 36) / 60));
        if (next == swipeStep) return false;
        swipeStep = next;
        return true;
    }

    /** The finger may already have moved. Opening applies that offset immediately. */
    int holdMatured(boolean equippedPlasmid, float density) {
        if (!wantsHold()) return 0;
        state = OPEN;
        paused = true;
        mode = equippedPlasmid ? PLASMID : WEAPON;
        aim(density);
        return OPENED;
    }

    int move(float x, float y, float density, boolean equippedPlasmid) {
        if (state == IDLE) return 0;
        this.x = x;
        this.y = y;
        travel = Math.max(travel, (float)Math.hypot(x - originX, y - originY));
        if (state != OPEN) return 0;
        aim(density);
        return 0;
    }

    int up(float x, float y, long time, float slopPx, float density, boolean equippedPlasmid) {
        this.x = x;
        this.y = y;
        if (state == OPEN || paused) {
            if (state == OPEN) aim(density);
            int flags = CLOSED;
            if (aimed) flags |= COMMIT;
            state = IDLE;
            paused = false;
            lastUp = Long.MIN_VALUE;
            return flags;
        }
        if (state != HELD) return 0;
        state = IDLE;
        travel = Math.max(travel, (float)Math.hypot(x - originX, y - originY));
        // A swipe that returns to the button is still a swipe, not a second reload.
        boolean tap = swipeRow < 0 && travel <= slopPx * 1.5f;
        boolean quick = time - downAt < HOLD_MS;
        if (!tap) {
            lastUp = Long.MIN_VALUE;
            return 0;
        }
        boolean second = doubleTap && quick && lastUp != Long.MIN_VALUE && time - lastUp <= DOUBLE_MS;
        lastUp = quick ? time : Long.MIN_VALUE;
        if (second) {
            lastUp = Long.MIN_VALUE;
            return TOGGLE;
        }
        return RELOAD;
    }

    /** Focus loss, cancel, a context change, or any other exit. Never commits a selection. */
    int exit() {
        int flags = state == OPEN || paused ? CLOSED : 0;
        state = IDLE;
        paused = false;
        aimed = false;
        mode = -1;
        stickX = stickY = 0;
        return flags;
    }

    /** Finger movement selects a slot only; the opening category stays latched through release. */
    private void aim(float density) {
        float radius = RADIUS_DP * (density > 0f ? density : 1f);
        float dx = (x - originX) / radius;
        float dy = (originY - y) / radius;
        float length = (float)Math.hypot(dx, dy);
        if (length < DEAD_ZONE) {
            stickX = stickY = 0;
            return;
        }
        aimed = true;
        if (length > 1f) { dx /= length; dy /= length; }
        stickX = dx;
        stickY = dy;
    }
}
