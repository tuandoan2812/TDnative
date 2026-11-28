package dev.nxnative.android;

import android.app.Activity;
import android.app.Presentation;
import android.content.Context;
import android.graphics.Color;
import android.graphics.Typeface;
import android.graphics.drawable.GradientDrawable;
import android.hardware.display.DeviceProductInfo;
import android.hardware.display.DisplayManager;
import android.os.Bundle;
import android.os.Handler;
import android.text.TextUtils;
import android.view.Display;
import android.view.Gravity;
import android.view.View;
import android.view.Window;
import android.view.WindowManager;
import android.widget.Button;
import android.widget.FrameLayout;
import android.widget.LinearLayout;
import android.widget.TextView;

import java.util.ArrayList;
import java.util.List;
import java.util.Locale;
import java.util.function.BooleanSupplier;

/**
 * Opt-in Stage 1 secondary-display Presentation controller. Instantiated only when Prefs.secondScreen(host) is enabled; reads only existing app telemetry
 * (Native.fps and pause state) at 2 Hz and keeps input focus on Display 0 via FLAG_NOT_FOCUSABLE.
 */
final class SecondScreen implements DisplayManager.DisplayListener {
    private static final int TICK_MS = 500;
    private static final int TICKS_PER_ORBIT = 60;   // 30 s per burn-in shift step at 2 Hz
    private static final int MAX_SCREENS = SecondScreenModel.MAX_DISPLAYS;

    private final Activity host;
    private final Handler ui;
    private final String gameTitle;
    private final BooleanSupplier pausedNow;
    private final Runnable togglePause;
    private final Runnable togglePanel;

    private final SecondScreenModel.Stats stats = new SecondScreenModel.Stats();
    private final SecondScreenModel.Snapshot snap = new SecondScreenModel.Snapshot();
    private final List<SecondScreenModel.Screen> screenScratch = new ArrayList<>(MAX_SCREENS);
    private final float[] fpsBuf = new float[6];
    private final Runnable tickTask = this::tick;

    private DisplayManager dm;
    private Display activeDisplay;
    private PanelDialog dialog;
    private boolean started;
    private int tickCount;

    SecondScreen(Activity host, Handler ui, String gameTitle, BooleanSupplier pausedNow, Runnable togglePause, Runnable togglePanel) {
        if (host == null || ui == null) throw new IllegalArgumentException("host and handler are required");
        this.host = host;
        this.ui = ui;
        this.gameTitle = gameTitle != null ? gameTitle : "";
        this.pausedNow = pausedNow != null ? pausedNow : () -> false;
        this.togglePause = togglePause != null ? togglePause : () -> {};
        this.togglePanel = togglePanel != null ? togglePanel : () -> {};
    }

    void start() {
        if (started) return;
        started = true;
        if (dm == null) dm = (DisplayManager) host.getSystemService(Context.DISPLAY_SERVICE);
        if (dm == null) return;
        dm.registerDisplayListener(this, ui);
        syncDisplay();
    }

    void stop() {
        if (!started) return;
        started = false;
        ui.removeCallbacks(tickTask);
        if (dm != null) dm.unregisterDisplayListener(this);
        dismissDialog();
        activeDisplay = null;
    }

    void destroy() {
        stop();
        dm = null;
    }

    @Override public void onDisplayAdded(int displayId) { if (started) syncDisplay(); }
    @Override public void onDisplayRemoved(int displayId) { if (started) syncDisplay(); }
    @Override public void onDisplayChanged(int displayId) { if (started) syncDisplay(); }

    private void syncDisplay() {
        if (!started || dm == null) return;
        Display chosen = findTargetDisplay();
        if (chosen == null) {
            ui.removeCallbacks(tickTask);
            dismissDialog();
            activeDisplay = null;
            return;
        }
        if (dialog != null && dialog.isShowing() && activeDisplay != null && activeDisplay.getDisplayId() == chosen.getDisplayId()) {
            return;
        }
        showOn(chosen);
    }

    private Display findTargetDisplay() {
        Display[] raw = dm.getDisplays();
        if (raw == null || raw.length == 0) return null;
        String mainPnp = pnpOf(host.getDisplay());
        int limit = Math.min(raw.length, MAX_SCREENS);
        screenScratch.clear();
        for (int i = 0; i < limit; i++) screenScratch.add(toScreen(raw[i]));
        SecondScreenModel.Screen picked = SecondScreenModel.select(screenScratch, mainPnp);
        if (picked == null) return null;
        for (int i = 0; i < limit; i++) {
            Display d = raw[i];
            if (d != null && d.getDisplayId() == picked.id) return d;
        }
        return null;
    }

    private static SecondScreenModel.Screen toScreen(Display d) {
        if (d == null) return null;
        boolean usable = d.isValid() && d.getState() != Display.STATE_OFF;
        int flags = d.getFlags();
        boolean pres = (flags & Display.FLAG_PRESENTATION) != 0;
        boolean priv = (flags & Display.FLAG_PRIVATE) != 0;
        DeviceProductInfo info = d.getDeviceProductInfo();
        int sink = info != null ? info.getConnectionToSinkType() : SecondScreenModel.SINK_UNKNOWN;
        String pnp = info != null && info.getManufacturerPnpId() != null ? info.getManufacturerPnpId() : "";
        return new SecondScreenModel.Screen(d.getDisplayId(), usable, pres, priv, sink, pnp);
    }

    private static String pnpOf(Display d) {
        if (d == null) return "";
        DeviceProductInfo info = d.getDeviceProductInfo();
        return info != null && info.getManufacturerPnpId() != null ? info.getManufacturerPnpId() : "";
    }

    private void showOn(Display target) {
        assert target != null;
        if (target == null) return;
        ui.removeCallbacks(tickTask);
        dismissDialog();
        stats.reset();
        tickCount = 0;
        PanelDialog next = new PanelDialog(host, target);
        try {
            next.show();
        } catch (WindowManager.InvalidDisplayException e) {
            Native.note("secondscreen: invalid display: " + e.getMessage());
            activeDisplay = null;
            return;
        } catch (RuntimeException e) {
            Native.note("secondscreen: show failed: " + e.getMessage());
            activeDisplay = null;
            return;
        }
        dialog = next;
        activeDisplay = target;
        refreshNow();
        scheduleTick();
    }

    private void scheduleTick() {
        if (!ui.postDelayed(tickTask, TICK_MS)) {
            Native.note("secondscreen: failed to schedule refresh tick");
            stop();
        }
    }

    private void dismissDialog() {
        if (dialog == null) return;
        try {
            if (dialog.isShowing()) dialog.dismiss();
        } catch (RuntimeException ignored) {
            // Display may already have been detached by system_server.
        }
        dialog = null;
    }

    private void tick() {
        if (!started || dialog == null || !dialog.isShowing()) return;
        refreshNow();
        scheduleTick();
    }

    private void refreshNow() {
        if (dialog == null) return;
        assert fpsBuf.length == 6;
        boolean paused = pausedNow.getAsBoolean();
        boolean ok = !paused && Native.fps(fpsBuf);
        stats.record(ok, fpsBuf, paused, snap);
        int step = SecondScreenModel.orbitStep(tickCount++, TICKS_PER_ORBIT);
        dialog.render(snap, SecondScreenModel.orbitX(step), SecondScreenModel.orbitY(step));
    }

    private final class PanelDialog extends Presentation {
        private LinearLayout content;
        private TextView titleView, statusView, fpsView, fgView, frameView, lowView, gpuView;
        private Button pauseBtn;
        private float dp;
        private boolean renderedOnce, lastPaused, lastHasData, lastFgActive;
        private int lastOx = Integer.MIN_VALUE, lastOy = Integer.MIN_VALUE;
        private int lastFps10 = Integer.MIN_VALUE, lastPres10 = Integer.MIN_VALUE, lastFgScale = Integer.MIN_VALUE;
        private int lastFrame10 = Integer.MIN_VALUE, lastLow10 = Integer.MIN_VALUE, lastGpu10 = Integer.MIN_VALUE;

        PanelDialog(Context ctx, Display display) {
            super(ctx, display);
        }

        @Override protected void onCreate(Bundle savedInstanceState) {
            super.onCreate(savedInstanceState);
            Window w = getWindow();
            if (w != null) {
                w.addFlags(WindowManager.LayoutParams.FLAG_NOT_FOCUSABLE | WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
                w.setBackgroundDrawableResource(android.R.color.black);
            }
            setCancelable(false);
            setCanceledOnTouchOutside(false);
            dp = getContext().getResources().getDisplayMetrics().density;
            setContentView(buildContentView());
        }

        private View buildContentView() {
            FrameLayout root = new FrameLayout(getContext());
            root.setBackgroundColor(Color.BLACK);

            content = new LinearLayout(getContext());
            content.setOrientation(LinearLayout.VERTICAL);
            content.setGravity(Gravity.CENTER_VERTICAL);
            int pad = Math.round(20 * dp);
            content.setPadding(pad, pad, pad, pad);

            addHeaderRow(content);
            addMetricsRows(content);
            addControlsRow(content);

            FrameLayout.LayoutParams lp = new FrameLayout.LayoutParams(
                    FrameLayout.LayoutParams.MATCH_PARENT, FrameLayout.LayoutParams.MATCH_PARENT);
            root.addView(content, lp);
            return root;
        }

        private void addHeaderRow(LinearLayout parent) {
            LinearLayout row = new LinearLayout(getContext());
            row.setOrientation(LinearLayout.HORIZONTAL);
            row.setGravity(Gravity.CENTER_VERTICAL);

            titleView = label(gameTitle, 16, 0xFFEDE8DF, Typeface.DEFAULT_BOLD);
            titleView.setMaxLines(1);
            titleView.setEllipsize(TextUtils.TruncateAt.END);
            LinearLayout.LayoutParams tlp = new LinearLayout.LayoutParams(0, LinearLayout.LayoutParams.WRAP_CONTENT, 1f);
            row.addView(titleView, tlp);

            statusView = label("", 12, 0xFFF2C94C, Typeface.DEFAULT_BOLD);
            row.addView(statusView);
            parent.addView(row);
        }

        private void addMetricsRows(LinearLayout parent) {
            fpsView = label("--", 42, Color.WHITE, Typeface.MONOSPACE);
            fpsView.setPadding(0, Math.round(12 * dp), 0, Math.round(2 * dp));
            parent.addView(fpsView);

            fgView = label("", 13, 0xFF9BD88E, Typeface.MONOSPACE);
            fgView.setVisibility(View.GONE);
            parent.addView(fgView);

            frameView = metricRow(parent);
            lowView = metricRow(parent);
            gpuView = metricRow(parent);
        }

        private TextView metricRow(LinearLayout parent) {
            TextView tv = label("--", 14, 0xFFB8C0CC, Typeface.MONOSPACE);
            tv.setPadding(0, Math.round(4 * dp), 0, 0);
            parent.addView(tv);
            return tv;
        }

        private void addControlsRow(LinearLayout parent) {
            LinearLayout bar = new LinearLayout(getContext());
            bar.setOrientation(LinearLayout.HORIZONTAL);
            LinearLayout.LayoutParams blp = new LinearLayout.LayoutParams(
                    LinearLayout.LayoutParams.MATCH_PARENT, LinearLayout.LayoutParams.WRAP_CONTENT);
            blp.topMargin = Math.round(18 * dp);

            pauseBtn = nonFocusButton(Tx.s(R.string.second_screen_pause), v -> {
                togglePause.run();
                refreshNow();
            });
            LinearLayout.LayoutParams p1 = new LinearLayout.LayoutParams(0, LinearLayout.LayoutParams.WRAP_CONTENT, 1f);
            p1.setMarginEnd(Math.round(10 * dp));
            bar.addView(pauseBtn, p1);

            Button menuBtn = nonFocusButton(Tx.s(R.string.second_screen_menu), v -> togglePanel.run());
            LinearLayout.LayoutParams p2 = new LinearLayout.LayoutParams(0, LinearLayout.LayoutParams.WRAP_CONTENT, 1f);
            bar.addView(menuBtn, p2);

            parent.addView(bar, blp);
        }

        private TextView label(String text, float sp, int color, Typeface tf) {
            TextView tv = new TextView(getContext());
            tv.setText(text);
            tv.setTextSize(sp);
            tv.setTextColor(color);
            tv.setTypeface(tf);
            return tv;
        }

        private Button nonFocusButton(String text, View.OnClickListener listener) {
            Button b = new Button(getContext());
            b.setText(text);
            b.setTextColor(Color.WHITE);
            b.setTextSize(14);
            b.setAllCaps(false);
            b.setFocusable(false);
            b.setFocusableInTouchMode(false);
            GradientDrawable bg = new GradientDrawable();
            bg.setColor(0xFF1D222B);
            bg.setCornerRadius(12 * dp);
            bg.setStroke(Math.max(1, Math.round(dp)), 0xFF394252);
            b.setBackground(bg);
            int vp = Math.round(10 * dp);
            b.setPadding(vp, vp, vp, vp);
            b.setOnClickListener(listener);
            return b;
        }

        void render(SecondScreenModel.Snapshot s, int ox, int oy) {
            if (content == null) return;
            if (ox != lastOx || oy != lastOy) {
                content.setTranslationX(ox * dp);
                content.setTranslationY(oy * dp);
                lastOx = ox;
                lastOy = oy;
            }
            if (!renderedOnce || s.paused != lastPaused) {
                pauseBtn.setText(s.paused ? Tx.s(R.string.second_screen_resume) : Tx.s(R.string.second_screen_pause));
            }
            if (!renderedOnce || s.paused != lastPaused || s.hasData != lastHasData) {
                String st = s.paused ? Tx.s(R.string.second_screen_paused) : (s.hasData ? "" : Tx.s(R.string.second_screen_waiting));
                statusView.setText(st);
                statusView.setVisibility(st.isEmpty() ? View.GONE : View.VISIBLE);
            }
            if (!s.hasData) renderNoData();
            else renderMetrics(s);
            renderedOnce = true;
            lastHasData = s.hasData;
            lastPaused = s.paused;
        }

        private void renderNoData() {
            if (renderedOnce && !lastHasData) return;
            fpsView.setText("--");
            fgView.setVisibility(View.GONE);
            frameView.setText(Tx.s(R.string.second_screen_frame_time) + ": --");
            lowView.setText(Tx.s(R.string.second_screen_low_fps) + ": --");
            gpuView.setVisibility(View.GONE);
            lastFgActive = false;
            lastFps10 = Integer.MIN_VALUE;
            lastPres10 = Integer.MIN_VALUE;
            lastFgScale = Integer.MIN_VALUE;
            lastFrame10 = Integer.MIN_VALUE;
            lastLow10 = Integer.MIN_VALUE;
            lastGpu10 = Integer.MIN_VALUE;
        }

        private void renderMetrics(SecondScreenModel.Snapshot s) {
            boolean reset = !renderedOnce || !lastHasData;
            int fps10 = Math.round(s.fps * 10f);
            if (reset || fps10 != lastFps10) {
                fpsView.setText(String.format(Locale.ROOT, "%.1f FPS", s.fps));
                lastFps10 = fps10;
            }
            renderFrameGen(s, reset);
            int frame10 = Math.round(s.frameMs * 10f);
            if (reset || frame10 != lastFrame10) {
                frameView.setText(String.format(Locale.ROOT, "%s: %.1f ms", Tx.s(R.string.second_screen_frame_time), s.frameMs));
                lastFrame10 = frame10;
            }
            int low10 = Math.round(s.low1PctFps * 10f);
            if (reset || low10 != lastLow10) {
                lowView.setText(String.format(Locale.ROOT, "%s: %.1f FPS", Tx.s(R.string.second_screen_low_fps), s.low1PctFps));
                lastLow10 = low10;
            }
            renderGpuMetric(s, reset);
        }

        private void renderFrameGen(SecondScreenModel.Snapshot s, boolean reset) {
            if (!s.fgActive) {
                if (reset || lastFgActive) fgView.setVisibility(View.GONE);
                lastFgActive = false;
                return;
            }
            if (reset || !lastFgActive) fgView.setVisibility(View.VISIBLE);
            int pres10 = Math.round(s.presentedFps * 10f);
            int scale = Math.round(s.fgScale);
            if (reset || !lastFgActive || pres10 != lastPres10 || scale != lastFgScale) {
                fgView.setText(String.format(Locale.ROOT, "%s: %.1f FPS (x%.0f)",
                        Tx.s(R.string.second_screen_framegen), s.presentedFps, s.fgScale));
                lastPres10 = pres10;
                lastFgScale = scale;
            }
            lastFgActive = true;
        }

        private void renderGpuMetric(SecondScreenModel.Snapshot s, boolean reset) {
            if (s.gpuMs < 0f) {
                if (reset || lastGpu10 >= 0) gpuView.setVisibility(View.GONE);
                lastGpu10 = -1;
                return;
            }
            if (reset || lastGpu10 < 0) gpuView.setVisibility(View.VISIBLE);
            int gpu10 = Math.round(s.gpuMs * 10f);
            if (reset || gpu10 != lastGpu10) {
                gpuView.setText(String.format(Locale.ROOT, "%s: %.1f ms", Tx.s(R.string.second_screen_gpu), s.gpuMs));
                lastGpu10 = gpu10;
            }
        }
    }
}
