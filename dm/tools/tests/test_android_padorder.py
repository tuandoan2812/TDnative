"""Which gamepad is player 1 on Android (PadOrder.java with android/app/src/jvmtest's PadOrderJvmTest; issues #42, #62): an external controller before a phone's own
gamepad-like device, which gets a player only from its input; the in-game panel's Player 1 choice. The host's side, pad_slot_first, is checked in dm/host/tests/t_hid.c.
The JVM part is skipped without a JDK."""
import shutil
import subprocess
import tempfile
import unittest
from pathlib import Path

REPO = Path(__file__).resolve().parents[3]
SRC = REPO / 'android/app/src/main/java/dev/nxnative/android/PadOrder.java'
TEST = REPO / 'android/app/src/jvmtest/java/dev/nxnative/android/PadOrderJvmTest.java'
ACTIVITY = REPO / 'android/app/src/main/java/dev/nxnative/android/GameActivity.java'


# The old InputDevice snapshot keeps its sources while the input service changes its live key map.
INPUT_DEVICE = """package android.view;
    public class InputDevice {
        public static final int SOURCE_GAMEPAD = 0x401, SOURCE_JOYSTICK = 0x01000010,
                                SOURCE_DPAD = 0x201, SOURCE_SENSOR = 0x04000000;
        public int sources, mappedKey = -1;
        public boolean isVirtual() { return false; }
        public boolean supportsSource(int s) { return (sources & s) == s; }
        public boolean[] hasKeys(int... codes) {
            boolean[] found = new boolean[codes.length];
            for (int i = 0; i < codes.length; i++) found[i] = codes[i] == mappedKey;
            return found;
        }
    }"""
KEY_EVENT = """package android.view;
    public class KeyEvent {
        public static final int KEYCODE_DPAD_UP=19, KEYCODE_DPAD_DOWN=20, KEYCODE_DPAD_LEFT=21,
                                KEYCODE_DPAD_RIGHT=22, KEYCODE_DPAD_CENTER=23;
        public static int getMaxKeyCode() { return 320; }
        public static boolean isGamepadButton(int k) { return k >= 96 && k <= 110 || k >= 188 && k <= 203; }
    }"""


class Wiring(unittest.TestCase):
    def test_activity_uses_it(self):
        t = ACTIVITY.read_text()
        self.assertIn('order.start(now)', t)
        self.assertIn('order.plays(e.getDeviceId())', t)   # keys and axes of a device without a player wait for PadOrder.active
        self.assertNotIn('Native.deviceAdded(id, d.getName(), false)', t)   # every device goes through PadOrder

    def test_bindings(self):
        self.assertIn('Java_dev_nxnative_android_Native_deviceFirst', (REPO / 'android/app/src/main/cpp/nxlaunch.c').read_text())
        self.assertIn('"deviceFirst", "(ILjava/lang/String;)I"', (REPO / 'dm/host/android/jni_android.c').read_text())


@unittest.skipUnless(shutil.which('javac') and shutil.which('java'), 'no JDK')
class PadOrderJvm(unittest.TestCase):
    def test_jvm(self):
        with tempfile.TemporaryDirectory() as d:
            device, event = Path(d) / 'InputDevice.java', Path(d) / 'KeyEvent.java'
            device.write_text(INPUT_DEVICE)
            event.write_text(KEY_EVENT)
            c = subprocess.run(['javac', '-Xlint:all', '-Werror', '-encoding', 'UTF-8', '-d', d, str(SRC), str(SRC.with_name('PadInput.java')),
                                str(device), str(event), str(TEST)], capture_output=True, text=True)
            self.assertEqual(c.returncode, 0, c.stderr)
            r = subprocess.run(['java', '-cp', d, 'dev.nxnative.android.PadOrderJvmTest'], capture_output=True, text=True)
            self.assertEqual(r.returncode, 0, r.stderr)
            self.assertEqual(r.stdout.strip(), 'ok')


if __name__ == '__main__':
    unittest.main()
