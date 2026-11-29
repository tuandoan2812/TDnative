package dev.nxnative.android;

import java.io.IOException;
import java.nio.charset.StandardCharsets;
import java.util.ArrayList;
import java.util.Base64;
import java.util.Collections;
import java.util.LinkedHashMap;
import java.util.List;
import java.util.Map;

/**
 * Signing in to EmuReady (android/README.md "Community reports"). EmuReady's accounts are Clerk accounts, and its own Android app signs in with Clerk's native
 * Frontend API: so does this one, over plain HTTPS (no SDK). The steps are Clerk's sign-in attempt: an identifier (e-mail address or user name), then a password or a
 * code Clerk e-mails (which also serves accounts made with Google, Discord, GitHub or Apple), then, when Clerk asks for it on a new device, a second code. A finished
 * attempt leaves a session; each EmuReady call then gets a short-lived session token (about a minute) from it, kept until shortly before it expires.
 * <p>
 * What is kept between runs (Store: CommunityUi keeps it encrypted with a key in the Android Keystore) is Clerk's client token and the session's ID, never the password
 * or a code. Signing out ends the session at Clerk and forgets both. New accounts are made on the site (its sign-up has a captcha).
 * <p>
 * Plain Java, no Android: checked on the JVM with recorded answers (dm/tools/tests/test_android_emuready.py).
 */
final class EmuReadyAuth implements EmuReady.Token {
    static final String FAPI = "https://clerk.emuready.com";

    /** Where the client token and session are kept between runs */
    interface Store {
        String load();
        void save(String value);   // null: forget
    }

    /** Clerk said no: its error code (form_password_incorrect, form_code_incorrect, form_identifier_not_found, too_many_requests…) and its message */
    static final class AuthException extends IOException {
        private static final long serialVersionUID = 1L;
        final String code;
        final int status;   // the HTTP status, 0 when the answer was not an error status
        AuthException(String code, String message, int status) { super(message); this.code = code; this.status = status; }
    }

    /** A way to prove the account: "password", "email_code", "totp", "phone_code", "backup_code"; for an e-mail code the address's ID and how Clerk shows it (j***@example.com) */
    static final class Factor {
        final String strategy, emailAddressId, shown;
        Factor(String strategy, String emailAddressId, String shown) { this.strategy = strategy; this.emailAddressId = emailAddressId; this.shown = shown; }
    }

    /** Where a sign-in attempt stands */
    static final class Step {
        final String id, status;
        final List<Factor> first, second;
        Step(String id, String status, List<Factor> first, List<Factor> second) { this.id = id; this.status = status; this.first = first; this.second = second; }
        boolean done() { return "complete".equals(status); }
        /** Clerk wants a second proof: a second factor, or a code because the device is new to the account (client trust) */
        boolean needsSecond() { return "needs_second_factor".equals(status) || "needs_client_trust".equals(status); }
        boolean needsFirst() { return "needs_first_factor".equals(status); }
        Factor first(String strategy) { for (Factor f : first) if (f.strategy.equals(strategy)) return f; return null; }
        Factor second(String strategy) { for (Factor f : second) if (f.strategy.equals(strategy)) return f; return null; }
    }

    private final EmuReady.Http http;
    private final Store store;
    private final java.util.function.LongSupplier clock;
    private String client, session, name;
    private String jwt;
    private long jwtUntil;

    EmuReadyAuth(EmuReady.Http http, Store store, java.util.function.LongSupplier clock) {
        this.http = http; this.store = store; this.clock = clock;
        String s = store.load();
        if (s != null && !s.isEmpty()) {
            try {
                Map<String, Object> m = Json.obj(Json.parse(s));
                if (m != null) { client = Json.str(m, "client"); session = Json.str(m, "session"); name = Json.str(m, "name"); }
            } catch (IllegalArgumentException ignored) { /* unreadable: signed out */ }
        }
    }

    synchronized boolean signedIn() { return session != null && client != null; }
    /** The account's name as the site shows it (set after sign-in, EmuReady.me), null when unknown */
    synchronized String name() { return name; }
    synchronized void name(String n) { name = n; keep(); }

    private void keep() {
        if (client == null && session == null) { store.save(null); return; }
        Map<String, Object> m = new LinkedHashMap<>();
        m.put("client", client); m.put("session", session); m.put("name", name);
        store.save(Json.write(m));
    }

    // ---- Clerk's Frontend API, native mode ----

    static String form(Map<String, String> f) {
        StringBuilder b = new StringBuilder();
        for (Map.Entry<String, String> e : f.entrySet()) {
            if (e.getValue() == null) continue;
            if (b.length() > 0) b.append('&');
            b.append(EmuReady.enc(e.getKey())).append('=').append(EmuReady.enc(e.getValue()));
        }
        return b.toString();
    }

    static Map<String, String> fields(String... kv) {
        Map<String, String> m = new LinkedHashMap<>();
        for (int k = 0; k + 1 < kv.length; k += 2) m.put(kv[k], kv[k + 1]);
        return m;
    }

    /** One call: native mode (?_is_native=true), the client token as Authorization once there is one, and the new one Clerk sends back kept */
    private synchronized Map<String, Object> call(String method, String path, Map<String, String> f) throws IOException {
        Map<String, String> h = new LinkedHashMap<>();
        h.put("Accept", "application/json");
        h.put("User-Agent", EmuReady.USER_AGENT);
        if (client != null) h.put("Authorization", client);
        String body = null;
        if (f != null) { h.put("Content-Type", "application/x-www-form-urlencoded"); body = form(f); }
        EmuReady.Response r = http.send(method, FAPI + path + (path.contains("?") ? "&" : "?") + "_is_native=true", h, body);
        String auth = r.headers.get("authorization");
        if (auth != null && !auth.isEmpty() && !auth.equals(client)) { client = auth; if (session != null) keep(); }
        Map<String, Object> m;
        try { m = Json.obj(Json.parse(r.body)); } catch (IllegalArgumentException e) { m = null; }
        if (m == null) throw new AuthException("http_" + r.code, "EmuReady's sign-in answered HTTP " + r.code, r.code);
        List<Object> errs = Json.list(m, "errors");
        if (!errs.isEmpty() || r.code >= 400) {
            Map<String, Object> e = errs.isEmpty() ? null : Json.obj(errs.get(0));
            String code = e == null ? "http_" + r.code : Json.str(e, "code");
            String msg = e == null ? null : Json.str(e, "long_message");
            if (msg == null && e != null) msg = Json.str(e, "message");
            throw new AuthException(code == null ? "http_" + r.code : code, msg == null ? "EmuReady's sign-in answered HTTP " + r.code : msg, r.code);
        }
        return m;
    }

    static List<Factor> factors(Map<String, Object> s, String key) {
        List<Factor> out = new ArrayList<>();
        for (Object o : Json.list(s, key)) {
            Map<String, Object> f = Json.obj(o);
            if (f != null && Json.str(f, "strategy") != null) out.add(new Factor(Json.str(f, "strategy"), Json.str(f, "email_address_id"), Json.str(f, "safe_identifier")));
        }
        return Collections.unmodifiableList(out);
    }

    /** The attempt in an answer ("response"); a finished one starts the session */
    private Step step(Map<String, Object> answer) throws AuthException {
        Map<String, Object> s = Json.obj(answer, "response");
        if (s == null || !"sign_in_attempt".equals(Json.str(s, "object"))) throw new AuthException("unexpected", "EmuReady's sign-in answered something unexpected", 0);
        Step st = new Step(Json.str(s, "id"), Json.str(s, "status"), factors(s, "supported_first_factors"), factors(s, "supported_second_factors"));
        if (st.done()) {
            String sid = Json.str(s, "created_session_id");
            if (sid == null) throw new AuthException("unexpected", "EmuReady's sign-in finished without a session", 0);
            synchronized (this) { session = sid; jwt = null; jwtUntil = 0; keep(); }
        }
        return st;
    }

    /** Starts a sign-in with an e-mail address or a user name; the answer says which proofs the account has */
    Step start(String identifier) throws IOException {
        synchronized (this) { if (session == null) client = null; }   // a fresh client for a fresh attempt
        return step(call("POST", "/v1/client/sign_ins", fields("identifier", identifier.trim())));
    }

    Step password(Step s, String password) throws IOException {
        return step(call("POST", "/v1/client/sign_ins/" + s.id + "/attempt_first_factor", fields("strategy", "password", "password", password)));
    }

    /** Has Clerk e-mail a code (first proof, or second when second is true) */
    Step sendCode(Step s, Factor f, boolean second) throws IOException {
        return step(call("POST", "/v1/client/sign_ins/" + s.id + (second ? "/prepare_second_factor" : "/prepare_first_factor"),
                fields("strategy", f.strategy, "email_address_id", f.emailAddressId)));
    }

    Step code(Step s, String strategy, String code, boolean second) throws IOException {
        return step(call("POST", "/v1/client/sign_ins/" + s.id + (second ? "/attempt_second_factor" : "/attempt_first_factor"), fields("strategy", strategy, "code", code.trim())));
    }

    /** The seconds-since-epoch expiry in a JWT's payload, 0 when it has none */
    static long expiry(String token) {
        String[] p = token == null ? new String[0] : token.split("\\.");
        if (p.length < 2) return 0;
        try {
            Map<String, Object> m = Json.obj(Json.parse(new String(Base64.getUrlDecoder().decode(p[1]), StandardCharsets.UTF_8)));
            return m == null ? 0 : Json.num(m, "exp");
        } catch (IllegalArgumentException e) { return 0; }
    }

    /** A session token for EmuReady's API, null when signed out. Clerk's answer that the session ended (signed out elsewhere, expired) signs out here too */
    @Override public String get() throws IOException {
        synchronized (this) {
            if (session == null || client == null) return null;
            if (jwt != null && clock.getAsLong() < jwtUntil) return jwt;
        }
        Map<String, Object> m;
        try { m = call("POST", "/v1/client/sessions/" + session + "/tokens", fields()); }
        catch (AuthException e) {
            if (e.status == 401 || e.status == 404) forget();   // the session is gone at Clerk: signed out here too
            throw e;
        }
        String t = Json.str(m, "jwt");
        if (t == null) throw new AuthException("unexpected", "EmuReady's sign-in gave no session token", 0);
        long exp = expiry(t);
        synchronized (this) { jwt = t; jwtUntil = exp > 0 ? exp * 1000 - 10_000 : clock.getAsLong() + 30_000; }
        return t;
    }

    /** Ends the session at Clerk (best effort) and forgets it here */
    void signOut() {
        String sid;
        synchronized (this) { sid = session; }
        if (sid != null) {
            try { call("POST", "/v1/client/sessions/" + sid + "/end", fields()); } catch (IOException ignored) { /* forgotten here either way */ }
        }
        forget();
    }

    synchronized void forget() { client = null; session = null; name = null; jwt = null; jwtUntil = 0; keep(); }
}
