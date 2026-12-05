/* Stroka Launcher — version terminal */

#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "api.h"
#include "auth.h"
#include "game.h"
#include "http.h"
#include "pack.h"
#include "settings.h"
#include "social.h"
#include "util.h"

static int do_login(account *acc) {
    account fresh = {0};
    if (auth_login(&fresh) != 0) {
        printf("\n  \033[31mConnexion impossible : %s\033[0m\n", last_error());
        account_free(&fresh);
        return -1;
    }
    account_free(acc);
    *acc = fresh;
    printf("\n  \033[32mConnecté en tant que %s.\033[0m\n", acc->name);
    return 0;
}

static int do_play(account *acc, const pack *p, const pack_list *all) {
    /* API locale : le jeu ou les mods peuvent parler au launcher pendant la partie */
    if (api_start() == 0) {
        api_set_player(acc->name, acc->uuid);
        api_set_packs(all);
        api_set_selected(p->slug);
    }
    social_start(); /* présence et room du compte Stroka pendant la partie */
    settings st;
    settings_load(&st);
    launch_opts o = {st.ram_mb, st.join_server, 0, 0};
    if (pack_is_game(p)) { /* jeu externe : pas besoin de compte Minecraft */
        if (acc->name && auth_ensure_valid(acc) != 0) printf("  (session Minecraft expirée : le jeu ne verra pas ton compte)\n");
        if (game_launch(acc->name ? acc : NULL, p, &o) != 0) {
            printf("\n  \033[31mErreur : %s\033[0m\n", last_error());
            return -1;
        }
        return 0;
    }
    if (!acc->name) {
        printf("\n  Un compte Minecraft officiel est requis pour jouer.\n");
        if (do_login(acc) != 0) return -1;
    }
    if (auth_ensure_valid(acc) != 0) {
        printf("  \033[31m%s\033[0m\n", last_error());
        return -1;
    }
    if (game_launch(acc, p, &o) != 0) {
        printf("\n  \033[31mErreur : %s\033[0m\n", last_error());
        return -1;
    }
    return 0;
}

static void print_packs(const pack_list *l) {
    printf("\n  Packs disponibles :\n");
    for (int i = 0; i < l->n; i++) {
        char loader[96];
        pack_loader_label(&l->v[i], loader, sizeof loader);
        if (pack_is_game(&l->v[i])) {
            int n = 0;
            pack_game_size(&l->v[i], game_os_current(), &n);
            printf("  [%d] %-24s Jeu %s%s  (%s)\n", i + 1, l->v[i].name, l->v[i].game_version, n ? "" : " • indisponible sur ce système",
                   l->v[i].slug);
        } else {
            printf("  [%d] %-24s %s • Minecraft %s  (%s)\n", i + 1, l->v[i].name, loader, l->v[i].mc_version, l->v[i].slug);
        }
    }
}

static const pack *find_pack(const pack_list *l, const char *slug) {
    for (int i = 0; i < l->n; i++)
        if (strcmp(l->v[i].slug, slug) == 0) return &l->v[i];
    return NULL;
}

/* API locale seule, pour développer un jeu ou un mod sans l'interface (voir docs/API.md) */
static volatile sig_atomic_t g_stop_api;
static void on_sigint(int sig) {
    (void)sig;
    g_stop_api = 1;
}

static int do_api(account *acc) {
    if (api_start() != 0) {
        printf("  \033[31m%s\033[0m\n", last_error());
        return 1;
    }
    api_set_player(acc->name, acc->uuid);
    pack_list packs;
    if (packs_fetch(&packs, NULL) >= 0) {
        api_set_packs(&packs);
        if (packs.n) api_set_selected(packs.v[0].slug);
    }
    social_start(); /* compte Stroka enregistré (stroka-cli account login) : amis et rooms pour les jeux */
    printf("\n  API locale du launcher : %s\n", api_url());
    printf("  Jeton développeur      : %s\n", api_dev_token());
    printf("  (aussi dans %s/api.json)\n\n", data_dir());
    printf("  Exemple : curl -H 'Authorization: Bearer %s' %s/v1/info\n", api_dev_token(), api_url());
    printf("  Ctrl+C pour arrêter.\n\n");
    fflush(stdout);
    signal(SIGINT, on_sigint); /* Ctrl+C : arrêt propre (événement « shutdown » aux jeux, api.json retiré) */
    signal(SIGTERM, on_sigint);
    while (!g_stop_api) {
        api_ui_msg m;
        while (api_poll_ui(&m)) {
            if (m.type == API_UI_NOTIFY) printf("  [notification%s%s] %s\n", m.game[0] ? " de " : "", m.game, m.text);
            else printf("  [le jeu%s%s demande d'afficher le launcher]\n", m.game[0] ? " " : "", m.game);
            fflush(stdout);
        }
        social_note sn;
        while (social_poll_note(&sn)) {
            printf("  [Stroka] %s\n", sn.text);
            fflush(stdout);
        }
        sleep_ms(200);
    }
    social_stop();
    printf("\n  API arrêtée.\n");
    packs_free(&packs);
    return 0;
}

/* Compte Stroka : stroka-cli account [login <e-mail> | signup <e-mail> <pseudo> | logout]
 * Le mot de passe se lit sur l'entrée standard (une ligne). */
static int read_password(char *out, size_t n) {
    printf("  Mot de passe : ");
    fflush(stdout);
    if (!fgets(out, (int)n, stdin)) return -1;
    out[strcspn(out, "\r\n")] = '\0';
    return out[0] ? 0 : -1;
}

static int do_account(int argc, char **argv) {
    social_start();
    char pw[256];
    if (argc > 3 && strcmp(argv[2], "login") == 0) {
        if (read_password(pw, sizeof pw) != 0 || social_sign_in(argv[3], pw) != 0) {
            printf("  \033[31mConnexion impossible : %s\033[0m\n", last_error());
            return 1;
        }
    } else if (argc > 4 && strcmp(argv[2], "signup") == 0) {
        int confirm = 0;
        if (read_password(pw, sizeof pw) != 0 || social_sign_up(argv[3], pw, argv[4], &confirm) != 0) {
            printf("  \033[31mInscription impossible : %s\033[0m\n", last_error());
            return 1;
        }
        if (confirm) {
            printf("  Compte créé : ouvre le lien reçu par e-mail, puis « %s account login %s ».\n", argv[0], argv[3]);
            return 0;
        }
    } else if (argc > 2 && strcmp(argv[2], "logout") == 0) {
        social_sign_out();
        printf("  Déconnecté du compte Stroka.\n");
        return 0;
    } else if (argc > 2) {
        printf("Usage : %s account [login <e-mail> | signup <e-mail> <pseudo> | logout]\n", argv[0]);
        return 1;
    }
    social_sync_now();
    cJSON *st = social_snapshot();
    const cJSON *me = cJSON_GetObjectItem(st, "me");
    const char *state = cJSON_GetStringValue(cJSON_GetObjectItem(st, "state"));
    if (strcmp(state, "logged_out") == 0) printf("  Pas de compte Stroka connecté.\n");
    else if (!cJSON_IsObject(me)) printf("  Compte Stroka : %s (%s)\n", cJSON_GetStringValue(cJSON_GetObjectItem(st, "email")),
                                         cJSON_GetStringValue(cJSON_GetObjectItem(st, "error")));
    else
        printf("  Compte Stroka : %s (%s) · %d ami(s) · %s\n", cJSON_GetStringValue(cJSON_GetObjectItem(me, "username")) ?: "pseudo à choisir",
               cJSON_GetStringValue(cJSON_GetObjectItem(st, "email")), cJSON_GetArraySize(cJSON_GetObjectItem(st, "friends")), state);
    cJSON_Delete(st);
    return 0;
}

int main(int argc, char **argv) {
    http_global_init();
    account acc;
    if (auth_load(&acc) != 0) memset(&acc, 0, sizeof acc);
    int rc = 0;

    if (argc > 1 && strcmp(argv[1], "login") == 0) {
        rc = do_login(&acc) == 0 ? 0 : 1;
    } else if (argc > 1 && strcmp(argv[1], "logout") == 0) {
        auth_logout();
    } else if (argc > 1 && strcmp(argv[1], "api") == 0) {
        rc = do_api(&acc);
    } else if (argc > 1 && strcmp(argv[1], "account") == 0) {
        rc = do_account(argc, argv);
    } else if (argc > 1 && strcmp(argv[1], "packs") != 0 && strcmp(argv[1], "play") != 0) {
        printf("Usage : %s [packs | play <pack> | login | logout | api | account]\n", argv[0]);
        rc = 1;
    } else {
        pack_list packs;
        int fr = packs_fetch(&packs, NULL);
        if (fr < 0) {
            printf("  \033[31mImpossible de récupérer les packs : %s\033[0m\n", last_error());
            rc = 1;
        } else {
            if (fr == 1) printf("  (hors ligne : liste des packs en cache)\n");
            if (argc > 2 && strcmp(argv[1], "play") == 0) {
                const pack *p = find_pack(&packs, argv[2]);
                if (!p) printf("  Pack « %s » introuvable.\n", argv[2]);
                rc = p && do_play(&acc, p, &packs) == 0 ? 0 : 1;
                social_stop();
            } else {
                print_packs(&packs);
                if (argc == 1 && packs.n > 0) {
                    printf("\n  Numéro du pack à lancer (0 pour quitter) : ");
                    char line[32];
                    int n = fgets(line, sizeof line, stdin) ? atoi(line) : 0;
                    if (n >= 1 && n <= packs.n) rc = do_play(&acc, &packs.v[n - 1], &packs) == 0 ? 0 : 1;
                }
            }
        }
        packs_free(&packs);
    }

    api_stop();
    account_free(&acc);
    http_global_cleanup();
    return rc;
}
