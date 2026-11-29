package dev.nxnative.android;

import java.io.IOException;
import java.net.URLEncoder;
import java.nio.charset.StandardCharsets;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.Collections;
import java.util.LinkedHashMap;
import java.util.List;
import java.util.Locale;
import java.util.Map;

/**
 * EmuReady (emuready.com, android/README.md "Community reports"): a community site where players report how a game runs on their device with a given emulator and
 * which settings they used. This is its public app API (tRPC over HTTPS, `/api/mobile/trpc`, documented in the site's docs/MOBILE_API.md): reports ("listings") of
 * one game, one device (with its SoC) and one emulator entry, a rating from the site's performance scale, notes, and the entry's own fields. Reads need no account;
 * voting and sending a report need a signed-in EmuReady account (EmuReadyAuth gives the session token, sent as Authorization: Bearer).
 * <p>
 * Plain Java, no Android: the requests it makes and the answers it reads are checked on the JVM (dm/tools/tests/test_android_emuready.py). The HTTP itself is an
 * interface (Http): CommunityUi gives it HttpsURLConnection, the tests a recorder.
 * <p>
 * Only the entry of this app is read and written: the first of ENTRY_NAMES that the site lists. "Banana Native" is the entry asked for; until the site has it, "NX"
 * (the site's entry for nxnative and its forks) is used, and the page says so.
 */
final class EmuReady {
    static final String SITE = "https://www.emuready.com", API = SITE + "/api/mobile/trpc";
    static final String SIGN_UP = "https://accounts.emuready.com/sign-up", NEW_GAME = SITE + "/games/new";
    static final String HOST = "www.emuready.com";
    /** The site's entries for this app, preferred first */
    static final List<String> ENTRY_NAMES = Collections.unmodifiableList(Arrays.asList("Banana Native", "NX"));
    /** The site's system for the games this app plays */
    static final String SYSTEM = "Nintendo Switch 2";
    static final String USER_AGENT = "BananaNative-community";
    static final int PAGE = 20;

    /** One HTTP exchange: CommunityUi's HttpsURLConnection, a recorder in the tests */
    interface Http {
        Response send(String method, String url, Map<String, String> headers, String body) throws IOException;
    }

    static final class Response {
        final int code;
        final String body;
        final Map<String, String> headers;   // lower-case names
        Response(int code, String body, Map<String, String> headers) {
            this.code = code; this.body = body == null ? "" : body;
            Map<String, String> h = new LinkedHashMap<>();
            if (headers != null) for (Map.Entry<String, String> e : headers.entrySet()) if (e.getKey() != null) h.put(e.getKey().toLowerCase(Locale.ROOT), e.getValue());
            this.headers = Collections.unmodifiableMap(h);
        }
    }

    /** The session token of the signed-in account, null when nobody is signed in (EmuReadyAuth.token) */
    interface Token {
        String get() throws IOException;
    }

    /** The site said no: its tRPC code (UNAUTHORIZED, FORBIDDEN, BAD_REQUEST, NOT_FOUND, CONFLICT, TOO_MANY_REQUESTS…, or HTTP_<n>) and its message */
    static final class ApiException extends IOException {
        private static final long serialVersionUID = 1L;
        final String code;
        ApiException(String code, String message) { super(message); this.code = code; }
        boolean signedOut() { return "UNAUTHORIZED".equals(code); }
    }

    private final Http http;
    private final Token token;

    EmuReady(Http http, Token token) { this.http = http; this.token = token; }

    // ---- Requests ----

    static String enc(String s) {
        try { return URLEncoder.encode(s, "UTF-8").replace("+", "%20"); } catch (java.io.UnsupportedEncodingException e) { throw new IllegalStateException(e); }
    }

    /** tRPC's GET form: the input as superjson's {"json": input} in ?input= */
    static String queryUrl(String path, Object input) {
        return API + "/" + path + (input == null ? "" : "?input=" + enc(Json.write(Collections.singletonMap("json", input))));
    }

    /** tRPC's POST body */
    static String mutationBody(Object input) { return Json.write(Collections.singletonMap("json", input)); }

    /** An answer's data (result.data.json), or its error as an ApiException */
    static Object unwrap(Response r) throws ApiException {
        Object root;
        try { root = Json.parse(r.body); }
        catch (IllegalArgumentException e) { throw new ApiException("HTTP_" + r.code, "EmuReady answered with something that is not JSON (HTTP " + r.code + ")"); }
        Map<String, Object> m = Json.obj(root);
        if (m == null) throw new ApiException("HTTP_" + r.code, "EmuReady's answer has no result");
        Map<String, Object> err = Json.obj(m, "error");
        if (err != null) {
            Map<String, Object> j = Json.obj(err, "json");
            if (j == null) j = err;
            Map<String, Object> data = Json.obj(j, "data");
            String code = data == null ? null : Json.str(data, "code");
            String msg = Json.str(j, "message");
            throw new ApiException(code != null ? code : "HTTP_" + r.code, readable(msg));
        }
        if (r.code < 200 || r.code >= 300) throw new ApiException("HTTP_" + r.code, "EmuReady answered HTTP " + r.code);
        Map<String, Object> data = Json.obj(Json.obj(m, "result"), "data");
        if (data == null) throw new ApiException("HTTP_" + r.code, "EmuReady's answer has no result");
        return data.containsKey("json") ? data.get("json") : data;
    }

    /** A zod error is a JSON list of issues in the message: its first issue's message */
    static String readable(String msg) {
        if (msg == null || msg.isEmpty()) return "EmuReady refused the request";
        String t = msg.trim();
        if (t.startsWith("[")) {
            try {
                List<Object> l = Json.list(Json.parse(t));
                Map<String, Object> first = l.isEmpty() ? null : Json.obj(l.get(0));
                String m = first == null ? null : Json.str(first, "message");
                if (m != null) return m;
            } catch (IllegalArgumentException ignored) { /* not JSON: the message as it is */ }
        }
        return t.length() > 300 ? t.substring(0, 300) + "…" : t;
    }

    private Map<String, String> headers(boolean auth, boolean needAuth) throws IOException {
        Map<String, String> h = new LinkedHashMap<>();
        h.put("Accept", "application/json");
        h.put("User-Agent", USER_AGENT);
        if (auth) {
            String t = token == null ? null : token.get();
            if (t != null) h.put("Authorization", "Bearer " + t);
            else if (needAuth) throw new ApiException("UNAUTHORIZED", "Sign in to EmuReady first");
        }
        return h;
    }

    Object query(String path, Object input, boolean auth) throws IOException {
        return unwrap(http.send("GET", queryUrl(path, input), headers(auth, false), null));
    }

    Object mutate(String path, Object input) throws IOException {
        Map<String, String> h = headers(true, true);
        h.put("Content-Type", "application/json");
        return unwrap(http.send("POST", API + "/" + path, h, mutationBody(input)));
    }

    // ---- What the site holds ----

    static final class Entry {
        final String id, name;
        Entry(String id, String name) { this.id = id; this.name = name; }
        /** Whether this is the site's shared entry for every nxnative fork, not this app's own */
        boolean shared() { return !name.equalsIgnoreCase(ENTRY_NAMES.get(0)); }
    }

    static final class GameRef {
        final String id, title;
        final Map<String, Object> metadata;
        GameRef(String id, String title, Map<String, Object> metadata) { this.id = id; this.title = title; this.metadata = metadata == null ? Collections.emptyMap() : metadata; }
        /** A Switch title ID the site keeps for the game (its metadata, under a key with "titleid" in its name), upper case; null when none */
        String titleId() {
            for (Map.Entry<String, Object> e : metadata.entrySet()) {
                String k = e.getKey().toLowerCase(Locale.ROOT).replace("_", "");
                if (k.contains("titleid") && e.getValue() instanceof String) {
                    String v = ((String) e.getValue()).trim().toUpperCase(Locale.ROOT);
                    if (v.matches("[0-9A-F]{16}")) return v;
                }
            }
            return null;
        }
    }

    static final class Device {
        final String id, brand, model, socId, soc;
        Device(String id, String brand, String model, String socId, String soc) { this.id = id; this.brand = brand; this.model = model; this.socId = socId; this.soc = soc; }
        String name() { return (brand == null || brand.isEmpty() ? "" : brand + " ") + (model == null ? "" : model); }
    }

    static final class Scale {
        final long id, rank;
        final String label, description;
        Scale(long id, String label, long rank, String description) { this.id = id; this.label = label; this.rank = rank; this.description = description; }
    }

    static final class FieldDef {
        final String id, name, label, type;
        final List<String> options;   // a SELECT's values
        FieldDef(String id, String name, String label, String type, List<String> options) { this.id = id; this.name = name; this.label = label; this.type = type; this.options = options; }
    }

    static final class FieldValue {
        final String name, label, type;
        final Object value;
        FieldValue(String name, String label, String type, Object value) { this.name = name; this.label = label; this.type = type; this.value = value; }
        String text() { return value == null ? "" : value instanceof Boolean ? ((Boolean) value ? "Yes" : "No") : String.valueOf(value); }
    }

    static final class Listing {
        final String id, gameId, gameTitle, notes, author, createdAt, status;
        final Device device;
        final Scale performance;
        final long up, down;
        final double successRate;
        final Boolean myVote;   // the signed-in account's vote: true up, false down, null none (or nobody signed in)
        final boolean verifiedDeveloper;
        final List<FieldValue> fields;   // only from listing(); listings() leaves it empty
        Listing(String id, String gameId, String gameTitle, Device device, Scale performance, String notes, String author, String createdAt, String status,
                long up, long down, double successRate, Boolean myVote, boolean verifiedDeveloper, List<FieldValue> fields) {
            this.id = id; this.gameId = gameId; this.gameTitle = gameTitle; this.device = device; this.performance = performance; this.notes = notes == null ? "" : notes;
            this.author = author; this.createdAt = createdAt; this.status = status; this.up = up; this.down = down; this.successRate = successRate; this.myVote = myVote;
            this.verifiedDeveloper = verifiedDeveloper; this.fields = fields;
        }
        /** The day it was sent, YYYY-MM-DD */
        String day() { return createdAt != null && createdAt.length() >= 10 ? createdAt.substring(0, 10) : ""; }
        FieldValue field(String name) { for (FieldValue f : fields) if (f.name.equals(name)) return f; return null; }
        Listing withVote(Boolean v) {
            long u = up - (Boolean.TRUE.equals(myVote) ? 1 : 0) + (Boolean.TRUE.equals(v) ? 1 : 0);
            long d = down - (Boolean.FALSE.equals(myVote) ? 1 : 0) + (Boolean.FALSE.equals(v) ? 1 : 0);
            return new Listing(id, gameId, gameTitle, device, performance, notes, author, createdAt, status, Math.max(0, u), Math.max(0, d), successRate, v, verifiedDeveloper, fields);
        }
    }

    static final class Page {
        final List<Listing> listings;
        final long total;
        final boolean more;
        Page(List<Listing> listings, long total, boolean more) { this.listings = listings; this.total = total; this.more = more; }
    }

    static final class User {
        final String id, name;
        User(String id, String name) { this.id = id; this.name = name; }
    }

    // ---- Reading answers ----

    /** A device as reports and devices.byId give it (brand and soc objects), or as the devices.get search gives it (brandName, socName, no soc ID) */
    static Device device(Map<String, Object> d) {
        if (d == null) return null;
        Map<String, Object> b = Json.obj(d, "brand"), s = Json.obj(d, "soc");
        return new Device(Json.str(d, "id"), b != null ? Json.str(b, "name") : Json.str(d, "brandName"), Json.str(d, "modelName"),
                s != null ? Json.str(s, "id") : Json.str(d, "socId"), s != null ? Json.str(s, "name") : Json.str(d, "socName"));
    }

    static Scale scale(Map<String, Object> p) {
        return p == null ? null : new Scale(Json.num(p, "id"), Json.str(p, "label"), Json.num(p, "rank"), Json.str(p, "description"));
    }

    static long count(Map<String, Object> m, String... keys) {
        for (String k : keys) if (m.get(k) instanceof Number) return ((Number) m.get(k)).longValue();
        return 0;
    }

    static Listing listing(Map<String, Object> m) {
        Map<String, Object> g = Json.obj(m, "game"), a = Json.obj(m, "author");
        List<FieldValue> fs = new ArrayList<>();
        for (Object o : Json.list(m, "customFieldValues")) {
            Map<String, Object> v = Json.obj(o), def = Json.obj(v, "customFieldDefinition");
            if (v == null || def == null || Json.str(def, "name") == null) continue;
            fs.add(new FieldValue(Json.str(def, "name"), Json.str(def, "label"), Json.str(def, "type"), v.get("value")));
        }
        Object vote = m.get("userVote");
        Boolean mine = vote instanceof Boolean ? (Boolean) vote : null;
        Object sr = m.get("successRate");
        return new Listing(Json.str(m, "id"), Json.str(m, "gameId"), g == null ? null : Json.str(g, "title"), device(Json.obj(m, "device")), scale(Json.obj(m, "performance")),
                Json.str(m, "notes"), a == null ? null : Json.str(a, "name"), Json.str(m, "createdAt"), Json.str(m, "status"),
                count(m, "upvoteCount", "upVotes"), count(m, "downvoteCount", "downVotes"), sr instanceof Number ? ((Number) sr).doubleValue() : 0, mine,
                Json.bool(m, "isVerifiedDeveloper"), Collections.unmodifiableList(fs));
    }

    static Page page(Object data) {
        Map<String, Object> m = Json.obj(data);
        List<Listing> out = new ArrayList<>();
        for (Object o : Json.list(m, "listings")) { Map<String, Object> l = Json.obj(o); if (l != null && Json.str(l, "id") != null) out.add(listing(l)); }
        Map<String, Object> p = Json.obj(m, "pagination");
        return new Page(Collections.unmodifiableList(out), p == null ? out.size() : Json.num(p, "total"), p != null && Json.bool(p, "hasNextPage"));
    }

    static List<Entry> entries(Object data) {
        Map<String, Object> m = Json.obj(data);
        List<Object> l = m != null ? Json.list(m, "emulators") : Json.list(data);
        List<Entry> out = new ArrayList<>();
        for (Object o : l) { Map<String, Object> e = Json.obj(o); if (e != null && Json.str(e, "id") != null && Json.str(e, "name") != null) out.add(new Entry(Json.str(e, "id"), Json.str(e, "name"))); }
        return out;
    }

    /** This app's entry among the site's: the first of ENTRY_NAMES it lists (any case); null when none */
    static Entry ourEntry(List<Entry> all) {
        for (String want : ENTRY_NAMES) for (Entry e : all) if (e.name.trim().equalsIgnoreCase(want)) return e;
        return null;
    }

    static List<GameRef> games(Object data) {
        Map<String, Object> m = Json.obj(data);
        List<Object> l = m != null ? Json.list(m, "games") : Json.list(data);
        List<GameRef> out = new ArrayList<>();
        for (Object o : l) { Map<String, Object> g = Json.obj(o); if (g != null && Json.str(g, "id") != null) out.add(new GameRef(Json.str(g, "id"), Json.str(g, "title"), Json.obj(g, "metadata"))); }
        return out;
    }

    static List<Device> devices(Object data) {
        Map<String, Object> m = Json.obj(data);
        List<Object> l = m != null ? Json.list(m, "devices") : Json.list(data);
        List<Device> out = new ArrayList<>();
        for (Object o : l) { Device d = device(Json.obj(o)); if (d != null && d.id != null) out.add(d); }
        return out;
    }

    static List<Scale> scales(Object data) {
        List<Scale> out = new ArrayList<>();
        for (Object o : Json.list(data)) { Scale s = scale(Json.obj(o)); if (s != null && s.label != null) out.add(s); }
        out.sort((x, y) -> Long.compare(x.rank, y.rank));
        return out;
    }

    static List<FieldDef> fieldDefs(Object data) {
        List<FieldDef> out = new ArrayList<>();
        for (Object o : Json.list(data)) {
            Map<String, Object> f = Json.obj(o);
            if (f == null || Json.str(f, "id") == null || Json.str(f, "name") == null) continue;
            List<String> opts = new ArrayList<>();
            for (Object x : Json.list(f, "options")) { Map<String, Object> op = Json.obj(x); if (op != null && Json.str(op, "value") != null) opts.add(Json.str(op, "value")); }
            out.add(new FieldDef(Json.str(f, "id"), Json.str(f, "name"), Json.str(f, "label"), Json.str(f, "type"), Collections.unmodifiableList(opts)));
        }
        return out;
    }

    /** A system's ID by name, null when the site has none of that name */
    static String systemId(Object data, String name) {
        for (Object o : Json.list(data)) { Map<String, Object> s = Json.obj(o); if (s != null && name.equals(Json.str(s, "name"))) return Json.str(s, "id"); }
        return null;
    }

    /** The vote the site keeps after listings.vote: true, false, or null when the same vote again took it back */
    static Boolean voteAfter(Object data) {
        Map<String, Object> m = Json.obj(data);
        if (m == null || Json.bool(m, "removed")) return null;
        Object v = m.get("value");
        return v instanceof Boolean ? (Boolean) v : null;
    }

    // ---- Calls ----

    static Map<String, Object> map(Object... kv) {
        Map<String, Object> m = new LinkedHashMap<>();
        for (int k = 0; k + 1 < kv.length; k += 2) if (kv[k + 1] != null) m.put((String) kv[k], kv[k + 1]);
        return m;
    }

    Entry entry() throws IOException { return ourEntry(entries(query("emulators.get", map("limit", 100), false))); }

    String systemId() throws IOException { return systemId(query("general.systems", null, false), SYSTEM); }

    List<GameRef> findGames(String systemId, String search) throws IOException {
        return games(query("games.get", map("search", search.length() > 100 ? search.substring(0, 100) : search, "systemId", systemId, "limit", 20), false));
    }

    /** One page (from 1) of the entry's approved reports of a game, only of these devices or these SoCs when given (null or empty: all); with the account's votes when signed in */
    Page listings(String entryId, String gameId, List<String> deviceIds, List<String> socIds, int page) throws IOException {
        return page(query("listings.get", map("page", page, "limit", PAGE, "emulatorIds", Collections.singletonList(entryId), "gameIds", Collections.singletonList(gameId),
                "deviceIds", deviceIds == null || deviceIds.isEmpty() ? null : deviceIds, "socIds", socIds == null || socIds.isEmpty() ? null : socIds), true));
    }

    Listing listing(String id) throws IOException { return listing(Json.obj(query("listings.byId", map("id", id), true))); }

    List<FieldDef> fields(String entryId) throws IOException { return fieldDefs(query("customFieldDefinitions.getByEmulator", map("emulatorId", entryId), false)); }

    List<Scale> scales() throws IOException { return scales(query("general.performanceScales", null, false)); }

    /** One device with its SoC's ID, which the search leaves out */
    Device device(String id) throws IOException { return device(Json.obj(query("devices.byId", map("id", id), false))); }

    List<Device> findDevices(String search) throws IOException {
        return devices(query("devices.get", map("search", search.length() > 100 ? search.substring(0, 100) : search, "limit", 20), false));
    }

    /** Votes a report up (true) or down; the same vote again takes it back. The vote the site now keeps */
    Boolean vote(String listingId, boolean up) throws IOException { return voteAfter(mutate("listings.vote", map("listingId", listingId, "value", up))); }

    /** Sends a report; the site keeps it for review (PENDING) before it shows. Its ID */
    String create(String gameId, String deviceId, String entryId, long performanceId, String notes, List<Map<String, Object>> fields) throws IOException {
        Map<String, Object> m = Json.obj(mutate("listings.create", map("gameId", gameId, "deviceId", deviceId, "emulatorId", entryId, "performanceId", performanceId,
                "notes", notes, "customFieldValues", fields)));
        return m == null ? null : Json.str(m, "id");
    }

    /** The signed-in account as the site knows it; ApiException UNAUTHORIZED / NOT_FOUND when it does not */
    User me() throws IOException {
        Map<String, Object> m = Json.obj(query("auth.getSession", null, true));
        Map<String, Object> u = m == null ? null : Json.obj(m, "user");
        if (u == null) u = m;
        if (u == null || Json.str(u, "id") == null) throw new ApiException("UNAUTHORIZED", "EmuReady does not know this account yet: sign in once on emuready.com");
        return new User(Json.str(u, "id"), Json.str(u, "name"));
    }

    /** A report's page on the site */
    static String listingUrl(String id) { return SITE + "/listings/" + id; }
}
