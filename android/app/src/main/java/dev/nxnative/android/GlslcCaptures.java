package dev.nxnative.android;

import java.io.File;
import java.util.Arrays;
import java.util.Locale;

/** Local, build-scoped outputs from the game's runtime NVN shader compiler. */
final class GlslcCaptures {
    private GlslcCaptures() {}

    static File root(File files) { return new File(files, "glslc-captures"); }

    static boolean available(File dir) {
        String[] files = dir == null ? null : dir.list((parent, name) -> name.matches("[0-9a-f]{16}\\.glslc"));
        return files != null && files.length > 0;
    }

    static File folder(File files, String id, String build) {
        if (build == null || !build.matches("[0-9a-fA-F]{32,64}")
                || !Arrays.asList(BuildConfig.NX_GLSLC_PROFILES.split(",")).contains(id)) return null;
        return new File(root(files), id + "/" + build.substring(0, 32).toLowerCase(Locale.ROOT));
    }
}
