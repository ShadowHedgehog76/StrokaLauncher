#ifndef STROKA_EXTGAME_H
#define STROKA_EXTGAME_H

/* Jeux externes (Godot, Unity, n'importe quel exécutable) : un dossier de fichiers par système, publié comme un pack
 * (fichiers « windows/… », « macos/… », « linux/… »), installé dans data/games/<slug>/ et lancé tel quel. */

#include "auth.h"
#include "game.h"
#include "pack.h"
#include "util.h"

/* Installe ou met à jour les fichiers du jeu pour ce système. full_check : relit l'empreinte de chaque fichier
 * (« Réparer ») au lieu de la vérification rapide (taille + date). 0 si OK. */
int extgame_install(const pack *p, int full_check);

/* Installe puis lance le jeu (bloquant jusqu'à sa fermeture) ; acc peut être NULL (pas de compte : le jeu le saura
 * par l'API). Avec opts->no_launch : installation seulement. */
int extgame_launch(const account *acc, const pack *p, const launch_opts *opts);

/* Fichiers qui peuvent être le programme à lancer, du plus probable au moins probable.
 * paths : chemins relatifs au dossier du système (ex : "MonJeu.exe", "MonJeu.app/Contents/MacOS/MonJeu") ;
 * base_dir : dossier où lire ces fichiers pour reconnaître les exécutables à leur contenu (NULL : noms seulement). */
void extgame_candidates(const char *const *paths, int n, int os, const char *base_dir, strvec *out);

/* Système dont un dossier semble être l'export (exe Windows, app macOS, binaire Linux), -1 si on ne sait pas */
int extgame_detect_os(const char *const *paths, int n, const char *base_dir);

#endif
