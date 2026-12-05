package stroka.api;

import com.google.gson.JsonArray;
import com.google.gson.JsonElement;
import com.google.gson.JsonObject;
import com.google.gson.JsonParser;

import java.io.ByteArrayOutputStream;
import java.io.File;
import java.io.InputStream;
import java.io.OutputStream;
import java.net.HttpURLConnection;
import java.net.URL;
import java.net.URLEncoder;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.util.ArrayList;
import java.util.List;
import java.util.concurrent.CompletableFuture;
import java.util.concurrent.ExecutorService;
import java.util.concurrent.Executors;
import java.util.function.Supplier;

/**
 * API du launcher Stroka pour les mods Minecraft (Fabric, NeoForge, Forge…) et tout programme Java 8 ou plus.
 *
 * <p>Le launcher passe au jeu l'adresse de l'API et un jeton propres à la partie (variables d'environnement
 * {@code STROKA_API_URL} et {@code STROKA_API_TOKEN}). Hors du launcher, {@link #isAvailable()} vaut false et les
 * appels rendent null / false : le mod marche aussi sans lui.
 *
 * <p>Seule dépendance : Gson, déjà fourni par Minecraft. Copier ce fichier dans le mod (changer le paquet si besoin).
 *
 * <p>Les appels sont bloquants (délais courts) : depuis le fil du rendu ou du serveur, passer par les variantes
 * asynchrones ({@link #async(Supplier)}, {@link #setPresence}, {@link #notify}…).
 *
 * <pre>{@code
 * StrokaApi.async(StrokaApi::player).thenAccept(p -> { if (p != null) LOGGER.info("Joueur : {}", p.get("name")); });
 * StrokaApi.setPresence("En multijoueur", "play.monserveur.fr");
 * StrokaApi.notify("Succès débloqué : Diamant !", StrokaApi.Kind.SUCCESS);
 * }</pre>
 *
 * Référence complète : docs/API.md du dépôt StrokaLauncher.
 */
public final class StrokaApi {
    public static final String SDK_VERSION = "1.1.0";
    public static final int API_VERSION = 1;

    /** Genre de notification affichée dans le launcher */
    public enum Kind {
        INFO("info"), SUCCESS("success"), ERROR("error");

        final String id;

        Kind(String id) {
            this.id = id;
        }
    }

    /** Événement du launcher (voir {@link #listen(Listener)}) */
    public interface Listener {
        /**
         * @param type « player », « update », « games », « installed », « shutdown », « account », « friends »,
         *             « friend.request », « invite », « room », « room.message » (d'autres pourront s'ajouter)
         * @param data contenu de l'événement (jamais null)
         */
        void onEvent(String type, JsonObject data);
    }

    private static final String URL_ENV = System.getenv("STROKA_API_URL");
    private static final String TOKEN_ENV = System.getenv("STROKA_API_TOKEN");
    private static volatile String url = URL_ENV;
    private static volatile String token = TOKEN_ENV;
    private static volatile boolean dev;
    private static volatile String devGame = "";
    private static volatile boolean closed;

    private static final ExecutorService POOL = Executors.newSingleThreadExecutor(r -> {
        Thread t = new Thread(r, "Stroka API");
        t.setDaemon(true);
        return t;
    });

    private StrokaApi() {}

    // ---------- disponibilité ----------

    /** Le jeu peut parler au launcher (lancé par lui, ou {@link #useDevLauncher(String)} réussi) */
    public static boolean isAvailable() {
        return !closed && url != null && !url.isEmpty() && token != null && !token.isEmpty();
    }

    /** Lancé par le launcher (false : lancé depuis l'IDE avec {@link #useDevLauncher(String)}) */
    public static boolean isLaunchedByLauncher() {
        return isAvailable() && !dev;
    }

    /** Identifiant du pack ou du jeu dans le launcher (« stroka-smp »), "" hors du launcher */
    public static String gameId() {
        String g = System.getenv("STROKA_GAME");
        return g != null ? g : devGame;
    }

    /** Dossier d'installation du pack (STROKA_GAME_DIR), "" hors du launcher */
    public static String gameDir() {
        String d = System.getenv("STROKA_GAME_DIR");
        return d != null ? d : "";
    }

    /**
     * Développement (jeu lancé depuis l'IDE, launcher ouvert) : lit l'adresse et le jeton développeur dans
     * data/api.json du launcher. Sans effet si le jeu a été lancé par le launcher.
     *
     * @param game identifiant du pack ou du jeu à utiliser (comme dans Stroka Admin)
     * @return true si le launcher est joignable
     */
    public static boolean useDevLauncher(String game) {
        if (URL_ENV != null && TOKEN_ENV != null) return true;
        try {
            File f = new File(dataDir(), "api.json");
            JsonObject d = parse(new String(Files.readAllBytes(f.toPath()), StandardCharsets.UTF_8)).getAsJsonObject();
            url = d.get("url").getAsString();
            token = d.get("token").getAsString();
            dev = true;
            closed = false;
            devGame = game != null ? game : "";
            return info() != null;
        } catch (Exception e) {
            return false;
        }
    }

    // ---------- informations (bloquant) ----------

    /** {api, launcher, launcher_version, os, language, game, dev, capabilities[]} */
    public static JsonObject info() {
        return object(call("GET", "/v1/info", null));
    }

    /** Le launcher accepte cette fonction (« storage », « events »…) ? Utile face à un launcher plus ancien. */
    public static boolean hasCapability(String name) {
        JsonObject i = info();
        if (i == null || !i.has("capabilities")) return false;
        for (JsonElement c : i.getAsJsonArray("capabilities"))
            if (name.equals(c.getAsString())) return true;
        return false;
    }

    /** {logged_in, name, uuid, has_skin} — name et uuid seulement si logged_in */
    public static JsonObject player() {
        return object(call("GET", "/v1/player", null));
    }

    /** Skin du joueur (PNG 64x64), null sans compte */
    public static byte[] skinPng() {
        Response r = request("GET", "/v1/player/skin", null, 5000);
        return r != null && r.status == 200 ? r.body : null;
    }

    /** Ce pack / jeu : {slug, name, kind, version, revision, installed_revision, update_available, dir, running…} */
    public static JsonObject game() {
        return object(call("GET", "/v1/game", null));
    }

    /** Tous les packs et jeux du launcher */
    public static JsonArray games() {
        JsonObject o = object(call("GET", "/v1/games", null));
        return o != null && o.has("games") ? o.getAsJsonArray("games") : new JsonArray();
    }

    /** {game, available, installed_revision, latest_revision, version} */
    public static JsonObject update() {
        return object(call("GET", "/v1/update", null));
    }

    // ---------- launcher (asynchrone : ne bloque jamais le jeu) ----------

    /** Statut affiché dans le launcher pendant la partie (« En multijoueur », « play.monserveur.fr ») */
    public static CompletableFuture<Boolean> setPresence(String state, String details) {
        JsonObject b = new JsonObject();
        b.addProperty("state", state != null ? state : "");
        b.addProperty("details", details != null ? details : "");
        return async(() -> call("POST", "/v1/presence", b) != null);
    }

    public static CompletableFuture<Boolean> clearPresence() {
        return async(() -> call("DELETE", "/v1/presence", null) != null);
    }

    /** Notification dans le launcher */
    public static CompletableFuture<Boolean> notify(String message, Kind kind) {
        JsonObject b = new JsonObject();
        b.addProperty("message", message);
        b.addProperty("kind", (kind != null ? kind : Kind.INFO).id);
        return async(() -> call("POST", "/v1/notify", b) != null);
    }

    /** Ramène le launcher au premier plan */
    public static CompletableFuture<Boolean> showLauncher() {
        return async(() -> call("POST", "/v1/launcher/show", new JsonObject()) != null);
    }

    /** Ouvre la liste d'amis du launcher (connexion au compte Stroka, ajout d'amis…) */
    public static CompletableFuture<Boolean> openFriends() {
        JsonObject b = new JsonObject();
        b.addProperty("page", "friends");
        return async(() -> call("POST", "/v1/launcher/show", b) != null);
    }

    // ---------- compte Stroka et amis (bloquant) ----------
    // Le launcher garde la session et parle au serveur : le mod ne voit jamais l'e-mail ni le mot de passe.
    // Sans compte Stroka connecté, ces appels rendent null / false et lastErrorCode() vaut « not_logged_in ».

    /** {logged_in, id, username, display_name, status, online} — id… seulement si logged_in */
    public static JsonObject account() {
        return object(call("GET", "/v1/account", null));
    }

    /**
     * {friends, incoming, outgoing}. Un ami : {id, username, display_name, status (online, busy, offline), game,
     * game_name, state, details, room: {id, game, members, max_members, joinable} ou null}
     */
    public static JsonObject friends() {
        return object(call("GET", "/v1/friends", null));
    }

    /** Demande d'ami par pseudo : « sent », « accepted » (il nous avait déjà demandé), null si erreur */
    public static String sendFriendRequest(String username) {
        JsonObject b = new JsonObject();
        b.addProperty("username", username);
        return str(object(call("POST", "/v1/friends/request", b)), "result");
    }

    public static boolean acceptFriend(String userId) {
        return call("POST", "/v1/friends/accept", idBody(userId)) != null;
    }

    /** Refuse une demande reçue ou annule une demande envoyée */
    public static boolean declineFriend(String userId) {
        return call("POST", "/v1/friends/decline", idBody(userId)) != null;
    }

    public static boolean removeFriend(String userId) {
        return call("DELETE", "/v1/friends/" + enc(userId), null) != null;
    }

    // ---------- rooms (groupe de joueurs de CE pack / jeu ; bloquant) ----------
    // Room : {id, code, game, host, is_host, join, max_members, state, data, members: [{id, username, display_name,
    // host, ready, data, joined_at}]}. La room se quitte quand le jeu se ferme.

    /** Room du joueur dans ce pack / jeu, null sans room */
    public static JsonObject room() {
        return obj(object(call("GET", "/v1/room", null)), "room");
    }

    /** Le jeu a été lancé pour rejoindre une room (invitation acceptée dans le launcher) : son identifiant, sinon null */
    public static String launchRoomId() {
        String id = System.getenv("STROKA_ROOM");
        return id != null && !id.isEmpty() ? id : null;
    }

    /**
     * Crée une room (quitte l'actuelle). options : {join: "friends" (défaut) | "invite" | "code" | "closed",
     * max_members: 2 à 64 (8), data: {...}} ; null : réglages par défaut
     */
    public static JsonObject createRoom(JsonObject options) {
        return obj(object(call("POST", "/v1/room", options != null ? options : new JsonObject())), "room");
    }

    public static JsonObject joinRoom(String roomId) {
        return obj(object(call("POST", "/v1/room/join", idBody(roomId))), "room");
    }

    /** Rejoint avec le code à 6 caractères de la room (« K7M2QX ») */
    public static JsonObject joinRoomByCode(String code) {
        JsonObject b = new JsonObject();
        b.addProperty("code", code);
        return obj(object(call("POST", "/v1/room/join", b)), "room");
    }

    public static boolean leaveRoom() {
        return call("POST", "/v1/room/leave", new JsonObject()) != null;
    }

    /** Hôte seulement : {join, max_members, state: "lobby" | "playing", data: {...}} (data fusionné, clé à null retirée) */
    public static JsonObject updateRoom(JsonObject changes) {
        return obj(object(call("PATCH", "/v1/room", changes)), "room");
    }

    /** Ma place dans la room : {ready: bool, data: {...}} */
    public static JsonObject setRoomMember(JsonObject changes) {
        return obj(object(call("PATCH", "/v1/room/me", changes)), "room");
    }

    public static JsonObject setReady(boolean ready) {
        JsonObject b = new JsonObject();
        b.addProperty("ready", ready);
        return setRoomMember(b);
    }

    /** Invite un ami dans la room (à créer d'abord) : identifiant de l'invitation, null si erreur */
    public static String inviteFriend(String userId) {
        return str(object(call("POST", "/v1/room/invite", idBody(userId))), "invite");
    }

    /** Hôte seulement */
    public static boolean kickMember(String userId) {
        return call("POST", "/v1/room/kick", idBody(userId)) != null;
    }

    /** Hôte seulement : donne le rôle d'hôte à un autre membre */
    public static boolean transferHost(String userId) {
        return call("POST", "/v1/room/host", idBody(userId)) != null;
    }

    /** Message à la room (to : un membre pour un message privé, sinon null). text : 500 caractères ; data : 4 Ko ou null */
    public static boolean sendRoomMessage(String text, JsonElement data, String to) {
        JsonObject b = new JsonObject();
        b.addProperty("text", text != null ? text : "");
        if (data != null) b.add("data", data);
        if (to != null) b.addProperty("to", to);
        return call("POST", "/v1/room/messages", b) != null;
    }

    /** Invitations reçues pour ce pack / jeu : [{id, room, game, from: {id, username, display_name}, members, …}] */
    public static JsonArray invites() {
        JsonObject o = object(call("GET", "/v1/invites", null));
        return o != null && o.has("invites") ? o.getAsJsonArray("invites") : new JsonArray();
    }

    /** Accepte une invitation : la room rejointe, null si erreur (room pleine, expirée…) */
    public static JsonObject acceptInvite(String inviteId) {
        return obj(object(call("POST", "/v1/invites/" + enc(inviteId) + "/accept", new JsonObject())), "room");
    }

    public static boolean declineInvite(String inviteId) {
        return call("POST", "/v1/invites/" + enc(inviteId) + "/decline", new JsonObject()) != null;
    }

    /** Code de la dernière erreur de ce fil (« not_logged_in », « room_full »… voir docs/API.md), "" sinon */
    public static String lastErrorCode() {
        return LAST_ERROR.get()[0];
    }

    /** Message lisible (français) de la dernière erreur de ce fil */
    public static String lastError() {
        return LAST_ERROR.get()[1];
    }

    // ---------- stockage (gardé par le launcher, propre au pack / jeu et à cet ordinateur ; bloquant) ----------

    /** Valeur enregistrée sous key, null si elle n'existe pas. Clé : 1 à 64 caractères a-z A-Z 0-9 - _ . */
    public static JsonElement storageGet(String key) {
        JsonObject o = object(call("GET", "/v1/storage/" + enc(key), null));
        return o != null ? o.get("value") : null;
    }

    /** 64 Ko par valeur, 1 Mo par pack / jeu */
    public static boolean storageSet(String key, JsonElement value) {
        return call("PUT", "/v1/storage/" + enc(key), value) != null;
    }

    public static boolean storageDelete(String key) {
        return call("DELETE", "/v1/storage/" + enc(key), null) != null;
    }

    public static List<String> storageKeys() {
        List<String> out = new ArrayList<>();
        JsonObject o = object(call("GET", "/v1/storage", null));
        if (o != null && o.has("keys"))
            for (JsonElement k : o.getAsJsonArray("keys")) out.add(k.getAsString());
        return out;
    }

    // ---------- événements ----------

    /**
     * Écoute les événements du launcher dans un fil de fond (le listener y est appelé : repasser sur le fil du jeu
     * avant de toucher au monde, ex. {@code MinecraftClient.getInstance().execute(…)}). S'arrête à « shutdown ».
     */
    public static void listen(Listener listener) {
        if (!isAvailable()) return;
        Thread t = new Thread(() -> {
            long since = -1;
            int failures = 0;
            while (isAvailable()) {
                Response r = request("GET", "/v1/events?timeout=25" + (since >= 0 ? "&since=" + since : ""), null, 35000);
                JsonObject o = r != null && r.status == 200 ? object(r.json()) : null;
                if (o == null) {
                    sleep(Math.min(2000L * ++failures, 15000L));
                    continue;
                }
                failures = 0;
                if (o.has("next")) since = o.get("next").getAsLong();
                for (JsonElement e : o.getAsJsonArray("events")) {
                    JsonObject ev = e.getAsJsonObject();
                    String type = ev.get("type").getAsString();
                    JsonObject data = ev.has("data") && ev.get("data").isJsonObject() ? ev.getAsJsonObject("data") : new JsonObject();
                    if ("shutdown".equals(type)) closed = true; // jetons caducs
                    try {
                        listener.onEvent(type, data);
                    } catch (RuntimeException ex) {
                        // une erreur du mod n'arrête pas l'écoute
                    }
                }
            }
        }, "Stroka API events");
        t.setDaemon(true);
        t.start();
    }

    /** Exécute un appel bloquant dans le fil de l'API */
    public static <T> CompletableFuture<T> async(Supplier<T> call) {
        return CompletableFuture.supplyAsync(call, POOL);
    }

    // ---------- HTTP ----------

    private static final class Response {
        int status;
        byte[] body;

        JsonElement json() {
            try {
                return body.length > 0 ? parse(new String(body, StandardCharsets.UTF_8)) : null;
            } catch (RuntimeException e) {
                return null;
            }
        }
    }

    private static final ThreadLocal<String[]> LAST_ERROR = ThreadLocal.withInitial(() -> new String[] {"", ""});

    /** Réponse JSON d'un appel réussi (2xx) ; null en cas d'erreur ou sans launcher (voir lastErrorCode()) */
    private static JsonElement call(String method, String path, JsonElement body) {
        String[] err = LAST_ERROR.get();
        err[0] = err[1] = "";
        Response r = request(method, path, body, 8000);
        if (r == null) {
            err[0] = "unavailable";
            err[1] = "launcher Stroka absent ou injoignable";
            return null;
        }
        if (r.status < 200 || r.status >= 300) {
            JsonObject o = object(r.json());
            JsonObject e = o != null && o.has("error") && o.get("error").isJsonObject() ? o.getAsJsonObject("error") : null;
            err[0] = e != null && e.has("code") ? e.get("code").getAsString() : "http_" + r.status;
            err[1] = e != null && e.has("message") ? e.get("message").getAsString() : "erreur " + r.status;
            return null;
        }
        JsonElement j = r.json();
        return j != null ? j : new JsonObject();
    }

    private static Response request(String method, String path, JsonElement body, int readTimeout) {
        if (!isAvailable()) return null;
        HttpURLConnection c = null;
        try {
            String g = gameId();
            if (dev && !g.isEmpty()) path += (path.contains("?") ? "&" : "?") + "game=" + enc(g);
            c = (HttpURLConnection) new URL(url + path).openConnection();
            if ("PATCH".equals(method)) { // HttpURLConnection ne connaît pas PATCH : le launcher accepte cet en-tête
                c.setRequestMethod("POST");
                c.setRequestProperty("X-HTTP-Method-Override", "PATCH");
            } else {
                c.setRequestMethod(method);
            }
            c.setConnectTimeout(2000);
            c.setReadTimeout(readTimeout);
            c.setUseCaches(false);
            c.setRequestProperty("Authorization", "Bearer " + token);
            c.setRequestProperty("Accept", "application/json");
            if (body != null) {
                byte[] b = body.toString().getBytes(StandardCharsets.UTF_8);
                c.setDoOutput(true);
                c.setRequestProperty("Content-Type", "application/json; charset=utf-8");
                c.setFixedLengthStreamingMode(b.length);
                try (OutputStream out = c.getOutputStream()) {
                    out.write(b);
                }
            }
            Response r = new Response();
            r.status = c.getResponseCode();
            InputStream in = r.status >= 400 ? c.getErrorStream() : c.getInputStream();
            ByteArrayOutputStream buf = new ByteArrayOutputStream();
            if (in != null) {
                try (InputStream i = in) {
                    byte[] chunk = new byte[8192];
                    int n;
                    while ((n = i.read(chunk)) > 0) buf.write(chunk, 0, n);
                }
            }
            r.body = buf.toByteArray();
            return r;
        } catch (Exception e) {
            return null;
        } finally {
            if (c != null) c.disconnect();
        }
    }

    @SuppressWarnings("deprecation") // JsonParser.parseString n'existe pas dans le Gson des vieux Minecraft
    private static JsonElement parse(String s) {
        return new JsonParser().parse(s);
    }

    private static JsonObject object(JsonElement e) {
        return e != null && e.isJsonObject() ? e.getAsJsonObject() : null;
    }

    private static JsonObject obj(JsonObject o, String key) {
        return o != null && o.has(key) && o.get(key).isJsonObject() ? o.getAsJsonObject(key) : null;
    }

    private static String str(JsonObject o, String key) {
        return o != null && o.has(key) && o.get(key).isJsonPrimitive() ? o.get(key).getAsString() : null;
    }

    private static JsonObject idBody(String id) {
        JsonObject b = new JsonObject();
        b.addProperty("id", id);
        return b;
    }

    private static String enc(String s) {
        try {
            return URLEncoder.encode(s, "UTF-8").replace("+", "%20");
        } catch (Exception e) {
            return s;
        }
    }

    private static void sleep(long ms) {
        try {
            Thread.sleep(ms);
        } catch (InterruptedException e) {
            Thread.currentThread().interrupt();
        }
    }

    /** Dossier de données du launcher (STROKA_HOME, sinon celui du système) */
    private static File dataDir() {
        String custom = System.getenv("STROKA_HOME");
        if (custom != null && !custom.isEmpty()) return new File(custom);
        String os = System.getProperty("os.name", "").toLowerCase();
        String home = System.getProperty("user.home");
        if (os.contains("win")) return new File(System.getenv("APPDATA"), "StrokaLauncher");
        if (os.contains("mac")) return new File(home, "Library/Application Support/StrokaLauncher");
        String xdg = System.getenv("XDG_DATA_HOME");
        return new File(xdg != null && !xdg.isEmpty() ? xdg : home + "/.local/share", "StrokaLauncher");
    }
}
