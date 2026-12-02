/* Icône de la zone de notification : Windows et Linux (macOS : tray_macos.m) */
#include "tray.h"

#include <stddef.h>
#include <stdio.h>
#include <string.h>

#if defined(_WIN32)

#include <windows.h>
#include <shellapi.h>

#define WM_TRAY (WM_APP + 7)
enum { CMD_OPEN = 1, CMD_QUIT = 2 };

static HWND g_hwnd;
static NOTIFYICONDATAW g_nid;
static UINT g_wm_taskbar;
static volatile LONG g_action;

static void show_menu(HWND h) {
    POINT p;
    GetCursorPos(&p);
    HMENU m = CreatePopupMenu();
    AppendMenuW(m, MF_STRING, CMD_OPEN, L"Ouvrir Stroka");
    AppendMenuW(m, MF_SEPARATOR, 0, NULL);
    AppendMenuW(m, MF_STRING, CMD_QUIT, L"Fermer Stroka");
    SetMenuDefaultItem(m, CMD_OPEN, FALSE);
    SetForegroundWindow(h); /* sans cela, le menu ne se ferme pas en cliquant ailleurs */
    int cmd = TrackPopupMenu(m, TPM_RETURNCMD | TPM_NONOTIFY | TPM_RIGHTBUTTON | TPM_BOTTOMALIGN, p.x, p.y, 0, h, NULL);
    PostMessageW(h, WM_NULL, 0, 0);
    DestroyMenu(m);
    if (cmd == CMD_OPEN) InterlockedExchange(&g_action, TRAY_OPEN);
    else if (cmd == CMD_QUIT) InterlockedExchange(&g_action, TRAY_QUIT);
}

static LRESULT CALLBACK tray_proc(HWND h, UINT msg, WPARAM w, LPARAM l) {
    if (msg == WM_TRAY) {
        UINT ev = (UINT)l;
        if (ev == WM_LBUTTONUP || ev == WM_RBUTTONUP) show_menu(h);
        else if (ev == WM_LBUTTONDBLCLK) InterlockedExchange(&g_action, TRAY_OPEN);
        return 0;
    }
    if (g_wm_taskbar && msg == g_wm_taskbar) { /* l'Explorateur a redémarré : l'icône est à remettre */
        Shell_NotifyIconW(NIM_ADD, &g_nid);
        return 0;
    }
    return DefWindowProcW(h, msg, w, l);
}

/* Icône depuis un PNG RGBA décodé par l'appelant : ici, celle de l'exécutable (stroka.rc) suffit */
int tray_init(const char *png, const char *tip) {
    (void)png;
    HINSTANCE inst = GetModuleHandleW(NULL);
    WNDCLASSEXW wc = {0};
    wc.cbSize = sizeof wc;
    wc.lpfnWndProc = tray_proc;
    wc.hInstance = inst;
    wc.lpszClassName = L"StrokaTrayWindow";
    RegisterClassExW(&wc);
    /* fenêtre jamais affichée (pas « message-only » : elle doit recevoir TaskbarCreated, diffusé à tous) */
    g_hwnd = CreateWindowExW(0, wc.lpszClassName, L"Stroka", WS_OVERLAPPED, 0, 0, 0, 0, NULL, NULL, inst, NULL);
    if (!g_hwnd) return -1;
    g_wm_taskbar = RegisterWindowMessageW(L"TaskbarCreated");

    memset(&g_nid, 0, sizeof g_nid);
    g_nid.cbSize = sizeof g_nid;
    g_nid.hWnd = g_hwnd;
    g_nid.uID = 1;
    g_nid.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP;
    g_nid.uCallbackMessage = WM_TRAY;
    g_nid.hIcon = (HICON)LoadImageW(inst, MAKEINTRESOURCEW(1), IMAGE_ICON, GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON),
                                    LR_DEFAULTCOLOR);
    if (!g_nid.hIcon) g_nid.hIcon = LoadIconW(NULL, (LPCWSTR)IDI_APPLICATION);
    MultiByteToWideChar(CP_UTF8, 0, tip ? tip : "Stroka", -1, g_nid.szTip, (int)(sizeof g_nid.szTip / sizeof g_nid.szTip[0]));
    g_nid.szTip[sizeof g_nid.szTip / sizeof g_nid.szTip[0] - 1] = 0;
    if (!Shell_NotifyIconW(NIM_ADD, &g_nid)) {
        DestroyWindow(g_hwnd);
        g_hwnd = NULL;
        return -1;
    }
    return 0;
}

/* Les messages de la fenêtre de l'icône passent par la boucle de messages du fil principal (glfwPollEvents) */
int tray_poll(void) { return (int)InterlockedExchange(&g_action, TRAY_NONE); }

void tray_app_hidden(int hidden) { (void)hidden; }

void tray_shutdown(void) {
    if (!g_hwnd) return;
    Shell_NotifyIconW(NIM_DELETE, &g_nid);
    DestroyWindow(g_hwnd);
    g_hwnd = NULL;
}

#elif !defined(__APPLE__)

/* Linux : AppIndicator (libayatana-appindicator3 ou libappindicator3) et GTK 3 chargés à l'exécution : rien à
 * installer pour compiler, et sans eux le launcher marche comme avant (fermer la fenêtre le quitte). */
#include <dlfcn.h>

typedef void (*gcallback)(void);
static struct {
    void *gtk, *ai, *ind;
    int (*gtk_init_check)(int *, char ***);
    void (*gtk_disable_setlocale)(void);
    void *(*gtk_menu_new)(void);
    void *(*gtk_menu_item_new_with_label)(const char *);
    void *(*gtk_separator_menu_item_new)(void);
    void (*gtk_menu_shell_append)(void *, void *);
    void (*gtk_widget_show_all)(void *);
    unsigned long (*g_signal_connect_data)(void *, const char *, gcallback, void *, void *, int);
    int (*g_main_context_iteration)(void *, int);
    void *(*app_indicator_new_with_path)(const char *, const char *, int, const char *);
    void (*app_indicator_set_status)(void *, int);
    void (*app_indicator_set_menu)(void *, void *);
    void (*app_indicator_set_title)(void *, const char *);
} L;
static volatile int g_action;

static void on_open(void *item, void *data) {
    (void)item;
    (void)data;
    g_action = TRAY_OPEN;
}
static void on_quit(void *item, void *data) {
    (void)item;
    (void)data;
    g_action = TRAY_QUIT;
}

#define SYM(lib, name)                                         \
    do {                                                       \
        *(void **)(&L.name) = dlsym(lib, #name);               \
        if (!L.name) goto fail;                                \
    } while (0)

int tray_init(const char *png, const char *tip) {
    if (!png || !*png) return -1;
    const char *ai_names[] = {"libayatana-appindicator3.so.1", "libappindicator3.so.1", NULL};
    for (int i = 0; ai_names[i] && !L.ai; i++) L.ai = dlopen(ai_names[i], RTLD_NOW | RTLD_LOCAL);
    if (!L.ai) return -1;
    L.gtk = dlopen("libgtk-3.so.0", RTLD_NOW | RTLD_LOCAL);
    if (!L.gtk) goto fail;
    SYM(L.gtk, gtk_init_check);
    SYM(L.gtk, gtk_menu_new);
    SYM(L.gtk, gtk_menu_item_new_with_label);
    SYM(L.gtk, gtk_separator_menu_item_new);
    SYM(L.gtk, gtk_menu_shell_append);
    SYM(L.gtk, gtk_widget_show_all);
    SYM(L.gtk, g_signal_connect_data);    /* GObject, dépendance de GTK */
    SYM(L.gtk, g_main_context_iteration); /* GLib, dépendance de GTK */
    SYM(L.ai, app_indicator_new_with_path);
    SYM(L.ai, app_indicator_set_status);
    SYM(L.ai, app_indicator_set_menu);
    *(void **)(&L.gtk_disable_setlocale) = dlsym(L.gtk, "gtk_disable_setlocale");
    *(void **)(&L.app_indicator_set_title) = dlsym(L.ai, "app_indicator_set_title");

    /* GTK ne doit pas changer la langue des nombres du programme (« 1,5 » au lieu de « 1.5 ») */
    if (L.gtk_disable_setlocale) L.gtk_disable_setlocale();
    if (!L.gtk_init_check(NULL, NULL)) goto fail;

    /* icône : dossier du PNG + nom sans extension */
    char dir[1024], name[256];
    snprintf(dir, sizeof dir, "%s", png);
    char *slash = strrchr(dir, '/');
    if (!slash) goto fail;
    *slash = '\0';
    snprintf(name, sizeof name, "%s", slash + 1);
    char *dot = strrchr(name, '.');
    if (dot) *dot = '\0';

    L.ind = L.app_indicator_new_with_path("stroka-launcher", name, 0 /* APPLICATION_STATUS */, dir);
    if (!L.ind) goto fail;
    if (L.app_indicator_set_title) L.app_indicator_set_title(L.ind, tip ? tip : "Stroka");
    void *menu = L.gtk_menu_new();
    void *open = L.gtk_menu_item_new_with_label("Ouvrir Stroka");
    void *sep = L.gtk_separator_menu_item_new();
    void *quit = L.gtk_menu_item_new_with_label("Fermer Stroka");
    L.g_signal_connect_data(open, "activate", (gcallback)on_open, NULL, NULL, 0);
    L.g_signal_connect_data(quit, "activate", (gcallback)on_quit, NULL, NULL, 0);
    L.gtk_menu_shell_append(menu, open);
    L.gtk_menu_shell_append(menu, sep);
    L.gtk_menu_shell_append(menu, quit);
    L.gtk_widget_show_all(menu);
    L.app_indicator_set_menu(L.ind, menu);
    L.app_indicator_set_status(L.ind, 1 /* ACTIVE */);
    return 0;

fail:
    L.ind = NULL;
    return -1;
}

int tray_poll(void) {
    if (!L.ind) return TRAY_NONE;
    for (int i = 0; i < 64 && L.g_main_context_iteration(NULL, 0); i++) {
    }
    int a = g_action;
    g_action = TRAY_NONE;
    return a;
}

void tray_app_hidden(int hidden) { (void)hidden; }

void tray_shutdown(void) {
    if (L.ind) L.app_indicator_set_status(L.ind, 0 /* PASSIVE */);
    L.ind = NULL;
}

#endif
