package dev.nxnative.android;

import java.util.ArrayList;
import java.util.Arrays;
import java.util.Collections;
import java.util.Comparator;
import java.util.LinkedHashMap;
import java.util.LinkedHashSet;
import java.util.List;
import java.util.Locale;
import java.util.Map;
import java.util.Set;

/**
 * A game's settings as players share them on EmuReady (android/README.md "Community reports"; the site: EmuReady): the snapshot a report carries, what of another
 * player's snapshot this game on this phone can take, what applying it changes, and how reports are ranked for this phone.
 * <p>
 * The snapshot ("bn-settings", version 1) is JSON: the app's version and shader chain, the title ID and build, the GPU driver (System, or a custom driver's name and
 * version, with what it reports: driver.id, gpu.device, gpu.vendor) and the settings, in the words of the profile's recommend rows (Recommend: res_preset, upscaler,
 * hold60, fps_cap, drs, vegetation, skip_layers, option.&lt;ENV&gt;) plus RAM saver (ram_saver off / on / strong). Nothing else is shared: never the Extra environment's
 * lines (they can set anything, a driver's path too), never a path or a name of the phone's owner. A report keeps it in the entry's field bn_settings when the site has
 * one, else as the last line of its notes, after TAG.
 * <p>
 * Plain Java, no Android: checked on the JVM (dm/tools/tests/test_android_emuready.py).
 */
final class Community {
    private Community() {}

    static final int VERSION = 1;
    static final String TAG = "[bn-settings v1]", FIELD = "bn_settings";
    static final int NOTES_MAX = 5000;   // the site's limit for a report's notes

    static final String RAM_SAVER = "ram_saver";
    static final String[] RAM_SAVER_VALUES = {"off", "on", "strong"};
    static final String[] ON_OFF = {"on", "off"};

    /** The settings a snapshot may hold, in the order the page lists them; "option.&lt;ENV&gt;" after them */
    static final List<String> SETTINGS;
    static {
        List<String> l = new ArrayList<>(Recommend.SETTINGS);
        l.remove(Recommend.DRIVER);   // the driver is its own part of the snapshot
        l.add(RAM_SAVER);
        SETTINGS = Collections.unmodifiableList(l);
    }

    /** The GPU driver a report ran on */
    static final class Driver {
        final String kind, name, version, driverId, gpuDevice, vendor;   // kind "system" or "custom"
        Driver(String kind, String name, String version, String driverId, String gpuDevice, String vendor) {
            this.kind = "custom".equals(kind) ? "custom" : "system"; this.name = name; this.version = version; this.driverId = driverId; this.gpuDevice = gpuDevice; this.vendor = vendor;
        }
        boolean system() { return kind.equals("system"); }
        /** "System driver", or the custom driver's name and version */
        String label() {
            if (system()) return "System driver";
            String n = name == null || name.isEmpty() ? "Custom driver" : name;
            return version == null || version.isEmpty() || n.contains(version) ? n : n + " (" + version + ")";
        }
    }

    static final class Snapshot {
        final String app, chain, title, build;
        final Driver driver;
        final Map<String, String> settings;
        Snapshot(String app, String chain, String title, String build, Driver driver, Map<String, String> settings) {
            this.app = app; this.chain = chain; this.title = title; this.build = build; this.driver = driver;
            this.settings = Collections.unmodifiableMap(new LinkedHashMap<>(settings));
        }
    }

    // ---- The snapshot as text ----

    static String encode(Snapshot s) {
        Map<String, Object> m = new LinkedHashMap<>();
        m.put("v", VERSION);
        m.put("app", s.app);
        m.put("chain", s.chain);
        m.put("title", s.title);
        if (s.build != null && !s.build.isEmpty()) m.put("build", s.build);
        if (s.driver != null) {
            Map<String, Object> d = new LinkedHashMap<>();
            d.put("kind", s.driver.kind);
            if (!s.driver.system()) { d.put("name", s.driver.name); d.put("version", s.driver.version); }
            if (s.driver.driverId != null) d.put("driver_id", s.driver.driverId);
            if (s.driver.gpuDevice != null) d.put("gpu_device", s.driver.gpuDevice);
            if (s.driver.vendor != null) d.put("vendor", s.driver.vendor);
            m.put("driver", d);
        }
        m.put("settings", s.settings);
        return Json.write(m);
    }

    private static String clip(String s, int n) { return s == null ? null : s.length() > n ? s.substring(0, n) : s; }

    /** A snapshot from its JSON; null when it is not one of this version (any other text, another v, no title) */
    static Snapshot decode(String json) {
        if (json == null) return null;
        Map<String, Object> m;
        try { m = Json.obj(Json.parse(json.trim())); } catch (IllegalArgumentException e) { return null; }
        if (m == null || Json.num(m, "v") != VERSION || Json.str(m, "title") == null) return null;
        Map<String, Object> d = Json.obj(m, "driver"), st = Json.obj(m, "settings");
        Driver drv = d == null ? null : new Driver(Json.str(d, "kind"), clip(Json.str(d, "name"), 80), clip(Json.str(d, "version"), 40), clip(Json.str(d, "driver_id"), 20),
                clip(Json.str(d, "gpu_device"), 20), clip(Json.str(d, "vendor"), 20));
        Map<String, String> set = new LinkedHashMap<>();
        if (st != null) for (Map.Entry<String, Object> e : st.entrySet()) if (e.getValue() instanceof String && e.getKey().length() <= 64) set.put(e.getKey(), clip((String) e.getValue(), 64));
        return new Snapshot(clip(Json.str(m, "app"), 40), clip(Json.str(m, "chain"), 40), Json.str(m, "title").toUpperCase(Locale.ROOT), clip(Json.str(m, "build"), 80), drv, set);
    }

    /** The player's notes with the snapshot as their last line, cut to the site's limit (the notes give way, never the snapshot) */
    static String notesWith(String notes, Snapshot s) {
        String tail = TAG + " " + encode(s), n = notes == null ? "" : notes.trim();
        int room = NOTES_MAX - tail.length() - 2;
        if (room < 0) return tail.length() <= NOTES_MAX ? tail : n.substring(0, Math.min(n.length(), NOTES_MAX));
        if (n.length() > room) n = n.substring(0, Math.max(0, room - 1)).trim() + "…";
        return n.isEmpty() ? tail : n + "\n\n" + tail;
    }

    /** A report's notes without the snapshot line */
    static String plainNotes(String notes) {
        if (notes == null) return "";
        int at = notes.lastIndexOf(TAG);
        return (at < 0 ? notes : notes.substring(0, at)).trim();
    }

    /** The snapshot in a report's notes, null when none */
    static Snapshot fromNotes(String notes) {
        if (notes == null) return null;
        int at = notes.lastIndexOf(TAG);
        if (at < 0) return null;
        String rest = notes.substring(at + TAG.length()).trim();
        int nl = rest.indexOf('\n');
        return decode(nl < 0 ? rest : rest.substring(0, nl));
    }

    /** A report's snapshot: the entry's field when it has one, else the notes' line */
    static Snapshot of(EmuReady.Listing l) {
        EmuReady.FieldValue f = l.field(FIELD);
        Snapshot s = f == null || !(f.value instanceof String) ? null : decode((String) f.value);
        return s != null ? s : fromNotes(l.notes);
    }

    // ---- What this game on this phone can take ----

    /** What the game offers (its profile, through CommunityUi): the Resolution presets' IDs, whether it is a DLSS game, limited, has Hold 60 and so on, its options */
    static final class Offer {
        final Set<String> presets, options;
        final boolean dlss, limited, hold60, drs, vegetation, skipLayers;
        Offer(Set<String> presets, boolean dlss, boolean limited, boolean hold60, boolean drs, boolean vegetation, boolean skipLayers, Set<String> options) {
            this.presets = presets; this.dlss = dlss; this.limited = limited; this.hold60 = hold60; this.drs = drs; this.vegetation = vegetation; this.skipLayers = skipLayers;
            this.options = options;
        }
    }

    /** The values a setting may take on this game, null when the game does not offer it */
    static List<String> values(String setting, Offer o) {
        switch (setting) {
            case Recommend.RES_PRESET: return o.presets.isEmpty() ? null : new ArrayList<>(o.presets);
            case Recommend.UPSCALER: return Arrays.asList(o.dlss ? Recommend.DLSS_MODES : Recommend.UPSCALERS);
            case Recommend.HOLD60: return o.hold60 ? Arrays.asList(ON_OFF) : null;
            case Recommend.FPS_CAP: return Arrays.asList(o.limited ? Recommend.PACE : Recommend.CAPS);
            case Recommend.DRS: return o.drs ? Arrays.asList(Recommend.DRS_VALUES) : null;
            case Recommend.VEGETATION: return o.vegetation ? Arrays.asList(ON_OFF) : null;
            case Recommend.SKIP_LAYERS: return o.skipLayers ? Arrays.asList(ON_OFF) : null;
            case RAM_SAVER: return Arrays.asList(RAM_SAVER_VALUES);
            default:
                return setting.startsWith(Recommend.OPTION) && o.options.contains(setting.substring(Recommend.OPTION.length())) ? Arrays.asList(ON_OFF) : null;
        }
    }

    /** The settings of a snapshot this game can take, in the page's order; the rest (a setting it does not offer, a value it has not) named in dropped */
    static Map<String, String> usable(Map<String, String> theirs, Offer o, List<String> dropped) {
        Map<String, String> out = new LinkedHashMap<>();
        List<String> order = new ArrayList<>(SETTINGS);
        for (String k : theirs.keySet()) if (!order.contains(k)) order.add(k);
        for (String k : order) {
            String v = theirs.get(k);
            if (v == null) continue;
            List<String> ok = values(k, o);
            if (ok != null && ok.contains(v)) out.put(k, v);
            else if (dropped != null) dropped.add(k + "=" + v);
        }
        return out;
    }

    /** One setting that applying would change */
    static final class Change {
        final String setting, now, theirs;
        Change(String setting, String now, String theirs) { this.setting = setting; this.now = now; this.theirs = theirs; }
        @Override public String toString() { return setting + ": " + now + " → " + theirs; }
    }

    static List<Change> diff(Map<String, String> now, Map<String, String> theirs) {
        List<Change> out = new ArrayList<>();
        for (Map.Entry<String, String> e : theirs.entrySet()) {
            String cur = now.get(e.getKey());
            if (!e.getValue().equals(cur)) out.add(new Change(e.getKey(), cur == null ? "-" : cur, e.getValue()));
        }
        return out;
    }

    /**
     * A report's custom driver among the installed ones (folder → {meta.json name, driverVersion}): the folder of the one with the same name and version; null when none
     * (another version of the same driver can behave differently, so it is never taken for it: the page asks the player to install that one, or keep their own)
     */
    static String installedDriver(Driver d, Map<String, String[]> installed) {
        if (d == null || d.system() || d.name == null) return null;
        for (Map.Entry<String, String[]> e : installed.entrySet()) {
            String[] nv = e.getValue();
            if (d.name.equals(nv[0]) && (d.version == null || d.version.isEmpty() || d.version.equals(nv[1]))) return e.getKey();
        }
        return null;
    }

    // ---- Ranking for this phone ----

    /** How close a report's device is to this one: 3 the same GPU on the same kind of driver, 2 the same GPU, 1 the SoC of one of the player's devices, 0 otherwise */
    static int closeness(Snapshot theirs, String theirSoc, Map<String, String> myFacts, java.util.Collection<String> mySocs) {
        if (theirs != null && theirs.driver != null && myFacts != null && theirs.driver.gpuDevice != null && theirs.driver.gpuDevice.equalsIgnoreCase(myFacts.getOrDefault("gpu.device", ""))) {
            return theirs.driver.driverId != null && theirs.driver.driverId.equals(myFacts.get("driver.id")) ? 3 : 2;
        }
        return mySocs != null && theirSoc != null && mySocs.contains(theirSoc) ? 1 : 0;
    }

    /** The reports, closest phone first, then the better rating, then the share of up votes, then the newest */
    static List<EmuReady.Listing> rank(List<EmuReady.Listing> ls, Map<String, String> myFacts, java.util.Collection<String> mySocs) {
        List<EmuReady.Listing> out = new ArrayList<>(ls);
        Map<String, Integer> close = new LinkedHashMap<>();
        for (EmuReady.Listing l : ls) close.put(l.id, closeness(of(l), l.device == null ? null : l.device.socId, myFacts, mySocs));
        out.sort(Comparator.<EmuReady.Listing>comparingInt(l -> -close.get(l.id))
                .thenComparingLong(l -> l.performance == null ? Long.MAX_VALUE : l.performance.rank)
                .thenComparingDouble(l -> -(l.up + 1.0) / (l.up + l.down + 2.0))
                .thenComparing(l -> l.createdAt == null ? "" : l.createdAt, Comparator.reverseOrder()));
        return out;
    }

    // ---- A new report ----

    /**
     * The entry's fields a new report fills (customFieldValues: {customFieldDefinitionId, value}), from the snapshot and what the player gave (extra: game_version,
     * average_fps): emulator_version / app_version the app's version, shader_chain, gpu_driver / driver the driver's label, driver_id, gpu_device, bn_settings the
     * snapshot, and a field named after a setting (option.X as option_X) that setting's value, as the field's type takes it. A SELECT takes only one of its options;
     * a URL field nothing. fieldsHold says whether bn_settings is among them (else the notes carry the snapshot)
     */
    static List<Map<String, Object>> fieldValues(List<EmuReady.FieldDef> defs, Snapshot s, Map<String, String> extra, boolean[] fieldsHold) {
        Map<String, String> want = new LinkedHashMap<>();
        want.put("emulator_version", s.app);
        want.put("app_version", s.app);
        want.put("shader_chain", s.chain);
        if (s.driver != null) {
            want.put("gpu_driver", s.driver.label());
            want.put("driver", s.driver.label());
            want.put("driver_version", s.driver.system() ? "System" : s.driver.version);
            want.put("dynamic_driver_version", s.driver.system() ? "System" : s.driver.version);   // the name most Switch emulators on EmuReady use
            want.put("driver_id", s.driver.driverId);
            want.put("gpu_device", s.driver.gpuDevice);
        }
        for (Map.Entry<String, String> e : s.settings.entrySet()) want.put(e.getKey().replace('.', '_'), e.getValue());
        if (extra != null) want.putAll(extra);
        String snap = encode(s);
        List<Map<String, Object>> out = new ArrayList<>();
        if (fieldsHold != null && fieldsHold.length > 0) fieldsHold[0] = false;
        Set<String> done = new LinkedHashSet<>();
        for (EmuReady.FieldDef d : defs) {
            if (!done.add(d.name)) continue;
            Object v;
            if (d.name.equals(FIELD)) {
                if (!"TEXT".equals(d.type) && !"TEXTAREA".equals(d.type)) continue;
                v = snap;
                if (fieldsHold != null && fieldsHold.length > 0) fieldsHold[0] = true;
            } else {
                String t = want.get(d.name);
                if (t == null || t.isEmpty()) continue;
                v = typed(d, t);
                if (v == null) continue;
            }
            Map<String, Object> m = new LinkedHashMap<>();
            m.put("customFieldDefinitionId", d.id);
            m.put("value", v);
            out.add(m);
        }
        return out;
    }

    /** A value as a field of this type takes it, null when it cannot */
    static Object typed(EmuReady.FieldDef d, String v) {
        String t = d.type == null ? "TEXT" : d.type;
        switch (t) {
            case "TEXT": case "TEXTAREA": return v;
            case "SELECT": return d.options.contains(v) ? v : null;
            case "BOOLEAN": return "on".equals(v) || "true".equals(v) ? Boolean.TRUE : "off".equals(v) || "false".equals(v) ? Boolean.FALSE : null;
            case "RANGE":
                try { double x = Double.parseDouble(v.trim()); return Double.isNaN(x) || Double.isInfinite(x) ? null : x; } catch (NumberFormatException e) { return null; }
            default: return null;   // URL and anything newer
        }
    }
}
