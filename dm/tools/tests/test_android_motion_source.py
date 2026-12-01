"""Per-controller motion source selection and split-device USB controller IMU routing (issue #676).
The JVM part is skipped without a JDK."""
import re
import shutil
import subprocess
import tempfile
import unittest
from pathlib import Path

REPO = Path(__file__).resolve().parents[3]
SRC = REPO / 'android/app/src/main/java/dev/nxnative/android/MotionSource.java'
PAD_MOTION = REPO / 'android/app/src/main/java/dev/nxnative/android/PadMotion.java'
ACTIVITY = REPO / 'android/app/src/main/java/dev/nxnative/android/GameActivity.java'
PANEL = REPO / 'android/app/src/main/java/dev/nxnative/android/SidePanel.java'
PREFS = REPO / 'android/app/src/main/java/dev/nxnative/android/Prefs.java'
TEST = REPO / 'android/app/src/jvmtest/java/dev/nxnative/android/MotionSourceJvmTest.java'


class Wiring(unittest.TestCase):
    def test_pad_motion_keeps_button_id_for_native(self):
        pm = PAD_MOTION.read_text(encoding='utf-8')
        self.assertIn('void attach(int padId, int sensorId)', pm)
        self.assertIn('Native.padMotion(id, a[0], a[1], a[2]', pm)
        self.assertIn('InputDevice.getDevice(sensorId)', pm)

    def test_activity_rebinds_across_device_events_and_prefs(self):
        ga = ACTIVITY.read_text(encoding='utf-8')
        self.assertIn('MotionSource.resolve(', ga)
        self.assertIn('rebindMotion()', ga)
        self.assertIn('Prefs.motionSource(this, ', ga)
        self.assertIn('padMotion.attach(padId, target)', ga)
        prefs = PREFS.read_text(encoding='utf-8')
        self.assertIn('motion_src_', prefs)

    def test_panel_exposes_per_controller_picker_with_live_rate(self):
        sp = PANEL.read_text(encoding='utf-8')
        self.assertIn('motionSourceRows(ga, pads)', sp)
        self.assertIn('Sensor.TYPE_GYROSCOPE', sp)
        self.assertIn('unregisterListener', sp)

    def test_model_has_no_android_imports(self):
        t = SRC.read_text(encoding='utf-8')
        self.assertIsNone(re.search(r'^\s*import\s+android\.', t, re.M))


@unittest.skipUnless(shutil.which('javac') and shutil.which('java'), 'no JDK')
class MotionSourceJvm(unittest.TestCase):
    def test_jvm(self):
        with tempfile.TemporaryDirectory() as d:
            c = subprocess.run(
                ['javac', '-Xlint:all', '-Werror', '-encoding', 'UTF-8', '-d', d, str(SRC), str(SRC.with_name('MotionAxes.java')), str(TEST)],
                capture_output=True, text=True,
            )
            self.assertEqual(c.returncode, 0, c.stderr)
            r = subprocess.run(
                ['java', '-ea', '-cp', d, 'dev.nxnative.android.MotionSourceJvmTest'],
                capture_output=True, text=True,
            )
            self.assertEqual(r.returncode, 0, r.stderr)
            self.assertEqual(r.stdout.strip(), 'ok')


if __name__ == '__main__':
    unittest.main()
