package dev.nxnative.android;

import android.content.Context;
import android.content.res.AssetManager;

import java.io.File;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.util.List;

/** Unpacks opt-in FSR 4.1.1 + QNN HTP v81 NPU assets into filesDir when BuildConfig.NX_FSR4_NPU is enabled. */
final class Fsr4Assets {
    private Fsr4Assets() {}

    private static final String[] FILES = {
        "1080/performance/pass-00.spv",
        "1080/performance/pass-01-npu.spv",
        "1080/performance/pass-28.spv",
        "1080/performance/initializers.bin",
        "1080/ultraperf/pass-00.spv",
        "1080/ultraperf/pass-01-npu.spv",
        "1080/ultraperf/pass-28.spv",
        "1080/ultraperf/initializers.bin",
        "v81/nf4_k1h.bin",
        "v81/nf4up_k1h.bin",
        "adsp/libQnnHtpV81.so",
        "adsp/libQnnHtpV81Skel.so",
        "adsp/libQairtHtpV81Skel.so",
        "adsp/libqnnhtpv81.cat",
        "adsp/libqairthtpv81.cat",
    };

    static void prepare(Context ctx, List<String> env, List<String> notes) {
        if (!BuildConfig.NX_FSR4_NPU) return;
        File root = new File(ctx.getFilesDir(), "fsr4");
        File stamp = new File(root, ".stamp");
        String tag = Prefs.buildTag(ctx);
        boolean ready = false;
        try {
            if (stamp.isFile() && new String(Files.readAllBytes(stamp.toPath()), StandardCharsets.UTF_8).equals(tag)) {
                ready = true;
                for (String rel : FILES) {
                    if (!new File(root, rel).isFile()) { ready = false; break; }
                }
            }
        } catch (IOException ignored) {}

        if (!ready) {
            AssetManager am = ctx.getAssets();
            byte[] buf = new byte[65536];
            for (String rel : FILES) {
                File dst = new File(root, rel);
                File parent = dst.getParentFile();
                if (parent != null && !parent.exists() && !parent.mkdirs()) {
                    notes.add("[nxlaunch] FSR4 NPU: mkdir failed for " + parent.getAbsolutePath());
                    return;
                }
                File tmp = new File(parent, dst.getName() + ".tmp");
                try (InputStream in = am.open("fsr4/" + rel); FileOutputStream out = new FileOutputStream(tmp)) {
                    int n;
                    while ((n = in.read(buf)) != -1) out.write(buf, 0, n);
                } catch (IOException e) {
                    tmp.delete();
                    notes.add("[nxlaunch] FSR4 NPU asset unpack failed (" + rel + "): " + e.getMessage());
                    return;
                }
                if (!tmp.renameTo(dst)) {
                    tmp.delete();
                    notes.add("[nxlaunch] FSR4 NPU rename failed for " + rel);
                    return;
                }
            }
            try {
                Files.write(stamp.toPath(), tag.getBytes(StandardCharsets.UTF_8));
            } catch (IOException ignored) {}
        }

        String fsr4Dir = root.getAbsolutePath();
        String nat = ctx.getApplicationInfo().nativeLibraryDir;
        String adsp = fsr4Dir + "/adsp;/vendor/dsp/cdsp;/vendor/lib/rfsa/adsp;/system/lib/rfsa/adsp"
                + (nat != null && !nat.isEmpty() ? ";" + nat : "");
        env.add("DM_FSR4_DIR=" + fsr4Dir);
        env.add("ADSP_LIBRARY_PATH=" + adsp);
    }
}
