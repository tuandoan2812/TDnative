"""Game settings [adv] logging (AdvancedSettings.java + GameActivity.java with android/app/src/jvmtest's GameSettingsLogJvmTest):
changed Game settings produce [adv] lines naming the setting and its env lines, paths are redacted, and [adv] none appears only when
nothing at all is changed. javac compiles AdvancedSettings.java with stand-ins for Android's Context, AssetManager and SharedPreferences
and for Prefs. Skipped without a JDK."""
import shutil
import subprocess
import tempfile
import unittest
from pathlib import Path

REPO = Path(__file__).resolve().parents[3]
JAVA = REPO / 'android/app/src/main/java/dev/nxnative/android'
SRC = [JAVA / 'AdvancedSettings.java', JAVA / 'AdvancedTable.java', JAVA / 'Streams.java']
TEST = REPO / 'android/app/src/jvmtest/java/dev/nxnative/android/GameSettingsLogJvmTest.java'

STUBS = {
    'android/content/res/AssetManager.java': (
        'package android.content.res;\n'
        'import java.io.*;\n'
        'public class AssetManager { public InputStream open(String f) throws IOException { throw new IOException("stub"); } }\n'
    ),
    'android/content/Context.java': (
        'package android.content;\n'
        'import android.content.res.AssetManager;\n'
        'public class Context { public AssetManager getAssets() { return new AssetManager(); } }\n'
    ),
    'android/content/SharedPreferences.java': (
        'package android.content;\n'
        'import java.util.*;\n'
        'public interface SharedPreferences {\n'
        '  String getString(String k, String d);\n'
        '  Map<String, ?> getAll();\n'
        '  Editor edit();\n'
        '  interface Editor { Editor putString(String k, String v); Editor remove(String k); boolean commit(); }\n'
        '}\n'
    ),
    'dev/nxnative/android/Prefs.java': (
        'package dev.nxnative.android;\n'
        'import java.util.*;\n'
        'final class Prefs {\n'
        '  static final Map<String, String> M = new HashMap<>();\n'
        '  static String gameKey(String k, String id) { return k + "@" + id; }\n'
        '  static android.content.SharedPreferences of(android.content.Context c) { return new android.content.SharedPreferences() {\n'
        '    public String getString(String k, String d) { return M.getOrDefault(k, d); }\n'
        '    public Map<String, ?> getAll() { return new HashMap<>(M); }\n'
        '    public Editor edit() { return new Editor() {\n'
        '      public Editor putString(String k, String v) { M.put(k, v); return this; }\n'
        '      public Editor remove(String k) { M.remove(k); return this; }\n'
        '      public boolean commit() { return true; }\n'
        '    }; }\n'
        '  }; }\n'
        '}\n'
    ),
}


@unittest.skipUnless(shutil.which('javac') and shutil.which('java'), 'no JDK')
class GameSettingsLogJvm(unittest.TestCase):
    def test_jvm(self):
        with tempfile.TemporaryDirectory() as t:
            t = Path(t)
            for rel, text in STUBS.items():
                p = t / 'stub' / rel
                p.parent.mkdir(parents=True, exist_ok=True)
                p.write_text(text, encoding='utf-8')
            r = subprocess.run(
                ['javac', '-Xlint:all', '-Werror', '-encoding', 'UTF-8', '-d', str(t / 'classes'),
                 *map(str, SRC), str(TEST), *map(str, (t / 'stub').rglob('*.java'))],
                capture_output=True, text=True)
            self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
            r = subprocess.run(
                ['java', '-Dstdout.encoding=UTF-8', '-cp', str(t / 'classes'), 'dev.nxnative.android.GameSettingsLogJvmTest'],
                capture_output=True, text=True, encoding='utf-8')
            self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
            self.assertEqual(r.stdout.strip(), 'ok')


class Wiring(unittest.TestCase):
    def test_game_activity_records_changed_game_settings(self):
        ga = (JAVA / 'GameActivity.java').read_text(encoding='utf-8')
        self.assertIn('AdvancedSettings.gameNote(AdvancedSettings.table(this), KNOWN_SWITCHES, ', ga)
        self.assertIn('Fast FP16 shader math', ga)
        self.assertIn('Background pipelines', ga)
        self.assertIn('Motion sensitivity', ga)
        self.assertIn('settingsEnv(id, packDir(), env, gameNotes)', ga)
        self.assertIn('settingsEnv(id, packDir(), genv, null)', ga)
        self.assertIn('AdvancedSettings.notes(this, id, PROTECTED, KNOWN_SWITCHES, fromFiles, gameNotes)', ga)
        # no profile text as a source: options log under one fixed row
        self.assertNotIn('" + opt.label', ga)

    def test_launch_env_unchanged(self):
        """the launch lines are made by the same calls as before the log change (the note is computed beside them, never instead)"""
        ga = (JAVA / 'GameActivity.java').read_text(encoding='utf-8')
        self.assertIn('env.addAll(prof.optionsEnv(optEnv -> Prefs.gameOption(this, id, optEnv)));', ga)
        self.assertIn('if (!full) env.add("DM_VK_VEGETATION=0");', ga)
        self.assertIn('if (hold) env.add("DM_FPS_HOLD60=1");', ga)
        self.assertIn('if (keepUp) env.add("DM_VK_ADPF_SPAN_ANY=1");', ga)
        self.assertIn('GameUpscaler.env(this, id, env);', ga)

    def test_defaults_are_the_readers_own(self):
        """each note compares the value with the default its reader falls back to (one shared resolver), not a copy of it"""
        ga = (JAVA / 'GameActivity.java').read_text(encoding='utf-8')
        prefs = (JAVA / 'Prefs.java').read_text(encoding='utf-8')
        up = (JAVA / 'GameUpscaler.java').read_text(encoding='utf-8')
        for reader, default in [('fullVegetation', 'defaultFullVegetation'), ('hold60', 'defaultHold60'), ('keepGpuUp', 'defaultKeepGpuUp'),
                                ('skipLayers', 'defaultSkipLayers')]:
            self.assertRegex(prefs, rf'static boolean {reader}\(Context c, String titleId\) \{{ return of\(c\)\.getBoolean\([^;]*, {default}\(c, titleId\)\); \}}')
            self.assertIn(f'Prefs.{default}(this, id)', ga)
        for p, g in [('getBoolean(gameKey("opt_" + env, titleId), defaultGameOption(c, titleId, env))', 'Prefs.defaultGameOption(this, id, opt.env)'),
                     ('int d = defaultDrs(c, titleId);', 'Prefs.defaultDrs(this, id)'),
                     ('paceOf(of(c).getInt(gameKey("fps_cap", titleId), paceBase(c, titleId)))', 'Prefs.defaultPaceCap(this, id)'),
                     ('getInt(gameKey("fps_cap", titleId), defaultFpsCap(c, titleId))', 'Prefs.defaultFpsCap(this, id)'),
                     ('return resolutionChoice(c, titleId, false);', 'Prefs.defaultStartWindow(this, id)'),
                     ('static String defaultResolutionChoice(', 'Prefs.defaultResolutionChoice(this, id)'),
                     ('static Profile.Render defaultRender(', 'Prefs.defaultRender(this, prof, id)')]:
            self.assertIn(p, prefs)
            self.assertIn(g, ga)
        self.assertIn('int d = defaultMode(c, titleId);', up)
        self.assertIn('int d = defaultDlssMode(c, titleId);', up)
        self.assertIn('GameUpscaler.defaultLines(this, id)', ga)
        # an explicit GPU driver pick equal to the default is no change; GPU timing equal to the profile's is no change
        self.assertIn('driverChanged(', ga)
        self.assertIn('ts.equals(prof.gpuTs)', ga)
        for gone in ('profDefWin', 'Recommend.bool(Prefs.rec(this', 'DRS_DEFAULT)', 'GameUpscaler.MODE_DEFAULT'):
            self.assertNotIn(gone, ga)


if __name__ == '__main__':
    unittest.main()
