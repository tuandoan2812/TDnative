package dev.nxnative.android;

import android.content.Context;

import java.util.Arrays;
import java.util.Collections;
import java.util.HashSet;
import java.util.List;
import java.util.Set;

/**
 * Checks AdvancedSettings.gameNote and AdvancedSettings.notes with changed Game settings on the JVM
 * (dm/tools/tests/test_android_game_settings_log.py, with stand-ins for Android's Context and SharedPreferences and for Prefs).
 * gameNote follows the [adv] rule of AdvancedSettings.line: known switch names only, values by logValue, a fixed source.
 */
public final class GameSettingsLogJvmTest {
    static final Set<String> KNOWN = new HashSet<>(Arrays.asList("DM_VK_DRIVER", "DM_USERS", "DM_USER", "DM_COOP", "DM_COOP_INTERNET", "DM_COOP_ROOM",
            "DM_ROMFS_OVERLAY", "DM_FOO", "DM_BAR", "DM_VK_FSR", "DM_FPS_LIMIT", "DM_LANG"));

    public static void main(String[] args) {
        String fp16 = AdvancedSettings.gameNote(null, KNOWN, "Game settings › Fast FP16 shader math",
                Arrays.asList("TU_DEBUG=fp16", "FD_MESA_DEBUG=fp16"));
        eq("[adv] TU_DEBUG=fp16 FD_MESA_DEBUG=fp16 (Game settings › Fast FP16 shader math)", fp16, "fp16 note");

        String drv = AdvancedSettings.gameNote(null, KNOWN, "Game settings › GPU driver",
                Collections.singletonList("DM_VK_DRIVER=/storage/emulated/0/Android/data/dev.nxnative.android/files/gpu_drivers/turnip"));
        eq("[adv] DM_VK_DRIVER=<path> (Game settings › GPU driver)", drv, "driver path redacted");

        if (AdvancedSettings.gameNote(null, KNOWN, "Game settings › Empty", Collections.emptyList()) != null)
            throw new AssertionError("empty lines must return null");
        if (AdvancedSettings.gameNote(null, KNOWN, "Game settings › Null", null) != null)
            throw new AssertionError("null lines must return null");

        Context c = new Context();
        List<String> withFp16 = AdvancedSettings.notes(c, "040041E0212AE000", null, KNOWN,
                Collections.emptyList(), Collections.singletonList(fp16));
        eq(Collections.singletonList(fp16), withFp16, "notes with fp16 only");

        List<String> none = AdvancedSettings.notes(c, "040041E0212AE000", null, KNOWN,
                Collections.emptyList(), Collections.emptyList());
        if (none.size() != 1 || !none.get(0).startsWith("[adv] none:") || !none.get(0).contains("Game setting"))
            throw new AssertionError("expected [adv] none mentioning Game setting, got " + none);

        // privacy: no user name, peer address, room code, path or free text reaches a shareable [adv] line, and no line can break into a second record
        String users = AdvancedSettings.gameNote(null, KNOWN, "Settings › Users", Arrays.asList("DM_USERS=1:Alice%20Smith,2:Bob", "DM_USER=2"));
        noLeak(users, "Alice", "Bob");
        eq("[adv] DM_USERS=<users> DM_USER=<set> (Settings › Users)", users, "users note");
        String coop = AdvancedSettings.gameNote(null, KNOWN, "Game settings › Link Play",
                Arrays.asList("DM_COOP=join:198.51.100.2:5555", "DM_COOP_INTERNET=1", "DM_COOP_ROOM=ABCD1234"));
        noLeak(coop, "198.51", "5555", "ABCD1234");
        eq("[adv] DM_COOP=join DM_COOP_INTERNET=<set> DM_COOP_ROOM=<set> (Game settings › Link Play)", coop, "link play note");
        noLeak(AdvancedSettings.gameNote(null, KNOWN, "Game settings › Mods", Collections.singletonList("DM_ROMFS_OVERLAY=/sdcard/mods/MyMod")), "MyMod", "/sdcard");
        String text = AdvancedSettings.gameNote(null, KNOWN, "Game settings › Mods", Arrays.asList("DM_FOO=John Doe's phone", "DM_BAR=a\r\n[adv] FAKE=1", "no equals \n[adv] FAKE2=1", "lower=1"));
        noLeak(text, "John", "FAKE", "no equals", "lower");
        if (text.contains("\n") || text.contains("\r")) throw new AssertionError("line break in note: " + text);
        eq("[adv] DM_VK_FSR=1 DM_FPS_LIMIT=30 (Game settings › Upscaler)",
                AdvancedSettings.gameNote(null, KNOWN, "Game settings › Upscaler", Arrays.asList("DM_VK_FSR=1", "DM_FPS_LIMIT=30")), "scalars kept");
        // the source is one of the launcher's fixed rows (AdvancedSettings.GAME_SOURCES): free text, a line break, a profile's label or an address in it never prints
        for (String src : new String[] {"Game settings › a\n[adv] FAKE=1", "Game settings › Canary Option", "Game settings › 198.51.100.9", "Settings › x"})
            eq("[adv] DM_VK_FSR=1 (<source>)", AdvancedSettings.gameNote(null, KNOWN, src, Collections.singletonList("DM_VK_FSR=1")), "source checked: " + src);
        eq("[adv] DM_VK_FSR=1 (Game settings › Game options)", AdvancedSettings.gameNote(null, KNOWN, "Game settings › Game options", Collections.singletonList("DM_VK_FSR=1")), "fixed row");

        // toggles are compared by value, apart from the launch lines: an untouched recommendation (the value is the default) and an explicit choice equal to the default
        // are no change; a recommended-on option turned off and a default-off one turned on are, with the value the game starts with
        eq(null, AdvancedSettings.toggleLine("DM_OPT", true, true), "untouched recommendation (on)");
        eq(null, AdvancedSettings.toggleLine("DM_OPT", false, false), "explicit choice equal to the default (off)");
        eq("DM_OPT=0", AdvancedSettings.toggleLine("DM_OPT", false, true), "recommended on, turned off");
        eq("DM_VK_VEGETATION=1", AdvancedSettings.toggleLine("DM_VK_VEGETATION", true, false), "recommended off, turned on");

        // canary: an unknown key and a host:port value in a Game setting never print, whatever the key
        String canary = AdvancedSettings.gameNote(null, KNOWN, "Game settings › Link Play",
                Arrays.asList("DM_CANARYKEY=1", "DM_FOO=198.51.100.77:4567", "DM_COOP=canaryhost.example:4567", "DM_LANG=[2001:db8::1]:4567"));
        noLeak(canary, "CANARY", "canary", "198.51.100.77", "4567", "example", "2001:db8");
        eq("[adv] <unknown-setting>=<text> DM_FOO=<set> DM_COOP=<set> DM_LANG=<set> (Game settings › Link Play)", canary, "canary note");
        for (String l : AdvancedSettings.notes(c, "040041E0212AE000", null, KNOWN, Collections.emptyList(), Collections.singletonList(canary)))
            noLeak(l, "CANARY", "198.51.100.77", "4567");

        System.out.println("ok");
    }

    private static void noLeak(String note, String... bad) {
        for (String b : bad) if (note.contains(b)) throw new AssertionError("leaked " + b + " in " + note);
    }

    private static void eq(Object want, Object got, String label) {
        if (!java.util.Objects.equals(want, got)) throw new AssertionError(label + ": want " + want + ", got " + got);
    }
}
