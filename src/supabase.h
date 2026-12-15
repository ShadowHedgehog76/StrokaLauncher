#ifndef STROKA_SUPABASE_H
#define STROKA_SUPABASE_H

#include <stddef.h>

#include "http.h"

/* Renseignés à la compilation depuis supabase.env (voir Makefile) */
#ifndef SUPABASE_URL
#define SUPABASE_URL ""
#endif
#ifndef SUPABASE_KEY
#define SUPABASE_KEY ""
#endif

/* Base partagée avec d'autres projets : tables, fonctions et bucket du launcher portent ce préfixe */
#define SB_PREFIX "strokalauncher_"
#define SUPABASE_BUCKET SB_PREFIX "packs"

int supabase_configured(void);

/* Requête vers l'API REST / Auth / Storage.
 * path : ex. "/rest/v1/" SB_PREFIX "packs?select=*". token : JWT utilisateur ou NULL (accès public).
 * extra : en-têtes supplémentaires (terminés par NULL) ou NULL. */
int sb_request(const char *method, const char *path, const char *token, const char *const *extra, const void *body,
               size_t body_len, http_resp *r);

/* Message d'erreur lisible depuis une réponse Supabase */
const char *sb_error_message(const http_resp *r);

/* URL publique d'un objet du bucket (à libérer) */
char *sb_public_url(const char *object_path);

/* Envoie un fichier dans le bucket ; réussit aussi si l'objet existe déjà. */
int sb_upload(const char *token, const char *object_path, const void *data, size_t len, const char *content_type);

/* ---------- authentification (app admin) ---------- */

typedef struct {
    char *access_token;
    char *refresh_token;
    char *email;
    char *user_id;
    long long expires_at;
} sb_session;

/* Fichier de la session dans le dossier de données (« admin_session.json » par défaut ; le launcher : « account.json ») */
void sb_session_set_file(const char *name);

int sb_sign_in(const char *email, const char *password, sb_session *s);
/* Inscription, puis connexion immédiate (le serveur confirme les comptes d'office : il n'envoie pas d'e-mail) */
int sb_sign_up(const char *email, const char *password, const char *username, sb_session *s);
void sb_sign_out(const char *access_token); /* révoque la session côté serveur (sans attendre de réponse utile) */
/* Appel d'une fonction SQL (POST /rest/v1/rpc/<SB_PREFIX><fn>) ; args : objet JSON des paramètres (NULL : aucun) */
int sb_rpc(const char *token, const char *fn, const cJSON *args, http_resp *r);
int sb_refresh(sb_session *s);
int sb_refresh_status(sb_session *s, long *http_status); /* *http_status : 0 sans réponse (hors ligne), 400 session révoquée… */
int sb_ensure_session(sb_session *s); /* rafraîchit si expiration proche */
int sb_is_admin(const sb_session *s);
void sb_session_free(sb_session *s);
int sb_session_load(sb_session *s);
int sb_session_save(const sb_session *s);
void sb_session_clear(void);

#endif
