package dev.nxnative.android;

import java.util.Locale;

/**
 * The two halves of a Nintendo Joy-Con pair (Settings › Controls: Merge Joy-Con L/R). Android reports each half as a gamepad of its own, with the left half's
 * stick on X / Y and the right half's on Z / RZ; the merge itself is GameActivity's (updateJoyConPair), and what a device reports is this class, so
 * JoyConPairJvmTest checks it on the JVM.
 */
final class JoyConPair {
    /** Nintendo's USB vendor ID: Pro Controllers and Joy-Con (the kernel's hid-nintendo driver) */
    static final int NINTENDO = 0x057E;

    private JoyConPair() {}

    /** A Joy-Con half: Nintendo's vendor and "Joy-Con" in the name (Pro Controllers and other Nintendo pads are no halves) */
    static boolean isJoyCon(int vendor, String name) {
        return vendor == NINTENDO && name != null && name.toLowerCase(Locale.ROOT).contains("joy-con");
    }

    /** -1 for a left Joy-Con, 1 for a right one, 0 when its name does not say */
    static int side(String name) {
        String n = name == null ? "" : name.toLowerCase(Locale.ROOT);
        if (n.contains("(l") || n.contains(" left") || n.endsWith(" l")) return -1;
        if (n.contains("(r") || n.contains(" right") || n.endsWith(" r")) return 1;
        return 0;
    }
}
