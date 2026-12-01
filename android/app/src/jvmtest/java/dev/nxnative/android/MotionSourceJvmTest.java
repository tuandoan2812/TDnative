package dev.nxnative.android;

import java.util.ArrayList;
import java.util.Arrays;
import java.util.Collections;
import java.util.List;

/**
 * Pure-JVM tests for {@link MotionSource} (dm/tools/tests/test_android_motion_source.py).
 * Prints "ok" or throws AssertionError.
 */
public final class MotionSourceJvmTest {
    private static void check(boolean cond, String what) {
        if (!cond) throw new AssertionError(what);
    }

    private static void testPickerHotplug() {
        MotionSource.Device imu = new MotionSource.Device(12, "imu", "Motion sensor", 0, 0, true, true);
        MotionSource.Device keyboard = new MotionSource.Device(20, "kbd", "Keyboard", 0, 0, true, false);
        List<MotionSource.Device> empty = Collections.emptyList();
        List<MotionSource.Device> plugged = MotionSource.candidates(Arrays.asList(imu, keyboard));
        check(MotionSource.pickerChange(true, empty, plugged) == MotionSource.PickerChange.REFRESH, "sensor-only device arrives");
        check(MotionSource.pickerChange(true, plugged, empty) == MotionSource.PickerChange.REFRESH, "sensor leaves, picker owner stays");
        MotionSource.Device snapshot = new MotionSource.Device(imu.id, imu.key, imu.name, imu.vendor, imu.product, true, true);
        List<MotionSource.Device> afterKeyboard = MotionSource.candidates(Collections.singletonList(snapshot));
        check(MotionSource.pickerChange(true, plugged, afterKeyboard) == MotionSource.PickerChange.KEEP, "unrelated keyboard removed");
        check(MotionSource.pickerChange(false, plugged, afterKeyboard) == MotionSource.PickerChange.CLOSE, "owner loses buttons, IMU survives");
        check(MotionSource.pickerChange(false, plugged, empty) == MotionSource.PickerChange.CLOSE, "owner and IMU removed together");
        MotionSource.Device replugged = new MotionSource.Device(25, imu.key, imu.name, imu.vendor, imu.product, true, true);
        check(MotionSource.pickerChange(true, plugged, Collections.singletonList(replugged)) == MotionSource.PickerChange.REFRESH,
                "same name and descriptor with a new device ID needs a new meter");
    }

    private static void testDeviceCapBound() {
        List<MotionSource.Device> capped = new ArrayList<>();
        for (int i = 0; i < MotionSource.MAX_DEVICES; i++) {
            capped.add(new MotionSource.Device(100 + i, "pad-" + i, "Pad " + i, 0x057e, 0x2009, true, true));
        }
        capped.add(new MotionSource.Device(9999, "beyond-cap", "Beyond Cap", 0x057e, 0x2009, true, true));
        check(MotionSource.candidates(capped).size() == MotionSource.MAX_DEVICES, "candidates capped at MAX_DEVICES");
        MotionSource.Resolution rCap = MotionSource.resolve(capped.get(0), capped, "beyond-cap");
        check(rCap.sensorId == MotionSource.NO_DEVICE && !rCap.ambiguous, "explicit resolve stops at MAX_DEVICES");
        MotionSource.Device atEdge = new MotionSource.Device(500, "at-edge", "Edge Pad", 0x057e, 0x2009, true, true);
        capped.set(MotionSource.MAX_DEVICES - 1, atEdge);
        MotionSource.Resolution rEdge = MotionSource.resolve(capped.get(0), capped, "at-edge");
        check(rEdge.sensorId == 500 && !rEdge.ambiguous, "explicit resolve reaches MAX_DEVICES - 1");
    }

    public static void main(String[] args) {
        boolean ea = false;
        assert (ea = true);
        check(ea, "JVM assertions (-ea) must be enabled");
        testDeviceCapBound();
        testPickerHotplug();
        // 1. Standard controller with its own gyro/accel uses itself in Auto.
        MotionSource.Device btPro = new MotionSource.Device(10, "bt-pro-1", "Pro Controller", 0x057e, 0x2009, true, true);
        MotionSource.Resolution r1 = MotionSource.resolve(btPro, Collections.singletonList(btPro), MotionSource.AUTO);
        check(r1.sensorId == 10 && !r1.ambiguous && !r1.explicit, "same-device motion in Auto");

        // 2. Wired USB Switch Pro Controller split across two InputDevices (buttons on 11, IMU on 12 with same VID/PID).
        MotionSource.Device usbBtn = new MotionSource.Device(11, "usb-btn", "Nintendo Co., Ltd. Pro Controller", 0x057e, 0x2009, true, false);
        MotionSource.Device usbImu = new MotionSource.Device(12, "usb-imu", "Nintendo Co., Ltd. Pro Controller IMU", 0x057e, 0x2009, true, true);
        MotionSource.Device phoneGyro = new MotionSource.Device(1, "phone", "Built-in Gamepad", 0, 0, false, true);
        List<MotionSource.Device> wiredSet = Arrays.asList(phoneGyro, usbBtn, usbImu);
        MotionSource.Resolution r2 = MotionSource.resolve(usbBtn, wiredSet, MotionSource.AUTO);
        check(r2.sensorId == 12 && !r2.ambiguous && !r2.explicit, "wired USB sibling VID/PID IMU auto-paired");

        // 3. No matching sibling & no self motion -> unbound (handheld fallback applies).
        MotionSource.Device xbox = new MotionSource.Device(15, "xbox-1", "Xbox Wireless", 0x045e, 0x0b13, true, false);
        MotionSource.Resolution r3 = MotionSource.resolve(xbox, Arrays.asList(phoneGyro, xbox), MotionSource.AUTO);
        check(r3.sensorId == MotionSource.NO_DEVICE && !r3.ambiguous, "Xbox without gyro stays unbound in Auto");

        // 4. Explicit Off ("none") disables controller gyro even when controller has IMU.
        MotionSource.Resolution r4 = MotionSource.resolve(btPro, Collections.singletonList(btPro), MotionSource.NONE);
        check(r4.sensorId == MotionSource.NO_DEVICE && !r4.ambiguous && r4.explicit, "None disables controller gyro");

        // 5. Explicit selection routes chosen sensor device even if controller lacks/differs in IMU.
        MotionSource.Resolution r5 = MotionSource.resolve(xbox, Arrays.asList(xbox, usbImu), "usb-imu");
        check(r5.sensorId == 12 && !r5.ambiguous && r5.explicit, "explicit descriptor routes chosen IMU");

        // 6. Two identical controllers with same saved descriptor become ambiguous on reconnect.
        MotionSource.Device dupA = new MotionSource.Device(20, "same-desc", "Pro Controller", 0x057e, 0x2009, true, true);
        MotionSource.Device dupB = new MotionSource.Device(21, "same-desc", "Pro Controller", 0x057e, 0x2009, true, true);
        MotionSource.Resolution r6 = MotionSource.resolve(dupA, Arrays.asList(dupA, dupB), "same-desc");
        check(r6.sensorId == MotionSource.NO_DEVICE && r6.ambiguous && r6.explicit, "duplicate saved descriptor marks ambiguous");

        // 7. Ambiguous sibling VID/PID sensors in Auto do not bind blindly.
        MotionSource.Resolution r7 = MotionSource.resolve(usbBtn, Arrays.asList(usbBtn, dupA, dupB), MotionSource.AUTO);
        check(r7.sensorId == MotionSource.NO_DEVICE && r7.ambiguous && !r7.explicit, "two sibling IMUs with same VID/PID mark ambiguous in Auto");

        // 8. Disconnected explicit sensor resolves cleanly to NO_DEVICE without ambiguity.
        MotionSource.Resolution r8 = MotionSource.resolve(usbBtn, Collections.singletonList(usbBtn), "usb-imu");
        check(r8.sensorId == MotionSource.NO_DEVICE && !r8.ambiguous && r8.explicit, "disconnected explicit target");

        // 9. Candidate filtering sorts external devices before internal ones.
        List<MotionSource.Device> cands = MotionSource.candidates(Arrays.asList(phoneGyro, usbBtn, usbImu));
        check(cands.size() == 2 && cands.get(0).id == 12 && cands.get(1).id == 1, "candidates filter hasMotion & external first");

        String imu = "Nintendo Switch Pro Controller IMU";
        float[] sample = {2f, -3f, 5f}, mapped = new float[3];
        MotionAxes wired = MotionAxes.forSource(0x057e, 0x2009, imu, 0x8111, imu, 0x8111, () -> true);
        wired.copy(sample, mapped);
        check(Arrays.equals(mapped, new float[]{3f, 2f, 5f}), "wired Pro pitch, roll and yaw");
        check(MotionAxes.forSource(0x057e, 0x2009, imu, 0x8001, imu, 0x8001, () -> false) == wired, "Bluetooth Pro uses the wired Pro axes");
        check(MotionAxes.forSource(0x057e, 0x2009, imu, 0x8001, imu, 0x8001, () -> true) == wired, "Bluetooth Pro with a wired Pro also attached");
        MotionAxes halfTurn = MotionAxes.NINTENDO_HALF_TURN;
        halfTurn.copy(sample, mapped);
        check(Arrays.equals(mapped, new float[]{-2f, 3f, 5f}), "default Nintendo half-turn");
        check(MotionAxes.forSource(0x057e, 0x2009, imu, 0x8111, imu, 0x8111, () -> false) == halfTurn, "no USB Pro attached");
        check(MotionAxes.forSource(0x057e, 0x2009, imu, 0x8001, imu, 0x8111, () -> true) == halfTurn, "different sensor revisions");
        check(MotionAxes.forSource(0x057e, 0x2009, imu, 1, imu, 1, () -> true) == halfTurn, "unknown IMU revision");
        check(MotionAxes.forSource(0x057e, 0x2009, "Other", 0x8001, imu, 0x8001, () -> false) == halfTurn, "another accelerometer");
        check(MotionAxes.forSource(0x057e, 0x2006, imu, 0x8001, imu, 0x8001, () -> false) == halfTurn, "other Nintendo product");
        MotionAxes.forSource(0x054c, 0x2009, imu, 0x8111, imu, 0x8111, () -> true).copy(sample, mapped);
        check(Arrays.equals(mapped, sample), "other vendors keep the Android frame");

        System.out.println("ok");
    }
}
