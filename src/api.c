/* API locale du launcher (voir api.h et docs/API.md) */

#include "api.h"

#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>
#include <unistd.h>

#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
typedef SOCKET sock_t;
#define BAD_SOCK INVALID_SOCKET
#define sock_close closesocket
#else
#include <arpa/inet.h>
#include <netinet/in.h>
#include <signal.h>
#include <sys/socket.h>
#include <sys/time.h>
typedef int sock_t;
#define BAD_SOCK (-1)
#define sock_close close
#endif

#include "../third_party/cjson/cJSON.h"
#include "config.h"
#include "social.h"
#include "sync.h"

#define MAX_CLIENTS 32
#define MAX_SESSIONS 16
#define MAX_HEADER (16 << 10)
#define MAX_BODY (256 << 10)
#define MAX_VALUE (64 << 10)     /* une valeur du stockage */
#define MAX_STORE (1 << 20)      /* stockage d'un jeu */
#define MAX_EVENTS 128
#define MAX_UI 16

#if defined(_WIN32)
#define OS_ID "windows"
#elif defined(__APPLE__)
#define OS_ID "macos"
#else
#define OS_ID "linux"
#endif

/* ---------- état ---------- */

typedef struct {
    char token[65];
    char slug[64];
    char state[128], details[128]; /* statut envoyé par le jeu */
    long long opened;              /* heure d'ouverture (secondes) */
    int used;
} session;

typedef struct {
    long long id;
    char type[24];
    char game[64]; /* jeu concerné ("" : tous) : les événements d'une room ne vont qu'au jeu de cette room */
    char *data;    /* JSON */
} event;

static struct {
    pthread_mutex_t mu;
    pthread_cond_t cv;
    int running, port, clients;
    char url[64];
    char dev_token[65];
    char player_name[64], player_uuid[64];
    unsigned char *skin;
    size_t skin_len;
    cJSON *games; /* tableau : un objet par pack / jeu */
    char selected[64];
    session sessions[MAX_SESSIONS];
    event events[MAX_EVENTS];
    long long last_event;
    api_ui_msg ui[MAX_UI];
    int ui_head, ui_n;
} A = {.mu = PTHREAD_MUTEX_INITIALIZER, .cv = PTHREAD_COND_INITIALIZER};

static pthread_mutex_t g_store_mu = PTHREAD_MUTEX_INITIALIZER;

static void hex_token(char out[65]) {
    unsigned char b[32];
    random_bytes(b, sizeof b);
    for (int i = 0; i < 32; i++) snprintf(out + 2 * i, 3, "%02x", b[i]);
}

/* comparaison en temps constant (jetons) */
static int same_token(const char *a, const char *b) {
    size_t la = strlen(a), lb = strlen(b);
    unsigned char d = (unsigned char)(la != lb);
    for (size_t i = 0; i < la && i < lb; i++) d |= (unsigned char)(a[i] ^ b[i]);
    return la == 64 && d == 0;
}

/* événement pour les jeux en attente (verrou tenu). data : JSON (copié) ; game : jeu concerné (NULL : tous) */
static void push_event_game_locked(const char *type, const char *game, const char *data) {
    event *e = &A.events[(A.last_event) % MAX_EVENTS];
    free(e->data);
    e->id = ++A.last_event;
    snprintf(e->type, sizeof e->type, "%s", type);
    snprintf(e->game, sizeof e->game, "%s", game ? game : "");
    e->data = xstrdup(data ? data : "{}");
    pthread_cond_broadcast(&A.cv);
}

static void push_event_locked(const char *type, const char *data) { push_event_game_locked(type, NULL, data); }

static void push_event(const char *type, cJSON *data) {
    char *s = data ? cJSON_PrintUnformatted(data) : NULL;
    pthread_mutex_lock(&A.mu);
    push_event_locked(type, s);
    pthread_mutex_unlock(&A.mu);
    free(s);
    cJSON_Delete(data);
}

void api_social_event(const char *type, const char *game, cJSON *data) {
    char *s = data ? cJSON_PrintUnformatted(data) : NULL;
    pthread_mutex_lock(&A.mu);
    if (A.running) push_event_game_locked(type, game && *game ? game : NULL, s);
    pthread_mutex_unlock(&A.mu);
    free(s);
    cJSON_Delete(data);
}

static void push_ui(int type, int kind, const char *game, const char *text) {
    pthread_mutex_lock(&A.mu);
    if (A.ui_n < MAX_UI) {
        api_ui_msg *m = &A.ui[(A.ui_head + A.ui_n++) % MAX_UI];
        memset(m, 0, sizeof *m);
        m->type = type;
        m->kind = kind;
        snprintf(m->game, sizeof m->game, "%s", game ? game : "");
        snprintf(m->text, sizeof m->text, "%s", text ? text : "");
    }
    pthread_mutex_unlock(&A.mu);
}

int api_poll_ui(api_ui_msg *out) {
    pthread_mutex_lock(&A.mu);
    int got = A.ui_n > 0;
    if (got) {
        *out = A.ui[A.ui_head];
        A.ui_head = (A.ui_head + 1) % MAX_UI;
        A.ui_n--;
    }
    pthread_mutex_unlock(&A.mu);
    return got;
}

void api_presence(const char *slug, char *state, size_t n, char *details, size_t m) {
    state[0] = details[0] = '\0';
    pthread_mutex_lock(&A.mu);
    long long best = -1;
    for (int i = 0; i < MAX_SESSIONS; i++) {
        session *s = &A.sessions[i];
        if (!s->used || (slug && strcmp(s->slug, slug) != 0) || s->opened < best) continue;
        best = s->opened;
        snprintf(state, n, "%s", s->state);
        snprintf(details, m, "%s", s->details);
    }
    pthread_mutex_unlock(&A.mu);
}

int api_running_game(char *slug, size_t n, char *name, size_t nn, char *state, size_t sn, char *details, size_t dn) {
    pthread_mutex_lock(&A.mu);
    const session *best = NULL;
    for (int i = 0; i < MAX_SESSIONS; i++)
        if (A.sessions[i].used && (!best || A.sessions[i].opened >= best->opened)) best = &A.sessions[i];
    if (best) {
        if (slug && n) snprintf(slug, n, "%s", best->slug);
        if (state && sn) snprintf(state, sn, "%s", best->state);
        if (details && dn) snprintf(details, dn, "%s", best->details);
        if (name && nn) {
            const cJSON *g;
            snprintf(name, nn, "%s", best->slug);
            cJSON_ArrayForEach(g, A.games) {
                const char *gs = cJSON_GetStringValue(cJSON_GetObjectItem(g, "slug"));
                if (gs && strcmp(gs, best->slug) == 0) snprintf(name, nn, "%s", cJSON_GetStringValue(cJSON_GetObjectItem(g, "name")));
            }
        }
    }
    pthread_mutex_unlock(&A.mu);
    return best != NULL;
}

int api_game_name(const char *slug, char *out, size_t n) {
    int found = 0;
    pthread_mutex_lock(&A.mu);
    const cJSON *g;
    cJSON_ArrayForEach(g, A.games) {
        const char *gs = cJSON_GetStringValue(cJSON_GetObjectItem(g, "slug"));
        if (gs && slug && strcmp(gs, slug) == 0) {
            snprintf(out, n, "%s", cJSON_GetStringValue(cJSON_GetObjectItem(g, "name")));
            found = 1;
        }
    }
    pthread_mutex_unlock(&A.mu);
    return found ? 0 : -1;
}

const char *api_url(void) { return A.running ? A.url : ""; }
const char *api_dev_token(void) { return A.running ? A.dev_token : ""; }

/* ---------- état publié par le launcher ---------- */

static cJSON *player_json_locked(void) {
    cJSON *o = cJSON_CreateObject();
    int logged = A.player_name[0] != '\0';
    cJSON_AddBoolToObject(o, "logged_in", logged);
    if (logged) {
        cJSON_AddStringToObject(o, "name", A.player_name);
        cJSON_AddStringToObject(o, "uuid", A.player_uuid);
        cJSON_AddBoolToObject(o, "has_skin", A.skin != NULL);
    }
    return o;
}

void api_set_player(const char *name, const char *uuid) {
    name = name ? name : "";
    uuid = uuid ? uuid : "";
    pthread_mutex_lock(&A.mu);
    int changed = strcmp(A.player_name, name) != 0 || strcmp(A.player_uuid, uuid) != 0;
    if (changed) {
        snprintf(A.player_name, sizeof A.player_name, "%s", name);
        snprintf(A.player_uuid, sizeof A.player_uuid, "%s", uuid);
        free(A.skin); /* skin de l'ancien compte */
        A.skin = NULL;
        A.skin_len = 0;
    }
    cJSON *pj = changed ? player_json_locked() : NULL;
    pthread_mutex_unlock(&A.mu);
    if (changed) push_event("player", pj);
}

void api_set_skin(const void *png, size_t len) {
    pthread_mutex_lock(&A.mu);
    free(A.skin);
    A.skin = NULL;
    A.skin_len = 0;
    if (png && len) {
        A.skin = malloc(len);
        memcpy(A.skin, png, len);
        A.skin_len = len;
    }
    cJSON *pj = player_json_locked();
    pthread_mutex_unlock(&A.mu);
    push_event("player", pj);
}

void api_set_selected(const char *slug) {
    pthread_mutex_lock(&A.mu);
    snprintf(A.selected, sizeof A.selected, "%s", slug ? slug : "");
    pthread_mutex_unlock(&A.mu);
}

static cJSON *game_json(const pack *p) {
    cJSON *o = cJSON_CreateObject();
    int game = pack_is_game(p);
    cJSON_AddStringToObject(o, "slug", p->slug);
    cJSON_AddStringToObject(o, "name", p->name);
    cJSON_AddStringToObject(o, "kind", game ? "game" : "minecraft");
    cJSON_AddStringToObject(o, "description", p->description);
    if (game) {
        cJSON_AddStringToObject(o, "version", p->game_version);
        int n = 0;
        long long size = pack_game_size(p, game_os_current(), &n);
        cJSON_AddBoolToObject(o, "available", n > 0); /* fichiers pour ce système */
        cJSON_AddNumberToObject(o, "size", (double)size);
    } else {
        cJSON_AddStringToObject(o, "version", p->mc_version);
        cJSON_AddStringToObject(o, "minecraft", p->mc_version);
        cJSON_AddStringToObject(o, "loader", p->loader);
        if (strcmp(p->loader, "vanilla") != 0) cJSON_AddStringToObject(o, "loader_version", p->loader_version);
        if (p->server_address[0]) cJSON_AddStringToObject(o, "server", p->server_address);
        cJSON_AddBoolToObject(o, "available", 1);
    }
    cJSON_AddBoolToObject(o, "local", p->local);
    cJSON_AddBoolToObject(o, "private", p->access_key[0] != '\0');
    cJSON_AddNumberToObject(o, "revision", p->revision);
    char *dir = pack_instance_dir(p);
    int inst = pack_installed_revision(dir);
    cJSON_AddBoolToObject(o, "installed", p->local || inst >= 0);
    cJSON_AddNumberToObject(o, "installed_revision", p->local ? p->revision : inst);
    cJSON_AddBoolToObject(o, "update_available", !p->local && inst >= 0 && inst != p->revision);
    cJSON_AddStringToObject(o, "dir", dir);
    free(dir);
    if (p->logo_url[0] && strncmp(p->logo_url, "preset:", 7) != 0) cJSON_AddStringToObject(o, "logo_url", p->logo_url);
    if (p->banner_url[0]) cJSON_AddStringToObject(o, "banner_url", p->banner_url);
    return o;
}

static const cJSON *find_game_locked(const char *slug) {
    const cJSON *g;
    cJSON_ArrayForEach(g, A.games) {
        const char *s = cJSON_GetStringValue(cJSON_GetObjectItem(g, "slug"));
        if (s && slug && strcmp(s, slug) == 0) return g;
    }
    return NULL;
}

void api_set_packs(const pack_list *l) {
    cJSON *arr = cJSON_CreateArray();
    for (int i = 0; l && i < l->n; i++) cJSON_AddItemToArray(arr, game_json(&l->v[i]));

    pthread_mutex_lock(&A.mu);
    cJSON *old = A.games;
    A.games = arr;
    /* nouvelles révisions (mise à jour publiée) et liste changée : événements pour les jeux */
    int list_changed = cJSON_GetArraySize(old) != cJSON_GetArraySize(arr);
    const cJSON *g;
    cJSON_ArrayForEach(g, arr) {
        const char *slug = cJSON_GetStringValue(cJSON_GetObjectItem(g, "slug"));
        const cJSON *og = NULL, *e;
        cJSON_ArrayForEach(e, old) {
            const char *s = cJSON_GetStringValue(cJSON_GetObjectItem(e, "slug"));
            if (s && slug && strcmp(s, slug) == 0) og = e;
        }
        if (!og) {
            list_changed = 1;
            continue;
        }
        int rev = cJSON_GetObjectItem(g, "revision")->valueint, orev = cJSON_GetObjectItem(og, "revision")->valueint;
        int upd = cJSON_IsTrue(cJSON_GetObjectItem(g, "update_available"));
        int oupd = cJSON_IsTrue(cJSON_GetObjectItem(og, "update_available"));
        if (rev != orev || upd != oupd) {
            cJSON *d = cJSON_CreateObject();
            cJSON_AddStringToObject(d, "game", slug);
            cJSON_AddNumberToObject(d, "revision", rev);
            cJSON_AddBoolToObject(d, "update_available", upd);
            const char *v = cJSON_GetStringValue(cJSON_GetObjectItem(g, "version"));
            cJSON_AddStringToObject(d, "version", v ? v : "");
            char *s = cJSON_PrintUnformatted(d);
            cJSON_Delete(d);
            push_event_locked("update", s);
            free(s);
        }
    }
    if (old && list_changed) push_event_locked("games", "{}");
    pthread_mutex_unlock(&A.mu);
    cJSON_Delete(old);
}

void api_pack_installed(const pack *p) {
    cJSON *fresh = game_json(p);
    pthread_mutex_lock(&A.mu);
    int i = 0, found = -1;
    const cJSON *g;
    cJSON_ArrayForEach(g, A.games) {
        const char *s = cJSON_GetStringValue(cJSON_GetObjectItem(g, "slug"));
        if (s && strcmp(s, p->slug) == 0) found = i;
        i++;
    }
    if (found >= 0) {
        cJSON_ReplaceItemInArray(A.games, found, fresh);
        fresh = NULL;
        cJSON *d = cJSON_CreateObject();
        cJSON_AddStringToObject(d, "game", p->slug);
        cJSON_AddNumberToObject(d, "revision", p->revision);
        char *s = cJSON_PrintUnformatted(d);
        cJSON_Delete(d);
        push_event_locked("installed", s);
        free(s);
    }
    pthread_mutex_unlock(&A.mu);
    cJSON_Delete(fresh);
}

/* ---------- parties ---------- */

int api_session_open(const pack *p, char *token, size_t n) {
    if (!A.running || n < 65) return -1;
    pthread_mutex_lock(&A.mu);
    int k = -1;
    long long oldest = 0;
    for (int i = 0; i < MAX_SESSIONS; i++) {
        if (!A.sessions[i].used) {
            k = i;
            break;
        }
        if (k < 0 || A.sessions[i].opened < oldest) k = i, oldest = A.sessions[i].opened;
    }
    session *s = &A.sessions[k];
    memset(s, 0, sizeof *s);
    hex_token(s->token);
    snprintf(s->slug, sizeof s->slug, "%s", p->slug);
    s->opened = (long long)time(NULL);
    s->used = 1;
    snprintf(token, n, "%s", s->token);
    pthread_mutex_unlock(&A.mu);
    return 0;
}

void api_session_close(const char *token) {
    if (!token || !*token) return;
    char slug[64] = "";
    pthread_mutex_lock(&A.mu);
    for (int i = 0; i < MAX_SESSIONS; i++)
        if (A.sessions[i].used && strcmp(A.sessions[i].token, token) == 0) {
            snprintf(slug, sizeof slug, "%s", A.sessions[i].slug);
            memset(&A.sessions[i], 0, sizeof A.sessions[i]);
        }
    int still = 0; /* une autre partie du même jeu continue */
    for (int i = 0; i < MAX_SESSIONS; i++)
        if (A.sessions[i].used && strcmp(A.sessions[i].slug, slug) == 0) still = 1;
    pthread_mutex_unlock(&A.mu);
    if (slug[0] && !still) social_game_closed(slug); /* la room suit la partie : le jeu fermé, on la quitte */
}

void api_session_env(const char *token, const pack *p, const char *game_dir, strvec *out) {
    if (!A.running || !token || !*token) return;
    sv_push_owned(out, xasprintf("STROKA_API_URL=%s", A.url));
    sv_push_owned(out, xasprintf("STROKA_API_TOKEN=%s", token));
    sv_push_owned(out, xasprintf("STROKA_API_VERSION=%d", API_VERSION));
    sv_push_owned(out, xasprintf("STROKA_GAME=%s", p->slug));
    if (game_dir) sv_push_owned(out, xasprintf("STROKA_GAME_DIR=%s", game_dir));
    sv_push_owned(out, xasprintf("STROKA_LAUNCHER_VERSION=%s", LAUNCHER_VERSION));
    char room[64], game[64]; /* lancé pour rejoindre une room (invitation acceptée dans le launcher) */
    if (social_room(room, sizeof room, game, sizeof game) && strcmp(game, p->slug) == 0) sv_push_owned(out, xasprintf("STROKA_ROOM=%s", room));
}

/* ---------- requêtes ---------- */

typedef struct {
    sock_t s;
    char method[8];
    char path[512];  /* sans la requête */
    char query[512];
    char host[128], origin[256], auth[160];
    char *body;
    size_t body_len;
    /* appelant */
    int dev;          /* jeton développeur */
    char slug[64];    /* jeu appelant ("" : aucun) */
    char token[65];
} req;

static int send_all(sock_t s, const char *p, size_t n) {
    while (n > 0) {
        int k = send(s, p, (int)(n > 65536 ? 65536 : n), 0);
        if (k <= 0) return -1;
        p += k;
        n -= (size_t)k;
    }
    return 0;
}

static void send_raw(req *r, int status, const char *ctype, const void *body, size_t len) {
    const char *reason = status == 200 ? "OK" : status == 204 ? "No Content" : status == 400 ? "Bad Request" : status == 401 ? "Unauthorized"
                       : status == 403 ? "Forbidden" : status == 404 ? "Not Found" : status == 405 ? "Method Not Allowed"
                       : status == 409 ? "Conflict" : status == 413 ? "Payload Too Large" : status == 429 ? "Too Many Requests"
                       : status == 502 ? "Bad Gateway" : "Internal Server Error";
    char h[320];
    snprintf(h, sizeof h,
             "HTTP/1.1 %d %s\r\nContent-Type: %s\r\nContent-Length: %zu\r\nCache-Control: no-store\r\nConnection: close\r\n"
             "X-Stroka-Api: %d\r\n\r\n",
             status, reason, ctype, len, API_VERSION);
    if (send_all(r->s, h, strlen(h)) == 0 && len) send_all(r->s, body, len);
}

static void send_json(req *r, int status, cJSON *j) {
    char *s = cJSON_PrintUnformatted(j);
    send_raw(r, status, "application/json; charset=utf-8", s, strlen(s));
    free(s);
    cJSON_Delete(j);
}

static void send_error(req *r, int status, const char *code, const char *msg) {
    cJSON *j = cJSON_CreateObject();
    cJSON *e = cJSON_AddObjectToObject(j, "error");
    cJSON_AddStringToObject(e, "code", code);
    cJSON_AddStringToObject(e, "message", msg);
    send_json(r, status, j);
}

static void send_ok(req *r) {
    cJSON *j = cJSON_CreateObject();
    cJSON_AddBoolToObject(j, "ok", 1);
    send_json(r, 200, j);
}

/* paramètre de la requête (?a=1&b=2), "" s'il est absent */
static void query_param(const req *r, const char *name, char *out, size_t n) {
    out[0] = '\0';
    size_t nl = strlen(name);
    for (const char *p = r->query; *p;) {
        const char *amp = strchr(p, '&');
        size_t len = amp ? (size_t)(amp - p) : strlen(p);
        if (len > nl && strncmp(p, name, nl) == 0 && p[nl] == '=') {
            size_t vl = len - nl - 1;
            if (vl >= n) vl = n - 1;
            memcpy(out, p + nl + 1, vl);
            out[vl] = '\0';
            return;
        }
        p += len + (amp ? 1 : 0);
        if (!amp) break;
    }
}

static int slug_ok(const char *s) {
    if (!*s || strlen(s) > 48) return 0;
    for (; *s; s++)
        if (!((*s >= 'a' && *s <= 'z') || (*s >= '0' && *s <= '9') || *s == '-')) return 0;
    return 1;
}

static int key_ok(const char *s) {
    size_t n = strlen(s);
    if (n == 0 || n > 64 || s[0] == '.') return 0;
    for (; *s; s++)
        if (!((*s >= 'a' && *s <= 'z') || (*s >= 'A' && *s <= 'Z') || (*s >= '0' && *s <= '9') || *s == '-' || *s == '_' || *s == '.'))
            return 0;
    return 1;
}

/* Hôte local seulement (protection contre le « DNS rebinding » d'une page web) */
static int host_ok(const char *host) {
    const char *names[] = {"127.0.0.1", "localhost", "[::1]"};
    for (int i = 0; i < 3; i++) {
        size_t n = strlen(names[i]);
        if (strncasecmp(host, names[i], n) == 0 && (host[n] == '\0' || host[n] == ':')) return 1;
    }
    return 0;
}

/* Identifie l'appelant ; 0 si le jeton est valide */
static int authenticate(req *r) {
    const char *tok = NULL;
    if (strncasecmp(r->auth, "Bearer ", 7) == 0) tok = r->auth + 7;
    else if (r->auth[0]) tok = r->auth; /* en-tête X-Stroka-Token */
    if (!tok) return -1;
    pthread_mutex_lock(&A.mu);
    int ok = 0;
    if (same_token(tok, A.dev_token)) {
        ok = 1;
        r->dev = 1;
    }
    for (int i = 0; !ok && i < MAX_SESSIONS; i++) {
        if (A.sessions[i].used && same_token(tok, A.sessions[i].token)) {
            ok = 1;
            snprintf(r->slug, sizeof r->slug, "%s", A.sessions[i].slug);
            snprintf(r->token, sizeof r->token, "%s", A.sessions[i].token);
        }
    }
    if (ok && r->dev) {
        /* outil de développement : jeu choisi par ?game=, sinon le pack affiché dans le launcher */
        char g[64];
        query_param(r, "game", g, sizeof g);
        snprintf(r->slug, sizeof r->slug, "%s", slug_ok(g) ? g : A.selected);
    }
    pthread_mutex_unlock(&A.mu);
    return ok ? 0 : -1;
}

static cJSON *parse_body(req *r) {
    if (!r->body || !r->body_len) return NULL;
    return cJSON_ParseWithLength(r->body, r->body_len);
}

/* ---------- points d'entrée ---------- */

static void h_info(req *r) {
    cJSON *j = cJSON_CreateObject();
    cJSON_AddNumberToObject(j, "api", API_VERSION);
    cJSON_AddStringToObject(j, "launcher", LAUNCHER_NAME);
    cJSON_AddStringToObject(j, "launcher_version", LAUNCHER_VERSION);
    cJSON_AddStringToObject(j, "os", OS_ID);
    cJSON_AddStringToObject(j, "language", "fr");
    cJSON_AddStringToObject(j, "game", r->slug);
    cJSON_AddBoolToObject(j, "dev", r->dev);
    static const char *caps[] = {"player", "skin", "game", "games", "update", "presence", "notify", "launcher.show", "storage", "events",
                                 "account", "friends", "rooms", "invites"};
    cJSON *c = cJSON_AddArrayToObject(j, "capabilities");
    for (size_t i = 0; i < sizeof caps / sizeof caps[0]; i++) cJSON_AddItemToArray(c, cJSON_CreateString(caps[i]));
    send_json(r, 200, j);
}

static void h_player(req *r) {
    pthread_mutex_lock(&A.mu);
    cJSON *j = player_json_locked();
    pthread_mutex_unlock(&A.mu);
    send_json(r, 200, j);
}

static void h_skin(req *r) {
    pthread_mutex_lock(&A.mu);
    size_t len = A.skin_len;
    unsigned char *copy = len ? malloc(len) : NULL;
    if (copy) memcpy(copy, A.skin, len);
    pthread_mutex_unlock(&A.mu);
    if (!copy) {
        send_error(r, 404, "no_skin", "skin du joueur inconnu (pas de compte, ou skin pas encore téléchargé)");
        return;
    }
    send_raw(r, 200, "image/png", copy, len);
    free(copy);
}

static void h_game(req *r) {
    pthread_mutex_lock(&A.mu);
    const cJSON *g = find_game_locked(r->slug);
    cJSON *j = g ? cJSON_Duplicate(g, 1) : NULL;
    pthread_mutex_unlock(&A.mu);
    if (!j) {
        send_error(r, 404, "no_game", r->slug[0] ? "jeu inconnu du launcher" : "aucun jeu : précise ?game=<identifiant>");
        return;
    }
    cJSON_AddBoolToObject(j, "running", !r->dev);
    send_json(r, 200, j);
}

static void h_games(req *r) {
    pthread_mutex_lock(&A.mu);
    cJSON *arr = A.games ? cJSON_Duplicate(A.games, 1) : cJSON_CreateArray();
    pthread_mutex_unlock(&A.mu);
    cJSON *j = cJSON_CreateObject();
    cJSON_AddItemToObject(j, "games", arr);
    send_json(r, 200, j);
}

static void h_update(req *r) {
    pthread_mutex_lock(&A.mu);
    const cJSON *g = find_game_locked(r->slug);
    cJSON *j = NULL;
    if (g) {
        j = cJSON_CreateObject();
        cJSON_AddStringToObject(j, "game", r->slug);
        cJSON_AddBoolToObject(j, "available", cJSON_IsTrue(cJSON_GetObjectItem(g, "update_available")));
        cJSON_AddNumberToObject(j, "installed_revision", cJSON_GetObjectItem(g, "installed_revision")->valuedouble);
        cJSON_AddNumberToObject(j, "latest_revision", cJSON_GetObjectItem(g, "revision")->valuedouble);
        const char *v = cJSON_GetStringValue(cJSON_GetObjectItem(g, "version"));
        cJSON_AddStringToObject(j, "version", v ? v : "");
    }
    pthread_mutex_unlock(&A.mu);
    if (!j) send_error(r, 404, "no_game", "jeu inconnu du launcher");
    else send_json(r, 200, j);
}

static void copy_field(const cJSON *j, const char *k, char *out, size_t n) {
    const char *v = cJSON_GetStringValue(cJSON_GetObjectItem(j, k));
    snprintf(out, n, "%s", v ? v : "");
    /* une ligne, sans caractères de contrôle */
    for (char *c = out; *c; c++)
        if ((unsigned char)*c < 0x20) *c = ' ';
}

static void h_presence(req *r, int clear) {
    char state[128] = "", details[128] = "";
    if (!clear) {
        cJSON *j = parse_body(r);
        if (!cJSON_IsObject(j)) {
            cJSON_Delete(j);
            send_error(r, 400, "bad_json", "corps attendu : {\"state\": \"…\", \"details\": \"…\"}");
            return;
        }
        copy_field(j, "state", state, sizeof state);
        copy_field(j, "details", details, sizeof details);
        cJSON_Delete(j);
    }
    pthread_mutex_lock(&A.mu); /* jeton développeur : accepté, mais rien à afficher (aucune partie en cours) */
    for (int i = 0; i < MAX_SESSIONS; i++) {
        session *s = &A.sessions[i];
        if (!s->used || strcmp(s->token, r->token) != 0) continue;
        snprintf(s->state, sizeof s->state, "%s", state);
        snprintf(s->details, sizeof s->details, "%s", details);
    }
    pthread_mutex_unlock(&A.mu);
    send_ok(r);
}

static void h_notify(req *r) {
    cJSON *j = parse_body(r);
    char msg[256], kind[16];
    copy_field(j, "message", msg, sizeof msg);
    copy_field(j, "kind", kind, sizeof kind);
    cJSON_Delete(j);
    if (!msg[0]) {
        send_error(r, 400, "bad_json", "corps attendu : {\"message\": \"…\", \"kind\": \"info|success|error\"}");
        return;
    }
    int k = strcmp(kind, "success") == 0 ? 1 : strcmp(kind, "error") == 0 ? 2 : 0;
    push_ui(API_UI_NOTIFY, k, r->slug, msg);
    send_ok(r);
}

/* ---------- stockage clé / valeur par jeu (data/api-storage/<jeu>.json) ---------- */

static char *store_path(const char *slug) { return xasprintf("%s/api-storage/%s.json", data_dir(), slug); }

static cJSON *store_load(const char *slug) {
    char *p = store_path(slug);
    char *data = read_file(p, NULL);
    free(p);
    cJSON *j = data ? cJSON_Parse(data) : NULL;
    free(data);
    if (!cJSON_IsObject(j)) {
        cJSON_Delete(j);
        j = cJSON_CreateObject();
    }
    return j;
}

static int store_save(const char *slug, const cJSON *j) {
    char *out = cJSON_PrintUnformatted(j);
    int rc = -1;
    if (strlen(out) <= MAX_STORE) {
        char *p = store_path(slug);
        char *tmp = xasprintf("%s.tmp", p);
        mkdirs_parent(p);
        rc = write_file(tmp, out, strlen(out)) == 0 && move_file(tmp, p) == 0 ? 0 : -1;
        free(tmp);
        free(p);
    }
    free(out);
    return rc;
}

static void h_storage(req *r, const char *key) {
    if (!slug_ok(r->slug)) {
        send_error(r, 400, "no_game", "aucun jeu : précise ?game=<identifiant>");
        return;
    }
    if (key && !key_ok(key)) {
        send_error(r, 400, "bad_key", "clé : 1 à 64 caractères parmi a-z A-Z 0-9 - _ .");
        return;
    }
    pthread_mutex_lock(&g_store_mu);
    cJSON *st = store_load(r->slug);
    if (!key) {
        if (strcmp(r->method, "GET") != 0) {
            send_error(r, 405, "method", "GET seulement");
        } else {
            cJSON *j = cJSON_CreateObject(), *keys = cJSON_AddArrayToObject(j, "keys");
            const cJSON *e;
            cJSON_ArrayForEach(e, st) cJSON_AddItemToArray(keys, cJSON_CreateString(e->string));
            send_json(r, 200, j);
        }
    } else if (strcmp(r->method, "GET") == 0) {
        const cJSON *v = cJSON_GetObjectItemCaseSensitive(st, key);
        if (!v) {
            send_error(r, 404, "not_found", "clé absente");
        } else {
            cJSON *j = cJSON_CreateObject();
            cJSON_AddStringToObject(j, "key", key);
            cJSON_AddItemToObject(j, "value", cJSON_Duplicate(v, 1));
            send_json(r, 200, j);
        }
    } else if (strcmp(r->method, "PUT") == 0) {
        cJSON *v = r->body_len <= MAX_VALUE ? parse_body(r) : NULL;
        if (!v) {
            send_error(r, r->body_len > MAX_VALUE ? 413 : 400, "bad_json", "corps attendu : une valeur JSON (64 Ko au plus)");
        } else {
            cJSON_DeleteItemFromObjectCaseSensitive(st, key);
            cJSON_AddItemToObject(st, key, v);
            if (store_save(r->slug, st) == 0) send_ok(r);
            else send_error(r, 413, "full", "stockage du jeu plein (1 Mo au plus)");
        }
    } else if (strcmp(r->method, "DELETE") == 0) {
        cJSON_DeleteItemFromObjectCaseSensitive(st, key);
        if (store_save(r->slug, st) == 0) send_ok(r);
        else send_error(r, 500, "io", "écriture impossible");
    } else {
        send_error(r, 405, "method", "GET, PUT ou DELETE");
    }
    cJSON_Delete(st);
    pthread_mutex_unlock(&g_store_mu);
}

/* ---------- événements (long polling) ---------- */

static void h_events(req *r) {
    char v[32];
    query_param(r, "timeout", v, sizeof v);
    int timeout = v[0] ? atoi(v) : 25;
    if (timeout < 0) timeout = 0;
    if (timeout > 60) timeout = 60;
    query_param(r, "since", v, sizeof v);

    pthread_mutex_lock(&A.mu);
    long long since = v[0] ? atoll(v) : A.last_event; /* sans « since » : seulement les prochains */
    if (since > A.last_event) since = A.last_event;  /* launcher redémarré : on repart de zéro */
    struct timespec until;
    clock_gettime(CLOCK_REALTIME, &until);
    until.tv_sec += timeout;
    cJSON *j = cJSON_CreateObject(), *arr = cJSON_AddArrayToObject(j, "events");
    for (;;) {
        /* événements pour tous les jeux, et ceux de ce jeu (rooms, invitations) */
        long long first = A.last_event - MAX_EVENTS + 1;
        if (since + 1 > first) first = since + 1;
        for (long long id = first; id <= A.last_event; id++) {
            const event *e = &A.events[(id - 1) % MAX_EVENTS];
            if (e->id != id || (e->game[0] && strcmp(e->game, r->slug) != 0)) continue;
            cJSON *o = cJSON_CreateObject();
            cJSON_AddNumberToObject(o, "id", (double)e->id);
            cJSON_AddStringToObject(o, "type", e->type);
            cJSON *d = cJSON_Parse(e->data);
            cJSON_AddItemToObject(o, "data", d ? d : cJSON_CreateObject());
            cJSON_AddItemToArray(arr, o);
        }
        since = A.last_event;
        if (cJSON_GetArraySize(arr) > 0 || !A.running) break;
        int timed_out = 0;
        while (A.last_event <= since && A.running && !timed_out)
            timed_out = pthread_cond_timedwait(&A.cv, &A.mu, &until) != 0;
        if (timed_out && A.last_event <= since) break;
    }
    cJSON_AddNumberToObject(j, "next", (double)A.last_event);
    pthread_mutex_unlock(&A.mu);
    send_json(r, 200, j);
}

/* ---------- compte Stroka, amis et rooms ----------
 * Le launcher fait tout le lien avec le serveur (social.c) : le jeu ne voit ni la session ni l'e-mail du joueur.
 * Une room appartient à un jeu : chaque jeu ne voit et ne modifie que la sienne. */

static void send_social_error(req *r, int status, const char *code) { send_error(r, status, code, social_error_text(code)); }

static int uuid_ok(const char *s) {
    if (strlen(s) != 36) return 0;
    for (int i = 0; i < 36; i++) {
        int dash = i == 8 || i == 13 || i == 18 || i == 23;
        if (dash ? s[i] != '-' : !((s[i] >= '0' && s[i] <= '9') || (s[i] >= 'a' && s[i] <= 'f') || (s[i] >= 'A' && s[i] <= 'F'))) return 0;
    }
    return 1;
}

static int logged_in(req *r) {
    if (social_state() != SOC_LOGGED_OUT) return 1;
    send_social_error(r, 401, "not_logged_in");
    return 0;
}

/* Corps JSON objet (NULL : erreur déjà envoyée) ; un corps vide vaut {} */
static cJSON *body_object(req *r) {
    if (!r->body_len) return cJSON_CreateObject();
    cJSON *j = parse_body(r);
    if (cJSON_IsObject(j)) return j;
    cJSON_Delete(j);
    send_error(r, 400, "bad_json", "corps attendu : un objet JSON");
    return NULL;
}

/* {"id": "<uuid>"} du corps, dans out ; 0 si absent (erreur envoyée) */
static int body_uuid(req *r, const cJSON *b, const char *key, char *out, size_t n) {
    const char *v = cJSON_GetStringValue(cJSON_GetObjectItem(b, key));
    if (!v || !uuid_ok(v)) {
        char msg[96];
        snprintf(msg, sizeof msg, "corps attendu : {\"%s\": \"<identifiant>\"}", key);
        send_error(r, 400, "bad_json", msg);
        return 0;
    }
    snprintf(out, n, "%s", v);
    return 1;
}

static int game_ok(req *r) {
    if (slug_ok(r->slug)) return 1;
    send_error(r, 400, "no_game", "aucun jeu : précise ?game=<identifiant>");
    return 0;
}

/* La room du joueur, si c'est celle de ce jeu (copie à libérer), NULL sinon */
static cJSON *my_room(req *r) {
    cJSON *snap = social_snapshot();
    cJSON *room = cJSON_DetachItemFromObject(snap, "room");
    cJSON_Delete(snap);
    if (cJSON_IsObject(room) && strcmp(cJSON_GetStringValue(cJSON_GetObjectItem(room, "game")) ?: "", r->slug) == 0) return room;
    cJSON_Delete(room);
    return NULL;
}

/* La room de ce jeu doit exister (sinon 404 envoyé) */
static int need_room(req *r) {
    cJSON *room = my_room(r);
    int ok = room != NULL;
    cJSON_Delete(room);
    if (!ok) send_social_error(r, 404, "room_not_found");
    return ok;
}

/* Appel au serveur puis réponse : {"<key>": résultat} (key NULL : {"ok": true}) */
static void call_reply(req *r, const char *fn, cJSON *args, const char *key) {
    cJSON *out = NULL;
    char err[32];
    int st = social_call(fn, args, &out, err, sizeof err);
    if (st != 200) {
        cJSON_Delete(out);
        send_social_error(r, st, err);
        return;
    }
    social_sync_now(); /* état local à jour (et événements) avant de répondre */
    cJSON *j = cJSON_CreateObject();
    if (key) cJSON_AddItemToObject(j, key, out ? out : cJSON_CreateNull());
    else {
        cJSON_Delete(out);
        cJSON_AddBoolToObject(j, "ok", 1);
    }
    send_json(r, 200, j);
}

static void h_account(req *r) {
    cJSON *snap = social_snapshot();
    const cJSON *me = cJSON_GetObjectItem(snap, "me");
    const char *state = cJSON_GetStringValue(cJSON_GetObjectItem(snap, "state"));
    cJSON *j = cJSON_CreateObject();
    int logged = strcmp(state, "logged_out") != 0 && cJSON_IsObject(me);
    cJSON_AddBoolToObject(j, "logged_in", logged);
    if (logged) {
        const cJSON *u = cJSON_GetObjectItem(me, "username");
        cJSON_AddStringToObject(j, "id", cJSON_GetStringValue(cJSON_GetObjectItem(me, "id")));
        cJSON_AddItemToObject(j, "username", cJSON_IsString(u) ? cJSON_CreateString(u->valuestring) : cJSON_CreateNull());
        cJSON_AddItemToObject(j, "display_name", cJSON_Duplicate(cJSON_GetObjectItem(me, "display_name"), 1));
        cJSON_AddItemToObject(j, "status", cJSON_Duplicate(cJSON_GetObjectItem(me, "status"), 1));
        cJSON_AddBoolToObject(j, "online", strcmp(state, "online") == 0);
    }
    cJSON_Delete(snap);
    send_json(r, 200, j);
}

static void h_friends(req *r) {
    if (!logged_in(r)) return;
    social_sync_if_older(2000); /* le jeu lit : état de moins de 2 s */
    cJSON *snap = social_snapshot(), *j = cJSON_CreateObject();
    cJSON_AddItemToObject(j, "friends", cJSON_DetachItemFromObject(snap, "friends"));
    cJSON_AddItemToObject(j, "incoming", cJSON_DetachItemFromObject(snap, "incoming"));
    cJSON_AddItemToObject(j, "outgoing", cJSON_DetachItemFromObject(snap, "outgoing"));
    cJSON_Delete(snap);
    send_json(r, 200, j);
}

/* POST /v1/friends/request|accept|decline, DELETE /v1/friends/<id> */
static void h_friend_action(req *r, const char *action) {
    if (!logged_in(r)) return;
    char id[64];
    cJSON *args = cJSON_CreateObject();
    if (strcmp(r->method, "DELETE") == 0) {
        if (!uuid_ok(action)) {
            cJSON_Delete(args);
            send_social_error(r, 404, "user_not_found");
            return;
        }
        cJSON_AddStringToObject(args, "p_user", action);
        call_reply(r, "friend_remove", args, NULL);
        return;
    }
    cJSON *b = body_object(r);
    if (!b) {
        cJSON_Delete(args);
        return;
    }
    if (strcmp(action, "request") == 0) {
        const char *name = cJSON_GetStringValue(cJSON_GetObjectItem(b, "username"));
        if (name && *name) cJSON_AddStringToObject(args, "p_username", name);
        else if (body_uuid(r, b, "id", id, sizeof id)) cJSON_AddStringToObject(args, "p_user", id);
        else goto fail;
        call_reply(r, "friend_request", args, "result");
    } else if (body_uuid(r, b, "id", id, sizeof id)) {
        cJSON_AddStringToObject(args, "p_user", id);
        call_reply(r, strcmp(action, "accept") == 0 ? "friend_accept" : "friend_remove", args, NULL);
    } else {
        goto fail;
    }
    cJSON_Delete(b);
    return;
fail:
    cJSON_Delete(args);
    cJSON_Delete(b);
}

static void h_room(req *r, const char *sub) {
    if (!logged_in(r) || !game_ok(r)) return;
    int get = strcmp(r->method, "GET") == 0, post = strcmp(r->method, "POST") == 0, patch = strcmp(r->method, "PATCH") == 0;
    if (get) social_sync_if_older(2000);
    if (!*sub && get) {
        cJSON *j = cJSON_CreateObject(), *room = my_room(r);
        cJSON_AddItemToObject(j, "room", room ? room : cJSON_CreateNull());
        send_json(r, 200, j);
        return;
    }
    if (strcmp(sub, "messages") == 0 && get) {
        char v[32];
        query_param(r, "since", v, sizeof v);
        long long next = 0;
        cJSON *room = my_room(r), *msgs = room ? social_messages(atoll(v), &next) : cJSON_CreateArray();
        cJSON_Delete(room);
        cJSON *j = cJSON_CreateObject();
        cJSON_AddItemToObject(j, "messages", msgs);
        cJSON_AddNumberToObject(j, "next", (double)next);
        send_json(r, 200, j);
        return;
    }
    if (!(post || patch)) {
        send_error(r, 405, "method", "méthode non prise en charge ici");
        return;
    }
    cJSON *b = body_object(r);
    if (!b) return;
    cJSON *args = cJSON_CreateObject();
    char id[64];
    if (!*sub && post) { /* nouvelle room */
        cJSON_AddStringToObject(args, "p_game", r->slug);
        const char *join = cJSON_GetStringValue(cJSON_GetObjectItem(b, "join"));
        if (join) cJSON_AddStringToObject(args, "p_join", join);
        const cJSON *max = cJSON_GetObjectItem(b, "max_members");
        if (cJSON_IsNumber(max)) cJSON_AddNumberToObject(args, "p_max", max->valuedouble);
        const cJSON *data = cJSON_GetObjectItem(b, "data");
        if (data) cJSON_AddItemToObject(args, "p_data", cJSON_Duplicate(data, 1));
        call_reply(r, "room_create", args, "room");
    } else if (strcmp(sub, "join") == 0 && post) {
        const char *code = cJSON_GetStringValue(cJSON_GetObjectItem(b, "code"));
        if (code && *code) cJSON_AddStringToObject(args, "p_code", code);
        else if (body_uuid(r, b, "id", id, sizeof id)) cJSON_AddStringToObject(args, "p_room", id);
        else goto fail;
        cJSON_AddStringToObject(args, "p_game", r->slug);
        call_reply(r, "room_join", args, "room");
    } else if (!need_room(r)) {
        goto fail;
    } else if (!*sub && patch) { /* hôte : réglages et données */
        cJSON_AddItemToObject(args, "p", cJSON_Duplicate(b, 1));
        call_reply(r, "room_update", args, "room");
    } else if (strcmp(sub, "me") == 0 && patch) {
        cJSON_AddItemToObject(args, "p", cJSON_Duplicate(b, 1));
        call_reply(r, "room_set_member", args, "room");
    } else if (strcmp(sub, "leave") == 0 && post) {
        call_reply(r, "room_leave", args, NULL);
    } else if ((strcmp(sub, "invite") == 0 || strcmp(sub, "kick") == 0 || strcmp(sub, "host") == 0) && post) {
        if (!body_uuid(r, b, "id", id, sizeof id)) goto fail;
        cJSON_AddStringToObject(args, "p_user", id);
        if (strcmp(sub, "invite") == 0) call_reply(r, "room_invite", args, "invite");
        else call_reply(r, strcmp(sub, "kick") == 0 ? "room_kick" : "room_transfer", args, "room");
    } else if (strcmp(sub, "messages") == 0 && post) {
        const cJSON *text = cJSON_GetObjectItem(b, "text"), *data = cJSON_GetObjectItem(b, "data");
        const char *to = cJSON_GetStringValue(cJSON_GetObjectItem(b, "to"));
        if (cJSON_IsString(text)) cJSON_AddStringToObject(args, "p_text", text->valuestring);
        if (data && !cJSON_IsNull(data)) cJSON_AddItemToObject(args, "p_data", cJSON_Duplicate(data, 1));
        if (to && uuid_ok(to)) cJSON_AddStringToObject(args, "p_to", to);
        call_reply(r, "room_message", args, "id");
    } else {
        send_error(r, 404, "not_found", "point d'entrée inconnu (voir docs/API.md)");
        goto fail;
    }
    cJSON_Delete(b);
    return;
fail:
    cJSON_Delete(args);
    cJSON_Delete(b);
}

/* GET /v1/invites, POST /v1/invites/<id>/accept|decline */
static void h_invites(req *r, const char *sub) {
    if (!logged_in(r) || !game_ok(r)) return;
    social_sync_if_older(2000);
    cJSON *snap = social_snapshot();
    cJSON *mine = cJSON_CreateArray(); /* invitations pour ce jeu */
    const cJSON *e;
    cJSON_ArrayForEach(e, cJSON_GetObjectItem(snap, "invites")) {
        const char *g = cJSON_GetStringValue(cJSON_GetObjectItem(e, "game"));
        if (g && strcmp(g, r->slug) == 0) cJSON_AddItemToArray(mine, cJSON_Duplicate(e, 1));
    }
    cJSON_Delete(snap);
    if (!*sub) {
        if (strcmp(r->method, "GET") != 0) {
            cJSON_Delete(mine);
            send_error(r, 405, "method", "GET seulement");
            return;
        }
        cJSON *j = cJSON_CreateObject();
        cJSON_AddItemToObject(j, "invites", mine);
        send_json(r, 200, j);
        return;
    }
    char id[64] = "";
    const char *slash = strchr(sub, '/');
    size_t len = slash ? (size_t)(slash - sub) : strlen(sub);
    if (len < sizeof id) memcpy(id, sub, len), id[len] = '\0';
    const char *what = slash ? slash + 1 : "";
    const cJSON *inv = NULL;
    cJSON_ArrayForEach(e, mine) if (strcmp(cJSON_GetStringValue(cJSON_GetObjectItem(e, "id")) ?: "", id) == 0) inv = e;
    if (strcmp(r->method, "POST") != 0 || (strcmp(what, "accept") != 0 && strcmp(what, "decline") != 0)) {
        send_error(r, 404, "not_found", "point d'entrée inconnu (voir docs/API.md)");
    } else if (!inv) {
        send_social_error(r, 404, "invite_not_found");
    } else {
        cJSON *args = cJSON_CreateObject();
        if (strcmp(what, "accept") == 0) {
            cJSON_AddStringToObject(args, "p_room", cJSON_GetStringValue(cJSON_GetObjectItem(inv, "room")));
            cJSON_AddStringToObject(args, "p_game", r->slug);
            call_reply(r, "room_join", args, "room");
        } else {
            cJSON_AddStringToObject(args, "p_invite", id);
            call_reply(r, "invite_decline", args, NULL);
        }
    }
    cJSON_Delete(mine);
}

/* ---------- aiguillage ---------- */

static int is(const req *r, const char *method, const char *path) { return strcmp(r->method, method) == 0 && strcmp(r->path, path) == 0; }

static void route(req *r) {
    if (strcmp(r->path, "/v1/ping") == 0) {
        cJSON *j = cJSON_CreateObject();
        cJSON_AddBoolToObject(j, "ok", 1);
        cJSON_AddNumberToObject(j, "api", API_VERSION);
        cJSON_AddStringToObject(j, "launcher", LAUNCHER_NAME);
        cJSON_AddStringToObject(j, "launcher_version", LAUNCHER_VERSION);
        send_json(r, 200, j);
        return;
    }
    if (strncmp(r->path, "/v1/", 4) != 0) {
        send_error(r, 404, "not_found", "point d'entrée inconnu (voir docs/API.md)");
        return;
    }
    if (authenticate(r) != 0) {
        send_error(r, 401, "unauthorized", "jeton absent ou invalide (en-tête Authorization: Bearer <STROKA_API_TOKEN>)");
        return;
    }
    if (is(r, "GET", "/v1/info")) h_info(r);
    else if (is(r, "GET", "/v1/player")) h_player(r);
    else if (is(r, "GET", "/v1/player/skin")) h_skin(r);
    else if (is(r, "GET", "/v1/game")) h_game(r);
    else if (is(r, "GET", "/v1/games")) h_games(r);
    else if (is(r, "GET", "/v1/update")) h_update(r);
    else if (is(r, "POST", "/v1/presence") || is(r, "PUT", "/v1/presence")) h_presence(r, 0);
    else if (is(r, "DELETE", "/v1/presence")) h_presence(r, 1);
    else if (is(r, "POST", "/v1/notify")) h_notify(r);
    else if (is(r, "POST", "/v1/launcher/show")) {
        cJSON *b = parse_body(r); /* {"page": "friends"} : ouvre aussi la liste d'amis */
        const char *page = cJSON_GetStringValue(cJSON_GetObjectItem(b, "page"));
        push_ui(API_UI_SHOW, 0, r->slug, page && strcmp(page, "friends") == 0 ? "friends" : "");
        cJSON_Delete(b);
        send_ok(r);
    } else if (is(r, "GET", "/v1/account")) h_account(r);
    else if (is(r, "GET", "/v1/friends")) h_friends(r);
    else if (strncmp(r->path, "/v1/friends/", 12) == 0 && (strcmp(r->method, "POST") == 0 || strcmp(r->method, "DELETE") == 0))
        h_friend_action(r, r->path + 12);
    else if (strcmp(r->path, "/v1/room") == 0) h_room(r, "");
    else if (strncmp(r->path, "/v1/room/", 9) == 0) h_room(r, r->path + 9);
    else if (strcmp(r->path, "/v1/invites") == 0) h_invites(r, "");
    else if (strncmp(r->path, "/v1/invites/", 12) == 0) h_invites(r, r->path + 12);
    else if (strcmp(r->path, "/v1/storage") == 0) h_storage(r, NULL);
    else if (strncmp(r->path, "/v1/storage/", 12) == 0) h_storage(r, r->path + 12);
    else if (is(r, "GET", "/v1/events")) h_events(r);
    else {
        static const char *known[] = {"/v1/info", "/v1/player", "/v1/player/skin", "/v1/game", "/v1/games", "/v1/update",
                                      "/v1/presence", "/v1/notify", "/v1/launcher/show", "/v1/events", "/v1/account", "/v1/friends"};
        for (size_t i = 0; i < sizeof known / sizeof known[0]; i++)
            if (strcmp(r->path, known[i]) == 0) {
                send_error(r, 405, "method", "méthode non prise en charge ici");
                return;
            }
        send_error(r, 404, "not_found", "point d'entrée inconnu (voir docs/API.md)");
    }
}

/* ---------- serveur ---------- */

static void set_timeout(sock_t s, int ms) {
#ifdef _WIN32
    DWORD t = (DWORD)ms;
    setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, (const char *)&t, sizeof t);
    setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, (const char *)&t, sizeof t);
#else
    struct timeval tv = {ms / 1000, (ms % 1000) * 1000};
    setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
    setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof tv);
#endif
}

/* valeur d'un en-tête (lignes « Nom: valeur »), "" s'il est absent */
static void header(const char *head, const char *name, char *out, size_t n) {
    out[0] = '\0';
    size_t nl = strlen(name);
    for (const char *p = strchr(head, '\n'); p; p = strchr(p + 1, '\n')) {
        if (strncasecmp(p + 1, name, nl) != 0 || p[1 + nl] != ':') continue;
        const char *v = p + 2 + nl;
        while (*v == ' ' || *v == '\t') v++;
        size_t len = strcspn(v, "\r\n");
        if (len >= n) len = n - 1;
        memcpy(out, v, len);
        out[len] = '\0';
        return;
    }
}

static void *client_thread(void *arg) {
    req r;
    memset(&r, 0, sizeof r);
    r.s = (sock_t)(intptr_t)arg;
    set_timeout(r.s, 15000);
    size_t cap = MAX_HEADER, len = 0;
    char *buf = malloc(cap + 1);
    char *end = NULL;
    while (len < cap) {
        int k = recv(r.s, buf + len, (int)(cap - len), 0);
        if (k <= 0) break;
        len += (size_t)k;
        buf[len] = '\0';
        if ((end = strstr(buf, "\r\n\r\n"))) break;
    }
    if (!end) goto done;
    *end = '\0';

    /* ligne de requête : MÉTHODE /chemin?requête HTTP/1.1 */
    char target[1024] = "";
    if (sscanf(buf, "%7s %1023s", r.method, target) != 2) goto done;
    char *q = strchr(target, '?');
    if (q) {
        *q = '\0';
        snprintf(r.query, sizeof r.query, "%s", q + 1);
    }
    snprintf(r.path, sizeof r.path, "%s", target);
    size_t pl = strlen(r.path);
    if (pl > 1 && r.path[pl - 1] == '/') r.path[pl - 1] = '\0';
    header(buf, "Host", r.host, sizeof r.host);
    header(buf, "Origin", r.origin, sizeof r.origin);
    header(buf, "Authorization", r.auth, sizeof r.auth);
    if (!r.auth[0]) header(buf, "X-Stroka-Token", r.auth, sizeof r.auth);
    if (strcmp(r.method, "POST") == 0) { /* clients sans PATCH ni DELETE (HttpURLConnection de Java) : POST + cet en-tête */
        char ov[8];
        header(buf, "X-HTTP-Method-Override", ov, sizeof ov);
        if (strcmp(ov, "PATCH") == 0 || strcmp(ov, "DELETE") == 0 || strcmp(ov, "PUT") == 0) snprintf(r.method, sizeof r.method, "%s", ov);
    }

    if (r.origin[0] || !host_ok(r.host)) {
        send_error(&r, 403, "forbidden", "requêtes locales seulement (pas depuis un navigateur)");
        goto done;
    }
    char cl_s[32];
    header(buf, "Content-Length", cl_s, sizeof cl_s);
    long long cl = cl_s[0] ? atoll(cl_s) : 0;
    if (cl < 0 || cl > MAX_BODY) {
        send_error(&r, 413, "too_large", "corps trop gros (256 Ko au plus)");
        goto done;
    }
    if (cl > 0) {
        char *body = end + 4;
        size_t have = len - (size_t)(body - buf);
        r.body = malloc((size_t)cl + 1);
        if (have > (size_t)cl) have = (size_t)cl;
        memcpy(r.body, body, have);
        while ((long long)have < cl) {
            int k = recv(r.s, r.body + have, (int)((size_t)cl - have), 0);
            if (k <= 0) break;
            have += (size_t)k;
        }
        r.body[have] = '\0';
        r.body_len = have;
    }
    set_timeout(r.s, 70000); /* événements : la réponse peut attendre jusqu'à 60 s */
    route(&r);
done:
    free(buf);
    free(r.body);
    sock_close(r.s);
    pthread_mutex_lock(&A.mu);
    A.clients--;
    pthread_mutex_unlock(&A.mu);
    return NULL;
}

static void *accept_thread(void *arg) {
    sock_t ls = (sock_t)(intptr_t)arg;
    while (A.running) {
        sock_t c = accept(ls, NULL, NULL);
        if (c == BAD_SOCK) {
            sleep_ms(100);
            continue;
        }
        pthread_mutex_lock(&A.mu);
        int busy = A.clients >= MAX_CLIENTS;
        if (!busy) A.clients++;
        pthread_mutex_unlock(&A.mu);
        pthread_t th;
        if (busy || pthread_create(&th, NULL, client_thread, (void *)(intptr_t)c) != 0) {
            if (!busy) {
                pthread_mutex_lock(&A.mu);
                A.clients--;
                pthread_mutex_unlock(&A.mu);
            }
            sock_close(c);
            continue;
        }
        pthread_detach(th);
    }
    return NULL;
}

static char *discovery_path(void) { return path_join(data_dir(), "api.json"); }

static sock_t listen_on(int port) {
    sock_t ls = socket(AF_INET, SOCK_STREAM, 0);
    if (ls == BAD_SOCK) return BAD_SOCK;
#ifdef _WIN32
    BOOL excl = TRUE; /* personne d'autre sur ce port */
    setsockopt(ls, SOL_SOCKET, SO_EXCLUSIVEADDRUSE, (const char *)&excl, sizeof excl);
#endif
    struct sockaddr_in a;
    memset(&a, 0, sizeof a);
    a.sin_family = AF_INET;
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK); /* cette machine seulement */
    a.sin_port = htons((unsigned short)port);
    if (bind(ls, (struct sockaddr *)&a, sizeof a) != 0 || listen(ls, 16) != 0) {
        sock_close(ls);
        return BAD_SOCK;
    }
    return ls;
}

int api_start(void) {
    if (A.running) return 0;
#ifdef _WIN32
    WSADATA wsa;
    WSAStartup(MAKEWORD(2, 2), &wsa);
#else
    signal(SIGPIPE, SIG_IGN); /* jeu parti pendant une réponse : erreur, pas d'arrêt du launcher */
#endif
    sock_t ls = listen_on(API_PORT);
    if (ls == BAD_SOCK) ls = listen_on(0); /* port occupé (autre launcher ?) : un port libre */
    if (ls == BAD_SOCK) {
        set_error("API locale : impossible d'ouvrir un port");
        return -1;
    }
    struct sockaddr_in a;
#ifdef _WIN32
    int al = sizeof a;
#else
    socklen_t al = sizeof a;
#endif
    getsockname(ls, (struct sockaddr *)&a, &al);
    pthread_mutex_lock(&A.mu);
    A.port = ntohs(a.sin_port);
    snprintf(A.url, sizeof A.url, "http://127.0.0.1:%d", A.port);
    hex_token(A.dev_token);
    A.running = 1;
    pthread_mutex_unlock(&A.mu);

    /* découverte pour les outils de développement (jeu lancé depuis son éditeur) */
    cJSON *d = cJSON_CreateObject();
    cJSON_AddStringToObject(d, "url", A.url);
    cJSON_AddStringToObject(d, "token", A.dev_token);
    cJSON_AddNumberToObject(d, "api", API_VERSION);
    cJSON_AddStringToObject(d, "launcher_version", LAUNCHER_VERSION);
#ifdef _WIN32
    cJSON_AddNumberToObject(d, "pid", (double)GetCurrentProcessId());
#else
    cJSON_AddNumberToObject(d, "pid", (double)getpid());
#endif
    char *out = cJSON_Print(d);
    cJSON_Delete(d);
    char *p = discovery_path();
    write_file(p, out, strlen(out));
    file_private(p);
    free(p);
    free(out);

    pthread_t th;
    if (pthread_create(&th, NULL, accept_thread, (void *)(intptr_t)ls) == 0) pthread_detach(th);
    return 0;
}

void api_stop(void) {
    if (!A.running) return;
    pthread_mutex_lock(&A.mu);
    push_event_locked("shutdown", "{}");
    pthread_mutex_unlock(&A.mu);
    sleep_ms(150); /* laisse partir les réponses aux jeux en attente d'événements */
    pthread_mutex_lock(&A.mu);
    A.running = 0;
    pthread_cond_broadcast(&A.cv);
    pthread_mutex_unlock(&A.mu);
    char *p = discovery_path();
    char *data = read_file(p, NULL);
    cJSON *d = data ? cJSON_Parse(data) : NULL;
    const char *tok = cJSON_GetStringValue(cJSON_GetObjectItem(d, "token"));
    if (!tok || strcmp(tok, A.dev_token) == 0) unlink(p); /* celui d'une autre copie du launcher reste */
    cJSON_Delete(d);
    free(data);
    free(p);
}
