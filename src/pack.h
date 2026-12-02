#ifndef STROKA_PACK_H
#define STROKA_PACK_H

#include "../third_party/cjson/cJSON.h"

/* Morceau d'un gros fichier : le stockage limite la taille d'un objet (50 Mo sur l'offre gratuite de Supabase), les
 * gros fichiers des jeux externes sont donc envoyés en morceaux, recollés dans l'ordre à l'installation. */
typedef struct {
    char *url;
    char sha1[41];
    long long size;
} pack_part;

/* Taille d'un morceau (et taille au-delà de laquelle un fichier de jeu externe est découpé) */
#define PACK_PART_SIZE (40LL * 1024 * 1024)

typedef struct {
    char *path; /* relatif au dossier du jeu, ex : mods/create.jar ; jeu externe : windows/MonJeu.exe */
    char *url;  /* fichier découpé : URL du premier morceau */
    char sha1[41];
    long long size;
    char kind[8]; /* mod | config | other */
    char *local;  /* app admin : fichier local pas encore envoyé (sinon NULL) */
    pack_part *parts; /* fichier découpé : morceaux dans l'ordre (sinon NULL) */
    int nparts;
} pack_file;

/* Jeux externes : un dossier de fichiers par système */
enum { GAME_WINDOWS, GAME_MACOS, GAME_LINUX, GAME_OS_COUNT };
extern const char *const GAME_OS_IDS[GAME_OS_COUNT];    /* "windows", "macos", "linux" (préfixe des fichiers) */
extern const char *const GAME_OS_LABELS[GAME_OS_COUNT]; /* "Windows", "macOS", "Linux" */
int game_os_current(void);                              /* système de cette machine */

typedef struct pack {
    char *id; /* NULL tant que le pack n'est pas enregistré */
    char *slug;
    char *name;
    char *description;
    char *mc_version;
    char *loader; /* vanilla | fabric | forge | neoforge */
    char *loader_version;
    char *server_address;
    char *logo_url;
    char *banner_url;
    char *theme;         /* fond animé (launcher et menus du jeu) : "night", "snow"… ; vide = thème par défaut */
    char *access_key;    /* pack privé : visible seulement avec cette clé (vide = public) */
    char *kind;          /* "minecraft" : pack Minecraft ; "game" : jeu externe (fichiers par système, lancés tels quels) */
    char *game_version;  /* jeu externe : version affichée (ex : 1.0.2) */
    char *game_exec[GAME_OS_COUNT]; /* jeu externe : fichier lancé, relatif au dossier du système (ex : MonJeu.exe) */
    char *game_args[GAME_OS_COUNT]; /* jeu externe : arguments (séparés par des espaces, "…" pour les regrouper) */
    int local;           /* pack solo créé par le joueur (enregistré sur cet ordinateur) */
    int published;
    int allow_user_mods; /* le joueur peut ajouter ses propres mods (launcher) */
    int revision;
    int sort_order;
    pack_file *files;
    int nfiles, cap;
} pack;

typedef struct {
    pack *v;
    int n;
} pack_list;

void pack_init(pack *p);
void pack_free(pack *p);
void pack_copy(pack *dst, const pack *src);
void pack_set(char **field, const char *value);
pack_file *pack_add_file(pack *p, const char *path, const char *url, const char *sha1, long long size, const char *kind);
void pack_file_add_part(pack_file *f, const char *url, const char *sha1, long long size);
void pack_file_clear_parts(pack_file *f);
void pack_remove_file(pack *p, int index);
int pack_find_file(const pack *p, const char *path);
int pack_count_kind(const pack *p, const char *kind);

int pack_from_json(const cJSON *j, pack *p);
cJSON *pack_files_to_json(const pack *p);

/* Libellé du loader, ex : « NeoForge 21.1.250 » ; jeu externe : « Jeu » */
void pack_loader_label(const pack *p, char *out, size_t n);

/* Jeu externe ? */
int pack_is_game(const pack *p);
/* Jeu externe : fichiers d'un système (nombre, taille totale) ; 0 fichier = jeu indisponible sur ce système */
long long pack_game_size(const pack *p, int os, int *nfiles);
/* Jeu externe : colonne « game » de la base (version, fichier lancé et arguments par système), à libérer */
cJSON *pack_game_to_json(const pack *p);

/* Récupère les packs publiés (Supabase), avec repli sur le cache local hors ligne.
 * token : JWT admin pour voir aussi les brouillons, ou NULL. */
int packs_fetch(pack_list *out, const char *token);
void packs_free(pack_list *l);

/* Clés d'accès des packs privés, séparées par des virgules (envoyées avec chaque récupération des packs) */
void packs_set_access_keys(const char *csv);

/* Dossier de jeu d'un pack (à libérer) : instances/<slug>, jeu externe : games/<slug> */
char *pack_instance_dir(const pack *p);

#endif
