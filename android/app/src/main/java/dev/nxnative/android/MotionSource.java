package dev.nxnative.android;

import java.util.ArrayList;
import java.util.Comparator;
import java.util.List;

/**
 * Selects the InputDevice that supplies a controller's gyroscope and accelerometer.
 * Auto uses the controller's own sensors first, then a unique sensor device with matching vendor and product IDs.
 * An explicit selection uses the saved descriptor. Multiple matches are ambiguous.
 */
final class MotionSource {
    private MotionSource() {}

    static final String AUTO = "";
    static final String NONE = "none";
    static final int NO_DEVICE = -1;
    static final int MAX_DEVICES = 128;
    static final int MAX_PADS = 16;

    /** Summary of an attached Android InputDevice inspected from InputManager. */
    static final class Device {
        final int id;
        final String key;
        final String name;
        final int vendor;
        final int product;
        final boolean external;
        final boolean hasMotion;

        Device(int id, String key, String name, int vendor, int product, boolean external, boolean hasMotion) {
            this.id = id;
            this.key = key != null ? key : "";
            this.name = name != null ? name : "";
            this.vendor = vendor;
            this.product = product;
            this.external = external;
            this.hasMotion = hasMotion;
        }
    }

    /** Outcome of resolving the motion sensor device for a gamepad. */
    static final class Resolution {
        final int sensorId;
        final boolean ambiguous;
        final boolean explicit;

        Resolution(int sensorId, boolean ambiguous, boolean explicit) {
            assert sensorId == NO_DEVICE || !ambiguous;
            this.sensorId = sensorId;
            this.ambiguous = ambiguous;
            this.explicit = explicit;
        }
    }

    /** Resolves which sensor InputDevice (if any) feeds {@code pad}, given all attached {@code devices} and the saved preference {@code savedKey}. */
    static Resolution resolve(Device pad, List<Device> devices, String savedKey) {
        if (pad == null) return new Resolution(NO_DEVICE, false, false);
        String saved = savedKey == null ? AUTO : savedKey;
        if (NONE.equals(saved)) return new Resolution(NO_DEVICE, false, true);
        if (!saved.isEmpty()) return resolveExplicit(devices, saved);
        if (pad.hasMotion) return new Resolution(pad.id, false, false);
        return resolveSibling(pad, devices);
    }

    private static Resolution resolveExplicit(List<Device> devices, String savedKey) {
        if (devices == null || devices.isEmpty()) return new Resolution(NO_DEVICE, false, true);
        int matchId = NO_DEVICE;
        int matches = 0;
        int limit = Math.min(devices.size(), MAX_DEVICES);
        for (int i = 0; i < limit; i++) {
            Device d = devices.get(i);
            if (d != null && d.hasMotion && savedKey.equals(d.key)) {
                matchId = d.id;
                matches++;
            }
        }
        assert matches >= 0;
        if (matches == 1) return new Resolution(matchId, false, true);
        if (matches > 1) return new Resolution(NO_DEVICE, true, true);
        return new Resolution(NO_DEVICE, false, true);
    }

    private static Resolution resolveSibling(Device pad, List<Device> devices) {
        if (devices == null || pad.vendor == 0 || pad.product == 0) {
            return new Resolution(NO_DEVICE, false, false);
        }
        int matchId = NO_DEVICE;
        int matches = 0;
        int limit = Math.min(devices.size(), MAX_DEVICES);
        for (int i = 0; i < limit; i++) {
            Device d = devices.get(i);
            if (d != null && d.id != pad.id && d.hasMotion && d.vendor == pad.vendor && d.product == pad.product) {
                matchId = d.id;
                matches++;
            }
        }
        assert matches >= 0;
        if (matches == 1) return new Resolution(matchId, false, false);
        if (matches > 1) return new Resolution(NO_DEVICE, true, false);
        return new Resolution(NO_DEVICE, false, false);
    }

    /** Returns all attached devices exposing both accelerometer and gyroscope, external devices first. */
    static List<Device> candidates(List<Device> devices) {
        List<Device> out = new ArrayList<>();
        if (devices == null) return out;
        int limit = Math.min(devices.size(), MAX_DEVICES);
        for (int i = 0; i < limit; i++) {
            Device d = devices.get(i);
            if (d != null && d.hasMotion) out.add(d);
        }
        out.sort(Comparator.comparing((Device d) -> !d.external).thenComparing(d -> d.name).thenComparingInt(d -> d.id));
        return out;
    }

    enum PickerChange { KEEP, REFRESH, CLOSE }

    /** Compare the displayed choices in order. Android can replace a device snapshot while its row stays the same. */
    static PickerChange pickerChange(boolean ownerPresent, List<Device> shown, List<Device> current) {
        if (!ownerPresent) return PickerChange.CLOSE;
        if (shown.size() != current.size()) return PickerChange.REFRESH;
        for (int i = 0; i < current.size(); i++) {
            Device a = shown.get(i), b = current.get(i);
            if (a.id != b.id || !a.key.equals(b.key) || !a.name.equals(b.name)) return PickerChange.REFRESH;
        }
        return PickerChange.KEEP;
    }

    /** Finds a connected device by Android InputDevice id, or null. */
    static Device byId(List<Device> devices, int id) {
        if (devices == null || id < 0) return null;
        int limit = Math.min(devices.size(), MAX_DEVICES);
        for (int i = 0; i < limit; i++) {
            Device d = devices.get(i);
            if (d != null && d.id == id) return d;
        }
        return null;
    }
}
