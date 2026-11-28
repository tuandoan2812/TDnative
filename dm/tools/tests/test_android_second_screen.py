"""Opt-in Stage 1 second-screen Presentation support (SecondScreenModel + SecondScreen + GameActivity/Prefs wiring).
The JVM part is skipped without a JDK."""
import re
import shutil
import subprocess
import tempfile
import unittest
from pathlib import Path

REPO = Path(__file__).resolve().parents[3]
MODEL = REPO / 'android/app/src/main/java/dev/nxnative/android/SecondScreenModel.java'
VIEW = REPO / 'android/app/src/main/java/dev/nxnative/android/SecondScreen.java'
PREFS = REPO / 'android/app/src/main/java/dev/nxnative/android/Prefs.java'
MAIN = REPO / 'android/app/src/main/java/dev/nxnative/android/MainActivity.java'
ACTIVITY = REPO / 'android/app/src/main/java/dev/nxnative/android/GameActivity.java'
TEST = REPO / 'android/app/src/jvmtest/java/dev/nxnative/android/SecondScreenJvmTest.java'


class Wiring(unittest.TestCase):
    def test_off_by_default_and_gated(self):
        prefs = PREFS.read_text(encoding='utf-8')
        self.assertIn('getBoolean("second_screen", false)', prefs)
        ga = ACTIVITY.read_text(encoding='utf-8')
        self.assertIn('if (Prefs.secondScreen(this) && secondScreen == null)', ga)
        self.assertIn('secondScreen.start()', ga)
        self.assertIn('secondScreen.stop()', ga)
        self.assertIn('secondScreen.destroy()', ga)
        ma = MAIN.read_text(encoding='utf-8')
        self.assertIn('R.string.settings_second_screen', ma)
        self.assertIn('Prefs.secondScreen(this', ma)

    def test_presentation_flags_and_cadence(self):
        view = VIEW.read_text(encoding='utf-8')
        self.assertIn('FLAG_NOT_FOCUSABLE', view)
        self.assertIn('FLAG_KEEP_SCREEN_ON', view)
        self.assertIn('Native.fps(fpsBuf)', view)
        self.assertIn('TICK_MS = 500', view)

    def test_model_has_no_android_imports(self):
        model = MODEL.read_text(encoding='utf-8')
        self.assertIsNone(re.search(r'^\s*import\s+android\.', model, re.M))


@unittest.skipUnless(shutil.which('javac') and shutil.which('java'), 'no JDK')
class SecondScreenJvm(unittest.TestCase):
    def test_jvm(self):
        with tempfile.TemporaryDirectory() as d:
            c = subprocess.run(
                ['javac', '-Xlint:all', '-Werror', '-encoding', 'UTF-8', '-d', d, str(MODEL), str(TEST)],
                capture_output=True, text=True,
            )
            self.assertEqual(c.returncode, 0, c.stderr)
            r = subprocess.run(
                ['java', '-ea', '-cp', d, 'dev.nxnative.android.SecondScreenJvmTest'],
                capture_output=True, text=True,
            )
            self.assertEqual(r.returncode, 0, r.stderr)
            self.assertEqual(r.stdout.strip(), 'ok')


if __name__ == '__main__':
    unittest.main()
