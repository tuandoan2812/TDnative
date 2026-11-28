package dev.nxnative.android;

import java.util.ArrayList;
import java.util.Arrays;
import java.util.Collections;
import java.util.List;

/**
 * Pure-JVM unit tests for {@link SecondScreenModel} (run by dm/tools/tests/test_android_second_screen.py).
 * Prints "ok" or throws AssertionError.
 */
public final class SecondScreenJvmTest {
    private static void check(boolean cond, String what) {
        if (!cond) throw new AssertionError(what);
    }

    private static void approx(float actual, float expected, float eps, String what) {
        if (Math.abs(actual - expected) > eps) {
            throw new AssertionError(what + ": expected " + expected + ", got " + actual);
        }
    }

    private static void testDisplaySelection() {
        String mainPnp = "QCM";
        SecondScreenModel.Screen primary = new SecondScreenModel.Screen(0, true, true, false, SecondScreenModel.SINK_BUILT_IN, mainPnp);
        SecondScreenModel.Screen unusable = new SecondScreenModel.Screen(1, false, true, false, SecondScreenModel.SINK_BUILT_IN, mainPnp);
        SecondScreenModel.Screen nonPres = new SecondScreenModel.Screen(2, true, false, false, SecondScreenModel.SINK_BUILT_IN, mainPnp);
        SecondScreenModel.Screen priv = new SecondScreenModel.Screen(3, true, true, true, SecondScreenModel.SINK_BUILT_IN, mainPnp);
        check(SecondScreenModel.select(Arrays.asList(primary, unusable, nonPres, priv), mainPnp) == null, "single-screen or ineligible only -> null");
        check(SecondScreenModel.select(Collections.emptyList(), mainPnp) == null, "empty list -> null");

        SecondScreenModel.Screen ext = new SecondScreenModel.Screen(5, true, true, false, SecondScreenModel.SINK_DIRECT, "EXT");
        SecondScreenModel.Screen thor = new SecondScreenModel.Screen(4, true, true, false, SecondScreenModel.SINK_UNKNOWN, mainPnp);
        SecondScreenModel.Screen builtIn = new SecondScreenModel.Screen(2, true, true, false, SecondScreenModel.SINK_BUILT_IN, "SEC");

        check(SecondScreenModel.isBuiltIn(thor, mainPnp), "SINK_UNKNOWN with matching main PnP treated as built-in");
        check(!SecondScreenModel.isBuiltIn(ext, mainPnp), "SINK_DIRECT is external");
        check(SecondScreenModel.select(Arrays.asList(primary, ext, thor), mainPnp).id == 4, "built-in SINK_UNKNOWN preferred over external");
        check(SecondScreenModel.select(Arrays.asList(primary, ext, thor, builtIn), mainPnp).id == 2, "explicit SINK_BUILT_IN preferred first");
        check(SecondScreenModel.select(Arrays.asList(primary, ext), mainPnp).id == 5, "external fallback when no built-in secondary display");
        SecondScreenModel.Screen extLow = new SecondScreenModel.Screen(3, true, true, false, SecondScreenModel.SINK_DIRECT, "EXT2");
        check(SecondScreenModel.select(Arrays.asList(primary, ext, extLow), mainPnp).id == 3, "lowest display ID tiebreak");
    }

    private static void testTelemetryStats() {
        SecondScreenModel.Stats stats = new SecondScreenModel.Stats();
        SecondScreenModel.Snapshot s = new SecondScreenModel.Snapshot();

        stats.record(false, new float[] {60f, 60f, 16.6f, 0f, 1f, 5f}, false, s);
        check(!s.hasData && !s.paused, "invalid sample yields no data");

        float[] steady = {60f, 60f, 1000f / 60f, 0f, 1f, 4.2f};
        stats.record(true, steady, false, s);
        check(s.hasData && !s.paused, "valid sample produces snapshot");
        approx(s.fps, 60f, 0.01f, "steady fps");
        approx(s.low1PctFps, 60f, 0.1f, "steady 1% low");
        approx(s.gpuMs, 4.2f, 0.01f, "gpu ms");
        check(!s.fgActive, "framegen off");

        // Pause must not push or wipe ring buffer unnecessarily until resumed/reset.
        stats.record(true, new float[] {10f, 10f, 100f, 0f, 1f, -1f}, true, s);
        check(s.paused && !s.hasData, "paused sample clears data");

        stats.record(true, steady, false, s);
        approx(s.low1PctFps, 60f, 0.1f, "paused noise did not pollute ring");

        // Inject a 33.333ms spike and confirm 1% low reflects it, then ages out after WINDOW steady samples.
        stats.record(true, new float[] {30f, 60f, 1000f / 30f, 1f, 2f, -1f}, false, s);
        check(s.fgActive, "framegen generating active");
        approx(s.fgScale, 2f, 0.01f, "framegen scale");
        approx(s.presentedFps, 60f, 0.01f, "presented fps");
        check(s.gpuMs < 0f, "gpu ms hidden when negative");
        approx(s.low1PctFps, 30f, 0.1f, "spike lowers 1% low");

        stats.record(true, steady, false, s);
        approx(s.low1PctFps, 30f, 0.1f, "1% low retains spike inside window");

        for (int i = 0; i < SecondScreenModel.WINDOW; i++) {
            stats.record(true, steady, false, s);
        }
        approx(s.low1PctFps, 60f, 0.1f, "spike evicts after WINDOW steady samples");

        // Reset clears spike immediately.
        stats.record(true, new float[] {30f, 30f, 1000f / 30f, 0f, 1f, -1f}, false, s);
        stats.reset();
        stats.record(true, steady, false, s);
        approx(s.low1PctFps, 60f, 0.1f, "reset clears prior worst frame");
    }

    private static void testOrbitBounds() {
        check(SecondScreenModel.orbitStep(0, 60) == 0, "step 0 at tick 0");
        check(SecondScreenModel.orbitStep(59, 60) == 0, "step stays 0 before period");
        check(SecondScreenModel.orbitStep(60, 60) == 1, "step advances at period");
        boolean moved = false;
        for (int step = 0; step < 32; step++) {
            int x = SecondScreenModel.orbitX(step);
            int y = SecondScreenModel.orbitY(step);
            check(x >= -2 && x <= 2 && y >= -2 && y <= 2, "orbit within +-2dp");
            if (x != 0 || y != 0) moved = true;
        }
        check(moved, "orbit shifts away from origin");
    }

    private static void testDisplayCapBound() {
        List<SecondScreenModel.Screen> cappedOut = new ArrayList<>();
        for (int i = 0; i < SecondScreenModel.MAX_DISPLAYS; i++) {
            cappedOut.add(new SecondScreenModel.Screen(i + 1, false, true, false, SecondScreenModel.SINK_BUILT_IN, "QCM"));
        }
        cappedOut.add(new SecondScreenModel.Screen(999, true, true, false, SecondScreenModel.SINK_DIRECT, "EXT"));
        check(SecondScreenModel.select(cappedOut, "QCM") == null, "display loop must stop at MAX_DISPLAYS");

        List<SecondScreenModel.Screen> atEdge = new ArrayList<>();
        for (int i = 0; i < SecondScreenModel.MAX_DISPLAYS - 1; i++) {
            atEdge.add(new SecondScreenModel.Screen(i + 1, false, true, false, SecondScreenModel.SINK_BUILT_IN, "QCM"));
        }
        atEdge.add(new SecondScreenModel.Screen(777, true, true, false, SecondScreenModel.SINK_DIRECT, "EXT"));
        SecondScreenModel.Screen picked = SecondScreenModel.select(atEdge, "QCM");
        check(picked != null && picked.id == 777, "display at MAX_DISPLAYS - 1 must still be selected");
    }

    public static void main(String[] args) {
        boolean ea = false;
        assert (ea = true);
        check(ea, "JVM assertions (-ea) must be enabled");
        testDisplaySelection();
        testDisplayCapBound();
        testTelemetryStats();
        testOrbitBounds();
        System.out.println("ok");
    }
}
