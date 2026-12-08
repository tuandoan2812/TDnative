// GPU breadcrumbs (dm/gfx/vk_android/vka_crumbs.h): the present's crumbs, their text and verdict, and the fence a part-start crumb belongs to
#include <stdio.h>
#include <string.h>
#include "../../gfx/vk_android/vka_crumbs.h"

static int fails;
#define CHECK(c, ...) do { if (!(c)) { fails++; printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

int main(void) {
    char b[400], v[400];
    crumb_t ring[16]; memset(ring, 0, sizeof ring);
    // A present with two stages: start, the scaler, the overlay, end (ids 1-4 of the present lane), present 2295 of frame 2294
    crumb_present_rec(ring, 16, 1, 2295, 2294, CRP_START, "start", 8086);
    crumb_present_rec(ring, 16, 2, 2295, 2294, CRP_STAGE, "upscale", 8086);
    crumb_present_rec(ring, 16, 3, 2295, 2294, CRP_STAGE, "overlay", 8086);
    crumb_present_rec(ring, 16, 4, 2295, 2294, CRP_END, "end", 8086);
    crumb_text(b, sizeof b, 1, "written", &ring[1]);
    CHECK(strstr(b, "present start") && strstr(b, "present 2295") && strstr(b, "frame 2294"), "%s", b);
    crumb_text(b, sizeof b, 2, "written", &ring[2]);
    CHECK(strstr(b, "present stage upscale") && strstr(b, "present 2295") && strstr(b, "frame 2294"), "%s", b);
    crumb_text(b, sizeof b, 4, "the last written", &ring[4]);
    CHECK(strstr(b, "present end") && strstr(b, "(the last written)"), "%s", b);
    // The verdict: the GPU stopped inside the present (after its stage), after its end, or no present reached it
    crumb_present_verdict(v, sizeof v, &ring[2], &ring[3]);
    CHECK(strstr(v, "observed is present 2295") && strstr(v, "after stage upscale") && strstr(v, "frame 2294"), "%s", v);
    crumb_present_verdict(v, sizeof v, &ring[1], &ring[2]);
    CHECK(strstr(v, "observed is present 2295") && strstr(v, "after its start"), "%s", v);
    crumb_present_verdict(v, sizeof v, &ring[4], NULL);
    CHECK(strstr(v, "present 2295's end") && strstr(v, "queue's signals"), "%s", v);
    crumb_present_verdict(v, sizeof v, NULL, &ring[1]);
    CHECK(strstr(v, "no present crumb") && strstr(v, "observed") && !strstr(v, "never"), "%s", v);   // an observation of host memory after a loss, not proof the GPU never started
    CHECK(strstr(v, "never started") == NULL, "%s", v);
    // A part-start crumb: its submission's fence is not known when the part starts (reserved at commit), so it carries none until the commit sets it; never the
    // previous submission's (the 0.3.51 log of issue 93: "part start, submission 8084" for the first part of 8086)
    CHECK(crumb_fence_for(0, 8086, 0) == 0, "a crumb between submissions took the previous fence");
    CHECK(crumb_fence_for(0, 8087, 1) == 8087, "the commit's own crumbs carry its fence");
    CHECK(crumb_fence_for(8088, 8087, 0) == 8088, "a reserved fence is known at once");
    memset(ring, 0, sizeof ring);
    crumb_rec(ring, 16, 5, crumb_fence_for(0, 8086, 0), 8, 2294, CR_PART_BEGIN, 1, 0);
    crumb_rec(ring, 16, 6, crumb_fence_for(0, 8086, 0), 8, 2294, CR_PASS_END, 1, (uint64_t)1920 << 32 | 1080);
    crumb_rec(ring, 16, 7, crumb_fence_for(7000, 8086, 0), 8, 2294, CR_PART_END, 1, 0);   // (a replay that reserved 7000 at its start)
    crumb_text(b, sizeof b, 5, "written", &ring[5]);
    CHECK(strstr(b, "not yet known"), "%s", b);
    crumb_assign(ring, 16, 5, 6, 8087);   // sub_commit: the fence taken
    crumb_text(b, sizeof b, 5, "written", &ring[5]);
    CHECK(strstr(b, "part start") && strstr(b, "submission 8087") && !strstr(b, "8086"), "%s", b);
    crumb_text(b, sizeof b, 6, "written", &ring[6]);
    CHECK(strstr(b, "submission 8087") && strstr(b, "1920x1080"), "%s", b);
    crumb_text(b, sizeof b, 7, "written", &ring[7]);
    CHECK(strstr(b, "submission 7000"), "a reserved fence was overwritten: %s", b);   // crumb_assign sets only those without one
    // Wording: what is read after a lost device is the last crumb observed, not what the GPU wrote or finished
    crumb_present_verdict(v, sizeof v, &ring[4], NULL);
    CHECK(strstr(v, "observed") && !strstr(v, "GPU finished") && !strstr(v, "wrote") && !strstr(v, "never"), "%s", v);
    // Frame generation's command buffer ends before the present's copy: its end crumb is not a finished present
    memset(ring, 0, sizeof ring);
    crumb_present_rec(ring, 16, 1, 9, 8, CRP_START, "frame generation", 5);
    crumb_present_rec(ring, 16, 2, 9, 8, CRP_GEN_END, "frame generation", 5);
    crumb_present_rec(ring, 16, 3, 9, 8, CRP_START, "start", 5);
    crumb_text(b, sizeof b, 2, "the last written", &ring[2]);
    CHECK(strstr(b, "frame generation end") && !strstr(b, "present end"), "%s", b);
    crumb_present_verdict(v, sizeof v, &ring[2], &ring[3]);
    CHECK(!strstr(v, "queue's signals") && strstr(v, "frame generation") && strstr(v, "observed"), "%s", v);
    // The fence backfill scans only the ids the ring still holds (ids from..to far beyond its size)
    {
        crumb_t big[8]; memset(big, 0, sizeof big);
        for (uint32_t i = 1; i <= 8; i++) crumb_rec(big, 8, 4000 + i, 0, 1, 1, CR_PART_BEGIN, 1, 0);
        CHECK(crumb_assign(big, 8, 1, 4008, 77) <= 8, "the backfill scanned more ids than the ring holds");
        for (uint32_t i = 0; i < 8; i++) CHECK(big[i].fence == 77, "slot %u not filled", i);
    }
    if (!fails) printf("t_android_crumbs: ok\n");
    return fails != 0;
}
