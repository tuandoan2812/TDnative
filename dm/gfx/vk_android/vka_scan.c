// The shader scan (DM_VK_FS_SCAN=1, diagnostic, off by default): for a wrong picture on a phone with no computer beside it. With the switch on, a change of the Upscaler in
// the in-game panel (a live DM_VK_DLSS or DM_VK_NDSR) starts it: one frame is logged whole (DM_VK_RT_LOG's lines for passes of every size), then each pixel shader of that
// frame (a draw without one: its vertex shader) is left out for some frames in turn, and the picture without it becomes one tile of a sheet. The sheets go to the game's
// album folder, which the launcher copies to the gallery (AlbumExport); the log names each tile's shader and what changed against the first tile, the whole picture.
// The player and the camera stand still meanwhile. The picture is wrong while it runs, and as before afterwards
#if defined(__ANDROID__)
#include "vka.h"
#include "vk_android.h"
#include "vka_scan.h"
#include <stdio.h>
#include <sys/stat.h>

uint64_t vka_frame(void);

enum { SC_IDLE, SC_WAIT, SC_COLLECT, SC_RUN };
enum { SC_DELAY = 240, SC_SETTLE = 9, SC_GIVEUP = 90 };   // frames: from the trigger to the logged frame (the panel closes), a shader left out before its picture, waiting for a picture
_Atomic int vka_scan_on;   // the draw path looks further only while a scan runs
// The phase hands the plain state below from thread to thread: it is stored last (sequentially consistent) and read with acquire or stronger before any of that state is used
static _Atomic int g_phase, g_step, g_got, g_ntile, g_past;   // g_past: the replay is past the logged frame
static _Atomic uint64_t g_target;                              // the logged frame
static uint64_t g_from;   // the frame the phase or step began: vka_scan_trigger's while SC_IDLE (one caller at a time, vka_ctl.c apply), vka_scan_frame's in every other phase
static vksc_list g_l;     // filled in SC_COLLECT, sorted by the change to SC_RUN and not written again before the next scan begins
static pthread_mutex_t g_ll = PTHREAD_MUTEX_INITIALIZER;   // the list, with the phase changes that begin and end its filling. Taken inside g_lm, never around it
static pthread_mutex_t g_lm = PTHREAD_MUTEX_INITIALIZER;   // the tiles and g_asked; a picture is taken in, and a scan begun and ended, whole under it
static uint32_t g_asked, g_nasked;   // the request whose picture has not come (0 = none), and the last number given: a picture of any other request is of a scan that ended
static uint8_t *g_sheet, *g_base, *g_tile; static int g_nsheet;
static uint32_t g_id;
enum { TILES = VKSC_COLS * VKSC_ROWS };

void vka_scan_trigger(const char *key) {   // vka_ctl.c apply: a live switch
    if ((strcmp(key, "DM_VK_DLSS") && strcmp(key, "DM_VK_NDSR")) || !VKA_ENV("DM_VK_FS_SCAN", 0) || atomic_load(&g_phase) != SC_IDLE) return;
    g_from = vka_frame(); atomic_store(&g_phase, SC_WAIT);
    VLOG("scan: starts in %d frames (DM_VK_FS_SCAN): stand still and leave the camera", SC_DELAY);
}
int vka_scan_log(void) {   // replay thread
    return atomic_load_explicit(&g_phase, memory_order_acquire) == SC_COLLECT && !vksc_when(atomic_load(&g_target), vka_exec_frame());
}
// A draw about to be recorded (replay thread): noted while the frame is collected (2 = its shader's first, whose bindings are logged); 1 = left out
int vka_scan_draw(uint64_t vs, uint64_t fs, int zwrite, uint32_t w, uint32_t h) {
    int is_vs = !fs, out = 0; uint64_t key = fs ? fs : vs;
    pthread_mutex_lock(&g_ll);   // not g_lm, which is held while a sheet is written
    int ph = atomic_load(&g_phase);   // under the lock: no draw is noted once the list is sorted, and none is looked up in a list being emptied
    if (ph == SC_COLLECT) {
        int when = vksc_when(atomic_load(&g_target), vka_exec_frame());
        if (when > 0) atomic_store(&g_past, 1);
        else if (!when) out = vksc_note(&g_l, key, is_vs, zwrite, w, h) ? 2 : 0;
    } else if (ph == SC_RUN) {
        int s = atomic_load(&g_step);
        out = s >= 1 && s <= g_l.n && g_l.e[s - 1].key == key && g_l.e[s - 1].is_vs == is_vs;
    }
    pthread_mutex_unlock(&g_ll);
    return out;
}
static void sheet_out(int last) {
    if (!g_ntile) return;
    const char *dir = getenv("DM_ALBUM_DIR"); char p[1200], t[1200];
    if (!dir || !*dir) dir = vka_ctl_dir();
    mkdir(dir, 0775);
    snprintf(p, sizeof p, "%s/shader-scan-%u-%d.png", dir, g_id, g_nsheet + 1); snprintf(t, sizeof t, "%s.tmp", p);   // whole at once: the launcher copies a finished .png
    int ok = vka_png_rgb(t, g_sheet, VKSC_COLS * VKSC_TW, VKSC_ROWS * VKSC_TH) && !rename(t, p);
    VLOG("scan: sheet %d%s %s", g_nsheet + 1, last ? " (the last)" : "", ok ? "written to the album folder" : "NOT written");
    g_nsheet++; g_ntile = 0; memset(g_sheet, 0, (size_t)TILES * VKSC_TW * VKSC_TH * 3);
}
void vka_scan_shot(uint32_t id, const uint8_t *rgb, int w, int h) {   // present thread: the picture of request id
    pthread_mutex_lock(&g_lm);
    if (atomic_load(&g_phase) != SC_RUN || !g_asked || id != g_asked) { pthread_mutex_unlock(&g_lm); return; }   // under the lock: done() frees the tiles
    g_asked = 0;
    int s = atomic_load(&g_step);
    vksc_tile(rgb, w, h, g_tile);
    if (!s) memcpy(g_base, g_tile, (size_t)VKSC_TW * VKSC_TH * 3);
    int t = g_ntile++, cx = t % VKSC_COLS * VKSC_TW, cy = t / VKSC_COLS * VKSC_TH;
    for (int y = 0; y < VKSC_TH; y++) memcpy(g_sheet + ((size_t)(cy + y) * VKSC_COLS * VKSC_TW + cx) * 3, g_tile + (size_t)y * VKSC_TW * 3, VKSC_TW * 3);
    vksc_diff d = vksc_compare(g_base, g_tile);
    if (!s || s > g_l.n) VLOG("scan: tile %d (sheet %d row %d column %d): nothing left out; brighter %d darker %d pixels", s, g_nsheet + 1, t / VKSC_COLS + 1, t % VKSC_COLS + 1, d.brighter, d.darker);
    else { const vksc_ent *e = &g_l.e[s - 1];
        VLOG("scan: tile %d (sheet %d row %d column %d): without %s shader %016llx (%u draws, %u writing depth, target %ux%u): brighter %d pixels in %d,%d-%d,%d, darker %d (of %dx%d)", s, g_nsheet + 1,
             t / VKSC_COLS + 1, t % VKSC_COLS + 1, e->is_vs ? "vertex-only" : "pixel", (unsigned long long)e->key, e->draws, e->zwrites, e->w, e->h, d.brighter, d.x0, d.y0, d.x1, d.y1, d.darker, VKSC_TW, VKSC_TH); }
    if (g_ntile == TILES) sheet_out(0);
    atomic_store(&g_got, 1);
    pthread_mutex_unlock(&g_lm);
}
static void done(const char *why) {
    pthread_mutex_lock(&g_lm);
    atomic_store(&g_phase, SC_IDLE); atomic_store(&vka_scan_on, 0); g_asked = 0;
    if (g_sheet) sheet_out(1); free(g_sheet); free(g_base); free(g_tile); g_sheet = g_base = g_tile = NULL; pthread_mutex_unlock(&g_lm);
    VLOG("scan: %s", why);
}
void vka_scan_frame(uint64_t f) {   // vka_ctl_frame: frame f begins
    int ph = atomic_load_explicit(&g_phase, memory_order_acquire);   // SC_WAIT: g_from is the trigger's
    if (ph == SC_IDLE) return;
    if (ph == SC_WAIT) {
        if (f < g_from + SC_DELAY) return;
        size_t n = (size_t)VKSC_TW * VKSC_TH * 3;
        pthread_mutex_lock(&g_lm);
        g_ntile = g_nsheet = 0; g_id = (uint32_t)f; g_sheet = calloc(TILES, n); g_base = malloc(n); g_tile = malloc(n);
        int ok = g_sheet && g_base && g_tile;
        pthread_mutex_unlock(&g_lm);
        if (!ok) { done("no memory for the sheet"); return; }
        VLOG("scan: frame %llu is logged", (unsigned long long)f);
        g_from = f; atomic_store(&g_target, f); atomic_store(&g_past, 0);
        pthread_mutex_lock(&g_ll); g_l.n = g_l.full = 0; atomic_store(&g_phase, SC_COLLECT); pthread_mutex_unlock(&g_ll);
        atomic_store(&vka_scan_on, 1); return;
    }
    if (ph == SC_COLLECT) {
        if (!atomic_load(&g_past)) { if (f > g_from + SC_GIVEUP) done("stopped: the logged frame was not recorded"); return; }   // the replay is still in it
        g_from = f; atomic_store(&g_step, 0); atomic_store(&g_got, 0);
        pthread_mutex_lock(&g_ll); vksc_sort(&g_l); int n = g_l.n, full = g_l.full; if (n) atomic_store(&g_phase, SC_RUN); pthread_mutex_unlock(&g_ll);   // sorted and published as one
        VLOG("scan: %d shaders%s, %d frames each", n, full ? " (more than the list holds)" : "", SC_SETTLE + 2);
        if (!n) done("the frame drew nothing");
        return;
    }
    if (f == g_from + SC_SETTLE) { pthread_mutex_lock(&g_lm); if (!++g_nasked) g_nasked = 1; uint32_t id = g_asked = g_nasked; pthread_mutex_unlock(&g_lm); vka_ctl_shot_scan(id); return; }
    if (atomic_load(&g_got)) {
        int s = atomic_load(&g_step) + 1;
        if (s > g_l.n + 1) { done("finished"); return; }   // the step after the last shader: the whole picture again
        atomic_store(&g_got, 0); atomic_store(&g_step, s); g_from = f;
    } else if (f > g_from + SC_GIVEUP) done("stopped: no picture came (the game was paused or left)");
}
#endif
