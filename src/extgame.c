/* Jeux externes : installation des fichiers du système en cours, puis lancement du programme choisi dans l'admin */

#include "extgame.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <time.h>

#include "api.h"
#include "report.h"
#include "sync.h"

/* ---------- reconnaissance des exécutables ---------- */

static const char *base_name(const char *p) {
    const char *s = strrchr(p, '/');
    return s ? s + 1 : p;
}

static int ends_with_ci(const char *s, const char *suffix) {
    size_t n = strlen(s), k = strlen(suffix);
    return n >= k && strcasecmp(s + n - k, suffix) == 0;
}

static int depth(const char *p) {
    int d = 0;
    for (; *p; p++) d += *p == '/';
    return d;
}

/* Premiers octets : binaire ELF (Linux), Mach-O (macOS) ou script (« #! ») */
static int magic_kind(const char *path) {
    unsigned char m[4] = {0};
    FILE *f = fopen(path, "rb");
    if (!f) return 0;
    size_t got = fread(m, 1, 4, f);
    fclose(f);
    if (got < 2) return 0;
    if (m[0] == '#' && m[1] == '!') return 3;
    if (got < 4) return 0;
    if (m[0] == 0x7f && m[1] == 'E' && m[2] == 'L' && m[3] == 'F') return 1;
    unsigned v = (unsigned)m[0] << 24 | (unsigned)m[1] << 16 | (unsigned)m[2] << 8 | m[3];
    if (v == 0xfeedfaceu || v == 0xfeedfacfu || v == 0xcefaedfeu || v == 0xcffaedfeu || v == 0xcafebabeu) return 2;
    return 0;
}

/* Outils livrés avec les jeux, jamais le jeu lui-même */
static int is_helper(const char *name) {
    static const char *words[] = {"crash", "unins", "redist", "setup", "prereq", "dxweb", "vc_", "helper", "updater", "report", NULL};
    for (int i = 0; words[i]; i++) {
        size_t k = strlen(words[i]);
        for (const char *c = name; *c; c++)
            if (strncasecmp(c, words[i], k) == 0) return 1;
    }
    return 0;
}

/* Probabilité (0 : non) que ce fichier soit le programme du jeu */
static int exec_score(const char *rel, int os, const char *base_dir) {
    const char *name = base_name(rel);
    if (name[0] == '.') return 0;
    int d = depth(rel), score = 0;
    if (os == GAME_WINDOWS) {
        if (ends_with_ci(name, ".exe")) score = 100;
        else if (ends_with_ci(name, ".bat") || ends_with_ci(name, ".cmd")) score = 40;
    } else if (os == GAME_MACOS) {
        const char *app = strstr(rel, ".app/Contents/MacOS/");
        if (app && !strchr(app + 20, '/')) {
            score = 100;
            /* programme principal : même nom que l'app (MonJeu.app/Contents/MacOS/MonJeu) */
            const char *start = rel;
            for (const char *c = rel; c < app; c++)
                if (*c == '/') start = c + 1;
            if ((size_t)(app - start) == strlen(name) && strncmp(start, name, strlen(name)) == 0) score += 20;
            d -= 3; /* profondeur comptée depuis l'app */
        } else if (ends_with_ci(name, ".sh") || ends_with_ci(name, ".command")) {
            score = 40;
        } else if (!strchr(name, '.') && !strstr(rel, ".app/")) {
            score = 20;
        }
    } else {
        if (ends_with_ci(name, ".x86_64")) score = 100;
        else if (ends_with_ci(name, ".AppImage")) score = 95;
        else if (ends_with_ci(name, ".arm64") || ends_with_ci(name, ".aarch64")) score = 85;
        else if (ends_with_ci(name, ".x86") || ends_with_ci(name, ".x86_32")) score = 60;
        else if (ends_with_ci(name, ".sh")) score = 50;
        else if (!strchr(name, '.')) score = 20;
    }
    if (!score) return 0;
    if (base_dir && os != GAME_WINDOWS && score <= 40) {
        /* nom peu parlant : le contenu tranche (binaire du bon système, ou script) */
        char *full = path_join(base_dir, rel);
        int mk = magic_kind(full);
        free(full);
        if ((os == GAME_LINUX && mk == 1) || (os == GAME_MACOS && mk == 2)) score = 80;
        else if (mk == 3) score = 45;
        else if (!mk) return 0;
    }
    if (is_helper(name)) score = score > 10 ? 10 : score;
    /* Godot (Windows) exporte aussi « MonJeu.console.exe », qui ouvre une console : utile pour déboguer, pas pour jouer */
    for (const char *c = name; *c; c++)
        if (strncasecmp(c, ".console.", 9) == 0) score -= 30;
    score -= 10 * (d > 0 ? d : 0);
    return score > 0 ? score : 1;
}

typedef struct {
    const char *path;
    int score;
} cand;

static int cand_cmp(const void *a, const void *b) {
    const cand *x = a, *y = b;
    if (x->score != y->score) return y->score - x->score;
    return strcmp(x->path, y->path);
}

void extgame_candidates(const char *const *paths, int n, int os, const char *base_dir, strvec *out) {
    cand *c = calloc((size_t)(n ? n : 1), sizeof *c);
    int k = 0;
    for (int i = 0; i < n; i++) {
        int s = exec_score(paths[i], os, base_dir);
        if (s > 0) c[k++] = (cand){paths[i], s};
    }
    qsort(c, (size_t)k, sizeof *c, cand_cmp);
    for (int i = 0; i < k; i++) sv_push(out, c[i].path);
    free(c);
}

int extgame_detect_os(const char *const *paths, int n, const char *base_dir) {
    int best = -1, best_score = 0;
    for (int os = 0; os < GAME_OS_COUNT; os++) {
        for (int i = 0; i < n; i++) {
            int s = exec_score(paths[i], os, base_dir);
            /* noms sans extension : seulement si le contenu le confirme (sinon tout dossier « ressemble » à Linux) */
            if (s >= 60 && s > best_score) best = os, best_score = s;
        }
    }
    return best;
}

/* ---------- installation ---------- */

/* Fichiers du système os, chemins relatifs au dossier du jeu (préfixe « windows/ »… retiré) */
static void os_pack(const pack *p, int os, pack *out) {
    pack_init(out);
    pack_set(&out->slug, p->slug);
    pack_set(&out->name, p->name);
    pack_set(&out->kind, p->kind);
    out->revision = p->revision;
    size_t pl = strlen(GAME_OS_IDS[os]);
    for (int i = 0; i < p->nfiles; i++) {
        const pack_file *f = &p->files[i];
        if (strncmp(f->path, GAME_OS_IDS[os], pl) != 0 || f->path[pl] != '/' || !f->path[pl + 1]) continue;
        pack_file *nf = pack_add_file(out, f->path + pl + 1, f->url, f->sha1, f->size, "other");
        for (int k = 0; k < f->nparts; k++) pack_file_add_part(nf, f->parts[k].url, f->parts[k].sha1, f->parts[k].size);
    }
}

/* macOS / Linux : les téléchargements n'ont pas le droit d'exécution ; rendu aux programmes, aux binaires des apps et
 * aux scripts (le système Windows n'en a pas besoin) */
static void mark_executables(const pack *sub, const char *dir, const char *exec) {
#ifdef _WIN32
    (void)sub, (void)dir, (void)exec;
#else
    for (int i = 0; i < sub->nfiles; i++) {
        const char *rel = sub->files[i].path;
        char *full = path_join(dir, rel);
        int x = (exec && strcmp(rel, exec) == 0) || strstr(rel, ".app/Contents/MacOS/") || magic_kind(full) != 0 ||
                ends_with_ci(rel, ".sh") || ends_with_ci(rel, ".AppImage") || ends_with_ci(rel, ".x86_64");
        struct stat st;
        if (x && stat(full, &st) == 0 && (st.st_mode & 0111) != 0111) chmod(full, (st.st_mode & 07777) | 0755);
        free(full);
    }
#endif
}

int extgame_install(const pack *p, int full_check) {
    int os = game_os_current();
    pack sub;
    os_pack(p, os, &sub);
    if (sub.nfiles == 0) {
        set_error("%s n'est pas disponible sur %s", p->name, GAME_OS_LABELS[os]);
        pack_free(&sub);
        return -1;
    }
    char *dir = pack_instance_dir(p);
    mkdirs(dir);
    report_status(full_check ? "Vérification de tous les fichiers de %s…" : "Préparation de %s…", p->name);
    int rc = pack_sync_ex(&sub, dir, !full_check);
    if (rc == 0) {
        mark_executables(&sub, dir, p->game_exec[os]);
        api_pack_installed(p);
    }
    free(dir);
    pack_free(&sub);
    return rc;
}

/* ---------- lancement ---------- */

/* MonJeu.app choisi en entier : son programme (Contents/MacOS/MonJeu, sinon le premier) */
static char *resolve_app(const char *full) {
    char *macos = xasprintf("%s/Contents/MacOS", full);
    strvec files = {0};
    list_files_recursive(macos, &files);
    char *out = NULL;
    const char *app = base_name(full);
    size_t an = strlen(app) - 4; /* sans « .app » */
    for (size_t i = 0; i < files.n && !out; i++)
        if (strlen(files.v[i]) == an && strncmp(files.v[i], app, an) == 0) out = path_join(macos, files.v[i]);
    if (!out && files.n) out = path_join(macos, files.v[0]);
    sv_free(&files);
    free(macos);
    return out;
}

/* Arguments : séparés par des espaces, « "deux mots" » regroupés ; ${player_name}, ${player_uuid}, ${game_dir} remplacés */
static void push_args(strvec *argv, const char *args, const account *acc, const char *dir) {
    const char *p = args;
    while (*p) {
        while (*p == ' ' || *p == '\t') p++;
        if (!*p) break;
        sbuf a;
        sb_init(&a);
        int quoted = 0;
        for (; *p && (quoted || (*p != ' ' && *p != '\t')); p++) {
            if (*p == '"') quoted = !quoted;
            else sb_addn(&a, p, 1);
        }
        const char *vars[][2] = {{"${player_name}", acc && acc->name ? acc->name : ""},
                                 {"${player_uuid}", acc && acc->uuid ? acc->uuid : ""},
                                 {"${game_dir}", dir}};
        char *s = xstrdup(a.s ? a.s : "");
        for (int v = 0; v < 3; v++) {
            char *at;
            while ((at = strstr(s, vars[v][0]))) {
                char *n = xasprintf("%.*s%s%s", (int)(at - s), s, vars[v][1], at + strlen(vars[v][0]));
                free(s);
                s = n;
            }
        }
        sv_push_owned(argv, s);
        sb_free(&a);
    }
}

int extgame_launch(const account *acc, const pack *p, const launch_opts *opts) {
    int os = game_os_current();
    if (extgame_install(p, opts->repair) != 0) return -1;
    if (opts->no_launch) {
        report_status("%s est à jour.", p->name);
        return 0;
    }

    char *dir = pack_instance_dir(p);
    char exec[1024];
    snprintf(exec, sizeof exec, "%s", p->game_exec[os]);
    if (!exec[0]) {
        /* rien de choisi dans l'admin : le programme le plus probable */
        pack sub;
        os_pack(p, os, &sub);
        const char **paths = calloc((size_t)(sub.nfiles ? sub.nfiles : 1), sizeof(char *));
        for (int i = 0; i < sub.nfiles; i++) paths[i] = sub.files[i].path;
        strvec c = {0};
        extgame_candidates(paths, sub.nfiles, os, dir, &c);
        if (c.n) snprintf(exec, sizeof exec, "%s", c.v[0]);
        sv_free(&c);
        free(paths);
        pack_free(&sub);
    }
    if (!exec[0] || !path_is_safe(exec)) {
        set_error("aucun programme à lancer pour %s : choisis-le dans Stroka Admin (onglet Fichiers)", GAME_OS_LABELS[os]);
        free(dir);
        return -1;
    }
    char *full = path_join(dir, exec);
    if (ends_with_ci(full, ".app")) {
        char *inner = resolve_app(full);
        if (inner) {
            free(full);
            full = inner;
        }
    }
    struct stat st;
    if (stat(full, &st) != 0 || S_ISDIR(st.st_mode)) {
        set_error("programme du jeu introuvable : %s", exec);
        free(full);
        free(dir);
        return -1;
    }
#ifndef _WIN32
    if ((st.st_mode & 0111) == 0) chmod(full, (st.st_mode & 07777) | 0755);
#endif

    /* ligne de commande (scripts lancés par leur interpréteur) */
    strvec argv = {0};
#ifdef _WIN32
    if (ends_with_ci(full, ".bat") || ends_with_ci(full, ".cmd")) {
        sv_push(&argv, "cmd.exe");
        sv_push(&argv, "/c");
    }
#else
    if ((ends_with_ci(full, ".sh") || ends_with_ci(full, ".command")) && magic_kind(full) != 3) sv_push(&argv, "/bin/sh");
#endif
    sv_push(&argv, full);
    push_args(&argv, p->game_args[os], acc, dir);

    /* dossier de travail : celui du programme (les jeux y cherchent souvent leurs données) */
    char *cwd = xstrdup(full);
    char *slash = strrchr(cwd, '/');
    if (slash) *slash = '\0';

    /* API locale : adresse et jeton de cette partie dans l'environnement du jeu */
    char token[80] = "";
    strvec env = {0};
    if (api_session_open(p, token, sizeof token) == 0) api_session_env(token, p, dir, &env);

    char *out_log = xasprintf("%s/.stroka/game-output.log", dir);
    game_session s;
    memset(&s, 0, sizeof s);
    s.external = 1;
    snprintf(s.instance, sizeof s.instance, "%s", dir);
    snprintf(s.output, sizeof s.output, "%s", out_log);
    snprintf(s.pack_name, sizeof s.pack_name, "%s", p->name);
    snprintf(s.pack_slug, sizeof s.pack_slug, "%s", p->slug);
    snprintf(s.mc, sizeof s.mc, "%s", p->game_version);
    snprintf(s.loader, sizeof s.loader, "Jeu externe");
    snprintf(s.java, sizeof s.java, "%s", exec);
    s.pack_revision = p->revision;
    s.local = p->local;
    report_status("Lancement de %s…", p->name);
    game_session_begin(&s);
    int code = run_process_env(argv.v, cwd, out_log, (const char *const *)env.v);
    game_session_end(code);
    api_session_close(token);
    report_status(code == -1 ? "Impossible de lancer le jeu." : "Le jeu s'est fermé (code %d).", code);

    sv_free(&env);
    sv_free(&argv);
    free(out_log);
    free(cwd);
    free(full);
    free(dir);
    if (code == -1) {
        set_error("impossible de lancer %s (%s)", p->name, exec);
        return -1;
    }
    return 0;
}
