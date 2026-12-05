#ifndef STROKA_API_H
#define STROKA_API_H

/* API locale du launcher : les jeux (Godot, Unity…) et les mods Minecraft lancés par le launcher lui parlent en
 * HTTP + JSON sur 127.0.0.1 (référence complète : docs/API.md).
 *
 * - Le launcher passe au jeu STROKA_API_URL et STROKA_API_TOKEN (variables d'environnement). Le jeton est propre à
 *   la partie : le launcher sait ainsi quel jeu l'appelle.
 * - Pour développer sans passer par le launcher (jeu lancé depuis l'éditeur Godot…), data/api.json donne l'adresse
 *   et un jeton « développeur » (lisible par l'utilisateur seul).
 * - Seules les requêtes locales sont servies ; celles d'un navigateur (en-tête Origin) sont refusées. */

#include <stddef.h>

#include "../third_party/cjson/cJSON.h"
#include "pack.h"
#include "util.h"

#define API_VERSION 1
#define API_PORT 47865 /* port préféré ; un port libre est pris s'il est occupé */

/* Démarre le serveur (une seule fois) et écrit data/api.json. 0 si OK. */
int api_start(void);
/* Prévient les jeux (événement « shutdown ») et retire data/api.json */
void api_stop(void);
/* Adresse du serveur (« http://127.0.0.1:47865 »), "" s'il ne tourne pas */
const char *api_url(void);
/* Jeton développeur (celui de data/api.json), "" s'il ne tourne pas */
const char *api_dev_token(void);

/* ---------- parties ---------- */

/* Nouvelle partie de ce pack / jeu : jeton (64 caractères) écrit dans token. 0 si OK. */
int api_session_open(const pack *p, char *token, size_t n);
void api_session_close(const char *token);
/* Variables d'environnement à passer au jeu (« NOM=valeur ») ajoutées à out : STROKA_API_URL, STROKA_API_TOKEN,
 * STROKA_API_VERSION, STROKA_GAME, STROKA_GAME_DIR, STROKA_LAUNCHER_VERSION. Rien si le serveur ne tourne pas. */
void api_session_env(const char *token, const pack *p, const char *game_dir, strvec *out);

/* ---------- état publié par le launcher (appelable depuis n'importe quel fil) ---------- */

void api_set_player(const char *name, const char *uuid); /* NULL ou "" : pas de compte */
void api_set_skin(const void *png, size_t len);          /* skin du joueur (PNG 64x64) */
void api_set_packs(const pack_list *l);                  /* packs et jeux (révisions installées lues sur le disque) */
void api_set_selected(const char *slug);                 /* pack affiché dans le launcher */
void api_pack_installed(const pack *p);                  /* pack / jeu tout juste installé ou mis à jour */

/* ---------- demandes des jeux à l'interface (lues à chaque image) ---------- */

enum { API_UI_NOTIFY = 1, API_UI_SHOW };
typedef struct {
    int type;       /* API_UI_NOTIFY : notification ; API_UI_SHOW : ramener le launcher au premier plan */
    int kind;       /* notification : 0 info, 1 succès, 2 erreur */
    char game[64];  /* slug du jeu qui demande ("" : outil de développement) */
    char text[256];
} api_ui_msg;

/* 1 si une demande a été lue dans out */
int api_poll_ui(api_ui_msg *out);

/* Statut envoyé par le jeu en cours (« Niveau 3 », « En ligne · 4 joueurs »…) ; chaînes vides sinon */
void api_presence(const char *slug, char *state, size_t n, char *details, size_t m);

/* Partie en cours (la plus récente) : 1 et son jeu, son nom et son statut ; 0 si aucun jeu ne tourne.
 * Chaque sortie peut être NULL. */
int api_running_game(char *slug, size_t n, char *name, size_t nn, char *state, size_t sn, char *details, size_t dn);
/* Nom affiché d'un jeu ou pack ; 0 si connu */
int api_game_name(const char *slug, char *out, size_t n);

/* ---------- compte Stroka, amis et rooms (social.c) ---------- */

/* Événement pour les jeux (data pris en charge) ; game : seul ce jeu le reçoit (NULL ou "" : tous) */
void api_social_event(const char *type, const char *game, cJSON *data);

#endif
