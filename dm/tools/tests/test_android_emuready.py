"""The launcher's community reports from EmuReady (android/README.md "Community reports"): the API client (EmuReady.java), the sign-in through Clerk's native API
(EmuReadyAuth.java) and the shared settings snapshot (Community.java) on the JVM with android/app/src/jvmtest's EmuReadyJvmTest and answers recorded from
emuready.com (android/app/src/jvmtest/emuready: trimmed, players' names and notes replaced); and source checks on the Android side (CommunityUi.java): it talks to
EmuReady's two hosts only, logs no token, shares none of the Extra environment's lines, and is the game page's Community tab. Skipped without a JDK."""
import re
import shutil
import subprocess
import tempfile
import unittest
from pathlib import Path

REPO = Path(__file__).resolve().parents[3]
SRC = REPO / 'android/app/src/main/java/dev/nxnative/android'
TEST = REPO / 'android/app/src/jvmtest/java/dev/nxnative/android/EmuReadyJvmTest.java'
FIXTURES = REPO / 'android/app/src/jvmtest/emuready'
PLAIN = ['Json.java', 'EmuReady.java', 'EmuReadyAuth.java', 'Community.java', 'Recommend.java', 'Readiness.java', 'Words.java']


@unittest.skipUnless(shutil.which('javac') and shutil.which('java'), 'no JDK')
class EmuReadyJvm(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.tmp = tempfile.TemporaryDirectory()
        subprocess.run(['javac', '-Xlint:all', '-Werror', '-encoding', 'UTF-8', '-d', cls.tmp.name, *(str(SRC / f) for f in PLAIN), str(TEST)],
                       check=True, capture_output=True, text=True)

    @classmethod
    def tearDownClass(cls): cls.tmp.cleanup()

    def test_client_signin_snapshot(self):
        r = subprocess.run(['java', '-Dstdout.encoding=UTF-8', '-cp', self.tmp.name, 'dev.nxnative.android.EmuReadyJvmTest', str(FIXTURES)],
                           capture_output=True, text=True, encoding='utf-8')
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
        self.assertTrue(r.stdout.startswith('ok '), r.stdout)


class CommunitySource(unittest.TestCase):
    ui = (SRC / 'CommunityUi.java').read_text(encoding='utf-8')
    auth = (SRC / 'EmuReadyAuth.java').read_text(encoding='utf-8')
    api = (SRC / 'EmuReady.java').read_text(encoding='utf-8')
    comm = (SRC / 'Community.java').read_text(encoding='utf-8')

    def test_only_emuready_hosts(self):
        self.assertIn('HOSTS = new LinkedHashSet<>(Arrays.asList(EmuReady.HOST, "clerk.emuready.com"))', self.ui)
        self.assertIn('!"https".equals(u.getProtocol()) || !HOSTS.contains(u.getHost())', self.ui)
        self.assertIn('setInstanceFollowRedirects(false)', self.ui)
        self.assertIn('FAPI = "https://clerk.emuready.com"', self.auth)
        for url in re.findall(r'"(https?://[^"]+)"', self.api + self.auth):
            self.assertRegex(url, r'^https://(www|accounts|clerk)\.emuready\.com(/|$)', url)

    def test_no_secret_in_logs(self):
        for name, t in (('CommunityUi', self.ui), ('EmuReadyAuth', self.auth), ('EmuReady', self.api)):
            self.assertIsNone(re.search(r'\b(Native\.note|Log\.[dewiv]|System\.out|printStackTrace)\b', t), name)

    def test_token_kept_encrypted(self):
        self.assertIn('"AndroidKeyStore"', self.ui)
        self.assertIn('AES/GCM/NoPadding', self.ui)
        self.assertNotRegex(self.auth, r'"password"\s*,\s*password\).*save', 'the password is never kept')

    def test_snapshot_shares_no_environment(self):
        for t in (self.ui, self.comm):
            self.assertNotRegex(t, r'gameEnv|layerEnv|env\.txt|DM_VK_DRIVER=')
        snap = re.search(r'static Community\.Snapshot snapshot\(.*?\n    }', self.ui, re.S).group(0)
        self.assertNotIn('Folder', snap)
        self.assertNotIn('Dir', snap)
        self.assertIn('removeIf("unset"::equals)', snap, 'a cap the player never set is not shared')

    def test_settings_vocabulary(self):
        self.assertIn('new ArrayList<>(Recommend.SETTINGS)', self.comm)
        self.assertIn('l.remove(Recommend.DRIVER)', self.comm)

    def test_tab(self):
        gs = (SRC / 'GameSettings.java').read_text(encoding='utf-8')
        self.assertIn('new String[] {PERFORMANCE, GAME, COMMUNITY, SAVES, STORAGE}', gs)
        self.assertIn('if (tab.equals(COMMUNITY)) { CommunityUi.page(a, content, g, again); return; }', gs)
        self.assertEqual(gs.count('tabKeys('), 3, 'one list of tabs: its definition, build and stepTab')

    def test_off_until_turned_on(self):
        page = re.search(r'static void page\(MainActivity a.*?\n    }\n', self.ui, re.S).group(0)
        self.assertLess(page.index('if (!on(a))'), page.index('account(a, content'), 'nothing is asked of the site before the player turns the tab on')
        self.assertLess(page.index('if (!on(a))'), page.index('load(a, g, again)'))

    def test_readme(self):
        r = (REPO / 'android/README.md').read_text(encoding='utf-8')
        self.assertIn('### Community reports', r)


if __name__ == '__main__':
    unittest.main()
