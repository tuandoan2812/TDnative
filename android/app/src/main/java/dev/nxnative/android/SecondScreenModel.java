package dev.nxnative.android;

import java.util.List;

/**
 * Pure-Java model for opt-in Stage 1 second-screen support: secondary display selection, bounded rolling frame-time telemetry over {@link Native#fps} samples, and
 * OLED burn-in pixel-orbit offsets. Holds zero Android imports so the JVM unit tests compile and run it directly.
 */
final class SecondScreenModel {
    private SecondScreenModel() {}

    static final int DEFAULT_DISPLAY = 0;
    static final int SINK_UNKNOWN = 0;      // android.hardware.display.DeviceProductInfo.CONNECTION_TO_SINK_UNKNOWN
    static final int SINK_BUILT_IN = 1;     // android.hardware.display.DeviceProductInfo.CONNECTION_TO_SINK_BUILT_IN
    static final int SINK_DIRECT = 2;       // android.hardware.display.DeviceProductInfo.CONNECTION_TO_SINK_DIRECT

    static final int FG_OFF = 0;
    static final int FG_GENERATING = 1;

    static final int WINDOW = 60;           // 30 s rolling window at 2 Hz
    static final int MAX_DISPLAYS = 64;

    /** Sixteen-step bounded orbit within [-2, 2] dp to prevent static HUD burn-in on secondary OLED panels. */
    private static final int[][] ORBIT = {
        {0, 0}, {1, 0}, {2, 0}, {2, 1},
        {2, 2}, {1, 2}, {0, 2}, {-1, 2},
        {-2, 2}, {-2, 1}, {-2, 0}, {-2, -1},
        {-2, -2}, {-1, -2}, {0, -2}, {1, -1}
    };

    /** Descriptor for a candidate secondary display returned by DisplayManager. */
    static final class Screen {
        final int id;
        final boolean usable;
        final boolean presentation;
        final boolean priv;
        final int sink;
        final String pnp;

        Screen(int id, boolean usable, boolean presentation, boolean priv, int sink, String pnp) {
            this.id = id;
            this.usable = usable;
            this.presentation = presentation;
            this.priv = priv;
            this.sink = sink;
            this.pnp = pnp != null ? pnp : "";
        }
    }

    /** True when {@code s} is physically integrated with the host device (including dual-screen handheld panels reporting SINK_UNKNOWN with the same PnP ID). */
    static boolean isBuiltIn(Screen s, String mainPnp) {
        if (s == null) return false;
        if (s.sink == SINK_BUILT_IN) return true;
        return s.sink == SINK_UNKNOWN && mainPnp != null && !mainPnp.isEmpty() && mainPnp.equals(s.pnp);
    }

    private static boolean eligible(Screen s) {
        return s != null && s.id != DEFAULT_DISPLAY && s.usable && s.presentation && !s.priv;
    }

    private static int rank(Screen s, String mainPnp) {
        if (s.sink == SINK_BUILT_IN) return 0;
        if (isBuiltIn(s, mainPnp)) return 1;
        return 2;
    }

    /** Selects the best secondary presentation display, preferring built-in panels over attached external displays, or null when none qualify. */
    static Screen select(List<Screen> screens, String mainPnp) {
        if (screens == null || screens.isEmpty()) return null;
        Screen best = null;
        int bestRank = Integer.MAX_VALUE;
        int limit = Math.min(screens.size(), MAX_DISPLAYS);
        for (int i = 0; i < limit; i++) {
            Screen s = screens.get(i);
            if (!eligible(s)) continue;
            int r = rank(s, mainPnp);
            if (best == null || r < bestRank || (r == bestRank && s.id < best.id)) {
                best = s;
                bestRank = r;
            }
        }
        assert best == null || eligible(best);
        return best;
    }

    static int orbitStep(int tick, int ticksPerStep) {
        if (tick <= 0 || ticksPerStep <= 0) return 0;
        return (tick / ticksPerStep) % ORBIT.length;
    }

    static int orbitX(int step) {
        int idx = Math.floorMod(step, ORBIT.length);
        int val = ORBIT[idx][0];
        assert val >= -2 && val <= 2;
        return val;
    }

    static int orbitY(int step) {
        int idx = Math.floorMod(step, ORBIT.length);
        int val = ORBIT[idx][1];
        assert val >= -2 && val <= 2;
        return val;
    }

    /** Mutable reusable telemetry snapshot populated in-place so the 2 Hz tick avoids per-tick allocations. */
    static final class Snapshot {
        boolean hasData;
        boolean paused;
        float fps;
        float presentedFps;
        float frameMs;
        float low1PctFps;
        float gpuMs;
        boolean fgActive;
        float fgScale;

        void clear(boolean isPaused) {
            hasData = false;
            paused = isPaused;
            fps = 0f;
            presentedFps = 0f;
            frameMs = 0f;
            low1PctFps = 0f;
            gpuMs = -1f;
            fgActive = false;
            fgScale = 1f;
        }
    }

    /** Fixed-capacity rolling aggregator for {@link Native#fps(float[])} telemetry. */
    static final class Stats {
        private final float[] frameMsRing = new float[WINDOW];
        private int count;
        private int head;

        void reset() {
            count = 0;
            head = 0;
        }

        Snapshot record(boolean valid, float[] raw, boolean paused, Snapshot out) {
            if (out == null) throw new IllegalArgumentException("out snapshot is required");
            assert frameMsRing.length == WINDOW;
            assert count >= 0 && count <= WINDOW && head >= 0 && head < WINDOW;
            if (paused || !valid || raw == null || raw.length < 6 || raw[0] <= 0f) {
                out.clear(paused);
                return out;
            }
            float fps = raw[0];
            float frameMs = raw[2] > 0f ? raw[2] : (1000f / fps);
            pushFrameMs(frameMs);
            float maxMs = worstFrameMs();
            float low1 = maxMs > 0f ? Math.min(fps, 1000f / maxMs) : fps;
            assert low1 <= fps + 0.01f;

            out.hasData = true;
            out.paused = false;
            out.fps = fps;
            out.presentedFps = raw[1] > 0f ? raw[1] : fps;
            out.frameMs = frameMs;
            out.low1PctFps = low1;
            out.gpuMs = raw[5] >= 0f ? raw[5] : -1f;
            out.fgActive = Math.round(raw[3]) == FG_GENERATING && raw[4] > 1f;
            out.fgScale = out.fgActive ? raw[4] : 1f;
            return out;
        }

        private void pushFrameMs(float ms) {
            assert ms > 0f && frameMsRing.length == WINDOW;
            frameMsRing[head] = ms;
            head = (head + 1) % WINDOW;
            if (count < WINDOW) count++;
        }

        private float worstFrameMs() {
            assert count >= 0 && count <= WINDOW;
            float max = 0f;
            int n = Math.min(count, WINDOW);
            for (int i = 0; i < n; i++) {
                if (frameMsRing[i] > max) max = frameMsRing[i];
            }
            return max;
        }
    }
}
