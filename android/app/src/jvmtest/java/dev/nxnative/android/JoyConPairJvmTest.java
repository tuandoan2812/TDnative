package dev.nxnative.android;

/**
 * JoyConPair on the JVM (dm/tools/tests/test_android_joycon.py): the names Android gives Nintendo's Joy-Con halves, and the pads that are no halves.
 * Prints "ok" or throws
 */
public final class JoyConPairJvmTest {
    private static void check(boolean c, String what) { if (!c) throw new AssertionError(what); }

    public static void main(String[] args) {
        check(JoyConPair.isJoyCon(0x057E, "Nintendo Switch Left Joy-Con"), "left Joy-Con");
        check(JoyConPair.isJoyCon(0x057E, "Nintendo Switch Right Joy-Con"), "right Joy-Con");
        check(JoyConPair.isJoyCon(0x057E, "Joy-Con 2 (L)"), "Joy-Con 2 (L)");
        check(JoyConPair.isJoyCon(0x057E, "Joy-Con 2 (R)"), "Joy-Con 2 (R)");
        check(!JoyConPair.isJoyCon(0x057E, "Pro Controller"), "a Pro Controller is no half");
        check(!JoyConPair.isJoyCon(0x045E, "Xbox Wireless Controller"), "another vendor");
        check(!JoyConPair.isJoyCon(0x057E, null), "no name");

        check(JoyConPair.side("Nintendo Switch Left Joy-Con") == -1, "left");
        check(JoyConPair.side("Nintendo Switch Right Joy-Con") == 1, "right");
        check(JoyConPair.side("Joy-Con 2 (L)") == -1 && JoyConPair.side("Joy-Con 2 (R)") == 1, "Joy-Con 2");
        check(JoyConPair.side("Joy-Con") == 0 && JoyConPair.side(null) == 0, "no side");
        System.out.println("ok");
    }
}
