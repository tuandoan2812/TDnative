package dev.nxnative.android;

import java.io.IOException;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.nio.file.Path;
import java.nio.file.Paths;
import java.util.ArrayDeque;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.Base64;
import java.util.Collections;
import java.util.Deque;
import java.util.LinkedHashMap;
import java.util.LinkedHashSet;
import java.util.List;
import java.util.Map;

/**
 * EmuReady's API client (EmuReady), its sign-in (EmuReadyAuth) and the shared settings snapshot (Community) on the JVM (no Android), with answers recorded from
 * emuready.com (android/app/src/jvmtest/emuready, trimmed, players' names and notes replaced) and Clerk answers in the shape its native API gives. Run by
 * dm/tools/tests/test_android_emuready.py with the fixtures' folder; prints "ok &lt;n&gt;" and exits 0, or the first failure and exits 1.
 */
public final class EmuReadyJvmTest {
    private static int n;
    private static Path dir;

    static void eq(Object want, Object got, String what) {
        if (want == null ? got != null : !want.equals(got)) throw new AssertionError(what + ": want " + want + ", got " + got);
        n++;
    }
    static void yes(boolean b, String what) { if (!b) throw new AssertionError(what); n++; }

    static String file(String name) throws IOException { return new String(Files.readAllBytes(dir.resolve(name)), StandardCharsets.UTF_8); }

    /** One request as sent, and the answers to give, in order */
    static final class Sent {
        final String method, url, body;
        final Map<String, String> headers;
        Sent(String method, String url, Map<String, String> headers, String body) { this.method = method; this.url = url; this.headers = new LinkedHashMap<>(headers); this.body = body; }
    }
    static final class Recorder implements EmuReady.Http {
        final List<Sent> sent = new ArrayList<>();
        final Deque<EmuReady.Response> answers = new ArrayDeque<>();
        Recorder answer(int code, String body, String... headers) {
            Map<String, String> h = new LinkedHashMap<>();
            for (int k = 0; k + 1 < headers.length; k += 2) h.put(headers[k], headers[k + 1]);
            answers.add(new EmuReady.Response(code, body, h));
            return this;
        }
        @Override public EmuReady.Response send(String method, String url, Map<String, String> headers, String body) {
            sent.add(new Sent(method, url, headers, body));
            if (answers.isEmpty()) throw new AssertionError("no answer left for " + method + " " + url);
            return answers.poll();
        }
        Sent last() { return sent.get(sent.size() - 1); }
    }
    static final class Mem implements EmuReadyAuth.Store {
        String v;
        @Override public String load() { return v; }
        @Override public void save(String value) { v = value; }
    }

    public static void main(String[] args) throws Exception {
        dir = Paths.get(args[0]);
        json();
        requests();
        answers();
        calls();
        signIn();
        snapshot();
        offer();
        ranking();
        fields();
        System.out.println("ok " + n);
    }

    static void json() {
        Map<String, Object> m = new LinkedHashMap<>();
        m.put("a", "quote \" slash \\ line\n tab\t \u0001 é 漢");
        m.put("n", 42L);
        m.put("d", 1.5);
        m.put("whole", 3.0);
        m.put("t", true);
        m.put("z", null);
        m.put("l", Arrays.asList(1L, "x", Collections.singletonMap("k", false)));
        String s = Json.write(m);
        eq("{\"a\":\"quote \\\" slash \\\\ line\\n tab\\t \\u0001 é 漢\",\"n\":42,\"d\":1.5,\"whole\":3,\"t\":true,\"z\":null,\"l\":[1,\"x\",{\"k\":false}]}", s, "write");
        Map<String, Object> back = Json.obj(Json.parse(s));
        eq(m.get("a"), back.get("a"), "string round trip");
        eq(3L, back.get("whole"), "a whole double is written as an integer");
        eq("null", Json.write(Double.NaN), "NaN is null");
        eq(Collections.emptyList(), Json.list(Json.obj(back, "missing"), "x"), "missing lists are empty");
    }

    static void requests() {
        String u = EmuReady.queryUrl("listings.get", EmuReady.map("page", 1, "emulatorIds", Collections.singletonList("e"), "socIds", null));
        yes(u.startsWith("https://www.emuready.com/api/mobile/trpc/listings.get?input="), "the query's address: " + u);
        String input = java.net.URLDecoder.decode(u.substring(u.indexOf("=") + 1), StandardCharsets.UTF_8);
        eq("{\"json\":{\"page\":1,\"emulatorIds\":[\"e\"]}}", input, "superjson's wrapper, null left out");
        yes(!u.contains("+") && !u.contains(" ") && !u.contains("\""), "the input is percent-encoded");
        eq("https://www.emuready.com/api/mobile/trpc/general.systems", EmuReady.queryUrl("general.systems", null), "no input, no ?input");
        eq("{\"json\":{\"listingId\":\"x\",\"value\":true}}", EmuReady.mutationBody(EmuReady.map("listingId", "x", "value", true)), "mutation body");
    }

    static void answers() throws IOException {
        List<EmuReady.Entry> es = EmuReady.entries(EmuReady.unwrap(new EmuReady.Response(200, file("emulators.json"), null)));
        eq(3, es.size(), "entries read");
        EmuReady.Entry ours = EmuReady.ourEntry(es);
        eq("NX", ours.name, "without a Banana Native entry the shared NX one is used");
        yes(ours.shared(), "NX is the shared entry");
        List<EmuReady.Entry> with = new ArrayList<>(es);
        with.add(new EmuReady.Entry("bn", "banana native"));
        eq("bn", EmuReady.ourEntry(with).id, "a Banana Native entry wins, any case");
        yes(!EmuReady.ourEntry(with).shared(), "our own entry is not shared");
        eq(null, EmuReady.ourEntry(Collections.singletonList(new EmuReady.Entry("e", "Eden"))), "no entry of ours");

        EmuReady.Page p = EmuReady.page(EmuReady.unwrap(new EmuReady.Response(200, file("listings-page.json"), null)));
        eq(3, p.listings.size(), "a page of reports");
        yes(p.more, "more pages");
        yes(p.total > 3, "the total");
        EmuReady.Listing l = p.listings.get(0);
        yes(l.device != null && l.device.model != null && l.device.brand != null, "the phone");
        yes(l.performance != null && l.performance.label != null && l.performance.rank > 0, "the rating");
        eq("player1", l.author, "the author");
        eq(null, l.myVote, "no vote when signed out");
        eq(10, l.day().length(), "the day");
        eq(Collections.emptyList(), l.fields, "a page has no fields");

        EmuReady.Listing b = EmuReady.listing(Json.obj(EmuReady.unwrap(new EmuReady.Response(200, file("listing-byid.json"), null))));
        eq(2, b.fields.size(), "a report's fields");
        eq("emulator_version", b.fields.get(0).name, "a field's name");
        yes(b.field("emulator_version").text().length() > 0, "a field's value");
        yes(b.device.soc != null && b.device.socId != null, "the SoC");

        try { EmuReady.unwrap(new EmuReady.Response(404, file("error-not-found.json"), null)); throw new AssertionError("no error"); }
        catch (EmuReady.ApiException e) { eq("NOT_FOUND", e.code, "a tRPC error's code"); eq("Report not found", e.getMessage(), "its message"); }
        try { EmuReady.unwrap(new EmuReady.Response(400, file("error-bad-request.json"), null)); throw new AssertionError("no error"); }
        catch (EmuReady.ApiException e) { eq("BAD_REQUEST", e.code, "a zod error's code"); eq("Invalid uuid", e.getMessage(), "a zod error's first issue"); }
        try { EmuReady.unwrap(new EmuReady.Response(502, "<html>Bad gateway</html>", null)); throw new AssertionError("no error"); }
        catch (EmuReady.ApiException e) { eq("HTTP_502", e.code, "not JSON"); }

        List<EmuReady.Scale> sc = EmuReady.scales(EmuReady.unwrap(new EmuReady.Response(200, file("scales.json"), null)));
        yes(sc.size() >= 5, "the scale");
        for (int k = 1; k < sc.size(); k++) yes(sc.get(k - 1).rank <= sc.get(k).rank, "best first");
        yes(EmuReady.systemId(EmuReady.unwrap(new EmuReady.Response(200, file("systems.json"), null)), EmuReady.SYSTEM) != null, "Switch 2 is a system");
        List<EmuReady.FieldDef> nx = EmuReady.fieldDefs(EmuReady.unwrap(new EmuReady.Response(200, file("nx-fields.json"), null)));
        eq(5, nx.size(), "NX's fields");

        eq(Boolean.TRUE, EmuReady.voteAfter(EmuReady.map("id", "v", "value", true)), "voted up");
        eq(Boolean.FALSE, EmuReady.voteAfter(EmuReady.map("id", "v", "value", false)), "voted down");
        eq(null, EmuReady.voteAfter(EmuReady.map("id", "v", "removed", true)), "the same vote again took it back");
        EmuReady.Listing up = l.withVote(true), down = up.withVote(false), none = down.withVote(null);
        eq(l.up + 1, up.up, "an up vote counts");
        eq(l.up, down.up, "changed to down: one up fewer");
        eq(l.down + 1, down.down, "and one down more");
        eq(l.down, none.down, "taken back");

        Map<String, Object> meta = new LinkedHashMap<>();
        meta.put("igdbId", 1L);
        meta.put("switchTitleId", "040074a01bf12000");
        eq("040074A01BF12000", new EmuReady.GameRef("g", "x", meta).titleId(), "a title ID in the game's metadata");
        eq(null, new EmuReady.GameRef("g", "x", Collections.singletonMap("titleId", "nope")).titleId(), "only a real title ID");
    }

    static void calls() throws IOException {
        Recorder r = new Recorder();
        String[] tok = {null};
        EmuReady api = new EmuReady(r, () -> tok[0]);
        r.answer(200, file("listings-page.json"));
        api.listings("e", "g", null, null, 2);
        Sent s = r.last();
        eq("GET", s.method, "listings are read with GET");
        yes(!s.headers.containsKey("Authorization"), "no Authorization signed out");
        eq(EmuReady.USER_AGENT, s.headers.get("User-Agent"), "our User-Agent");
        yes(java.net.URLDecoder.decode(s.url, StandardCharsets.UTF_8).contains("\"gameIds\":[\"g\"]"), "one game");
        yes(!java.net.URLDecoder.decode(s.url, StandardCharsets.UTF_8).contains("socIds"), "all devices: no SoC filter");
        yes(!java.net.URLDecoder.decode(s.url, StandardCharsets.UTF_8).contains("deviceIds"), "all devices: no device filter");
        tok[0] = "TOKEN";
        r.answer(200, file("listings-page.json"));
        api.listings("e", "g", null, Arrays.asList("soc", "soc2"), 1);
        eq("Bearer TOKEN", r.last().headers.get("Authorization"), "signed in: the session token");
        yes(java.net.URLDecoder.decode(r.last().url, StandardCharsets.UTF_8).contains("\"socIds\":[\"soc\",\"soc2\"]"), "the SoCs of the player's devices");
        r.answer(200, file("listings-page.json"));
        api.listings("e", "g", Arrays.asList("d1", "d2"), Collections.emptyList(), 1);
        String u = java.net.URLDecoder.decode(r.last().url, StandardCharsets.UTF_8);
        yes(u.contains("\"deviceIds\":[\"d1\",\"d2\"]") && !u.contains("socIds"), "the player's devices, no SoC filter");
        r.answer(200, "{\"result\":{\"data\":{\"json\":{\"id\":\"D\",\"modelName\":\"M\",\"brand\":{\"id\":\"b\",\"name\":\"B\"},\"soc\":{\"id\":\"S\",\"name\":\"Chip\"}}}}}");
        EmuReady.Device byId = api.device("D");
        yes(java.net.URLDecoder.decode(r.last().url, StandardCharsets.UTF_8).contains("devices.byId"), "a device by its ID");
        eq("S", byId.socId, "devices.byId gives the SoC's ID");
        eq("B M", byId.name(), "brand and model");
        r.answer(200, "{\"result\":{\"data\":{\"json\":{\"devices\":[{\"id\":\"D\",\"modelName\":\"Odin 3 Max\",\"brandName\":\"AYN\",\"socName\":\"Snapdragon 8 Elite\",\"listingsCount\":227}],\"pagination\":{}}}}}");
        EmuReady.Device flat = api.findDevices("Odin").get(0);
        eq("AYN Odin 3 Max", flat.name(), "the search's flat brandName");
        eq("Snapdragon 8 Elite", flat.soc, "the search's flat socName");
        eq(null, flat.socId, "the search gives no SoC ID (devices.byId does)");
        r.answer(200, "{\"result\":{\"data\":{\"json\":{\"id\":\"v\",\"value\":false}}}}");
        eq(Boolean.FALSE, api.vote("L", false), "a vote");
        eq("POST", r.last().method, "votes are POSTed");
        eq("application/json", r.last().headers.get("Content-Type"), "as JSON");
        eq("{\"json\":{\"listingId\":\"L\",\"value\":false}}", r.last().body, "the vote's body");
        tok[0] = null;
        int before = r.sent.size();
        try { api.vote("L", true); throw new AssertionError("voted signed out"); }
        catch (EmuReady.ApiException e) { yes(e.signedOut(), "signed out: UNAUTHORIZED"); }
        eq(before, r.sent.size(), "nothing sent signed out");
        tok[0] = "T";
        r.answer(200, "{\"result\":{\"data\":{\"json\":{\"id\":\"new\",\"status\":\"PENDING\"}}}}");
        List<Map<String, Object>> fv = Collections.singletonList(EmuReady.map("customFieldDefinitionId", "f", "value", "0.3.54"));
        eq("new", api.create("g", "d", "e", 51, "notes", fv), "a new report's ID");
        Map<String, Object> body = Json.obj(Json.obj(Json.parse(r.last().body)), "json");
        eq("g", body.get("gameId"), "its game");
        eq("d", body.get("deviceId"), "its device");
        eq("e", body.get("emulatorId"), "its entry");
        eq(51L, body.get("performanceId"), "its rating");
        eq(1, Json.list(body, "customFieldValues").size(), "its fields");
        yes(r.last().url.endsWith("/listings.create"), "listings.create");
        r.answer(200, "{\"result\":{\"data\":{\"json\":{\"user\":{\"id\":\"u\",\"name\":\"player\"},\"isAuthenticated\":true}}}}");
        eq("player", api.me().name, "the account's name");
    }

    static String jwt(long exp) {
        String p = Base64.getUrlEncoder().withoutPadding().encodeToString(("{\"sub\":\"user_1\",\"exp\":" + exp + "}").getBytes(StandardCharsets.UTF_8));
        return "eyJhbGciOiJSUzI1NiJ9." + p + ".sig";
    }

    static String attempt(String id, String status, String first, String second, String session) {
        return "{\"response\":{\"object\":\"sign_in_attempt\",\"id\":\"" + id + "\",\"status\":\"" + status + "\",\"supported_first_factors\":[" + first + "],"
                + "\"supported_second_factors\":" + (second == null ? "null" : "[" + second + "]") + ",\"created_session_id\":" + (session == null ? "null" : "\"" + session + "\"") + "},"
                + "\"client\":{\"object\":\"client\",\"id\":\"client_1\"}}";
    }

    static final String PW = "{\"strategy\":\"password\"}", CODE = "{\"strategy\":\"email_code\",\"email_address_id\":\"idn_1\",\"safe_identifier\":\"p***@example.com\"}";

    static void signIn() throws IOException {
        long[] now = {1_000_000_000_000L};
        Recorder r = new Recorder();
        Mem m = new Mem();
        EmuReadyAuth a = new EmuReadyAuth(r, m, () -> now[0]);
        yes(!a.signedIn(), "signed out at first");
        eq(null, a.get(), "no token signed out");

        r.answer(200, attempt("sia_1", "needs_first_factor", PW + "," + CODE, null, null), "Authorization", "CLIENT1");
        EmuReadyAuth.Step s = a.start("  player@example.com ");
        Sent st = r.last();
        eq("POST", st.method, "sign-in POST");
        eq("https://clerk.emuready.com/v1/client/sign_ins?_is_native=true", st.url, "native mode");
        eq("identifier=player%40example.com", st.body, "the identifier, trimmed, form-encoded");
        eq("application/x-www-form-urlencoded", st.headers.get("Content-Type"), "a form");
        yes(!st.headers.containsKey("Authorization"), "no client token on the first call");
        yes(s.needsFirst() && s.first("password") != null, "a password");
        eq("p***@example.com", s.first("email_code").shown, "the code's address as Clerk shows it");
        eq(null, m.v, "nothing kept before the session");

        r.answer(422, "{\"errors\":[{\"message\":\"Password is incorrect. Try again, or use another method.\",\"long_message\":\"Password is incorrect. Try again, or use another method.\",\"code\":\"form_password_incorrect\"}]}");
        try { a.password(s, "wrong"); throw new AssertionError("wrong password signed in"); }
        catch (EmuReadyAuth.AuthException e) { eq("form_password_incorrect", e.code, "Clerk's error code"); yes(e.getMessage().startsWith("Password is incorrect"), "its message"); eq(422, e.status, "its status"); }
        eq("CLIENT1", r.last().headers.get("Authorization"), "the client token goes back");

        r.answer(200, attempt("sia_1", "needs_client_trust", PW + "," + CODE, CODE, null));
        s = a.password(s, "p&ss=word");
        eq("strategy=password&password=p%26ss%3Dword", r.last().body, "the password, form-encoded");
        yes(r.last().url.contains("/v1/client/sign_ins/sia_1/attempt_first_factor"), "first factor");
        yes(s.needsSecond() && s.second("email_code") != null, "a new device: a second code");
        r.answer(200, attempt("sia_1", "needs_client_trust", PW, CODE, null));
        a.sendCode(s, s.second("email_code"), true);
        yes(r.last().url.contains("/prepare_second_factor"), "the second code is asked for");
        eq("strategy=email_code&email_address_id=idn_1", r.last().body, "for that address");
        long exp = now[0] / 1000 + 60;
        r.answer(200, attempt("sia_1", "complete", PW, CODE, "sess_1"), "Authorization", "CLIENT2");
        s = a.code(s, "email_code", " 123456 ", true);
        yes(r.last().url.contains("/attempt_second_factor"), "second factor");
        eq("strategy=email_code&code=123456", r.last().body, "the code, trimmed");
        yes(s.done() && a.signedIn(), "signed in");
        Map<String, Object> kept = Json.obj(Json.parse(m.v));
        eq("CLIENT2", kept.get("client"), "the newest client token is kept");
        eq("sess_1", kept.get("session"), "the session is kept");
        yes(!m.v.contains("p&ss") && !m.v.contains("123456"), "no password or code kept");

        r.answer(200, "{\"object\":\"token\",\"jwt\":\"" + jwt(exp) + "\"}");
        String t = a.get();
        eq("https://clerk.emuready.com/v1/client/sessions/sess_1/tokens?_is_native=true", r.last().url, "a session token");
        eq("CLIENT2", r.last().headers.get("Authorization"), "with the client token");
        int calls = r.sent.size();
        now[0] += 30_000;
        eq(t, a.get(), "kept while it lasts");
        eq(calls, r.sent.size(), "no call for a kept token");
        now[0] += 25_000;   // within 10 s of its expiry: a new one
        r.answer(200, "{\"object\":\"token\",\"jwt\":\"" + jwt(exp + 60) + "\"}");
        a.get();
        eq(calls + 1, r.sent.size(), "a new token near the expiry");
        eq(exp, EmuReadyAuth.expiry(jwt(exp)), "the expiry read");
        eq(0L, EmuReadyAuth.expiry("not.a-jwt"), "no expiry in junk");

        a.name("player");
        EmuReadyAuth again = new EmuReadyAuth(r, m, () -> now[0]);
        yes(again.signedIn(), "signed in after a restart");
        eq("player", again.name(), "the name too");

        now[0] += 120_000;
        r.answer(401, "{\"errors\":[{\"message\":\"Unauthorized\",\"code\":\"signed_out\"}]}");
        try { again.get(); throw new AssertionError("token after the session ended"); } catch (EmuReadyAuth.AuthException e) { eq(401, e.status, "the session ended"); }
        yes(!again.signedIn(), "signed out here too");
        eq(null, m.v, "and forgotten");

        Recorder r2 = new Recorder();
        Mem m2 = new Mem();
        EmuReadyAuth b = new EmuReadyAuth(r2, m2, () -> now[0]);
        r2.answer(200, attempt("sia_2", "needs_first_factor", CODE, null, null), "Authorization", "C");
        EmuReadyAuth.Step s2 = b.start("player");
        yes(s2.first("password") == null && s2.first("email_code") != null, "an account with no password: an e-mail code");
        r2.answer(200, attempt("sia_2", "needs_first_factor", CODE, null, null));
        b.sendCode(s2, s2.first("email_code"), false);
        yes(r2.last().url.contains("/prepare_first_factor"), "first-factor code");
        r2.answer(200, attempt("sia_2", "complete", CODE, null, "sess_2"));
        yes(b.code(s2, "email_code", "1", false).done(), "signed in by code");
        r2.answer(200, "{\"object\":\"session\",\"id\":\"sess_2\",\"status\":\"ended\"}");
        b.signOut();
        yes(r2.last().url.contains("/v1/client/sessions/sess_2/end"), "sign out ends the session at Clerk");
        yes(!b.signedIn() && m2.v == null, "and forgets it");
        int sent = r2.sent.size();
        b.signOut();
        eq(sent, r2.sent.size(), "signed out already: nothing sent");
        r2.answer(200, attempt("sia_3", "complete", PW, null, "sess_3"), "Authorization", "C3");
        yes(b.start("player").done(), "a sign-in Clerk finishes at once");
        r2.answer(500, "oops");
        b.signOut();
        yes(!b.signedIn() && m2.v == null, "a failed sign-out still forgets");
        eq(0, r2.answers.size(), "every answer used");
    }

    static Community.Snapshot snap(Map<String, String> set) {
        return new Community.Snapshot("0.3.54", "abc123", "040074A01BF12000", null, new Community.Driver("custom", "Turnip v26", "26.0.0", "13", "0x43050a01", "0x5143"), set);
    }

    static Map<String, String> m(String... kv) { Map<String, String> o = new LinkedHashMap<>(); for (int k = 0; k + 1 < kv.length; k += 2) o.put(kv[k], kv[k + 1]); return o; }

    static void snapshot() {
        Community.Snapshot s = snap(m("upscaler", "fsr1", "fps_cap", "30", "option.DM_X", "on"));
        String j = Community.encode(s);
        Community.Snapshot b = Community.decode(j);
        eq("0.3.54", b.app, "app");
        eq("040074A01BF12000", b.title, "title");
        eq("Turnip v26", b.driver.name, "driver name");
        eq("13", b.driver.driverId, "driver.id");
        eq(s.settings, b.settings, "settings round trip");
        eq("Turnip v26 (26.0.0)", b.driver.label(), "a custom driver's label");
        eq("System driver", new Community.Driver("system", "x", "y", null, null, null).label(), "the system driver's label");
        yes(!Community.encode(new Community.Snapshot("1", "c", "T", null, new Community.Driver("system", "secret", "v", null, null, null), m())).contains("secret"), "the system driver has no name in the snapshot");
        eq(null, Community.decode(j.replace("\"v\":1", "\"v\":2")), "another version is not read");
        eq(null, Community.decode("not json"), "junk is not read");
        eq(null, Community.decode("{\"v\":1}"), "no title, no snapshot");
        Community.Snapshot odd = Community.decode("{\"v\":1,\"title\":\"t\",\"settings\":{\"a\":1,\"b\":\"x\"}}");
        eq(m("b", "x"), odd.settings, "only text values");

        String notes = Community.notesWith("  Smooth in the forest.  ", s);
        yes(notes.startsWith("Smooth in the forest.\n\n" + Community.TAG + " {"), "notes then the snapshot line: " + notes);
        eq("Smooth in the forest.", Community.plainNotes(notes), "the notes without it");
        eq(s.settings, Community.fromNotes(notes).settings, "the snapshot back from the notes");
        eq(Community.TAG + " " + j, Community.notesWith("", s), "no notes: the line alone");
        StringBuilder big = new StringBuilder();
        for (int k = 0; k < 6000; k++) big.append('x');
        String cut = Community.notesWith(big.toString(), s);
        yes(cut.length() <= Community.NOTES_MAX, "within the site's limit");
        yes(Community.fromNotes(cut) != null, "the notes give way, not the snapshot");
        eq(null, Community.fromNotes("just notes"), "no line, no snapshot");

        List<EmuReady.FieldValue> fv = Collections.singletonList(new EmuReady.FieldValue(Community.FIELD, "Settings", "TEXTAREA", j));
        EmuReady.Listing withField = new EmuReady.Listing("i", "g", "t", null, null, "notes", "a", "2026-11-28T00:00:00Z", "APPROVED", 0, 0, 0, null, false, fv);
        eq("fsr1", Community.of(withField).settings.get("upscaler"), "the field first");
        EmuReady.Listing withNotes = new EmuReady.Listing("i", "g", "t", null, null, notes, "a", "", "APPROVED", 0, 0, 0, null, false, Collections.emptyList());
        eq("fsr1", Community.of(withNotes).settings.get("upscaler"), "else the notes");
    }

    static void offer() {
        Community.Offer o = new Community.Offer(new LinkedHashSet<>(Arrays.asList("perf", "quality")), false, false, true, true, false, false, new LinkedHashSet<>(Collections.singletonList("DM_X")));
        List<String> dropped = new ArrayList<>();
        Map<String, String> use = Community.usable(m("fps_cap", "45", "upscaler", "fsr1", "res_preset", "perf", "vegetation", "on", "option.DM_X", "on", "option.DM_Y", "on",
                "ram_saver", "strong", "hold60", "maybe", "drs", "70", "driver", "13"), o, dropped);
        eq(m("res_preset", "perf", "upscaler", "fsr1", "drs", "70", "ram_saver", "strong", "option.DM_X", "on"), use, "what this game takes, in the page's order");
        eq(Arrays.asList("hold60=maybe", "fps_cap=45", "vegetation=on", "option.DM_Y=on", "driver=13"), dropped, "and what not");
        Community.Offer lim = new Community.Offer(Collections.emptySet(), true, true, false, false, true, true, Collections.emptySet());
        eq(m("upscaler", "gsr2", "fps_cap", "45", "vegetation", "off", "skip_layers", "on"),
                Community.usable(m("upscaler", "gsr2", "fps_cap", "45", "vegetation", "off", "skip_layers", "on", "res_preset", "perf"), lim, null), "a DLSS, limited game's own lists");
        List<Community.Change> d = Community.diff(m("upscaler", "fsr1", "drs", "off"), m("upscaler", "fsr1", "drs", "70", "ram_saver", "on"));
        eq("[drs: off → 70, ram_saver: - → on]", d.toString(), "what applying changes");

        Map<String, String[]> inst = new LinkedHashMap<>();
        inst.put("turnip-25", new String[] {"Turnip v26", "25.0.0"});
        inst.put("turnip-26", new String[] {"Turnip v26", "26.0.0"});
        eq("turnip-26", Community.installedDriver(snap(m()).driver, inst), "the same name and version");
        inst.remove("turnip-26");
        eq(null, Community.installedDriver(snap(m()).driver, inst), "another version is not taken for it");
        eq(null, Community.installedDriver(new Community.Driver("system", null, null, null, null, null), inst), "the system driver is no folder");
    }

    static EmuReady.Listing rep(String id, String soc, long rank, long up, long down, String day, Community.Snapshot s) {
        EmuReady.Device dv = new EmuReady.Device("d" + id, "B", "M", soc, soc);
        return new EmuReady.Listing(id, "g", "t", dv, new EmuReady.Scale(rank, "r" + rank, rank, null), s == null ? "" : Community.notesWith("", s), "a", day, "APPROVED", up, down, 0, null, false,
                Collections.emptyList());
    }

    static void ranking() {
        Map<String, String> mine = m("gpu.device", "0x43050A01", "driver.id", "13");
        Community.Snapshot same = snap(m()), otherDriver = new Community.Snapshot("1", "c", "T", null, new Community.Driver("system", null, null, "8", "0x43050a01", null), m());
        eq(3, Community.closeness(same, "s", mine, Collections.singleton("x")), "same GPU and driver");
        eq(2, Community.closeness(otherDriver, "s", mine, Collections.singleton("x")), "same GPU");
        eq(1, Community.closeness(null, "s", mine, Arrays.asList("x", "s")), "the SoC of one of the player's devices");
        eq(0, Community.closeness(null, "s", null, null), "nothing known");
        List<EmuReady.Listing> ls = Arrays.asList(
                rep("old-perfect", "o", 1, 0, 0, "2026-01-01", null),
                rep("soc-poor", "s", 4, 5, 0, "2026-11-01", null),
                rep("gpu", "z", 3, 0, 0, "2026-11-02", otherDriver),
                rep("exact", "z", 5, 0, 3, "2026-11-03", same),
                rep("new-perfect", "o", 1, 0, 0, "2026-11-20", null),
                rep("liked-perfect", "o", 1, 9, 1, "2026-10-01", null));
        List<String> order = new ArrayList<>();
        for (EmuReady.Listing l : Community.rank(ls, mine, Collections.singleton("s"))) order.add(l.id);
        eq(Arrays.asList("exact", "gpu", "soc-poor", "liked-perfect", "new-perfect", "old-perfect"), order, "closest phone, then rating, then votes, then newest");
    }

    static void fields() {
        Community.Snapshot s = snap(m("fps_cap", "30", "option.DM_X", "on", "upscaler", "fsr1"));
        List<EmuReady.FieldDef> defs = new ArrayList<>(Arrays.asList(
                new EmuReady.FieldDef("f1", "emulator_version", "Emulator Version", "TEXT", Collections.emptyList()),
                new EmuReady.FieldDef("f2", "average_fps", "Average FPS", "TEXT", Collections.emptyList()),
                new EmuReady.FieldDef("f3", "game_version", "Game Version", "TEXT", Collections.emptyList()),
                new EmuReady.FieldDef("f4", "youtube", "YouTube", "URL", Collections.emptyList()),
                new EmuReady.FieldDef("f5", "fps_cap", "Frame cap", "SELECT", Arrays.asList("own", "60", "30")),
                new EmuReady.FieldDef("f6", "upscaler", "Upscaler", "SELECT", Arrays.asList("nearest", "bilinear")),
                new EmuReady.FieldDef("f7", "option_DM_X", "X", "BOOLEAN", Collections.emptyList()),
                new EmuReady.FieldDef("f8", "gpu_driver", "Driver", "TEXT", Collections.emptyList()),
                new EmuReady.FieldDef("f10", "dynamic_driver_version", "Driver Version", "TEXT", Collections.emptyList())));
        boolean[] held = {true};
        List<Map<String, Object>> out = Community.fieldValues(defs, s, m("average_fps", "29.5", "game_version", "1.0.1"), held);
        Map<String, Object> by = new LinkedHashMap<>();
        for (Map<String, Object> f : out) by.put((String) f.get("customFieldDefinitionId"), f.get("value"));
        eq("0.3.54", by.get("f1"), "the app's version");
        eq("29.5", by.get("f2"), "the player's fps");
        eq("1.0.1", by.get("f3"), "the game's version");
        yes(!by.containsKey("f4"), "a URL field is left empty");
        eq("30", by.get("f5"), "a SELECT takes a value among its options");
        yes(!by.containsKey("f6"), "and nothing else");
        eq(Boolean.TRUE, by.get("f7"), "a BOOLEAN takes on/off");
        eq("Turnip v26 (26.0.0)", by.get("f8"), "the driver's label");
        eq("26.0.0", by.get("f10"), "the driver's version, by the Switch emulators' name for it");
        yes(!held[0], "no bn_settings field: the notes carry the snapshot");
        defs.add(new EmuReady.FieldDef("f9", Community.FIELD, "Banana Native settings", "TEXTAREA", Collections.emptyList()));
        out = Community.fieldValues(defs, s, null, held);
        yes(held[0], "a bn_settings field holds it");
        eq(Community.encode(s), out.get(out.size() - 1).get("value"), "the snapshot in it");
        eq(29.5, Community.typed(new EmuReady.FieldDef("r", "average_fps", "x", "RANGE", Collections.emptyList()), "29.5"), "a RANGE takes a number");
        eq(null, Community.typed(new EmuReady.FieldDef("r", "average_fps", "x", "RANGE", Collections.emptyList()), "fast"), "not words");
    }
}
