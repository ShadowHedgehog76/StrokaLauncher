/* Compte Stroka, amis et rooms (voir social.h, supabase/schema.sql et docs/API.md) */

#include "social.h"

#include <pthread.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "api.h"
#include "supabase.h"
#include "util.h"

#define MAX_MSGS 200
#define MAX_NOTES 16

static struct {
    pthread_mutex_t mu;      /* état */
    pthread_mutex_t sess_mu; /* session (un seul rafraîchissement à la fois : Supabase change le jeton à chaque fois) */
    pthread_mutex_t sync_mu; /* une synchronisation à la fois */
    pthread_cond_t cv;
    int started, stopping, wake;
    int state, version, foreground;
    char error[256];      /* dernier problème de synchronisation ("" : aucun) */
    sb_session sess;
    int has_sess;
    char status_req[16];  /* statut choisi, à envoyer à la prochaine synchronisation ("" : inchangé) */
    cJSON *me, *friends, *incoming, *outgoing, *invites, *room;
    char fh[40], ih[40], rh[40]; /* empreintes des listes reçues (le serveur ne les renvoie que si elles changent) */
    long long since;      /* dernier message reçu */
    cJSON *msgs;          /* messages de la room actuelle */
    int loaded;           /* première synchronisation faite : les suivantes signalent les nouveautés */
    long long last_sync;  /* fin de la dernière synchronisation (ms, horloge monotone) */
    social_note notes[MAX_NOTES];
    int note_head, note_n;
} X = {.mu = PTHREAD_MUTEX_INITIALIZER, .sess_mu = PTHREAD_MUTEX_INITIALIZER, .sync_mu = PTHREAD_MUTEX_INITIALIZER,
       .cv = PTHREAD_COND_INITIALIZER};

/* ---------- outils ---------- */

static const char *str_of(const cJSON *o, const char *k) {
    const char *s = cJSON_GetStringValue(cJSON_GetObjectItem(o, k));
    return s ? s : "";
}

static int same_json(const cJSON *a, const cJSON *b) {
    if (!a || !b) return a == b;
    return cJSON_Compare(a, b, 1);
}

static const cJSON *find_by(const cJSON *arr, const char *key, const char *val) {
    const cJSON *e;
    cJSON_ArrayForEach(e, arr) if (strcmp(str_of(e, key), val) == 0) return e;
    return NULL;
}

static const char *display_of(const cJSON *u) {
    const char *d = str_of(u, "display_name");
    return *d ? d : str_of(u, "username");
}

/* avis pour l'interface (verrou tenu) */
static void note_locked(int kind, const char *id, const char *game, const char *fmt, ...) {
    if (X.note_n >= MAX_NOTES) return;
    social_note *n = &X.notes[(X.note_head + X.note_n++) % MAX_NOTES];
    memset(n, 0, sizeof *n);
    n->kind = kind;
    snprintf(n->id, sizeof n->id, "%s", id ? id : "");
    snprintf(n->game, sizeof n->game, "%s", game ? game : "");
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(n->text, sizeof n->text, fmt, ap);
    va_end(ap);
}

int social_poll_note(social_note *out) {
    pthread_mutex_lock(&X.mu);
    int got = X.note_n > 0;
    if (got) {
        *out = X.notes[X.note_head];
        X.note_head = (X.note_head + 1) % MAX_NOTES;
        X.note_n--;
    }
    pthread_mutex_unlock(&X.mu);
    return got;
}

/* Événements pour les jeux, rassemblés sous verrou puis envoyés après */
typedef struct {
    char type[24], game[64];
    cJSON *data;
} pending_ev;

typedef struct {
    pending_ev v[64];
    int n;
} ev_list;

static void ev_add(ev_list *l, const char *type, const char *game, cJSON *data) {
    if (l->n >= 64) {
        cJSON_Delete(data);
        return;
    }
    pending_ev *e = &l->v[l->n++];
    snprintf(e->type, sizeof e->type, "%s", type);
    snprintf(e->game, sizeof e->game, "%s", game ? game : "");
    e->data = data;
}

static void ev_flush(ev_list *l) {
    for (int i = 0; i < l->n; i++) api_social_event(l->v[i].type, l->v[i].game, l->v[i].data);
    l->n = 0;
}

/* /v1/account (sans l'e-mail) */
static cJSON *account_json_locked(void) {
    cJSON *o = cJSON_CreateObject();
    int logged = X.has_sess && X.me;
    cJSON_AddBoolToObject(o, "logged_in", logged);
    if (logged) {
        cJSON_AddStringToObject(o, "id", str_of(X.me, "id"));
        const cJSON *u = cJSON_GetObjectItem(X.me, "username");
        cJSON_AddItemToObject(o, "username", cJSON_IsString(u) ? cJSON_CreateString(u->valuestring) : cJSON_CreateNull());
        cJSON_AddStringToObject(o, "display_name", display_of(X.me));
        cJSON_AddStringToObject(o, "status", str_of(X.me, "status"));
        cJSON_AddBoolToObject(o, "online", X.state == SOC_ONLINE);
    }
    return o;
}

static cJSON *friends_json_locked(void) {
    cJSON *o = cJSON_CreateObject();
    cJSON_AddItemToObject(o, "friends", X.friends ? cJSON_Duplicate(X.friends, 1) : cJSON_CreateArray());
    cJSON_AddItemToObject(o, "incoming", X.incoming ? cJSON_Duplicate(X.incoming, 1) : cJSON_CreateArray());
    cJSON_AddItemToObject(o, "outgoing", X.outgoing ? cJSON_Duplicate(X.outgoing, 1) : cJSON_CreateArray());
    return o;
}

static int has_room_locked(void) { return X.room && cJSON_IsObject(X.room); }

/* Oublie tout l'état du compte (déconnexion) ; événements « account », « friends » et « room » (verrou tenu) */
static void clear_locked(ev_list *ev) {
    if (has_room_locked()) {
        cJSON *d = cJSON_CreateObject();
        cJSON_AddNullToObject(d, "room");
        cJSON *left = cJSON_AddArrayToObject(d, "left");
        const cJSON *m;
        cJSON_ArrayForEach(m, cJSON_GetObjectItem(X.room, "members")) cJSON_AddItemToArray(left, cJSON_CreateString(str_of(m, "id")));
        cJSON_AddArrayToObject(d, "joined");
        ev_add(ev, "room", str_of(X.room, "game"), d);
    }
    int had = X.me != NULL;
    cJSON_Delete(X.me), cJSON_Delete(X.friends), cJSON_Delete(X.incoming), cJSON_Delete(X.outgoing);
    cJSON_Delete(X.invites), cJSON_Delete(X.room), cJSON_Delete(X.msgs);
    X.me = X.friends = X.incoming = X.outgoing = X.invites = X.room = X.msgs = NULL;
    X.fh[0] = X.ih[0] = X.rh[0] = '\0';
    X.since = 0;
    X.loaded = 0;
    X.error[0] = '\0';
    X.version++;
    if (had) {
        ev_add(ev, "account", NULL, account_json_locked());
        ev_add(ev, "friends", NULL, friends_json_locked());
    }
}

/* ---------- session ---------- */

enum { TOK_OK = 0, TOK_NONE = -1, TOK_OFFLINE = -2 };

/* Session révoquée (mot de passe changé, compte supprimé…) ou déconnexion : il faut se reconnecter */
static void drop_session(void) {
    pthread_mutex_lock(&X.sess_mu);
    X.has_sess = 0;
    sb_session_free(&X.sess);
    sb_session_clear();
    pthread_mutex_unlock(&X.sess_mu);
    ev_list ev = {0};
    pthread_mutex_lock(&X.mu);
    X.state = SOC_LOGGED_OUT;
    clear_locked(&ev);
    pthread_mutex_unlock(&X.mu);
    ev_flush(&ev);
}

/* Jeton d'accès valable (copie à libérer dans *out) */
static int token_get(int force, char **out) {
    *out = NULL;
    pthread_mutex_lock(&X.sess_mu);
    if (!X.has_sess) {
        pthread_mutex_unlock(&X.sess_mu);
        return TOK_NONE;
    }
    int rc = TOK_OK;
    if (force || !X.sess.access_token || X.sess.expires_at - (long long)time(NULL) < 120) {
        long st = 0;
        if (sb_refresh_status(&X.sess, &st) != 0) rc = (st >= 400 && st < 500) ? TOK_NONE : TOK_OFFLINE;
    }
    if (rc == TOK_OK) *out = xstrdup(X.sess.access_token);
    pthread_mutex_unlock(&X.sess_mu);
    if (rc == TOK_NONE) drop_session();
    return rc;
}

/* Appel de fonction SQL ; statut HTTP (0 : serveur injoignable), *tok : état de la session */
static long rpc(const char *fn, const cJSON *args, cJSON **out, int *tok) {
    *out = NULL;
    for (int attempt = 0; attempt < 2; attempt++) {
        char *t = NULL;
        *tok = token_get(attempt > 0, &t);
        if (*tok != TOK_OK) return 0;
        http_resp r;
        int rc = sb_rpc(t, fn, args, &r);
        free(t);
        if (rc != 0) {
            http_resp_free(&r);
            *tok = TOK_OFFLINE;
            return 0;
        }
        long st = r.status;
        if (st == 401 && attempt == 0) { /* jeton expiré entre-temps : on le renouvelle et on recommence */
            http_resp_free(&r);
            continue;
        }
        *out = r.body ? cJSON_Parse(r.body) : NULL;
        http_resp_free(&r);
        return st;
    }
    return 401;
}

/* ---------- codes d'erreur ---------- */

static const struct {
    const char *code;
    int http;
    const char *text;
} ERRORS[] = {
    {"not_logged_in", 401, "connecte-toi à ton compte Stroka"},
    {"no_username", 403, "choisis d'abord ton pseudo"},
    {"not_allowed", 403, "action non autorisée"},
    {"not_friend", 403, "ce joueur n'est pas dans tes amis"},
    {"not_found", 404, "introuvable"},
    {"user_not_found", 404, "aucun joueur avec ce pseudo"},
    {"room_not_found", 404, "room introuvable (fermée ?)"},
    {"invite_not_found", 404, "invitation expirée"},
    {"room_full", 409, "la room est pleine"},
    {"already_friends", 409, "vous êtes déjà amis"},
    {"already_member", 409, "ce joueur est déjà dans la room"},
    {"wrong_game", 409, "cette room est celle d'un autre jeu"},
    {"username_taken", 409, "ce pseudo est déjà pris"},
    {"bad_username", 400, "pseudo : 3 à 20 caractères parmi lettres, chiffres et _"},
    {"bad_request", 400, "requête invalide"},
    {"bad_data", 400, "« data » doit être un objet JSON"},
    {"too_large", 413, "données trop grosses"},
    {"rate_limited", 429, "trop de demandes : patiente un peu"},
    {"offline", 502, "serveurs Stroka injoignables"},
    {"server_error", 500, "erreur du serveur Stroka"},
};

static int error_http(const char *code) {
    for (size_t i = 0; i < sizeof ERRORS / sizeof ERRORS[0]; i++)
        if (strcmp(ERRORS[i].code, code) == 0) return ERRORS[i].http;
    return 500;
}

const char *social_error_text(const char *code) {
    for (size_t i = 0; i < sizeof ERRORS / sizeof ERRORS[0]; i++)
        if (strcmp(ERRORS[i].code, code) == 0) return ERRORS[i].text;
    return code;
}

int social_call(const char *fn, cJSON *args, cJSON **out, char *err, size_t n) {
    if (out) *out = NULL;
    err[0] = '\0';
    char name[64];
    snprintf(name, sizeof name, "stroka_%s", fn);
    cJSON *res = NULL;
    int tok;
    long st = rpc(name, args, &res, &tok);
    cJSON_Delete(args);
    const char *code = NULL;
    if (tok == TOK_NONE) code = "not_logged_in";
    else if (tok == TOK_OFFLINE || st == 0) code = "offline";
    else if (st >= 200 && st < 300) {
        if (out) *out = res;
        else cJSON_Delete(res);
        return 200;
    } else {
        /* exception SQL : son message est le code (« room_full »…) */
        const char *m = cJSON_GetStringValue(cJSON_GetObjectItem(res, "message"));
        code = "server_error";
        if (m && strlen(m) < 32 && strspn(m, "abcdefghijklmnopqrstuvwxyz_") == strlen(m)) code = m;
        snprintf(err, n, "%s", code);
        cJSON_Delete(res);
        return error_http(err);
    }
    cJSON_Delete(res);
    snprintf(err, n, "%s", code);
    return error_http(code);
}

/* ---------- synchronisation ---------- */

static cJSON *ids_diff(const cJSON *a, const cJSON *b) {
    /* identifiants des membres de a absents de b */
    cJSON *out = cJSON_CreateArray();
    const cJSON *m;
    cJSON_ArrayForEach(m, cJSON_GetObjectItem(a, "members")) {
        if (!find_by(cJSON_GetObjectItem(b, "members"), "id", str_of(m, "id"))) cJSON_AddItemToArray(out, cJSON_CreateString(str_of(m, "id")));
    }
    return out;
}

/* Applique une réponse de stroka_sync (verrou tenu) */
static void apply_locked(cJSON *res, ev_list *ev) {
    int changed = 0;
    cJSON *me = cJSON_DetachItemFromObject(res, "me");
    if (!same_json(X.me, me)) {
        cJSON_Delete(X.me);
        X.me = me;
        me = NULL;
        changed = 1;
        ev_add(ev, "account", NULL, account_json_locked());
    }
    cJSON_Delete(me);

    /* amis et demandes (seulement si la liste a changé) */
    cJSON *fr = cJSON_GetObjectItem(res, "friends");
    if (fr) {
        cJSON *in = cJSON_DetachItemFromObject(res, "incoming"), *outg = cJSON_DetachItemFromObject(res, "outgoing");
        fr = cJSON_DetachItemFromObject(res, "friends");
        if (X.loaded) {
            const cJSON *e;
            cJSON_ArrayForEach(e, in) {
                if (find_by(X.incoming, "id", str_of(e, "id"))) continue;
                note_locked(SOC_NOTE_REQUEST, str_of(e, "id"), NULL, "%s veut être ton ami", display_of(e));
                cJSON *d = cJSON_CreateObject();
                cJSON_AddItemToObject(d, "from", cJSON_Duplicate(e, 1));
                ev_add(ev, "friend.request", NULL, d);
            }
            cJSON_ArrayForEach(e, fr) {
                if (find_by(X.outgoing, "id", str_of(e, "id")))
                    note_locked(SOC_NOTE_INFO, str_of(e, "id"), NULL, "%s a accepté ta demande d'ami", display_of(e));
            }
        }
        cJSON_Delete(X.friends), cJSON_Delete(X.incoming), cJSON_Delete(X.outgoing);
        X.friends = fr, X.incoming = in ? in : cJSON_CreateArray(), X.outgoing = outg ? outg : cJSON_CreateArray();
        ev_add(ev, "friends", NULL, friends_json_locked());
        changed = 1;
    }
    snprintf(X.fh, sizeof X.fh, "%s", str_of(res, "friends_hash"));

    /* invitations reçues */
    cJSON *inv = cJSON_DetachItemFromObject(res, "invites");
    if (inv) {
        const cJSON *e;
        cJSON_ArrayForEach(e, inv) {
            if (!X.loaded || find_by(X.invites, "id", str_of(e, "id"))) continue;
            char gname[64];
            if (api_game_name(str_of(e, "game"), gname, sizeof gname) != 0) snprintf(gname, sizeof gname, "%s", str_of(e, "game"));
            note_locked(SOC_NOTE_INVITE, str_of(e, "id"), str_of(e, "game"), "%s t'invite à jouer à %s", display_of(cJSON_GetObjectItem(e, "from")),
                        gname);
            ev_add(ev, "invite", str_of(e, "game"), cJSON_Duplicate(e, 1));
        }
        cJSON_Delete(X.invites);
        X.invites = inv;
        changed = 1;
    }
    snprintf(X.ih, sizeof X.ih, "%s", str_of(res, "invites_hash"));

    /* room */
    int history = 0;
    cJSON *room = cJSON_DetachItemFromObject(res, "room");
    if (room) {
        cJSON *old = X.room;
        int had = old && cJSON_IsObject(old), has = cJSON_IsObject(room);
        int same_room = had && has && strcmp(str_of(old, "id"), str_of(room, "id")) == 0;
        if (!same_room) { /* autre room (ou plus de room) : on repart de zéro pour les messages */
            cJSON_Delete(X.msgs);
            X.msgs = NULL;
            history = 1; /* les messages déjà là sont de l'historique : pas d'événement */
        }
        if (had && (!has || strcmp(str_of(old, "game"), str_of(room, "game")) != 0)) {
            cJSON *d = cJSON_CreateObject(); /* le jeu de l'ancienne room la voit partir */
            cJSON_AddNullToObject(d, "room");
            cJSON_AddItemToObject(d, "joined", cJSON_CreateArray());
            cJSON_AddItemToObject(d, "left", ids_diff(old, NULL));
            ev_add(ev, "room", str_of(old, "game"), d);
        }
        if (has) {
            cJSON *d = cJSON_CreateObject();
            cJSON_AddItemToObject(d, "room", cJSON_Duplicate(room, 1));
            cJSON_AddItemToObject(d, "joined", ids_diff(room, same_room ? old : NULL));
            cJSON_AddItemToObject(d, "left", same_room ? ids_diff(old, room) : cJSON_CreateArray());
            ev_add(ev, "room", str_of(room, "game"), d);
            if (same_room && X.loaded) {
                const char *me_id = str_of(X.me, "id");
                const cJSON *m;
                cJSON_ArrayForEach(m, cJSON_GetObjectItem(room, "members")) {
                    if (strcmp(str_of(m, "id"), me_id) != 0 && !find_by(cJSON_GetObjectItem(old, "members"), "id", str_of(m, "id")))
                        note_locked(SOC_NOTE_ROOM, str_of(m, "id"), str_of(room, "game"), "%s a rejoint la room", display_of(m));
                }
            }
        }
        cJSON_Delete(old);
        X.room = room;
        changed = 1;
    }
    snprintf(X.rh, sizeof X.rh, "%s", str_of(res, "room_hash"));

    /* nouveaux messages */
    const cJSON *msgs = cJSON_GetObjectItem(res, "messages");
    if (cJSON_GetArraySize(msgs) > 0) {
        if (!X.msgs) X.msgs = cJSON_CreateArray();
        const cJSON *m;
        cJSON_ArrayForEach(m, msgs) {
            const cJSON *idj = cJSON_GetObjectItem(m, "id");
            long long id = cJSON_IsNumber(idj) ? (long long)idj->valuedouble : 0;
            if (id <= X.since && !history) continue;
            if (id > X.since) X.since = id;
            cJSON_AddItemToArray(X.msgs, cJSON_Duplicate(m, 1));
            if (!history && X.loaded && has_room_locked()) ev_add(ev, "room.message", str_of(X.room, "game"), cJSON_Duplicate(m, 1));
        }
        while (cJSON_GetArraySize(X.msgs) > MAX_MSGS) cJSON_DeleteItemFromArray(X.msgs, 0);
        changed = 1;
    }
    if (changed) X.version++;
    X.loaded = 1;
}

static void set_state(int st, const char *err) {
    pthread_mutex_lock(&X.mu);
    if (X.state != st || strcmp(X.error, err ? err : "") != 0) X.version++;
    if (X.has_sess || st == SOC_LOGGED_OUT) X.state = st;
    snprintf(X.error, sizeof X.error, "%s", err ? err : "");
    pthread_mutex_unlock(&X.mu);
}

static void sync_once(void) {
    pthread_mutex_lock(&X.sync_mu);
    cJSON *p = cJSON_CreateObject();
    pthread_mutex_lock(&X.mu);
    if (X.status_req[0]) cJSON_AddStringToObject(p, "status", X.status_req);
    cJSON_AddNumberToObject(p, "since", (double)X.since);
    if (X.fh[0]) cJSON_AddStringToObject(p, "friends_hash", X.fh);
    if (X.ih[0]) cJSON_AddStringToObject(p, "invites_hash", X.ih);
    if (X.rh[0]) cJSON_AddStringToObject(p, "room_hash", X.rh);
    pthread_mutex_unlock(&X.mu);
    char slug[64], name[64], state[128], details[128];
    if (api_running_game(slug, sizeof slug, name, sizeof name, state, sizeof state, details, sizeof details)) {
        cJSON_AddStringToObject(p, "game", slug);
        cJSON_AddStringToObject(p, "game_name", name);
        cJSON_AddStringToObject(p, "state", state);
        cJSON_AddStringToObject(p, "details", details);
    }
    cJSON *args = cJSON_CreateObject();
    cJSON_AddItemToObject(args, "p", p);
    cJSON *res = NULL;
    int tok;
    long st = rpc("stroka_sync", args, &res, &tok);
    cJSON_Delete(args);
    if (tok == TOK_NONE) {
        /* plus de session : drop_session a déjà tout effacé */
    } else if (tok == TOK_OFFLINE || st == 0) {
        set_state(SOC_OFFLINE, "serveurs Stroka injoignables");
    } else if (st == 200 && cJSON_IsObject(res)) {
        ev_list ev = {0};
        pthread_mutex_lock(&X.mu);
        X.status_req[0] = '\0';
        apply_locked(res, &ev);
        pthread_mutex_unlock(&X.mu);
        set_state(SOC_ONLINE, NULL);
        ev_flush(&ev);
    } else {
        const char *code = cJSON_GetStringValue(cJSON_GetObjectItem(res, "code"));
        /* fonction absente : la base n'a pas encore les comptes (supabase/schema.sql à relancer) */
        set_state(SOC_OFFLINE, code && strcmp(code, "PGRST202") == 0 ? "le serveur n'a pas encore les comptes Stroka (schéma à mettre à jour)"
                                                                     : "erreur du serveur Stroka");
    }
    cJSON_Delete(res);
    pthread_mutex_lock(&X.mu);
    X.last_sync = mono_ms();
    pthread_mutex_unlock(&X.mu);
    pthread_mutex_unlock(&X.sync_mu);
}

void social_sync_now(void) {
    pthread_mutex_lock(&X.sess_mu);
    int has = X.has_sess;
    pthread_mutex_unlock(&X.sess_mu);
    if (has) sync_once();
}

void social_sync_if_older(int ms) {
    pthread_mutex_lock(&X.mu);
    int old = mono_ms() - X.last_sync > ms;
    pthread_mutex_unlock(&X.mu);
    if (old) social_sync_now();
}

static void *sync_thread(void *arg) {
    (void)arg;
    for (;;) {
        pthread_mutex_lock(&X.mu);
        int stop = X.stopping;
        pthread_mutex_unlock(&X.mu);
        if (stop) break;
        social_sync_now();

        int playing = api_running_game(NULL, 0, NULL, 0, NULL, 0, NULL, 0);
        pthread_mutex_lock(&X.mu);
        int ms = has_room_locked() ? 2000 : X.foreground || playing ? 5000 : 15000;
        if (X.state == SOC_OFFLINE && ms < 10000) ms = 10000;
        if (!X.has_sess) ms = 3600 * 1000; /* rien à faire avant une connexion (qui réveille le fil) */
        struct timespec until;
        clock_gettime(CLOCK_REALTIME, &until);
        until.tv_sec += ms / 1000;
        until.tv_nsec += (long)(ms % 1000) * 1000000L;
        if (until.tv_nsec >= 1000000000L) until.tv_sec++, until.tv_nsec -= 1000000000L;
        while (!X.wake && !X.stopping)
            if (pthread_cond_timedwait(&X.cv, &X.mu, &until) != 0) break;
        X.wake = 0;
        pthread_mutex_unlock(&X.mu);
    }
    return NULL;
}

static void wake(void) {
    pthread_mutex_lock(&X.mu);
    X.wake = 1;
    pthread_cond_broadcast(&X.cv);
    pthread_mutex_unlock(&X.mu);
}

void social_start(void) {
    pthread_mutex_lock(&X.mu);
    int started = X.started;
    X.started = 1;
    pthread_mutex_unlock(&X.mu);
    if (started) return;
    sb_session_set_file("stroka_account.json"); /* account.json : jetons Microsoft (auth.c) */
    if (!supabase_configured()) return;
    sb_session s;
    if (sb_session_load(&s) == 0) {
        pthread_mutex_lock(&X.sess_mu);
        X.sess = s;
        X.has_sess = 1;
        pthread_mutex_unlock(&X.sess_mu);
        pthread_mutex_lock(&X.mu);
        X.state = SOC_CONNECTING;
        pthread_mutex_unlock(&X.mu);
    }
    pthread_t th;
    if (pthread_create(&th, NULL, sync_thread, NULL) == 0) pthread_detach(th);
}

void social_stop(void) {
    pthread_mutex_lock(&X.mu);
    X.stopping = 1;
    pthread_cond_broadcast(&X.cv);
    int online = X.state == SOC_ONLINE;
    pthread_mutex_unlock(&X.mu);
    if (online) { /* hors ligne tout de suite pour les amis, et la room ne garde pas un membre absent */
        char err[32];
        social_call("sign_off", NULL, NULL, err, sizeof err);
    }
}

void social_set_foreground(int on) {
    pthread_mutex_lock(&X.mu);
    int was = X.foreground;
    X.foreground = on;
    pthread_mutex_unlock(&X.mu);
    if (on && !was) wake(); /* fenêtre rouverte : état frais tout de suite */
}

int social_state(void) {
    pthread_mutex_lock(&X.mu);
    int s = X.state;
    pthread_mutex_unlock(&X.mu);
    return s;
}

int social_version(void) {
    pthread_mutex_lock(&X.mu);
    int v = X.version;
    pthread_mutex_unlock(&X.mu);
    return v;
}

/* ---------- compte ---------- */

static void take_session(sb_session *s) {
    pthread_mutex_lock(&X.sess_mu);
    sb_session_free(&X.sess);
    X.sess = *s;
    X.has_sess = 1;
    pthread_mutex_unlock(&X.sess_mu);
    ev_list ev = {0};
    pthread_mutex_lock(&X.mu);
    clear_locked(&ev);
    X.state = SOC_CONNECTING;
    pthread_mutex_unlock(&X.mu);
    ev_flush(&ev);
    social_sync_now();
    wake();
}

int social_sign_in(const char *email, const char *password) {
    social_start();
    sb_session s = {0};
    if (sb_sign_in(email, password, &s) != 0) {
        sb_session_free(&s);
        return -1;
    }
    take_session(&s);
    return 0;
}

int social_sign_up(const char *email, const char *password, const char *username, int *confirm) {
    social_start();
    *confirm = 0;
    if (!username || strlen(username) < 3 || strlen(username) > 20 ||
        strspn(username, "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_") != strlen(username)) {
        set_error("pseudo : 3 à 20 caractères parmi lettres, chiffres et _");
        return -1;
    }
    /* pseudo libre ? (sans compte) */
    cJSON *a = cJSON_CreateObject();
    cJSON_AddStringToObject(a, "p_username", username);
    http_resp r;
    int rc = sb_rpc(NULL, "stroka_username_available", a, &r);
    cJSON_Delete(a);
    if (rc != 0) {
        http_resp_free(&r);
        set_error("serveurs Stroka injoignables");
        return -1;
    }
    int free_name = r.status == 200 && r.body && strncmp(r.body, "true", 4) == 0;
    int missing = r.status == 404; /* base pas encore à jour */
    http_resp_free(&r);
    if (missing) {
        set_error("le serveur n'a pas encore les comptes Stroka (schéma à mettre à jour)");
        return -1;
    }
    if (!free_name) {
        set_error("ce pseudo est déjà pris");
        return -1;
    }
    sb_session s = {0};
    if (sb_sign_up(email, password, username, &s, confirm) != 0) {
        sb_session_free(&s);
        return -1;
    }
    if (*confirm) {
        sb_session_free(&s);
        return 0;
    }
    take_session(&s);
    return 0;
}

void social_sign_out(void) {
    char err[32];
    social_call("sign_off", NULL, NULL, err, sizeof err);
    char *t = NULL;
    if (token_get(0, &t) == TOK_OK) sb_sign_out(t);
    free(t);
    drop_session();
}

int social_set_profile(const char *username, const char *display_name) {
    cJSON *a = cJSON_CreateObject();
    if (username) cJSON_AddStringToObject(a, "p_username", username);
    if (display_name) cJSON_AddStringToObject(a, "p_display_name", display_name);
    char err[32];
    int st = social_call("set_profile", a, NULL, err, sizeof err);
    if (st != 200) {
        set_error("%s", social_error_text(err));
        return -1;
    }
    social_sync_now();
    return 0;
}

int social_set_status(const char *status) {
    pthread_mutex_lock(&X.mu);
    snprintf(X.status_req, sizeof X.status_req, "%s", status);
    pthread_mutex_unlock(&X.mu);
    social_sync_now();
    return 0;
}

/* ---------- état ---------- */

cJSON *social_snapshot(void) {
    static const char *names[] = {"logged_out", "connecting", "online", "offline"};
    pthread_mutex_lock(&X.sess_mu);
    char email[256];
    snprintf(email, sizeof email, "%s", X.has_sess && X.sess.email ? X.sess.email : "");
    pthread_mutex_unlock(&X.sess_mu);
    pthread_mutex_lock(&X.mu);
    cJSON *o = cJSON_CreateObject();
    cJSON_AddStringToObject(o, "state", names[X.state]);
    cJSON_AddStringToObject(o, "error", X.error);
    cJSON_AddStringToObject(o, "email", email);
    cJSON_AddItemToObject(o, "me", X.me ? cJSON_Duplicate(X.me, 1) : cJSON_CreateNull());
    cJSON_AddItemToObject(o, "friends", X.friends ? cJSON_Duplicate(X.friends, 1) : cJSON_CreateArray());
    cJSON_AddItemToObject(o, "incoming", X.incoming ? cJSON_Duplicate(X.incoming, 1) : cJSON_CreateArray());
    cJSON_AddItemToObject(o, "outgoing", X.outgoing ? cJSON_Duplicate(X.outgoing, 1) : cJSON_CreateArray());
    cJSON_AddItemToObject(o, "invites", X.invites ? cJSON_Duplicate(X.invites, 1) : cJSON_CreateArray());
    cJSON_AddItemToObject(o, "room", has_room_locked() ? cJSON_Duplicate(X.room, 1) : cJSON_CreateNull());
    pthread_mutex_unlock(&X.mu);
    return o;
}

int social_room(char *id, size_t n, char *game, size_t m) {
    pthread_mutex_lock(&X.mu);
    int has = has_room_locked();
    if (id && n) snprintf(id, n, "%s", has ? str_of(X.room, "id") : "");
    if (game && m) snprintf(game, m, "%s", has ? str_of(X.room, "game") : "");
    pthread_mutex_unlock(&X.mu);
    return has;
}

cJSON *social_messages(long long since, long long *next) {
    cJSON *out = cJSON_CreateArray();
    pthread_mutex_lock(&X.mu);
    const cJSON *m;
    cJSON_ArrayForEach(m, X.msgs) {
        const cJSON *idj = cJSON_GetObjectItem(m, "id");
        if (cJSON_IsNumber(idj) && (long long)idj->valuedouble > since) cJSON_AddItemToArray(out, cJSON_Duplicate(m, 1));
    }
    if (next) *next = X.since;
    pthread_mutex_unlock(&X.mu);
    return out;
}

void social_game_closed(const char *slug) {
    char game[64];
    if (!slug || !social_room(NULL, 0, game, sizeof game) || strcmp(game, slug) != 0) return;
    char err[32];
    if (social_call("room_leave", NULL, NULL, err, sizeof err) == 200) social_sync_now();
}
