# API locale du launcher Stroka

Les jeux lancés par Stroka (jeux externes Godot, Unity… et Minecraft avec ses mods) parlent au launcher par
une petite API HTTP + JSON, sur l'ordinateur du joueur uniquement (`127.0.0.1`). Elle donne au jeu le compte
et le skin du joueur, l'état de ses mises à jour, un stockage de données, et lui permet d'afficher un statut
et des notifications dans le launcher.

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
  "capabilities": ["player", "skin", "game", "games", "update", "presence", "notify", "launcher.show", "storage", "events"]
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
Corps : `{}`.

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
