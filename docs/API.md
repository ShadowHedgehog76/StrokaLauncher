# API locale du launcher Stroka

Les jeux lancés par Stroka (jeux externes Godot, Unity… et Minecraft avec ses mods) parlent au launcher par
une petite API HTTP + JSON, sur l'ordinateur du joueur uniquement (`127.0.0.1`). Elle donne au jeu le compte
et le skin du joueur, l'état de ses mises à jour, un stockage de données, et lui permet d'afficher un statut
et des notifications dans le launcher. Avec le **compte Stroka** du joueur, elle donne aussi ses amis, leur
présence, et des **rooms** pour jouer ensemble (invitations, messages, données partagées) : le launcher fait
tout le lien avec le serveur (Supabase), le jeu ne parle qu'à lui.

Kits prêts à l'emploi :

- **Godot 4** : `sdk/godot/addons/stroka/` (singleton `Stroka`) — voir `sdk/godot/README.md` ;
- **Mods Minecraft / Java 8+** : `sdk/minecraft/StrokaApi.java` — voir `sdk/minecraft/README.md`.

Les autres moteurs (Unity, Unreal, GameMaker…) n'ont besoin que d'un client HTTP : tout est décrit ici.

Le launcher reste ouvert en arrière-plan quand on ferme sa fenêtre (icône dans la barre des menus de macOS ou
la zone de notification de Windows et Linux) : l'API répond pendant toute la partie.


## Connexion

Au lancement, le launcher passe au jeu ces variables d'environnement :

| Variable | Contenu |
| --- | --- |
| `STROKA_API_URL` | adresse de l'API, ex : `http://127.0.0.1:47865` (le port peut changer) |
| `STROKA_API_TOKEN` | jeton de la partie (64 caractères hexadécimaux) |
| `STROKA_API_VERSION` | version de l'API (`1`) |
| `STROKA_GAME` | identifiant du jeu ou du pack (celui de Stroka Admin, ex : `mon-jeu`) |
| `STROKA_GAME_DIR` | dossier d'installation du jeu ou du pack |
| `STROKA_LAUNCHER_VERSION` | version du launcher |
| `STROKA_ROOM` | identifiant de la room du joueur dans ce jeu, s'il en a une au lancement (invitation acceptée dans le launcher) |

Sans `STROKA_API_URL`, le jeu n'a pas été lancé par Stroka : il doit fonctionner normalement, sans l'API.

Chaque requête porte le jeton : `Authorization: Bearer <STROKA_API_TOKEN>` (ou l'en-tête `X-Stroka-Token`).
Le jeton identifie le jeu : il n'est valable que pendant la partie et pour ce jeu.

```sh
curl -H "Authorization: Bearer $STROKA_API_TOKEN" "$STROKA_API_URL/v1/player"
```

### Développement (jeu lancé depuis son éditeur)

Quand le launcher est ouvert, il écrit `api.json` dans son dossier de données (lisible par l'utilisateur seul) :

```json
{ "url": "http://127.0.0.1:47865", "token": "<jeton développeur>", "api": 1, "launcher_version": "1.4.0", "pid": 4242 }
```

| Système | Dossier de données |
| --- | --- |
| Windows | `%APPDATA%\StrokaLauncher\` |
| macOS | `~/Library/Application Support/StrokaLauncher/` |
| Linux | `$XDG_DATA_HOME/StrokaLauncher/` (sinon `~/.local/share/StrokaLauncher/`) |

(`STROKA_HOME` le remplace s'il est défini.) Avec ce jeton **développeur**, le jeu visé se choisit par
`?game=<identifiant>` sur chaque requête (sinon : le pack affiché dans le launcher). Les kits Godot et Java le
font tout seuls. Sans l'interface : `stroka-cli api` démarre l'API seule, affiche l'adresse et le jeton, et
écrit les notifications reçues dans le terminal.

### Sécurité

- Le serveur n'écoute que sur `127.0.0.1` ; l'en-tête `Host` doit être local (`127.0.0.1`, `localhost`).
- Les requêtes venant d'un navigateur (en-tête `Origin`) sont refusées : une page web ne peut pas s'en servir.
- Les jetons sont comparés en temps constant ; un jeton de partie meurt avec la partie.
- L'API ne donne jamais les jetons Microsoft / Minecraft du joueur.


## Réponses et erreurs

Corps en JSON UTF-8. En cas d'erreur, code HTTP 4xx / 5xx et :

```json
{ "error": { "code": "unauthorized", "message": "jeton absent ou invalide (…)" } }
```

| Code HTTP | `code` | Cas |
| --- | --- | --- |
| 400 | `bad_json`, `bad_key`, `no_game` | corps ou clé invalide, aucun jeu (jeton développeur sans `?game=`) |
| 401 | `unauthorized` | jeton absent, faux ou expiré |
| 403 | `forbidden` | requête d'un navigateur ou hôte non local |
| 404 | `not_found`, `no_game`, `no_skin` | point d'entrée, clé ou jeu inconnu ; pas de skin |
| 405 | `method` | méthode non prise en charge |
| 413 | `too_large`, `full` | requête de plus de 256 Ko, valeur trop grosse ou stockage plein |

Compte Stroka, amis et rooms (le `message` est une phrase en français, prête à afficher) :

| Code HTTP | `code` | Cas |
| --- | --- | --- |
| 400 | `bad_request`, `bad_data`, `bad_username` | paramètre invalide, `data` qui n'est pas un objet, pseudo mal formé |
| 401 | `not_logged_in` | pas de compte Stroka connecté dans le launcher : proposer `/v1/launcher/show` `{"page": "friends"}` |
| 403 | `not_allowed`, `not_friend`, `no_username` | réservé à l'hôte, room fermée ou sur invitation ; pas ami avec ce joueur ; compte sans pseudo |
| 404 | `user_not_found`, `room_not_found`, `invite_not_found` | pseudo inconnu ; pas de room (ou room fermée) ; invitation expirée |
| 409 | `room_full`, `already_friends`, `already_member`, `wrong_game`, `username_taken` | room pleine ; déjà amis ; déjà dans la room ; room d'un autre jeu ; pseudo pris |
| 413 | `too_large` | `data` trop gros (room : 16 Ko, joueur et message : 4 Ko) |
| 429 | `rate_limited` | trop de messages (20 par 10 secondes) ou de demandes d'ami en attente (50) |
| 502 | `offline` | le serveur Stroka ne répond pas (pas d'Internet ?) |

Clients sans `PATCH` (le `HttpURLConnection` de Java) : `POST` avec l'en-tête `X-HTTP-Method-Override: PATCH`
(ou `PUT`, `DELETE`) revient au même.

Les réponses portent l'en-tête `X-Stroka-Api: 1`. Les versions futures ajouteront des champs et des points
d'entrée sans changer ceux-ci : ignorer les champs inconnus, et tester `capabilities` (`/v1/info`) avant
d'utiliser une fonction récente.


## Points d'entrée

### `GET /v1/ping` (sans jeton)

```json
{ "ok": true, "api": 1, "launcher": "StrokaLauncher", "launcher_version": "1.4.0" }
```

### `GET /v1/info`

```json
{
  "api": 1, "launcher": "StrokaLauncher", "launcher_version": "1.4.0",
  "os": "windows", "language": "fr", "game": "mon-jeu", "dev": false,
  "capabilities": ["player", "skin", "game", "games", "update", "presence", "notify", "launcher.show", "storage", "events",
                   "account", "friends", "rooms", "invites"]
}
```

`os` : `windows`, `macos` ou `linux`. `dev` : appel avec le jeton développeur.

### `GET /v1/player`

```json
{ "logged_in": true, "name": "Steve", "uuid": "069a79f444e94726a5befca90e38aaf5", "has_skin": true }
```

Sans compte Microsoft connecté : `{ "logged_in": false }` (un jeu externe se lance sans compte).

### `GET /v1/player/skin`

Le skin du joueur, en PNG 64x64 (`Content-Type: image/png`) ; 404 `no_skin` sans compte. La tête est le
carré 8x8 en (8, 8), son calque (chapeau, cheveux) le carré 8x8 en (40, 8).

### `GET /v1/game`

Le jeu (ou pack) de la partie :

```json
{
  "slug": "mon-jeu", "name": "Mon Jeu", "kind": "game", "description": "…",
  "version": "1.0.2", "available": true, "size": 94371840,
  "local": false, "private": false,
  "revision": 3, "installed": true, "installed_revision": 3, "update_available": false,
  "dir": "C:/Users/…/StrokaLauncher/games/mon-jeu",
  "logo_url": "https://…", "banner_url": "https://…",
  "running": true
}
```

- `kind` : `game` (jeu externe) ou `minecraft` (pack). Un pack Minecraft a `version` = `minecraft` (version
  du jeu), `loader` (`vanilla`, `fabric`, `forge`, `neoforge`), `loader_version` et `server` s'il en a un.
- `revision` : numéro de publication, augmenté à chaque enregistrement dans Stroka Admin.
- `available` : le jeu a des fichiers pour ce système ; `size` : leur taille en octets.
- `installed_revision` : `-1` si le jeu n'est pas installé.

### `GET /v1/games`

`{ "games": [ … ] }` : tous les jeux et packs du launcher, même forme que `/v1/game` (sans `running`).

### `GET /v1/update`

```json
{ "game": "mon-jeu", "available": true, "installed_revision": 3, "latest_revision": 4, "version": "1.1.0" }
```

`available` : une version plus récente que celle installée est publiée (le launcher l'installera au
prochain clic sur Jouer). Idée : un bandeau « Mise à jour disponible » et un bouton qui appelle
`/v1/launcher/show`.

### `POST /v1/presence`

```json
{ "state": "Monde 2-1", "details": "3 étoiles sur 5" }
```

Statut affiché dans le launcher sous « <jeu> est lancé » pendant la partie (une ligne, 127 caractères au plus
par champ). `DELETE /v1/presence` l'efface ; il disparaît aussi à la fin de la partie.

### `POST /v1/notify`

```json
{ "message": "Succès débloqué : Premier pas", "kind": "success" }
```

Notification dans le launcher, précédée du nom du jeu. `kind` : `info` (par défaut), `success` ou `error`.
255 caractères au plus.

### `POST /v1/launcher/show`

Ramène la fenêtre du launcher au premier plan (la rouvre si elle était rangée dans la zone de notification).
Corps : `{}`, ou `{"page": "friends"}` pour ouvrir aussi la liste d'amis (connexion au compte Stroka, ajout d'amis).

### Stockage : `/v1/storage`

Données gardées par le launcher sur cet ordinateur, propres à chaque jeu (un jeu ne lit pas celles d'un autre) :
préférences, progression, statistiques… Fichier `api-storage/<jeu>.json` du dossier de données.

| Requête | Effet |
| --- | --- |
| `GET /v1/storage` | `{ "keys": ["sauvegarde", "options"] }` |
| `GET /v1/storage/<clé>` | `{ "key": "sauvegarde", "value": { … } }` ; 404 `not_found` si absente |
| `PUT /v1/storage/<clé>` | corps : n'importe quelle valeur JSON (objet, tableau, texte, nombre, booléen) |
| `DELETE /v1/storage/<clé>` | supprime la clé |

Clé : 1 à 64 caractères parmi `a-z A-Z 0-9 - _ .`. Valeur : 64 Ko au plus ; 1 Mo par jeu au total.

### Compte Stroka : `GET /v1/account`

```json
{ "logged_in": true, "id": "2b78e411-…", "username": "Dana", "display_name": "Dana", "status": "online", "online": true }
```

Le compte Stroka est séparé du compte Microsoft / Minecraft : le joueur le crée et s'y connecte dans le launcher
(bouton **Amis** sous son profil). Le jeu ne voit jamais l'e-mail, le mot de passe ni la session. `status` : choix
du joueur (`online`, `busy`, `invisible`) ; `online` : le serveur répond. Sans compte : `{ "logged_in": false }`.
Toutes les routes ci-dessous répondent alors 401 `not_logged_in`.

### Amis : `/v1/friends`

`GET /v1/friends` :

```json
{
  "friends": [
    { "id": "…", "username": "Erin", "display_name": "Erin", "status": "online",
      "game": "mon-jeu", "game_name": "Mon Jeu", "state": "Monde 2-1", "details": "",
      "room": { "id": "…", "game": "mon-jeu", "members": 2, "max_members": 4, "joinable": true } }
  ],
  "incoming": [ { "id": "…", "username": "Hugo", "display_name": "Hugo", "since": "2026-12-06T10:00:00Z" } ],
  "outgoing": [ { "id": "…", "username": "Ines", "display_name": "Ines", "since": "…" } ]
}
```

- `status` : `online`, `busy` (occupé) ou `offline` (déconnecté depuis plus d'une minute, ou invisible). Amis en
  ligne d'abord.
- `game`, `game_name`, `state`, `details` : le jeu lancé par l'ami et le statut envoyé par `/v1/presence` (null
  hors ligne).
- `room` : sa room (null sans room) ; `joinable` : on peut la rejoindre (amis acceptés, pas pleine).

| Requête | Corps | Effet |
| --- | --- | --- |
| `POST /v1/friends/request` | `{"username": "Erin"}` ou `{"id": "…"}` | `{"result": "sent"}`, ou `"accepted"` s'il nous avait déjà demandé |
| `POST /v1/friends/accept` | `{"id": "…"}` | accepte une demande reçue |
| `POST /v1/friends/decline` | `{"id": "…"}` | refuse une demande reçue ou annule une demande envoyée |
| `DELETE /v1/friends/<id>` | | retire un ami |

### Rooms : `/v1/room`

Une **room** est un groupe de joueurs d'**un** jeu : on y entre pour jouer ensemble. Un joueur est dans une room
au plus (en créer ou en rejoindre une quitte l'autre). Chaque jeu ne voit et ne modifie que la room de son jeu
(sinon `GET /v1/room` répond `{"room": null}`). La room se quitte quand le jeu se ferme ; un joueur qui ne donne
plus signe de vie (plantage, plus d'Internet) en sort après 45 secondes ; l'hôte qui part passe la main au plus
ancien membre ; la room vide disparaît.

```json
{ "room": {
    "id": "c82641f8-…", "code": "K7M2QX", "game": "mon-jeu", "host": "…", "is_host": true,
    "join": "friends", "max_members": 8, "state": "lobby", "data": { "carte": "volcan" },
    "created_at": "…",
    "members": [ { "id": "…", "username": "Dana", "display_name": "Dana", "host": true, "ready": false,
                   "data": {}, "joined_at": "…" } ] } }
```

- `join` : qui peut entrer — `friends` (amis de l'hôte, par défaut), `invite` (invités seulement), `code`
  (amis de l'hôte, et quiconque a le code), `closed` (personne). Un invité entre toujours (sauf `closed`).
- `state` : `lobby` ou `playing`, au choix du jeu (le launcher affiche « en partie »).
- `data` : ce que le jeu veut partager (carte, mode, adresse de son serveur de jeu…), 16 Ko au plus. Chaque
  membre a aussi son `data` (équipe, personnage…), 4 Ko au plus. Les deux se **fusionnent** au premier niveau :
  `{"data": {"manche": 2}}` ajoute ou remplace `manche`, `{"data": {"manche": null}}` la retire.

| Requête | Corps | Réponse |
| --- | --- | --- |
| `GET /v1/room` | | `{"room": …}` ou `{"room": null}` |
| `POST /v1/room` | `{"join": "friends", "max_members": 8, "data": {}}` (tout facultatif ; 2 à 64 joueurs) | `{"room": …}` (on en est l'hôte) |
| `POST /v1/room/join` | `{"id": "…"}` ou `{"code": "K7M2QX"}` | `{"room": …}` |
| `POST /v1/room/leave` | `{}` | `{"ok": true}` |
| `PATCH /v1/room` | hôte : `{"join", "max_members", "state", "data"}` (au choix) | `{"room": …}` |
| `PATCH /v1/room/me` | `{"ready": true, "data": {…}}` (au choix) | `{"room": …}` |
| `POST /v1/room/invite` | `{"id": "<ami>"}` | `{"invite": "<identifiant>"}` |
| `POST /v1/room/kick` | hôte : `{"id": "<membre>"}` | `{"room": …}` |
| `POST /v1/room/host` | hôte : `{"id": "<membre>"}` (lui passer la main) | `{"room": …}` |

Une invitation dure 15 minutes ; l'invité la voit dans le launcher (notification, liste d'amis) et dans le jeu
s'il est lancé (`/v1/invites`, événement `invite`). Accepter dans le launcher lance le jeu et y entre :
`STROKA_ROOM` donne alors l'identifiant de la room, et `GET /v1/room` la renvoie dès le démarrage.

### Messages de room : `/v1/room/messages`

`POST /v1/room/messages` `{"text": "prêt ?", "data": {…}, "to": "<membre>"}` → `{"id": 42}`. `text` : 500
caractères ; `data` (facultatif) : 4 Ko ; `to` (facultatif) : message privé. 20 messages par 10 secondes.

`GET /v1/room/messages?since=<id>` → `{"messages": [ { "id": 42, "room": "…", "from": {"id", "username",
"display_name"}, "to": null, "text": "prêt ?", "data": null, "at": "…" } ], "next": 42 }`. Les messages
envoyés par le joueur y sont aussi. Ils sont gardés une heure.

Les messages passent par le serveur Stroka (une à deux secondes) : parfaits pour s'organiser (chat, choix de la
carte, « lancer la partie », adresse d'un serveur), pas pour la partie elle-même. Pour jouer en temps réel, le jeu
ouvre sa propre connexion (serveur dédié, ou l'hôte qui écoute et met son adresse dans `data`).

### Invitations : `/v1/invites`

`GET /v1/invites` → `{"invites": [ { "id": "…", "room": "…", "game": "mon-jeu", "from": {"id", "username",
"display_name"}, "members": 2, "max_members": 4, "created_at": "…", "expires_at": "…" } ]}` : invitations
reçues pour **ce** jeu.

| Requête | Effet |
| --- | --- |
| `POST /v1/invites/<id>/accept` | rejoint la room : `{"room": …}` |
| `POST /v1/invites/<id>/decline` | refuse : `{"ok": true}` |

### Événements : `GET /v1/events?since=<n>&timeout=<s>`

Attente longue (« long polling ») : la réponse arrive dès qu'un événement se produit, ou après `timeout`
secondes (25 par défaut, 60 au plus) avec une liste vide.

```json
{ "events": [ { "id": 12, "type": "update", "data": { "game": "mon-jeu", "revision": 4, "update_available": true, "version": "1.1.0" } } ], "next": 12 }
```

Premier appel sans `since` (seulement les événements à venir), puis `since=<next>` de la réponse précédente.
Le launcher garde les 128 derniers événements.

| `type` | `data` | Quand |
| --- | --- | --- |
| `player` | comme `/v1/player` | connexion, déconnexion, changement de compte, skin téléchargé |
| `update` | `game`, `revision`, `update_available`, `version` | une nouvelle version d'un jeu ou pack est publiée |
| `games` | `{}` | jeux ou packs ajoutés, retirés ou modifiés |
| `installed` | `game`, `revision` | un jeu ou pack vient d'être installé ou mis à jour |
| `shutdown` | `{}` | le launcher se ferme : les jetons ne serviront plus |
| `account` | comme `/v1/account` | connexion, déconnexion, pseudo ou statut modifié |
| `friends` | comme `/v1/friends` | un ami se connecte, change de jeu ou de room ; demande reçue, acceptée… |
| `friend.request` | `{"from": {"id", "username", "display_name", "since"}}` | un joueur demande à devenir ami |
| `invite` | comme un élément de `/v1/invites` | invitation reçue pour **ce** jeu |
| `room` | `{"room": … ou null, "joined": [ids], "left": [ids]}` | la room de **ce** jeu a changé (membres, hôte, `data`, `ready`…) ; `null` : plus de room |
| `room.message` | comme un élément de `/v1/room/messages` | message reçu dans la room de ce jeu (et ses propres messages) |

D'autres types pourront s'ajouter : ignorer ceux qu'on ne connaît pas.


## Jeux externes : lancement

Dans Stroka Admin, un jeu externe a un dossier de fichiers par système et un **programme à lancer** par
système, avec des **arguments** facultatifs, où ces variables sont remplacées :

| Variable | Valeur |
| --- | --- |
| `${player_name}` | pseudo Minecraft du joueur (vide sans compte) |
| `${player_uuid}` | UUID du joueur (vide sans compte) |
| `${game_dir}` | dossier d'installation du jeu |

Les arguments sont séparés par des espaces ; `"deux mots"` reste un seul argument. Le jeu démarre dans le
dossier de son programme ; sur macOS, choisir `MonJeu.app` ou `MonJeu.app/Contents/MacOS/MonJeu` revient au
même. La sortie du jeu (stdout, stderr) s'affiche dans le panneau des logs du launcher et dans
`.stroka/game-output.log` du dossier du jeu.

Installation : `games/<jeu>/` du dossier de données. Les fichiers sont vérifiés par leur empreinte SHA1 ;
au lancement suivant, seuls les fichiers modifiés sont retéléchargés (vérification rapide par taille et date ;
« Réparer le jeu » relit tout). Les fichiers de plus de 40 Mo sont envoyés et téléchargés en morceaux.


## Exemples

**Godot 4** (avec le kit) :

```gdscript
func _ready() -> void:
	if not Stroka.is_available():
		return
	var joueur = await Stroka.get_player()
	if joueur and joueur.logged_in:
		$Pseudo.text = joueur.name
		$Tete.texture = await Stroka.get_head_texture(64)
	Stroka.set_presence("Menu principal")
	Stroka.update_available.connect(func(info): $BandeauMaj.show())
```

**Godot 4 : jouer avec ses amis** :

```gdscript
func _ready() -> void:
	Stroka.room_changed.connect(_on_room)
	Stroka.invite_received.connect(func(inv): $Invitation.show_from(inv.from.display_name, inv.id))
	if Stroka.get_launch_room_id() != "":  # lancé depuis une invitation acceptée dans le launcher
		_on_room(await Stroka.get_room(), [], [])

func _on_inviter_pressed(ami_id: String) -> void:
	if await Stroka.get_room() == null:
		await Stroka.create_room({"max_members": 4, "data": {"carte": "volcan"}})
	if await Stroka.invite_friend(ami_id) == null and Stroka.last_error_code == "not_logged_in":
		Stroka.open_friends()  # le joueur se connecte à son compte Stroka dans le launcher

func _on_room(room, joined, left) -> void:
	if room == null:
		return  # plus de room
	$Lobby.show_members(room.members)
	if room.is_host and room.members.all(func(m): return m.ready):
		Stroka.update_room({"state": "playing", "data": {"serveur": "%s:%d" % [mon_ip, 7777]}})
```

**Java** (mod Minecraft, avec le kit) :

```java
StrokaApi.setPresence("En multijoueur", "play.monserveur.fr");
StrokaApi.notify("Succès débloqué : Diamant !", StrokaApi.Kind.SUCCESS);
```

**C# (Unity)** :

```csharp
var url = System.Environment.GetEnvironmentVariable("STROKA_API_URL");
var token = System.Environment.GetEnvironmentVariable("STROKA_API_TOKEN");
if (url != null) {
    var req = UnityWebRequest.Get(url + "/v1/player");
    req.SetRequestHeader("Authorization", "Bearer " + token);
    yield return req.SendWebRequest();
    Debug.Log(req.downloadHandler.text);
}
```

**Python** :

```python
import json, os, urllib.request
req = urllib.request.Request(os.environ["STROKA_API_URL"] + "/v1/notify", method="POST",
                             data=json.dumps({"message": "Niveau terminé !", "kind": "success"}).encode(),
                             headers={"Authorization": "Bearer " + os.environ["STROKA_API_TOKEN"],
                                      "Content-Type": "application/json"})
urllib.request.urlopen(req)
```
