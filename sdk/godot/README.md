# Kit Stroka pour Godot 4

Relie un jeu Godot 4 au launcher Stroka : compte et skin du joueur, statut affiché dans le launcher,
notifications, mises à jour, stockage, événements, et jeu entre amis (compte Stroka, amis, rooms,
invitations, messages). Référence de l'API : `docs/API.md`.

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

## Jouer avec ses amis

Le joueur se connecte à son **compte Stroka** dans le launcher (bouton **Amis**). Le jeu ne voit ni son e-mail
ni sa session : il demande au launcher, qui parle au serveur. Une **room** regroupe les joueurs d'une partie ;
le jeu y range ce qu'ils doivent partager (`data` : carte, mode, adresse du serveur de jeu…).

```gdscript
func _ready() -> void:
	Stroka.room_changed.connect(_on_room)
	Stroka.invite_received.connect(_on_invitation)
	Stroka.room_message_received.connect(func(m): $Chat.add_line("%s : %s" % [m.from.display_name, m.text]))
	if Stroka.get_launch_room_id() != "":  # invitation acceptée dans le launcher : on arrive dans la room
		_on_room(await Stroka.get_room(), [], [])


# liste d'amis du jeu
func _remplir_amis() -> void:
	var compte = await Stroka.get_account()
	if not compte or not compte.logged_in:
		$BoutonCompte.show()  # appelle Stroka.open_friends()
		return
	for ami in await Stroka.get_online_friends():
		$Amis.add_friend(ami.id, ami.display_name, ami.game_name, ami.room != null and ami.room.joinable)


func _on_inviter(ami_id: String) -> void:
	if await Stroka.get_room() == null:
		await Stroka.create_room({"max_members": 4, "data": {"carte": "volcan"}})
	await Stroka.invite_friend(ami_id)


func _on_invitation(inv: Dictionary) -> void:
	$Popup.ask("%s t'invite" % inv.from.display_name, func(): await Stroka.accept_invite(inv.id))


func _on_room(room, joined: Array, left: Array) -> void:
	if room == null:
		$Lobby.hide()
		return
	$Lobby.show_members(room.members)  # {id, display_name, host, ready, data}
	if room.state == "playing" and not room.is_host:
		_rejoindre_partie(room.data.serveur)  # l'hôte a lancé la partie


func _on_bouton_pret(pret: bool) -> void:
	await Stroka.set_ready(pret)


func _on_lancer() -> void:  # hôte
	Stroka.update_room({"state": "playing", "data": {"serveur": "%s:7777" % mon_ip}})
```

Les erreurs se lisent dans `Stroka.last_error_code` (`"not_logged_in"`, `"room_full"`, `"not_friend"`…) et
`Stroka.last_error` (phrase prête à afficher). Les messages de room passent par le serveur (une à deux
secondes) : ils servent à s'organiser, pas à synchroniser la partie en temps réel.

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
| `open_friends()` | ouvre la liste d'amis du launcher (connexion au compte Stroka) |
| `await get_account()` | `{logged_in, id, username, display_name, status, online}` |
| `await get_friends()`, `get_online_friends()` | `{friends, incoming, outgoing}` ; amis en ligne |
| `await send_friend_request(pseudo)` | `"sent"` ou `"accepted"` |
| `accept_friend(id)`, `decline_friend(id)`, `remove_friend(id)` | demandes et amis |
| `await get_room()`, `get_launch_room_id()` | room du joueur dans ce jeu ; room donnée au lancement |
| `await create_room(options)` | `{join, max_members, data}` → la room |
| `join_room(id)`, `join_room_by_code(code)`, `leave_room()` | entrer, sortir |
| `update_room(changements)` | hôte : `{join, max_members, state, data}` |
| `set_room_member(changements)`, `set_ready(bool)` | ma place : `{ready, data}` |
| `invite_friend(id)`, `kick_member(id)`, `transfer_host(id)` | inviter ; hôte : exclure, passer la main |
| `send_room_message(texte, data, à)`, `get_room_messages(depuis)` | messages de la room |
| `await get_invites()`, `accept_invite(id)`, `decline_invite(id)` | invitations reçues pour ce jeu |
| `last_error`, `last_error_code` | texte et code de la dernière erreur |

Signaux : `player_changed(player)`, `update_available(info)` (ce jeu seulement), `games_changed()`,
`installed(info)`, `launcher_closed()`, `account_changed(account)`, `friends_changed(friends)`,
`friend_request_received(from)`, `invite_received(invite)`, `room_changed(room, joined, left)` (`room` null :
plus de room), `room_message_received(message)`, et `event_received(type, data)` pour tous les événements, y compris
ceux des versions futures. Les événements sont écoutés dès le démarrage (`Stroka.listen_events = false`
dans un script chargé avant pour s'en passer).

## Export

Rien à faire de spécial : exporte le jeu pour chaque système, puis dans Stroka Admin, **Fichiers du jeu** :
dépose le dossier ou le `.zip` de chaque export dans la colonne du système (Windows, macOS, Linux). Le
programme à lancer est reconnu tout seul (`MonJeu.exe`, `MonJeu.app`, `MonJeu.x86_64`) ; vérifie-le dans
la liste.
