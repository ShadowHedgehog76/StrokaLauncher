# Stroka Launcher

Launcher Minecraft en C avec interface graphique, pour les serveurs Stroka : les packs (mods, configs,
menus) sont publiés sur Supabase et installés automatiquement. Un **compte Microsoft possédant
Minecraft Java Edition** est obligatoire pour jouer.

- **StrokaLauncher** : l'app des joueurs (packs, installation automatique, connexion au serveur).
- **stroka-cli** : version terminal du launcher.

## Compiler

Dépendances : un compilateur C, libcurl et zlib. raylib, cJSON, le décodeur WebP et la police
Poppins sont fournis dans le projet.

```sh
make        # StrokaLauncher et stroka-cli
make app    # macOS : build/StrokaLauncher.app
```

| Système | Paquets |
| --- | --- |
| macOS | Xcode Command Line Tools (`xcode-select --install`) |
| Ubuntu / Debian | `sudo apt install build-essential libcurl4-openssl-dev zlib1g-dev libx11-dev libxrandr-dev libxinerama-dev libxcursor-dev libxi-dev libgl1-mesa-dev` |
| Arch / SteamOS | `sudo pacman -S base-devel curl zlib libx11 libxrandr libxinerama libxcursor libxi mesa` |
| Windows | [MSYS2](https://www.msys2.org), terminal **MINGW64** : `pacman -S make mingw-w64-x86_64-gcc mingw-w64-x86_64-curl mingw-w64-x86_64-zlib`, puis `make CC=gcc HOSTCC=gcc` |

Sous Linux, les fenêtres de choix de fichier utilisent `zenity` (GNOME) ou `kdialog` (KDE, SteamOS).

### Paquets et releases (GitHub Actions)

`.github/workflows/build.yml` compile à chaque push :

- **Windows** : `StrokaLauncher-Setup-Windows-x64.exe`, **installateur** (Inno Setup, en français) : installation
  pour l'utilisateur (sans droits administrateur) dans `%LOCALAPPDATA%\Programs\Stroka Launcher`, menu Démarrer,
  raccourci Bureau au choix, désinstallation depuis « Applications et fonctionnalités » (les données peuvent être
  gardées) ; et `StrokaLauncher-Windows-x64.zip` (version portable, utilisée par la mise à jour automatique) ;
- **macOS** : `StrokaLauncher-macOS.dmg`, **image disque** (glisser l'app sur Applications), application universelle
  Apple Silicon + Intel, non signée : au premier lancement, clic droit → **Ouvrir** ; `StrokaLauncher-macOS.zip`
  sert à la mise à jour automatique. Lancé depuis Téléchargements ou depuis l'image disque, le launcher propose de
  **se déplacer dans Applications** ;
- **Linux** : `StrokaLauncher-x86_64.AppImage` (Ubuntu 22.04+, Arch, SteamOS en mode bureau…) : au premier
  lancement, le launcher propose de **s'installer** (copie dans `~/.local/bin`, raccourci et icône dans le menu des
  applications) ; et une archive `.tar.gz`.
- Réglages → À propos → **Désinstaller** (tous les systèmes) : retire le launcher (menu, raccourcis, fichiers du
  programme ; sous Windows avec son désinstallateur) en gardant les données, sauf si « Supprimer aussi toutes mes
  données » est coché.

Avant le premier build, ajoute dans **Settings → Secrets and variables → Actions** les secrets `SUPABASE_URL` et
`SUPABASE_KEY` (clé publishable), et `DISCORD_WEBHOOK` (webhook du salon qui reçoit les rapports de plantage ;
sans lui, le bouton « Envoyer sur Discord » est désactivé). Pour publier une version : `git tag v1.0.0 && git push origin v1.0.0` — une
release GitHub est créée avec tous les paquets.

### Mises à jour automatiques du launcher

Le launcher vérifie la dernière release GitHub au démarrage puis toutes les 6 heures. Si une version plus
récente existe, un bouton **Mise à jour x.y.z** apparaît en haut à droite : il télécharge le paquet du système,
remplace l'application et redémarre (macOS : le `.app` ; Windows : l'exécutable et ses DLL ; Linux :
l'AppImage — l'archive `.tar.gz` ouvre simplement la page de téléchargement). La version vient du tag
(`v1.2.3`) ; une compilation locale est en version `dev` et ne se met pas à jour.


Configuration : copie `supabase.env.example` en `supabase.env` (adresse du serveur et clé publique,
jamais la clé `service_role` / `sb_secret_…`). Le serveur est un Supabase auto-hébergé, `database.stroka.cloud`,
**partagé avec d'autres projets** : tout ce qui est au launcher (tables, fonctions, règles, bucket) commence par
`strokalauncher_`. Le schéma est dans `supabase/schema.sql` : à relancer en entier dans l'éditeur SQL du Studio
après une mise à jour (il peut être rejoué sans rien perdre, et ne touche à rien d'autre). Les comptes sont
communs à tous les projets de la base ; le serveur n'envoie aucun e-mail et confirme les comptes d'office.

## Côté joueur

- Les packs publiés s'affichent dans la barre de gauche ; chaque pack a son propre dossier de jeu
  (`instances/<identifiant>`) et partage Java, Minecraft et les bibliothèques avec les autres.
- Au clic sur **JOUER** : Java (runtime officiel Mojang), Minecraft, le loader et les fichiers du pack
  s'installent ; seuls les fichiers modifiés sont retéléchargés ensuite.
- Mods : toujours identiques au pack (les mods retirés du pack sont supprimés). Les `.jar` ajoutés
  à la main dans le dossier `mods/` sont conservés.
- **Mes mods** (page Mods, ou Réglages → *Mods pour tous les packs*) : le joueur ajoute ses propres mods
  côté client, pour **ce pack** ou pour **tous les packs** :
  - recherche Modrinth (pour un pack : filtrée sur son loader et sa version) ; la version adaptée à chaque
    pack, avec ses dépendances obligatoires, est installée au lancement ;
  - ou un `.jar` (bouton ou glisser-déposer), installé seulement dans les packs du même loader ;
  - si le pack fournit déjà le mod, la version du pack est gardée ; un mod retiré de la liste est supprimé
    du dossier au lancement suivant ; hors ligne, la version déjà installée est conservée ;
  - la page Mods sépare deux catégories, **Mods du pack** et **Mes mods** ; badges PERSO (ce pack), TOUS (tous les packs), À INSTALLER, MANUEL, et
    une corbeille au survol pour les retirer ;
  - un pack peut les **bloquer** :
    le dossier `mods` reste alors identique au pack (mods perso retirés, `.jar` déposés à la main mis de
    côté dans `.stroka/mods-desactives` et remis en place si l'option est réactivée).
- **Accueil** : profil en haut à gauche (tête du skin, compte ; clic pour en changer), rail des icônes de
  tous les packs à gauche (en ligne puis solo ; **+** : nouveau pack solo ou clé d'accès), pack choisi au
  centre (titre, description, cartes Mods / Mémoire / Joueurs), et en bas la bulle **Bibliothèque**, la
  barre d'infos (loader, versions, état, ou progression) et le bouton **Jouer ▾** (le menu ▾ : Mods,
  Réglages, Dossier, Modifier le pack, Joueurs en ligne, Importer). La Bibliothèque montre tous les packs
  (recherche, filtres Tous / Minecraft / Jeux / Solo). Boutique et actus : affichés barrés, pour plus tard.
- **Packs solo** : page d'édition façon admin (**+** du rail, ou « Modifier le pack » du menu ▾) — onglet
  *Général* (nom, description, icône, loader et versions, fond animé avec aperçus) et onglet *Mods*
  (recherche Modrinth filtrée sur la version du pack, `.jar`, liste filtrable avec icônes). Enregistrés sur
  l'ordinateur (`local_packs.json`) ; suppression depuis la même page.
- **Fonds créés dans l'éditeur** : un pack peut utiliser un fond fait dans l'éditeur de l'admin (thème
  `scene:<id>`, table `scenes`) — grille de blocs qui défile en boucle, éléments animés (bateaux, trains,
  avions, dirigeables, moulins…) sur le ciel d'un thème de base. Le launcher le télécharge avec la liste des
  packs et le garde en cache (`cache/scenes/`).
- **Joueurs en ligne** : un clic sur la carte « Joueurs en ligne » ouvre la liste des joueurs connectés au
  serveur du pack (avec leur tête de skin), d'après l'échantillon renvoyé par le serveur (12 au plus en vanilla).
- **Recherche dans les mods** : barre de recherche sur la page Mods et dans « Mes mods » ; icônes Modrinth
  dans les résultats et la liste des mods ajoutés.
- **Packs privés** : un pack peut avoir une clé d'accès (réglée dans l'admin). Il n'apparaît que dans les
  launchers où la clé a été saisie (bouton clé en bas de la bulle des packs en ligne) ; la clé est envoyée à
  Supabase dans l'en-tête `x-stroka-keys` et vérifiée par la politique de sécurité (`supabase/schema.sql`).
- **Importer une ancienne installation** (Réglages → *Importer depuis un autre launcher*) : les instances
  Prism (y compris Flatpak), Modrinth App, CurseForge, GDLauncher et le launcher officiel sont détectées
  automatiquement ; sinon, on choisit le dossier de l'instance. Le pack est d'abord synchronisé (ses mods
  et ses configs restent les siens), puis sont copiés au choix :
  - touches, options et serveurs (`options*.txt`, `servers.dat`, `hotbar.nbt`) ; si le pack fournit un
    `options.txt`, les réglages du joueur y sont fusionnés (sauf la liste des packs de ressources du pack) ;
  - mondes (`saves/`), données et réglages des mods (`config/`, cartes JourneyMap / Xaero, schémas…),
    packs de ressources et shaders, captures d'écran ;
  - en option, les mods de l'ancienne instance absents du pack deviennent des mods perso de ce pack.
  Jamais copiés : `mods/`, logs, rapports de plantage, fichiers du launcher d'origine, menus FancyMenu si
  le pack a les siens. L'instance d'origine n'est pas modifiée.
- **Musique** : la musique des menus du pack affiché (son `.ogg` FancyMenu, téléchargé une fois) joue en
  boucle dans le launcher, avec un fondu. Elle s'efface quand Minecraft est lancé ou quand la fenêtre est
  réduite, et reprend au même endroit. Désactivable dans Réglages → *Pendant le jeu*.
- **Partage sur le réseau local** (Réglages → *Pendant le jeu*, activé par défaut) : chaque launcher ouvert
  propose aux autres launchers du réseau les fichiers qu'il a déjà (pack, mods, Minecraft, Java, assets). Avant
  un téléchargement, le launcher cherche les autres (diffusion UDP sur le port 47863), leur demande lesquels ont
  les fichiers manquants, et les récupère chez eux (HTTP, port 47864). Les fichiers sont demandés par leur
  empreinte SHA1, jamais par un chemin, et vérifiés à l'arrivée ; un fichier absent, modifié ou un launcher
  fermé, et le fichier est repris sur Internet. Au premier lancement, Windows demande d'autoriser le launcher
  dans le pare-feu (réseau privé).
- **Logs en direct** : pendant la partie, un panneau à droite de l'accueil affiche la sortie du jeu
  (avertissements en orange, erreurs et piles d'appels en rouge), avec Copier et Dossier des logs ; les cartes
  se resserrent pour lui laisser la place.
- **Plantage** : si le jeu se ferme sur une erreur (code de sortie, rapport de `crash-reports/` ou `hs_err_pid`),
  une fenêtre affiche l'erreur (« Description » + exception du rapport, sinon dernière exception des logs)
  avec **Copier les logs** et **Envoyer sur Discord** (webhook). Le rapport contient la version du launcher,
  le système, le joueur, le pack (révision), Minecraft, le loader, Java, la mémoire, le nombre de mods, le code de
  sortie, puis le rapport de plantage et `latest.log` ; le jeton de session et le dossier personnel sont masqués.
- Réglages → *À propos* : version du launcher, boutons **GitHub** et **Signaler un problème** (nouvelle issue).
- Configs : installées si absentes, mises à jour seulement quand le pack les modifie (les réglages du
  joueur sont gardés sinon).
- Mises à jour : quand un pack change, les joueurs voient une pastille de
  téléchargement sur le logo du pack et le bouton devient **Mettre à jour** (téléchargement sans lancer
  le jeu). Le launcher actualise les packs tout seul toutes les 30 secondes (et au retour sur sa fenêtre), sans rechargement : nouveaux packs et mises à jour apparaissent d'eux-mêmes.
- Mods : affichés en grille avec leur vrai nom et leur icône (Modrinth, ou métadonnées du .jar).
- Serveur : ajouté à la liste multijoueur, connexion directe au lancement (désactivable), nombre
  de joueurs en ligne affiché sur l'accueil.
- **Jeux externes** (Godot, Unity, n'importe quel exécutable) : publiés depuis Stroka Admin comme un pack,
  avec un dossier de fichiers par système (Windows, macOS, Linux) et le programme à lancer. Ils s'affichent
  dans le rail avec une manette ; **Jouer** les installe dans `games/<identifiant>/`, les met à jour (seuls les
  fichiers modifiés) et les lance, sans compte Microsoft. Cartes Taille / Version / Disponible sur, filtre
  « Jeux » de la Bibliothèque, menu ▾ : Dossier du jeu, Réparer le jeu (relit chaque fichier), Désinstaller.
  Un jeu sans fichiers pour le système du joueur est marqué **Indisponible**. Logs en direct et fenêtre de
  plantage comme pour Minecraft. Les anciens launchers ne voient pas les jeux externes.
- **API locale pour les jeux et les mods** (`docs/API.md`) : le launcher passe à chaque jeu lancé (jeux
  externes et Minecraft) l'adresse d'une petite API HTTP sur `127.0.0.1` et un jeton propre à la partie. Le jeu
  y lit le joueur, son skin, ses mises à jour, garde des données, affiche un statut sous « <jeu> est lancé »
  et des notifications dans le launcher, et reçoit des événements. Kits : Godot 4 (`sdk/godot/`) et Java pour
  les mods (`sdk/minecraft/`). `stroka-cli api` démarre l'API seule pour développer.
- **Compte Stroka et amis** : bouton **Amis** à droite du profil (avatars des amis en ligne, pastille rouge
  pour les demandes et invitations). Le panneau permet de créer un compte Stroka (e-mail, mot de passe,
  pseudo) ou de s'y connecter — séparé du compte Microsoft —, de choisir son statut (En ligne, Occupé,
  Invisible), d'ajouter un ami par son pseudo, d'accepter ou refuser les demandes, et montre chaque ami avec
  son jeu et son statut de partie. **Inviter** crée une room pour le jeu lancé (sinon le pack affiché) et y
  invite l'ami ; **Rejoindre** (invitation reçue, ou room ouverte d'un ami) lance le jeu et y entre. La room
  en cours s'affiche en haut du panneau (membres, hôte, prêts, code à copier, Quitter). Tout passe par
  Supabase (fonctions `strokalauncher_*` de `supabase/schema.sql`) : le launcher se synchronise toutes les 2 s dans
  une room, 5 s quand un jeu tourne ou que la fenêtre est visible, 15 s sinon. Les jeux y accèdent par l'API
  locale (amis, rooms, invitations, messages : `docs/API.md`) sans jamais voir la session. En terminal :
  `stroka-cli account [login <e-mail> | signup <e-mail> <pseudo> | logout]` (mot de passe lu sur l'entrée).
- **Arrière-plan** : fermer la fenêtre la range dans la barre des menus (macOS) ou la zone de notification
  (Windows, Linux) ; le launcher reste ouvert pour les jeux (API) et les mises à jour, sans rien dessiner ni
  jouer de musique. Un clic sur l'icône : **Ouvrir Stroka** / **Fermer Stroka**. Sur macOS, l'icône du Dock
  disparaît tant que la fenêtre est rangée, et Cmd+Q quitte. Relancer le launcher rouvre celui qui tourne (une
  seule copie à la fois). `StrokaLauncher --hidden` démarre directement rangé. Linux : icône par AppIndicator
  (`libayatana-appindicator3` ou `libappindicator3`, chargée si présente ; sous GNOME, l'extension
  « AppIndicator » est nécessaire) — sans elle, fermer la fenêtre quitte le launcher.


## Fichiers

| Emplacement | Contenu |
| --- | --- |
| `~/Library/Application Support/StrokaLauncher/` (macOS), `~/.local/share/StrokaLauncher/` (Linux) | données |
| `…/minecraft/` | partagé : versions, bibliothèques, ressources, Java |
| `…/instances/<pack>/` | dossier de jeu d'un pack : `mods/`, `config/`, `saves/`… |
| `…/account.json` | jetons Microsoft (lisibles par l'utilisateur seul) |
| `…/stroka_account.json` | session du compte Stroka (amis, rooms ; lisible par l'utilisateur seul) |
| `…/config.json`, `…/packs_cache.json` | réglages, liste des packs pour le mode hors ligne |
| `…/user_mods.json`, `…/user-mods/` | mods ajoutés par le joueur (liste, `.jar` importés) |
| `…/local_packs.json` | packs solo créés par le joueur |
| `…/games/<jeu>/` | jeux externes installés |
| `…/api.json` | adresse et jeton développeur de l'API locale (launcher ouvert) |
| `…/api-storage/<jeu>.json` | données gardées pour les jeux par l'API (`/v1/storage`) |

`STROKA_HOME` change le dossier de données. Pour le développement : `STROKA_PACKS_FILE=packs.json`
(packs lus depuis un fichier au format Supabase), `STROKA_PAGE=…`, `STROKA_SCREENSHOT=capture.png`
(+ `STROKA_SHOT_FRAME`), `STROKA_SCRIPT="60:x,y;90:x,y"` (clics simulés pour les tests d'interface) et
`STROKA_JVM_ARGS` (arguments Java supplémentaires au lancement du jeu), `STROKA_UPDATE_API` (autre source
pour la vérification des mises à jour, ex : `file:///…/latest.json`), `STROKA_UM_SEARCH=…` (recherche
pré-remplie dans « Mes mods », pour les captures), `STROKA_PAGE=import|solo|soloedit|soloedit-mods|key|players|mymods|install|friends` (fenêtres et pages ouvertes pour les captures), `STROKA_SCROLL=…` (Réglages défilés), `STROKA_SOCIAL=1` (compte Stroka et amis actifs pendant une capture).


## Code

| Fichier | Rôle |
| --- | --- |
| `gui/app.c` | interface du launcher |
| `gui/tray.c`, `gui/tray_macos.m` | icône de la zone de notification (Windows, Linux) et de la barre des menus (macOS) |
| `src/api.c` | API locale pour les jeux et les mods (HTTP sur 127.0.0.1, jetons par partie, stockage, événements, amis et rooms) |
| `src/social.c` | compte Stroka : session, synchronisation avec Supabase (présence, amis, invitations, room, messages) |
| `src/extgame.c` | jeux externes : installation par système, programme à lancer, lancement |
| `sdk/godot/`, `sdk/minecraft/` | kits de l'API pour Godot 4 et Java (mods Minecraft) |
| `gui/brand.c` | visuels de la marque rendus en PNG (logo, bannière, boutons, titre) |
| `gui/ui.c`, `gui/draw.c`, `gui/scene.c` | boîte à outils d'interface partagée, dessin, fond animé |
| `src/game.c` | installation vanilla + loaders, arguments, lancement, suivi de la partie (sortie, plantage) |
| `src/p2p.c` | partage des fichiers entre launchers du réseau local (index SHA1, serveur, recherche) |
| `src/crashreport.c` | rapport de plantage (versions, pack, logs, données sensibles masquées), envoi par webhook Discord |
| `src/pack.c`, `src/sync.c` | modèle de pack, synchronisation des fichiers, `servers.dat` |
| `src/updater.c`, `src/installer.c` | mise à jour automatique (releases GitHub) ; installation depuis une copie portable |
| `src/platform.c`, `src/zip.c` | code propre à chaque système (processus, fenêtres de choix, dossiers), lecture des .jar |
| `gui/customscene.c`, `src/scenes.c` | fonds de l'éditeur : format, dessin des blocs et éléments, téléchargement |
| `src/localpacks.c`, `src/versions.c` | packs solo ; versions de Minecraft et des loaders |
| `src/migrate.c` | import d'une instance Prism / Modrinth / CurseForge / GDLauncher / officielle |
| `src/usermods.c` | mods ajoutés par le joueur : liste, recherche Modrinth, installation au lancement |
| `src/supabase.c` | API REST / Auth / Storage |
| `src/auth.c` | Microsoft (code appareil) → Xbox Live → XSTS → Minecraft |
| `src/ping.c` | statut du serveur (joueurs en ligne) |
| `src/java.c`, `src/http.c`, `src/util.c` | Java, téléchargements vérifiés en SHA1, utilitaires |
| `supabase/` | schéma SQL de la base |


## Licences tierces

[raylib](https://github.com/raysan5/raylib) (zlib), [cJSON](https://github.com/DaveGamble/cJSON) (MIT),
[Poppins](https://github.com/itfoundry/Poppins) (SIL OFL, voir `assets/fonts/OFL.txt`),
[libwebp](https://chromium.googlesource.com/webm/libwebp) (BSD, décodeur uniquement).
