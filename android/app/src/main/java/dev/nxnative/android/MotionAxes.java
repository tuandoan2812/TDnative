package dev.nxnative.android;

/** Android sensor coordinates to host controller coordinates, for acceleration and angular velocity alike. */
enum MotionAxes {
    STANDARD, NINTENDO_HALF_TURN, SWITCH_PRO_IMU;

    private static final String PRO_IMU = "Nintendo Switch Pro Controller IMU";

    // SensorInputMapper exposes the kernel input version. hid-nintendo marks the wired HID 1.11 revision with bit 15.
    private static final int PRO_USB_VERSION = 0x8111;

    static MotionAxes forSource(int vendor, int product, String accelerometer, int accVersion, String gyroscope, int gyroVersion,
                                java.util.function.BooleanSupplier usbAttached) {
        if (vendor != 0x057e) return STANDARD;
        if (product == 0x2009 && PRO_IMU.equals(accelerometer) && PRO_IMU.equals(gyroscope)
                && accVersion == PRO_USB_VERSION && gyroVersion == PRO_USB_VERSION && usbAttached.getAsBoolean()) return SWITCH_PRO_IMU;
        return NINTENDO_HALF_TURN;
    }

    void copy(float[] in, float[] out) {
        switch (this) {
            case SWITCH_PRO_IMU: // hid-nintendo reports forward, left, up; the host expects right, forward, up
                out[0] = -in[1];
                out[1] = in[0];
                break;
            case NINTENDO_HALF_TURN:
                out[0] = -in[0];
                out[1] = -in[1];
                break;
            default:
                out[0] = in[0];
                out[1] = in[1];
        }
        out[2] = in[2];
    }
}
