"""Overlapping screenshot requests (vka_ctl.c, vka_scan.c): a finished copy goes to the request it was recorded for, whatever was asked for while the GPU made it. The real
request, recording, completion and scan code, with a mock queue whose copy is a picture of one shade."""
import shutil
import subprocess
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[3]
VK = ROOT / 'dm/gfx/vk_android'

HEAD = r'''
#include <assert.h>
#include <math.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <vulkan/vulkan_core.h>
#include "vka_scan.h"
int vka_swap_rb(void);   // vka.h's, which the code below calls
#define VLOG(...) ((void)0)
#define VRED(...) ((void)0)
#define VKA_ENV(key, def) (!strcmp(key, "DM_VK_FS_SCAN") ? 1 : (def))
typedef struct { int inited, samples; uint32_t w, h; VkImage img; VkImageAspectFlags aspect; struct { VkFormat vk; } f; } vka_img;
static struct { VkDevice dev; } V;
static uint64_t frame; static uint8_t shade, buf[64];   // shade: what is on screen when the copy is recorded
uint64_t vka_frame(void) { return frame; }
static uint64_t vka_exec_frame(void) { return frame; }
static uint32_t vka_mem_type(uint32_t bits, VkFlags want, VkFlags not) { (void)bits; (void)want; (void)not; return 0; }
static void vka_barrier(VkCommandBuffer cb) { (void)cb; }
static VkResult mk_buf(VkDevice d, const VkBufferCreateInfo *i, const VkAllocationCallbacks *a, VkBuffer *b) { (void)d; (void)a; assert(i->size <= sizeof buf); *b = (VkBuffer)(uintptr_t)1; return VK_SUCCESS; }
static void rm_buf(VkDevice d, VkBuffer b, const VkAllocationCallbacks *a) { (void)d; (void)b; (void)a; }
static void reqs(VkDevice d, VkBuffer b, VkMemoryRequirements *r) { (void)d; (void)b; *r = (VkMemoryRequirements){sizeof buf, 1, 1}; }
static VkResult mk_mem(VkDevice d, const VkMemoryAllocateInfo *i, const VkAllocationCallbacks *a, VkDeviceMemory *m) { (void)d; (void)i; (void)a; *m = (VkDeviceMemory)(uintptr_t)1; return VK_SUCCESS; }
static void rm_mem(VkDevice d, VkDeviceMemory m, const VkAllocationCallbacks *a) { (void)d; (void)m; (void)a; }
static VkResult bind(VkDevice d, VkBuffer b, VkDeviceMemory m, VkDeviceSize o) { (void)d; (void)b; (void)m; (void)o; return VK_SUCCESS; }
static VkResult map(VkDevice d, VkDeviceMemory m, VkDeviceSize o, VkDeviceSize n, VkMemoryMapFlags f, void **p) { (void)d; (void)m; (void)o; (void)n; (void)f; *p = buf; return VK_SUCCESS; }
static void copy(VkCommandBuffer cb, VkImage i, VkImageLayout l, VkBuffer b, uint32_t n, const VkBufferImageCopy *r) { (void)cb; (void)i; (void)l; (void)b; (void)n; (void)r; memset(buf, shade, sizeof buf); }
static void barrier(VkCommandBuffer cb, VkPipelineStageFlags a, VkPipelineStageFlags b, VkDependencyFlags f, uint32_t nm, const VkMemoryBarrier *m, uint32_t nb, const VkBufferMemoryBarrier *bb, uint32_t ni, const VkImageMemoryBarrier *ib) { (void)cb; (void)a; (void)b; (void)f; (void)nm; (void)m; (void)nb; (void)bb; (void)ni; (void)ib; }
static VkResult wait_fences(VkDevice d, uint32_t n, const VkFence *f, VkBool32 all, uint64_t t) { (void)d; (void)n; (void)f; (void)all; (void)t; return VK_SUCCESS; }
static struct { PFN_vkCreateBuffer vkCreateBuffer; PFN_vkDestroyBuffer vkDestroyBuffer; PFN_vkGetBufferMemoryRequirements vkGetBufferMemoryRequirements; PFN_vkAllocateMemory vkAllocateMemory;
    PFN_vkFreeMemory vkFreeMemory; PFN_vkBindBufferMemory vkBindBufferMemory; PFN_vkMapMemory vkMapMemory; PFN_vkCmdCopyImageToBuffer vkCmdCopyImageToBuffer;
    PFN_vkCmdPipelineBarrier vkCmdPipelineBarrier; PFN_vkWaitForFences vkWaitForFences; } vk = {mk_buf, rm_buf, reqs, mk_mem, rm_mem, bind, map, copy, barrier, wait_fences};
'''
WRITER = r'''
static int files; static char file_path[1100]; static uint8_t file_shade;   // the PNG writer: notes what it was given
static void *shot_main(void *arg) { shot_job *j = arg; files++; snprintf(file_path, sizeof file_path, "%s", j->path); file_shade = j->rgb[0]; free(j->rgb); free(j); return NULL; }
#define pthread_create(th, attr, fn, arg) ((void)(th), fn(arg), 0)
#define pthread_detach(th) ((void)(th))
'''
STUBS = r'''
#undef pthread_create
#undef pthread_detach
int vka_present_origin_ll(void) { return 0; }
int vka_swap_rb(void) { return 0; }
int vka_png_rgb(const char *path, const uint8_t *rgb, int w, int h) { (void)path; (void)rgb; (void)w; (void)h; return 0; }
const char *vka_ctl_dir(void) { return "/nonexistent"; }
'''
MAIN = r'''
static vka_img window = {.inited = 1, .samples = 1, .w = 4, .h = 4, .aspect = VK_IMAGE_ASPECT_COLOR_BIT, .f = {VK_FORMAT_R8G8B8A8_UNORM}};
static void record(uint8_t s) { shade = s; vka_ctl_shot_record(VK_NULL_HANDLE, &window, 0, 0, 0, 4, 4); }
static void finish(void) { vka_ctl_shot_done(VK_NULL_HANDLE); }
static void present(uint8_t s) { record(s); finish(); }
static void to(uint64_t f) { while (frame < f) { frame++; vka_scan_frame(frame); } }
static void scan_start(void) {   // up to the scan's first request, not recorded yet
    vka_scan_trigger("DM_VK_DLSS"); to(frame + SC_DELAY); assert(atomic_load(&g_phase) == SC_COLLECT);
    vka_scan_draw(1, 2, 0, 4, 4); frame++; vka_scan_draw(1, 2, 0, 4, 4); vka_scan_frame(frame); assert(atomic_load(&g_phase) == SC_RUN);
}
static void scan_ask(void) { to(g_from + SC_SETTLE); }
static int tiles(void) { return atomic_load(&g_ntile); }
static void scan_stop(void) { done("test"); }
int main(void) {
    // A file asked for and recorded; the scan asks before the copy is done
    scan_start(); dm_gfx_shot_at(1, "a.png"); record(10); scan_ask(); finish();
    assert(files == 1 && !strcmp(file_path, "a.png") && file_shade == 10 && !tiles());
    present(20); assert(files == 1 && tiles() == 1 && g_base[0] == 20); scan_stop();
    // The reverse
    scan_start(); scan_ask(); record(30); dm_gfx_shot_at(1, "b.png"); finish();
    assert(files == 1 && tiles() == 1 && g_base[0] == 30);
    present(40); assert(files == 2 && !strcmp(file_path, "b.png") && file_shade == 40 && tiles() == 1); scan_stop();
    // Both asked for before either is recorded, in both orders: neither takes the other's place
    for (int i = 0; i < 2; i++) {
        files = 0; scan_start(); if (i) dm_gfx_shot_at(1, "c.png"); scan_ask(); if (!i) dm_gfx_shot_at(1, "c.png");
        present(50); present(50); assert(files == 1 && !strcmp(file_path, "c.png") && file_shade == 50 && tiles() == 1 && g_base[0] == 50);
        present(60); assert(files == 1 && tiles() == 1); scan_stop();   // each once
    }
    // A picture recorded for a scan that ended is not the next scan's, though that one waits for its own
    scan_start(); scan_ask(); record(70); scan_stop(); scan_start(); scan_ask(); finish(); assert(!tiles());
    present(80); assert(tiles() == 1 && g_base[0] == 80); scan_stop();
    // A later file request while one is copied: each picture to its own file
    files = 0; dm_gfx_shot_at(1, "d.png"); record(90); dm_gfx_shot_at(1, "e.png"); finish(); assert(files == 1 && !strcmp(file_path, "d.png") && file_shade == 90);
    present(100); assert(files == 2 && !strcmp(file_path, "e.png") && file_shade == 100);
    return 0;
}
'''


@unittest.skipUnless(shutil.which('cc'), 'C compiler required')
class ShotRequests(unittest.TestCase):
    def test_overlapping_requests(self):
        def cut(s, a, b): return s[s.index(a):s.index(b, s.index(a))]
        hdr, ctl, scan = ((VK / f).read_text(encoding='utf-8') for f in ('vka.h', 'vka_ctl.c', 'vka_scan.c'))
        shot = cut(ctl, '// ---------- Screenshot', '// An RGB8 picture to a PNG')
        writer = cut(shot, 'static void put32(', 'static uint8_t half8(')
        code = (HEAD + cut(hdr, '// The control line "screenshot"', 'int vka_swap_rb(') + shot.replace(writer, WRITER) + STUBS
                + cut(scan, 'enum { SC_IDLE', '#endif') + MAIN)
        with tempfile.TemporaryDirectory() as td:
            exe = Path(td) / 'shots'
            r = subprocess.run(['cc', '-std=gnu11', '-Werror=implicit-function-declaration', '-I', str(ROOT / 'dm/third_party/vulkan-headers/include'), '-I', str(VK), '-x', 'c', '-', '-o', str(exe), '-pthread', '-lm'],
                               input=code, capture_output=True, text=True)
            self.assertEqual(r.returncode, 0, r.stderr)
            r = subprocess.run([str(exe)], capture_output=True, text=True, timeout=30)
            self.assertEqual(r.returncode, 0, r.stderr)


if __name__ == '__main__':
    unittest.main()
