# Kit Stroka pour Godot 4

Relie un jeu Godot 4 au launcher Stroka : compte et skin du joueur, statut affiché dans le launcher,
notifications, mises à jour, stockage, événements. Référence de l'API : `docs/API.md`.

## Installation

1. Copie le dossier `addons/stroka/` dans le dossier `addons/` du projet Godot.
2. **Projet → Paramètres du projet → Extensions** : active **Stroka Launcher**. Le singleton `Stroka` est
   ajouté aux chargements automatiques.
3. Pour tester depuis l'éditeur (launcher ouvert à côté) : **Paramètres du projet → Général → Stroka →
   Dev Game** (afficher les réglages avancés) = identifiant du jeu dans Stroka Admin (ex : `mon-jeu`).

Lancé par le launcher, le jeu reçoit tout ce qu'il faut (variables d'environnement). Lancé sans lui (éditeur
sans launcher ouvert, export lancé à la main), `Stroka.is_available()` vaut `false` et les fonctions rendent
`null` / `false` / `[]` : le jeu marche comme avant.

## Utilisation

Les fonctions qui parlent au launcher sont asynchrones : `await`.

```gdscript
func _ready() -> void:
	if not Stroka.is_available():
		return

	# joueur et tête de son skin
	var joueur = await Stroka.get_player()
	if joueur and joueur.logged_in:
		$Pseudo.text = joueur.name
		$Tete.texture = await Stroka.get_head_texture(64)

	# statut affiché dans le launcher (« Mon Jeu est lancé · Monde 2-1 · 3 étoiles sur 5 »)
	Stroka.set_presence("Monde 2-1", "3 étoiles sur 5")

	# mise à jour publiée pendant la partie
	Stroka.update_available.connect(_on_maj)

	# données gardées par le launcher
	var options = await Stroka.storage_get("options", {"volume": 0.8})
	await Stroka.storage_set("options", options)


func _on_maj(info: Dictionary) -> void:
	$BandeauMaj.text = "Version %s disponible" % info.version
	$BandeauMaj.show()


func _on_bouton_maj_pressed() -> void:
	Stroka.show_launcher()  # ramène le launcher : le joueur ferme le jeu et clique sur Mettre à jour


func _on_niveau_termine() -> void:
	Stroka.notify("Niveau terminé !", "success")
```

## Référence

| Fonction | Résultat |
| --- | --- |
| `is_available()` | `bool` : le launcher répond |
| `is_launched_by_launcher()` | `bool` : lancé par le launcher (et non depuis l'éditeur) |
| `get_game_id()`, `get_game_dir()` | identifiant et dossier d'installation du jeu |
| `await get_info()` | infos du launcher (`launcher_version`, `os`, `capabilities`…) |
| `await has_capability(nom)` | le launcher connaît cette fonction (`"storage"`, `"events"`…) |
| `await get_player()` | `{logged_in, name, uuid, has_skin}` |
| `await get_skin_image()`, `get_skin_texture()` | skin 64x64 (`Image`, `ImageTexture`), `null` sans compte |
| `await get_head_texture(taille)` | tête du joueur (avec le calque), agrandie sans flou |
| `await get_game()` | ce jeu : version, révision installée, `update_available`… |
| `await get_games()` | tous les jeux et packs du launcher |
| `await check_update()` | `{available, installed_revision, latest_revision, version}` |
| `set_presence(etat, details)`, `clear_presence()` | statut affiché dans le launcher |
| `notify(message, genre)` | notification (`"info"`, `"success"`, `"error"`) |
| `show_launcher()` | ramène le launcher au premier plan |
| `await storage_get(clé, défaut)`, `storage_set(clé, valeur)`, `storage_delete(clé)`, `storage_keys()` | stockage du jeu (64 Ko par valeur, 1 Mo en tout) |
| `last_error` | texte de la dernière erreur |

Signaux : `player_changed(player)`, `update_available(info)` (ce jeu seulement), `games_changed()`,
`installed(info)`, `launcher_closed()`, et `event_received(type, data)` pour tous les événements, y compris
ceux des versions futures. Les événements sont écoutés dès le démarrage (`Stroka.listen_events = false`
dans un script chargé avant pour s'en passer).

## Export

Rien à faire de spécial : exporte le jeu pour chaque système, puis dans Stroka Admin, **Fichiers du jeu** :
dépose le dossier ou le `.zip` de chaque export dans la colonne du système (Windows, macOS, Linux). Le
programme à lancer est reconnu tout seul (`MonJeu.exe`, `MonJeu.app`, `MonJeu.x86_64`) ; vérifie-le dans
la liste.
