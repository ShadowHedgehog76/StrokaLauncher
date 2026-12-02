# Kit Stroka pour les mods Minecraft (Java)

`StrokaApi.java` : un seul fichier, Java 8 ou plus, sans autre dépendance que Gson (fourni par Minecraft).
Fonctionne avec Fabric, Quilt, NeoForge et Forge, côté client. Référence de l'API : `docs/API.md`.

## Installation

Copie `StrokaApi.java` dans les sources du mod, par exemple `src/main/java/stroka/api/StrokaApi.java` (ou
change la ligne `package` pour le ranger dans ton propre paquet).

Le launcher passe l'adresse et le jeton de l'API à Minecraft au lancement. Lancé par un autre launcher ou
depuis l'IDE, `StrokaApi.isAvailable()` vaut `false` et le mod continue sans. Pour tester depuis l'IDE avec
le launcher ouvert : `StrokaApi.useDevLauncher("stroka-smp")` (identifiant du pack dans Stroka Admin).

Les lectures (`player()`, `game()`, `storageGet()`…) sont bloquantes (délais de quelques secondes au pire) :
depuis le fil du rendu ou du serveur, les envelopper dans `StrokaApi.async(…)`. Les écritures
(`setPresence`, `notify`, `showLauncher`…) sont déjà asynchrones.

## Fabric

```java
public class MonModClient implements ClientModInitializer {
    @Override
    public void onInitializeClient() {
        if (!StrokaApi.isAvailable()) return;

        ClientPlayConnectionEvents.JOIN.register((handler, sender, client) -> {
            ServerInfo s = client.getCurrentServerEntry();
            StrokaApi.setPresence(s != null ? "En multijoueur" : "En solo", s != null ? s.address : "");
        });
        ClientPlayConnectionEvents.DISCONNECT.register((handler, client) -> StrokaApi.setPresence("Dans les menus", ""));

        // mise à jour du pack publiée pendant la partie
        StrokaApi.listen((type, data) -> {
            if (type.equals("update") && data.get("game").getAsString().equals(StrokaApi.gameId()))
                MinecraftClient.getInstance().execute(() -> MinecraftClient.getInstance().inGameHud.getChatHud()
                        .addMessage(Text.literal("Une mise à jour du pack est disponible dans le launcher.")));
        });
    }
}
```

## NeoForge

```java
@EventBusSubscriber(modid = MonMod.ID, value = Dist.CLIENT)
public class StrokaEvents {
    @SubscribeEvent
    public static void onLogin(ClientPlayerNetworkEvent.LoggingIn e) {
        ServerData s = Minecraft.getInstance().getCurrentServer();
        StrokaApi.setPresence(s != null ? "En multijoueur" : "En solo", s != null ? s.ip : "");
    }

    @SubscribeEvent
    public static void onLogout(ClientPlayerNetworkEvent.LoggingOut e) {
        StrokaApi.setPresence("Dans les menus", "");
    }

    // en solo (serveur intégré dans le même jeu) ; sur un serveur dédié, l'événement a lieu sur le serveur
    @SubscribeEvent
    public static void onAdvancement(AdvancementEvent.AdvancementEarnEvent e) {
        StrokaApi.notify("Progrès : " + e.getAdvancement().id(), StrokaApi.Kind.SUCCESS);
    }
}
```

## Référence

| Méthode | Résultat |
| --- | --- |
| `isAvailable()`, `isLaunchedByLauncher()` | le launcher répond ; lancé par lui |
| `gameId()`, `gameDir()` | identifiant et dossier du pack |
| `useDevLauncher(id)` | développement : utilise le launcher ouvert (`api.json`) |
| `info()`, `hasCapability(nom)` | infos du launcher, fonctions connues |
| `player()` | `{logged_in, name, uuid, has_skin}` |
| `skinPng()` | skin du joueur (PNG), `null` sans compte |
| `game()`, `games()`, `update()` | ce pack, tous les packs et jeux, état de la mise à jour |
| `setPresence(etat, details)`, `clearPresence()` | statut affiché dans le launcher |
| `notify(message, Kind)` | notification (`INFO`, `SUCCESS`, `ERROR`) |
| `showLauncher()` | ramène le launcher au premier plan |
| `storageGet`, `storageSet`, `storageDelete`, `storageKeys` | stockage du pack (`JsonElement`) |
| `listen(listener)` | événements (`player`, `update`, `games`, `installed`, `shutdown`), dans un fil de fond |
| `async(appel)` | exécute un appel bloquant hors du fil du jeu (`CompletableFuture`) |
