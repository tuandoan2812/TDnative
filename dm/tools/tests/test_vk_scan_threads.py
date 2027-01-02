"""The shader scan (vka_scan.c) across its threads: the live switch starts it, the frame thread runs its phases, the replay thread notes and leaves out draws, the present
thread brings the pictures. The real code under ThreadSanitizer. Nothing else orders the threads here (every counter of the test is relaxed), so only the scan's own
synchronization can."""
import shutil
import subprocess
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[3]
VK = ROOT / 'dm/gfx/vk_android'

HEAD = r'''
#include <pthread.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include "vka_scan.h"
#define VLOG(...) ((void)0)
#define VKA_ENV(key, def) (!strcmp(key, "DM_VK_FS_SCAN") ? 1 : (def))
#define GET(v) atomic_load_explicit(&(v), memory_order_relaxed)
#define SET(v, x) atomic_store_explicit(&(v), x, memory_order_relaxed)
static _Atomic uint64_t frame, begun, replayed; static _Atomic uint32_t asked; static _Atomic int waiting, stop, ended, noted, left_out;
uint64_t vka_frame(void) { return GET(frame); }
static uint64_t vka_exec_frame(void) { return GET(replayed); }
static void vka_ctl_shot_scan(uint32_t id) { SET(waiting, 1); SET(asked, id); }
static const char *vka_ctl_dir(void) { return "/nonexistent"; }
static int vka_png_rgb(const char *path, const uint8_t *rgb, int w, int h) { (void)path; (void)rgb; (void)w; (void)h; return 0; }
'''
MAIN = r'''
enum { SCANS = 3, SHADERS = 4, FRAMES = 20000 };   // FRAMES: far more than the scans take
static void nap(void) { usleep(20); }
static void *frames(void *a) {   // the game's thread, at most two frames ahead of the replay; it waits for a picture asked for, which takes longer than these frames
    while (!GET(stop)) {
        uint64_t f = GET(frame) + 1; if (GET(waiting) || f > GET(replayed) + 2) { nap(); continue; }
        SET(frame, f); int was = GET(g_phase); vka_scan_frame(f); SET(begun, f); if (was == SC_RUN && GET(g_phase) != SC_RUN) SET(ended, GET(ended) + 1);
    }
    return a;
}
static void *replay(void *a) {
    while (!GET(stop)) {
        if (GET(replayed) >= GET(begun)) { nap(); continue; }
        SET(replayed, GET(replayed) + 1); vka_scan_log();
        for (uint64_t i = 1; GET(vka_scan_on) && i <= SHADERS; i++) { int r = vka_scan_draw(100 + i, i == SHADERS ? 0 : i, i & 1, 4, 4); if (r == 2) SET(noted, GET(noted) + 1); if (r == 1) SET(left_out, GET(left_out) + 1); }
    }
    return a;
}
static void *present(void *a) {
    static const uint8_t rgb[4 * 4 * 3];
    while (!GET(stop)) { uint32_t id = atomic_exchange_explicit(&asked, 0, memory_order_relaxed); if (id) { vka_scan_shot(id, rgb, 4, 4); SET(waiting, 0); } else nap(); }
    return a;
}
int main(void) {   // the switch's thread
    pthread_t t[3]; pthread_create(&t[0], 0, frames, 0); pthread_create(&t[1], 0, replay, 0); pthread_create(&t[2], 0, present, 0);
    while (GET(ended) < SCANS && GET(frame) < FRAMES) { vka_scan_trigger("DM_VK_DLSS"); nap(); }
    SET(stop, 1); for (int i = 0; i < 3; i++) pthread_join(t[i], 0);
    printf("%d scans, %d shaders noted, %d draws left out\n", GET(ended), GET(noted), GET(left_out));
    return GET(ended) < SCANS || GET(noted) < SCANS * SHADERS || !GET(left_out);
}
'''


@unittest.skipUnless(shutil.which('cc'), 'C compiler required')
class ScanThreads(unittest.TestCase):
    def test_scan_is_free_of_data_races(self):
        scan = (VK / 'vka_scan.c').read_text(encoding='utf-8')
        a = scan.index('enum { SC_IDLE')
        with tempfile.TemporaryDirectory() as td:
            exe, cc = Path(td) / 'scan', ['cc', '-std=gnu11', '-O1', '-g', '-fsanitize=thread', '-pthread', '-I', str(VK), '-x', 'c', '-']
            if subprocess.run(cc + ['-o', str(exe)], input='int main(void) { return 0; }', capture_output=True, text=True).returncode or subprocess.run([str(exe)], capture_output=True).returncode:
                self.skipTest('ThreadSanitizer does not run here')
            r = subprocess.run(cc + ['-Werror=implicit-function-declaration', '-o', str(exe)], input=HEAD + scan[a:scan.index('#endif', a)] + MAIN, capture_output=True, text=True)
            self.assertEqual(r.returncode, 0, r.stderr)
            r = subprocess.run([str(exe)], capture_output=True, text=True, timeout=60)
            self.assertEqual(r.returncode, 0, r.stdout + r.stderr[:6000])


if __name__ == '__main__':
    unittest.main()
