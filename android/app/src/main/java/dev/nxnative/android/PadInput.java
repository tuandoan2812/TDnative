package dev.nxnative.android;

import android.view.InputDevice;
import android.view.KeyEvent;

import java.util.WeakHashMap;
import java.util.stream.IntStream;

/** Which Android input interfaces can own a player. Called on the UI thread. */
final class PadInput {
    private PadInput() {}

    static boolean padKey(int code) {
        return KeyEvent.isGamepadButton(code) || code == KeyEvent.KEYCODE_DPAD_UP || code == KeyEvent.KEYCODE_DPAD_DOWN
                || code == KeyEvent.KEYCODE_DPAD_LEFT || code == KeyEvent.KEYCODE_DPAD_RIGHT || code == KeyEvent.KEYCODE_DPAD_CENTER;
    }
    private static final int[] PAD_KEYS = IntStream.rangeClosed(0, KeyEvent.getMaxKeyCode()).filter(PadInput::padKey).toArray();

    // For a mixed gamepad/sensor snapshot only: hasKeys queries the input service, while getSources can keep reporting the buttons after a USB handoff.
    // A keyless device can still be a joystick. Its first deliberate axis movement confirms that role unless this snapshot had buttons and just lost them.
    private enum Role { HAD_KEYS, AXES_ONLY }
    private static final WeakHashMap<InputDevice, Role> mixed = new WeakHashMap<>();

    static boolean canSend(InputDevice d) { return canSend(d, false); }
    static boolean canSend(InputDevice d, boolean movedJoystick) {
        if (d == null || d.isVirtual()) return false;
        boolean gamepad = d.supportsSource(InputDevice.SOURCE_GAMEPAD);
        boolean joystick = d.supportsSource(InputDevice.SOURCE_JOYSTICK);
        if (movedJoystick && !joystick && !gamepad) return false;
        if (!gamepad || !d.supportsSource(InputDevice.SOURCE_SENSOR))
            return gamepad || joystick || d.supportsSource(InputDevice.SOURCE_DPAD);
        for (boolean key : d.hasKeys(PAD_KEYS)) if (key) {
            mixed.put(d, Role.HAD_KEYS);
            return true;
        }
        if (movedJoystick && joystick && !mixed.containsKey(d)) mixed.put(d, Role.AXES_ONLY);
        return mixed.get(d) == Role.AXES_ONLY;
    }
}
