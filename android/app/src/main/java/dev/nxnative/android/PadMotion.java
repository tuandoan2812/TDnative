package dev.nxnative.android;

import android.hardware.Sensor;
import android.hardware.SensorEvent;
import android.hardware.SensorEventListener;
import android.hardware.SensorManager;
import android.os.Handler;
import android.os.HandlerThread;
import android.view.InputDevice;

import java.util.HashMap;
import java.util.HashSet;
import java.util.List;
import java.util.Map;
import java.util.Set;

/**
 * A gamepad's own motion sensors (a DualSense's or Switch Pro Controller's gyroscope and accelerometer) as the player's six-axis sensor:
 * InputDevice.getSensorManager() on Android 12+, forwarding paired samples to Native.padMotion under the button controller's device ID.
 * When a wired controller exposes buttons and IMU on sibling InputDevices (#676), {@link #attach(int, int)} reads sensors from {@code sensorId} while reporting
 * them for {@code padId}. Nothing of the phone's sensors is touched. Sensors run only while the screen is resumed and unpaused.
 */
final class PadMotion {
    private static final int PERIOD_US = 5000;
    // Nintendo's controllers (USB vendor 0x057e: Pro Controller, Joy-Con) through the kernel's hid-nintendo report the controller's own IMU frame (X toward
    // the triggers, Y to the left, Z up out of the buttons; the driver turns the right Joy-Con to match), which is the six-axis sensor's frame turned half a turn about Z:
    // yaw was right, pitch and roll came inverted (reported in Peanuts Native). X and Y of both sensors are negated, a rotation, so the accelerometer's gravity stays consistent with the gyro
    static final int NINTENDO_VENDOR = 0x057e;
    static boolean halfTurn(int vendorId) { return vendorId == NINTENDO_VENDOR; }
    private final Map<Integer, Pad> pads = new HashMap<>();   // main thread only
    private final Set<String> loggedMissing = new HashSet<>();
    private volatile HandlerThread thread;
    private volatile Handler handler;   // read by the sensor thread too
    private boolean on;

    /** One pad's bound sensor pair: button controller {@code id} fed by {@code sensorId}'s SensorManager. */
    private final class Pad implements SensorEventListener {
        final int id;
        final int sensorId;
        final String name;
        final SensorManager sm;
        final Sensor acc, gyro;
        final float s;   // -1 turns X and Y half a turn about Z (halfTurn), else 1
        private final float[] a = new float[3];
        private boolean haveA, dead;   // handler thread
        private volatile boolean registered;

        Pad(int id, int sensorId, String name, SensorManager sm, Sensor acc, Sensor gyro, boolean halfTurn) {
            this.id = id;
            this.sensorId = sensorId;
            this.name = name;
            this.sm = sm;
            this.acc = acc;
            this.gyro = gyro;
            this.s = halfTurn ? -1f : 1f;
        }

        @Override public void onSensorChanged(SensorEvent e) {
            if (dead || e == null || e.values == null || e.values.length < 3) return;
            assert a.length == 3;
            if (e.sensor.getType() == Sensor.TYPE_ACCELEROMETER) {
                a[0] = s * e.values[0];
                a[1] = s * e.values[1];
                a[2] = e.values[2];
                haveA = true;
            } else if (e.sensor.getType() == Sensor.TYPE_GYROSCOPE && haveA
                    && !Native.padMotion(id, a[0], a[1], a[2], s * e.values[0], s * e.values[1], e.values[2])) {
                dead = true;   // the host takes no controller motion: stop asking
                if (handler == null || !handler.post(() -> unregister(this))) unregister(this);
            }
        }

        @Override public void onAccuracyChanged(Sensor s, int accuracy) {}
    }

    /** True when {@code d} exposes both accelerometer and gyroscope via Android SensorManager. */
    static boolean hasSensors(InputDevice d) {
        if (d == null) return false;
        SensorManager sm = d.getSensorManager();
        return sm != null
                && sm.getDefaultSensor(Sensor.TYPE_ACCELEROMETER) != null
                && sm.getDefaultSensor(Sensor.TYPE_GYROSCOPE) != null;
    }

    /** Attaches controller {@code deviceId} using its own InputDevice sensors. */
    void attach(int deviceId) { attach(deviceId, deviceId); }

    /** Attaches controller {@code padId} using sensors from {@code sensorId} (or detaches when {@code sensorId < 0}). */
    void attach(int padId, int sensorId) {
        if (padId < 0) return;
        if (sensorId < 0) {
            detach(padId);
            return;
        }
        Pad prev = pads.get(padId);
        if (prev != null && prev.sensorId == sensorId) return;
        if (prev != null) {
            unregister(prev);
            pads.remove(padId);
        }
        if (pads.size() >= MotionSource.MAX_PADS) {
            Native.note("padmotion: pad cap reached (" + MotionSource.MAX_PADS + ")");
            return;
        }
        InputDevice sd = InputDevice.getDevice(sensorId);
        InputDevice pd = InputDevice.getDevice(padId);
        if (sd == null || pd == null) return;
        SensorManager sm = sd.getSensorManager();
        Sensor acc = sm == null ? null : sm.getDefaultSensor(Sensor.TYPE_ACCELEROMETER);
        Sensor gyro = sm == null ? null : sm.getDefaultSensor(Sensor.TYPE_GYROSCOPE);
        if (acc == null || gyro == null) {
            String key = padId + ":" + sensorId;
            if (loggedMissing.size() < MotionSource.MAX_DEVICES && loggedMissing.add(key)) {
                List<Sensor> all = sm == null ? null : sm.getSensorList(Sensor.TYPE_ALL);
                Native.note("padmotion: " + sd.getName() + " has no " + (gyro == null ? "gyroscope" : "accelerometer")
                        + " through Android (sensors: " + (all == null || all.isEmpty() ? "none" : all.size()) + ")");
            }
            return;
        }
        String label = padId == sensorId ? pd.getName() : pd.getName() + " <- " + sd.getName();
        boolean turn = halfTurn(sd.getVendorId());
        Pad p = new Pad(padId, sensorId, label, sm, acc, gyro, turn);
        pads.put(padId, p);
        Native.note("padmotion: " + p.name + ": gyroscope " + gyro.getName() + ", accelerometer " + acc.getName()
                + (turn ? "; Nintendo controller: X and Y turned half a turn about Z (hid-nintendo's frame)" : ""));
        if (on) register(p);
    }

    /** Currently bound sensor InputDevice ID for {@code padId}, or -1 when unbound. */
    int sensorId(int padId) {
        Pad p = pads.get(padId);
        return p != null ? p.sensorId : MotionSource.NO_DEVICE;
    }

    /** Detaches any motion binding for controller {@code padId}. */
    void detach(int padId) {
        Pad p = pads.remove(padId);
        if (p != null) unregister(p);
    }

    /** Screen resumed and game unpaused: register active pad listeners. */
    void resume() {
        if (on) return;
        on = true;
        int seen = 0;
        for (Pad p : pads.values()) {
            if (++seen > MotionSource.MAX_PADS) break;
            if (p != null) register(p);
        }
    }

    /** Screen paused or game paused: unregister listeners without dropping assignments. */
    void pause() {
        if (!on) return;
        on = false;
        int seen = 0;
        for (Pad p : pads.values()) {
            if (++seen > MotionSource.MAX_PADS) break;
            if (p != null) unregister(p);
        }
    }

    /** Activity teardown. */
    void release() {
        pause();
        pads.clear();
        loggedMissing.clear();
        if (thread != null) { thread.quitSafely(); thread = null; handler = null; }
    }

    private void register(Pad p) {
        if (p.registered) return;
        if (thread == null) { thread = new HandlerThread("pad motion"); thread.start(); handler = new Handler(thread.getLooper()); }
        boolean a = p.sm.registerListener(p, p.acc, PERIOD_US, 0, handler);
        boolean g = p.sm.registerListener(p, p.gyro, PERIOD_US, 0, handler);
        p.registered = a || g;
        if (!a || !g) Native.note("padmotion: " + p.name + ": the sensors did not register (accelerometer " + a + ", gyroscope " + g + ")");
    }

    private void unregister(Pad p) {
        p.sm.unregisterListener(p);
        p.registered = false;
    }
}
