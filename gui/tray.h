#ifndef STROKA_TRAY_H
#define STROKA_TRAY_H

/* Icône du launcher dans la barre des menus (macOS), la zone de notification (Windows) ou la zone d'état (Linux,
 * AppIndicator chargé à l'exécution). Un clic ouvre le menu « Ouvrir Stroka » / « Fermer Stroka » : fermer la fenêtre
 * la range, le launcher reste ouvert en arrière-plan (API locale des jeux, mises à jour). */

enum { TRAY_NONE, TRAY_OPEN, TRAY_QUIT };

/* Met l'icône en place (après InitWindow, sur le fil principal). png : icône (64x64 conseillé) ; tip : infobulle.
 * 0 si l'icône est affichée ; sinon fermer la fenêtre doit quitter le launcher (plus aucun moyen de la rouvrir). */
int tray_init(const char *png, const char *tip);
/* Action choisie depuis le dernier appel (TRAY_NONE, TRAY_OPEN, TRAY_QUIT), à appeler à chaque image */
int tray_poll(void);
/* Fenêtre rangée (1) ou affichée (0) : macOS retire l'icône du Dock quand elle est rangée */
void tray_app_hidden(int hidden);
void tray_shutdown(void);

#endif
