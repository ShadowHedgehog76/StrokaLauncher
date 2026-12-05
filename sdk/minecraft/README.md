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

## Inviter ses amis sur le serveur du pack

Les amis viennent du **compte Stroka** du joueur (bouton **Amis** du launcher). Exemple : un ami accepte
l'invitation, le launcher lance le pack, et le mod l'envoie sur le serveur de la room.

```java
// hôte : room avec l'adresse du serveur, puis invitation (appels bloquants : hors du fil du jeu)
StrokaApi.async(() -> {
    JsonObject data = new JsonObject();
    data.addProperty("serveur", "play.monserveur.fr");
    JsonObject options = new JsonObject();
    options.add("data", data);
    if (StrokaApi.createRoom(options) == null && "not_logged_in".equals(StrokaApi.lastErrorCode()))
        StrokaApi.openFriends();
    return StrokaApi.inviteFriend(amiId);
});

// invité : lancé depuis l'invitation, il rejoint le serveur noté dans la room
if (StrokaApi.launchRoomId() != null) {
    StrokaApi.async(StrokaApi::room).thenAccept(room -> {
        if (room == null) return;
        String serveur = room.getAsJsonObject("data").get("serveur").getAsString();
        MinecraftClient.getInstance().execute(() -> /* ConnectScreen.connect(…, ServerAddress.parse(serveur), …) */ {});
    });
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
| `openFriends()` | ouvre la liste d'amis du launcher (connexion au compte Stroka) |
| `account()`, `friends()` | compte Stroka ; `{friends, incoming, outgoing}` (présence, jeu, room de chaque ami) |
| `sendFriendRequest(pseudo)`, `acceptFriend`, `declineFriend`, `removeFriend` | demandes et amis |
| `room()`, `launchRoomId()` | room du joueur dans ce pack ; room donnée au lancement (`STROKA_ROOM`) |
| `createRoom(options)`, `joinRoom(id)`, `joinRoomByCode(code)`, `leaveRoom()` | créer, entrer, sortir |
| `updateRoom(changements)`, `setRoomMember(changements)`, `setReady(bool)` | hôte : réglages et `data` ; ma place |
| `inviteFriend(id)`, `kickMember(id)`, `transferHost(id)` | inviter ; hôte : exclure, passer la main |
| `sendRoomMessage(texte, data, à)` | message à la room (les messages arrivent par `listen`, type `room.message`) |
| `invites()`, `acceptInvite(id)`, `declineInvite(id)` | invitations reçues pour ce pack |
| `lastErrorCode()`, `lastError()` | code (`not_logged_in`, `room_full`…) et texte de la dernière erreur du fil |
| `listen(listener)` | événements (`player`, `update`, `games`, `installed`, `shutdown`, `account`, `friends`, `friend.request`, `invite`, `room`, `room.message`), dans un fil de fond |
| `async(appel)` | exécute un appel bloquant hors du fil du jeu (`CompletableFuture`) |
