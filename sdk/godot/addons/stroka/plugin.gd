@tool
extends EditorPlugin

# Active le singleton « Stroka » (Projet > Paramètres du projet > Extensions > Stroka Launcher).

const AUTOLOAD_NAME := "Stroka"
const DEV_GAME_SETTING := "stroka/dev_game"


func _enable_plugin() -> void:
	add_autoload_singleton(AUTOLOAD_NAME, "res://addons/stroka/stroka.gd")
	# Identifiant du jeu dans Stroka Admin, utilisé quand le jeu est lancé depuis l'éditeur (pas par le launcher)
	if not ProjectSettings.has_setting(DEV_GAME_SETTING):
		ProjectSettings.set_setting(DEV_GAME_SETTING, "")
		ProjectSettings.set_initial_value(DEV_GAME_SETTING, "")
		ProjectSettings.add_property_info({"name": DEV_GAME_SETTING, "type": TYPE_STRING, "hint": PROPERTY_HINT_PLACEHOLDER_TEXT, "hint_string": "mon-jeu"})
		ProjectSettings.save()


func _disable_plugin() -> void:
	remove_autoload_singleton(AUTOLOAD_NAME)
