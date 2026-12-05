#ifndef STROKA_SOCIAL_H
#define STROKA_SOCIAL_H

/* Compte Stroka, amis et rooms.
 *
 * Le launcher garde la session Supabase du joueur (data/stroka_account.json, lisible par lui seul) et se synchronise avec la
 * fonction SQL stroka_sync (supabase/schema.sql) : présence, amis, demandes d'ami, invitations, room et messages.
 * Rythme : toutes les 2 s dans une room, 5 s quand un jeu tourne ou que la fenêtre est visible, 15 s sinon ; une
 * action (inviter, rejoindre…) synchronise tout de suite. Chaque changement devient un événement de l'API locale.
 *
 * Les jeux n'y accèdent que par l'API locale (api.c, docs/API.md) : ils ne voient jamais la session ni l'e-mail.
 * Tout est appelable depuis n'importe quel fil ; les fonctions qui parlent au serveur sont bloquantes. */

#include <stddef.h>

#include "../third_party/cjson/cJSON.h"

enum { SOC_LOGGED_OUT, SOC_CONNECTING, SOC_ONLINE, SOC_OFFLINE };

void social_start(void);            /* reprend la session enregistrée et lance la synchronisation (une seule fois) */
void social_stop(void);             /* fermeture du launcher : hors ligne tout de suite, room quittée */
void social_set_foreground(int on); /* fenêtre du launcher visible : synchronisation plus fréquente */
int social_state(void);
int social_version(void);           /* augmente à chaque changement de l'état (l'interface le relit alors) */

/* ---------- compte (bloquant ; 0 si OK, sinon last_error()) ---------- */

int social_sign_in(const char *email, const char *password);
/* Inscription. *confirm = 1 : Supabase a envoyé un e-mail de confirmation, se connecter après l'avoir ouvert */
int social_sign_up(const char *email, const char *password, const char *username, int *confirm);
void social_sign_out(void);
int social_set_profile(const char *username, const char *display_name); /* NULL : inchangé */
int social_set_status(const char *status);                              /* online, busy, invisible */

/* ---------- état ---------- */

/* Copie de l'état, à libérer : {"state": "online"|"offline"|"connecting"|"logged_out", "error", "email", "me",
 * "friends", "incoming", "outgoing", "invites", "room"} (listes vides et room null tant que rien n'est connu) */
cJSON *social_snapshot(void);
/* Room actuelle : 1 et son identifiant et son jeu ; 0 sans room */
int social_room(char *id, size_t n, char *game, size_t m);
/* Messages de la room reçus après since (tableau à libérer) ; *next : identifiant du dernier */
cJSON *social_messages(long long since, long long *next);

/* ---------- actions ---------- */

/* Appelle la fonction SQL stroka_<fn> (args pris en charge, NULL : aucun paramètre). Renvoie le statut HTTP à donner
 * au jeu : 200 et *out (réponse, à libérer ; out peut être NULL), sinon le code d'erreur dans err (« room_full »,
 * « not_logged_in », « offline »…). */
int social_call(const char *fn, cJSON *args, cJSON **out, char *err, size_t n);
const char *social_error_text(const char *code); /* message lisible (français) pour un code d'erreur */
void social_sync_now(void);                      /* synchronise tout de suite, en attendant la réponse */
void social_sync_if_older(int ms);               /* idem si la dernière synchronisation date de plus de ms */
void social_game_closed(const char *slug);       /* le jeu s'est fermé : la room de ce jeu est quittée */

/* ---------- avis pour l'interface du launcher ---------- */

enum { SOC_NOTE_INFO, SOC_NOTE_REQUEST, SOC_NOTE_INVITE, SOC_NOTE_ROOM };
typedef struct {
    int kind;
    char text[256];
    char id[64];   /* demande : identifiant du joueur ; invitation : identifiant de l'invitation */
    char game[64]; /* invitation : jeu */
} social_note;

int social_poll_note(social_note *out); /* 1 si un avis a été lu */

#endif
