extends Node

## API du launcher Stroka pour les jeux Godot 4 (singleton « Stroka »).
##
## Lancé par le launcher, le jeu reçoit l'adresse de l'API et un jeton propres à la partie
## (variables d'environnement STROKA_API_URL et STROKA_API_TOKEN). Lancé depuis l'éditeur, le singleton lit
## data/api.json du launcher (il doit être ouvert) : réglage « stroka/dev_game » = identifiant du jeu dans Stroka Admin.
## Sans launcher, tout continue de marcher : is_available() vaut false et les fonctions rendent null / false.
##
## Toutes les fonctions qui parlent au launcher s'attendent avec await :
##     var joueur = await Stroka.get_player()
##     if joueur and joueur.logged_in: $Pseudo.text = joueur.name
##
## Référence complète : docs/API.md du dépôt StrokaLauncher.

## Le compte du joueur a changé (connexion, déconnexion, autre compte, skin) : même contenu que get_player()
signal player_changed(player: Dictionary)
## Une mise à jour de CE jeu vient d'être publiée : {game, revision, version, update_available}
signal update_available(info: Dictionary)
## La liste des jeux et packs du launcher a changé
signal games_changed()
## Un jeu ou pack vient d'être installé / mis à jour : {game, revision}
signal installed(info: Dictionary)
## Le launcher se ferme (l'API ne répondra plus)
signal launcher_closed()
## Tout événement, y compris ceux des versions futures du launcher
signal event_received(type: String, data: Dictionary)

const SDK_VERSION := "1.0.0"
const API_VERSION := 1

## Écoute les événements du launcher dès le démarrage (signaux ci-dessus)
var listen_events := true
## Dernière erreur (texte) d'un appel qui a échoué
var last_error := ""

var _url := ""
var _token := ""
var _game := ""
var _dev := false
var _available := false
var _events_running := false


func _ready() -> void:
	_url = OS.get_environment("STROKA_API_URL")
	_token = OS.get_environment("STROKA_API_TOKEN")
	_game = OS.get_environment("STROKA_GAME")
	if _url == "" or _token == "":
		_load_dev_discovery()
	_available = _url != "" and _token != ""
	if _available and listen_events:
		_events_loop.call_deferred()


## Le jeu peut parler au launcher (lancé par lui, ou launcher ouvert en développement)
func is_available() -> bool:
	return _available


## Lancé par le launcher (false : lancé depuis l'éditeur ou à la main)
func is_launched_by_launcher() -> bool:
	return _available and not _dev


## Identifiant du jeu dans le launcher (« mon-jeu »)
func get_game_id() -> String:
	return _game


## Dossier d'installation du jeu (STROKA_GAME_DIR), "" hors du launcher
func get_game_dir() -> String:
	return OS.get_environment("STROKA_GAME_DIR")


# ---------- informations ----------

## {api, launcher, launcher_version, os, language, game, dev, capabilities[]}
func get_info() -> Variant:
	return await _call("GET", "/v1/info")


## Accepte une fonction de l'API (« storage », « events »…) ? Utile pour les launchers plus anciens.
func has_capability(name: String) -> bool:
	var info = await get_info()
	return info is Dictionary and name in info.get("capabilities", [])


## {logged_in, name, uuid, has_skin} (name et uuid seulement si logged_in)
func get_player() -> Variant:
	return await _call("GET", "/v1/player")


## Skin du joueur (PNG 64x64), null sans compte
func get_skin_image() -> Image:
	var res = await _request("GET", "/v1/player/skin", "")
	if res.is_empty():
		return null
	if res.code != 200:
		last_error = "pas de skin : aucun compte connecté, ou skin pas encore téléchargé"
		return null
	var img := Image.new()
	if img.load_png_from_buffer(res.body) != OK:
		last_error = "skin illisible"
		return null
	return img


func get_skin_texture() -> ImageTexture:
	var img := await get_skin_image()
	return ImageTexture.create_from_image(img) if img else null


## Tête du joueur (visage + calque du chapeau), agrandie sans flou à size x size pixels
func get_head_texture(size := 64) -> ImageTexture:
	var skin := await get_skin_image()
	if skin == null:
		return null
	skin.convert(Image.FORMAT_RGBA8)
	var head := skin.get_region(Rect2i(8, 8, 8, 8))
	head.blend_rect(skin.get_region(Rect2i(40, 8, 8, 8)), Rect2i(0, 0, 8, 8), Vector2i.ZERO)
	head.resize(size, size, Image.INTERPOLATE_NEAREST)
	return ImageTexture.create_from_image(head)


## Ce jeu tel que le launcher le connaît : {slug, name, kind, version, revision, installed_revision,
## update_available, dir, running, …}
func get_game() -> Variant:
	return await _call("GET", "/v1/game")


## Tous les jeux et packs du launcher (Array de Dictionary, même forme que get_game())
func get_games() -> Array:
	var res = await _call("GET", "/v1/games")
	return res.get("games", []) if res is Dictionary else []


## {game, available, installed_revision, latest_revision, version}
func check_update() -> Variant:
	return await _call("GET", "/v1/update")


# ---------- launcher ----------

## Statut affiché dans le launcher pendant la partie (« Monde 2-1 », « 3 étoiles sur 5 »)
func set_presence(state: String, details := "") -> bool:
	return await _call("POST", "/v1/presence", {"state": state, "details": details}) != null


func clear_presence() -> bool:
	return await _call("DELETE", "/v1/presence") != null


## Notification dans le launcher. kind : "info", "success" ou "error"
func notify(message: String, kind := "info") -> bool:
	return await _call("POST", "/v1/notify", {"message": message, "kind": kind}) != null


## Ramène le launcher au premier plan (ex. : bouton « Mettre à jour » du menu du jeu)
func show_launcher() -> bool:
	return await _call("POST", "/v1/launcher/show", {}) != null


# ---------- stockage (gardé par le launcher, propre à ce jeu et à cet ordinateur) ----------

## Valeur JSON enregistrée sous key, default si elle n'existe pas
func storage_get(key: String, default: Variant = null) -> Variant:
	var res = await _request("GET", "/v1/storage/" + key.uri_encode(), "")
	if res.is_empty() or res.code != 200 or not res.json is Dictionary:
		return default
	return res.json.get("value", default)


## value : tout ce que JSON sait représenter (Dictionary, Array, String, nombre, bool). 64 Ko par valeur, 1 Mo par jeu.
func storage_set(key: String, value: Variant) -> bool:
	return await _call("PUT", "/v1/storage/" + key.uri_encode(), value) != null


func storage_delete(key: String) -> bool:
	return await _call("DELETE", "/v1/storage/" + key.uri_encode()) != null


func storage_keys() -> Array:
	var res = await _call("GET", "/v1/storage")
	return res.get("keys", []) if res is Dictionary else []


# ---------- événements (long polling) ----------

func _events_loop() -> void:
	if _events_running:
		return
	_events_running = true
	var since := -1
	var failures := 0
	while _available and listen_events and is_inside_tree():
		var path := "/v1/events?timeout=25" + ("&since=%d" % since if since >= 0 else "")
		var res = await _request("GET", path, "", 35.0)
		if res.is_empty() or res.code != 200 or not res.json is Dictionary:
			failures += 1
			await get_tree().create_timer(min(2.0 * failures, 15.0)).timeout
			continue
		failures = 0
		since = int(res.json.get("next", since))
		for e in res.json.get("events", []):
			_dispatch(str(e.get("type", "")), e.get("data", {}) if e.get("data") is Dictionary else {})
	_events_running = false


func _dispatch(type: String, data: Dictionary) -> void:
	event_received.emit(type, data)
	match type:
		"player":
			player_changed.emit(data)
		"update":
			if data.get("game", "") == _game and data.get("update_available", false):
				update_available.emit(data)
		"games":
			games_changed.emit()
		"installed":
			installed.emit(data)
		"shutdown":
			_available = false  # jetons caducs : un launcher relancé en donnera d'autres
			launcher_closed.emit()


# ---------- HTTP ----------

## Réponse JSON (Dictionary) ou null en cas d'erreur (voir last_error)
func _call(method: String, path: String, body: Variant = null) -> Variant:
	var res = await _request(method, path, JSON.stringify(body) if body != null else "")
	if res.is_empty():
		return null
	if res.code < 200 or res.code >= 300:
		var err = res.json.get("error", {}) if res.json is Dictionary else {}
		last_error = "%s (%d)" % [err.get("message", "erreur") if err is Dictionary else "erreur", res.code]
		return null
	return res.json if res.json != null else {}


## {code, body: PackedByteArray, json} ou {} si le launcher ne répond pas
func _request(method: String, path: String, body: String, timeout := 8.0) -> Dictionary:
	if not _available:
		last_error = "launcher Stroka absent"
		return {}
	if _dev and _game != "":
		path += ("&" if "?" in path else "?") + "game=" + _game.uri_encode()
	var http := HTTPRequest.new()
	http.timeout = timeout
	add_child(http)
	var methods := {"GET": HTTPClient.METHOD_GET, "POST": HTTPClient.METHOD_POST, "PUT": HTTPClient.METHOD_PUT, "DELETE": HTTPClient.METHOD_DELETE}
	var headers := PackedStringArray(["Authorization: Bearer " + _token, "Content-Type: application/json", "Accept: application/json"])
	var err := http.request(_url + path, headers, methods.get(method, HTTPClient.METHOD_GET), body)
	if err != OK:
		http.queue_free()
		last_error = "requête impossible (%d)" % err
		return {}
	var r = await http.request_completed
	http.queue_free()
	if r[0] != HTTPRequest.RESULT_SUCCESS:
		last_error = "launcher injoignable (%d)" % r[0]
		return {}
	var raw: PackedByteArray = r[3]
	var json = null
	if raw.size() > 0 and raw[0] in [0x7B, 0x5B]:  # { ou [
		json = JSON.parse_string(raw.get_string_from_utf8())
	return {"code": r[1], "body": raw, "json": json}


## Jeu lancé hors du launcher : adresse et jeton développeur de data/api.json (launcher ouvert)
func _load_dev_discovery() -> void:
	var root := OS.get_environment("STROKA_HOME")
	if root == "":
		match OS.get_name():
			"Windows":
				root = OS.get_environment("APPDATA").replace("\\", "/") + "/StrokaLauncher"
			"macOS":
				root = OS.get_environment("HOME") + "/Library/Application Support/StrokaLauncher"
			_:
				var xdg := OS.get_environment("XDG_DATA_HOME")
				root = (xdg if xdg != "" else OS.get_environment("HOME") + "/.local/share") + "/StrokaLauncher"
	var f := FileAccess.open(root + "/api.json", FileAccess.READ)
	if f == null:
		return
	var d = JSON.parse_string(f.get_as_text())
	if not d is Dictionary:
		return
	_url = str(d.get("url", ""))
	_token = str(d.get("token", ""))
	_dev = true
	if _game == "":
		_game = str(ProjectSettings.get_setting("stroka/dev_game", ""))
