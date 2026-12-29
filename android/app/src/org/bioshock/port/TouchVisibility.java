package org.bioshock.port;

/** Debounce short focus gaps between adjacent usable objects. */
final class TouchVisibility {
    private static final long HIDE_DELAY_MS = 200;
    private long useUntil;

    boolean showUse(boolean valid, boolean usable, boolean held, long now) {
        if (!valid || usable) useUntil = now + HIDE_DELAY_MS;
        return held || now < useUntil;
    }
}
