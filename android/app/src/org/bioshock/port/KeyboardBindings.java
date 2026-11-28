package org.bioshock.port;

import android.view.InputDevice;
import android.view.KeyEvent;

/** PC binding keys outside the Activity's letter, digit, function and navigation ranges. */
final class KeyboardBindings {
    private KeyboardBindings() {}

    static boolean alphabeticDevice(KeyEvent event) {
        return alphabeticDevice(event.getDevice());
    }

    static boolean alphabeticDevice(InputDevice device) {
        if (device == null || device.isVirtual()) return false;
        if (device.getKeyboardType() == InputDevice.KEYBOARD_TYPE_ALPHABETIC) return true;
        // InputReader merges HID collections. The joystick's NON_ALPHABETIC
        // type can win even when the merged device has a full keyboard.
        if (!device.supportsSource(InputDevice.SOURCE_KEYBOARD)) return false;
        boolean[] letters = device.hasKeys(KeyEvent.KEYCODE_Q, KeyEvent.KEYCODE_A, KeyEvent.KEYCODE_Z);
        return letters[0] && letters[1] && letters[2];
    }

    static int extraVk(KeyEvent event) {
        int code = event.getKeyCode();
        if (code >= KeyEvent.KEYCODE_NUMPAD_0 && code <= KeyEvent.KEYCODE_NUMPAD_9)
            return 0x60 + code - KeyEvent.KEYCODE_NUMPAD_0;
        switch (code) {
        case KeyEvent.KEYCODE_ALT_LEFT: return 0xA4;
        case KeyEvent.KEYCODE_ALT_RIGHT: return 0xA5;
        case KeyEvent.KEYCODE_CAPS_LOCK: return 0x14;
        case KeyEvent.KEYCODE_NUM_LOCK: return 0x90;
        case KeyEvent.KEYCODE_SCROLL_LOCK: return 0x91;
        case KeyEvent.KEYCODE_MOVE_HOME: return 0x24;
        case KeyEvent.KEYCODE_MOVE_END: return 0x23;
        case KeyEvent.KEYCODE_PAGE_UP: return 0x21;
        case KeyEvent.KEYCODE_PAGE_DOWN: return 0x22;
        case KeyEvent.KEYCODE_INSERT: return 0x2D;
        case KeyEvent.KEYCODE_FORWARD_DEL: return 0x2E;
        case KeyEvent.KEYCODE_EQUALS: return 0xBB;
        case KeyEvent.KEYCODE_COMMA: return 0xBC;
        case KeyEvent.KEYCODE_SLASH: return 0xBF;
        case KeyEvent.KEYCODE_LEFT_BRACKET: return 0xDB;
        case KeyEvent.KEYCODE_RIGHT_BRACKET: return 0xDD;
        case KeyEvent.KEYCODE_BACKSLASH: return 0xDC;
        case KeyEvent.KEYCODE_SEMICOLON: return 0xBA;
        case KeyEvent.KEYCODE_APOSTROPHE: return 0xDE;
        case KeyEvent.KEYCODE_NUMPAD_MULTIPLY: return 0x6A;
        case KeyEvent.KEYCODE_NUMPAD_ADD: return 0x6B;
        case KeyEvent.KEYCODE_NUMPAD_COMMA: return 0x6C;
        case KeyEvent.KEYCODE_NUMPAD_SUBTRACT: return 0x6D;
        case KeyEvent.KEYCODE_NUMPAD_DOT: return 0x6E;
        case KeyEvent.KEYCODE_NUMPAD_DIVIDE: return 0x6F;
        case KeyEvent.KEYCODE_NUMPAD_ENTER: return 0x0C;
        case KeyEvent.KEYCODE_UNKNOWN:
            // Some HID key layouts leave standard Linux key positions unmapped.
            return alphabeticDevice(event) ? scanVk(event.getScanCode()) : 0;
        default: return mislabeledVk(event);
        }
    }

    static int mislabeledVk(KeyEvent event) {
        // Linux gamepad buttons start at BTN_MISC (0x100). A keyboard row scan
        // on a composite alphabetic device still identifies the physical key.
        return KeyEvent.isGamepadButton(event.getKeyCode()) && alphabeticDevice(event) ?
            scanVk(event.getScanCode()) : 0;
    }

    static int scanVk(int scan) {
        if (scan >= 2 && scan <= 11) return "1234567890".charAt(scan - 2);
        if (scan >= 16 && scan <= 25) return "QWERTYUIOP".charAt(scan - 16);
        if (scan >= 30 && scan <= 38) return "ASDFGHJKL".charAt(scan - 30);
        if (scan >= 44 && scan <= 50) return "ZXCVBNM".charAt(scan - 44);
        if (scan >= 59 && scan <= 68) return 0x70 + scan - 59;
        switch (scan) {
        case 1: return 27;
        case 14: return 8;
        case 15: return 9;
        case 28: return 13;
        case 29: return 0xA2;
        case 42: return 0xA0;
        case 54: return 0xA1;
        case 56: return 0xA4;
        case 57: return 32;
        case 87: return 0x7A;
        case 88: return 0x7B;
        case 97: return 0xA3;
        case 100: return 0xA5;
        default: return 0;
        }
    }
}
