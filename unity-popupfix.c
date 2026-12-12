// unity-popupfix.c
//
// LD_PRELOAD shim for the Unity 6000.0.67f1 editor (SDL 3.50.0, X11) that makes
// Unity's popup/temporary windows (shader/material dropdowns, etc.) behave like
// real popup menus under KWin/XWayland instead of being decorated as dialogs.
//
// Root cause
// ----------
// Unity creates these popups as *managed* windows (override_redirect = False)
// with WM_TRANSIENT_FOR set, and only afterwards tags them with
// _NET_WM_WINDOW_TYPE_POPUP_MENU. Because they are managed and transient, KWin's
// managed-window type lookup (which does not include PopupMenu) reads the type as
// Unknown and coerces it to Dialog, so the window gets a server-side title bar.
// A genuine X11 popup menu is an *override-redirect* window, which KWin tracks as
// an unmanaged PopupMenu and never decorates.
//
// What the shim does
// ------------------
// 1. XChangeProperty: when a window's _NET_WM_WINDOW_TYPE becomes a popup-ish
//    type (POPUP_MENU / DROPDOWN_MENU / TOOLTIP by default), mark it as a popup
//    and rewrite its WM_CLASS to a distinct class (default "UnityPopup") so window
//    rules can target it.
// 2. XMapWindow: just before a popup-marked window is first mapped, set
//    override_redirect=True so KWin tracks it as an unmanaged popup (no decoration,
//    correct popup stacking layer).
// Normal windows and dialogs are left untouched.
//
// Config via environment (all optional):
//   UNITY_POPUP_CLASS   popup res_class   (default "UnityPopup")
//   UNITY_POPUP_NAME    popup res_name    (default: keep the original res_name)
//   UNITY_POPUP_TYPES   comma list of _NET_WM_WINDOW_TYPE suffixes treated as popup
//                       (default "POPUP_MENU,DROPDOWN_MENU,TOOLTIP")
//   UNITY_POPUP_DEBUG   if set, log decisions (to stderr, or UNITY_POPUP_LOG file)
//   UNITY_POPUP_LOG     file path for debug log (default stderr)
//
#define _GNU_SOURCE
#include <X11/Xlib.h>
#include <X11/X.h>
#include <X11/Xutil.h>
#include <dlfcn.h>
#include <stdio.h>
#include <stdlib.h>
#include <stdarg.h>
#include <strings.h>
#include <string.h>

#ifndef CWOverrideRedirect
#define CWOverrideRedirect (1L << 9)
#endif

#define MAXW 512

typedef struct { Window w; char name[256]; char class_[256]; int have; int popup; } Entry;

static Entry g_wins[MAXW];
static Atom g_atom_window_type = (Atom)-1;   // -1 = not interned yet
static char g_popup_class[256] = "UnityPopup";
static char g_popup_name[256]  = "";         // empty => keep original res_name
static char g_types[512]       = "POPUP_MENU,DROPDOWN_MENU,TOOLTIP";
static int  g_debug = 0;
static int  g_inited = 0;

static void dbg(const char *fmt, ...) {
    if (!g_debug) return;
    FILE *f = stderr;
    const char *lf = getenv("UNITY_POPUP_LOG");
    if (lf && *lf) { FILE *o = fopen(lf, "a"); if (o) f = o; }
    va_list ap; va_start(ap, fmt);
    fprintf(f, "[unity-popupfix] ");
    vfprintf(f, fmt, ap);
    fputc('\n', f);
    va_end(ap);
    if (f != stderr) fclose(f); else fflush(f);
}

static void init_once(void) {
    if (g_inited) return;
    g_inited = 1;
    const char *c = getenv("UNITY_POPUP_CLASS");
    if (c && *c) { strncpy(g_popup_class, c, sizeof(g_popup_class) - 1); }
    const char *n = getenv("UNITY_POPUP_NAME");
    if (n && *n) { strncpy(g_popup_name, n, sizeof(g_popup_name) - 1); }
    const char *t = getenv("UNITY_POPUP_TYPES");
    if (t && *t) { strncpy(g_types, t, sizeof(g_types) - 1); }
    g_debug = getenv("UNITY_POPUP_DEBUG") != NULL;
}

static Entry *find(Window w) {
    for (int i = 0; i < MAXW; i++) if (g_wins[i].have && g_wins[i].w == w) return &g_wins[i];
    return NULL;
}
static Entry *slot(Window w) {
    Entry *e = find(w);
    if (e) return e;
    for (int i = 0; i < MAXW; i++) if (!g_wins[i].have) {
        g_wins[i].have = 1; g_wins[i].w = w;
        g_wins[i].name[0] = 0; g_wins[i].class_[0] = 0;
        g_wins[i].popup = 0;
        return &g_wins[i];
    }
    return NULL;
}

// does the type atom's name match our popup list?
static int is_popup_type(const char *typename_) {
    if (!typename_) return 0;
    const char *suffix = typename_;
    const char *p = strstr(typename_, "_NET_WM_WINDOW_TYPE_");
    if (p) suffix = p + strlen("_NET_WM_WINDOW_TYPE_");
    char list[512]; strncpy(list, g_types, sizeof(list) - 1); list[sizeof(list) - 1] = 0;
    for (char *tok = strtok(list, ","); tok; tok = strtok(NULL, ",")) {
        if (strcasecmp(suffix, tok) == 0) return 1;
    }
    return 0;
}

// Just before a popup-marked window is first mapped, make it override-redirect
// so KWin tracks it as an unmanaged popup menu (never decorated, popup layer).
int XMapWindow(Display *dpy, Window w) {
    static int (*real)(Display *, Window) = NULL;
    if (!real) real = dlsym(RTLD_NEXT, "XMapWindow");
    init_once();
    Entry *e = find(w);
    if (e && e->popup) {
        XSetWindowAttributes a;
        a.override_redirect = True;
        XChangeWindowAttributes(dpy, w, CWOverrideRedirect, &a);
        dbg("XMapWindow: override_redirect on popup win=0x%lx", (unsigned long)w);
    }
    return real(dpy, w);
}

int XSetClassHint(Display *dpy, Window w, XClassHint *hint) {
    static int (*real)(Display *, Window, XClassHint *) = NULL;
    if (!real) real = dlsym(RTLD_NEXT, "XSetClassHint");
    init_once();
    if (hint) {
        Entry *e = slot(w);
        if (e) {
            if (hint->res_name)  { strncpy(e->name,   hint->res_name,  sizeof(e->name) - 1); }
            if (hint->res_class) { strncpy(e->class_, hint->res_class, sizeof(e->class_) - 1); }
        }
        dbg("XSetClassHint win=0x%lx name='%s' class='%s' (recorded)",
            (unsigned long)w,
            hint->res_name ? hint->res_name : "(null)",
            hint->res_class ? hint->res_class : "(null)");
    }
    return real(dpy, w, hint);
}

int XChangeProperty(Display *dpy, Window w, Atom property, Atom type, int format,
                    int mode, const unsigned char *data, int nelements) {
    static int (*real)(Display *, Window, Atom, Atom, int, int, const unsigned char *, int) = NULL;
    if (!real) real = dlsym(RTLD_NEXT, "XChangeProperty");
    init_once();

    if (g_atom_window_type == (Atom)-1) {
        Atom a = XInternAtom(dpy, "_NET_WM_WINDOW_TYPE", True);
        if (a != None) g_atom_window_type = a;
        dbg("intern _NET_WM_WINDOW_TYPE -> %lu", (unsigned long)a);
    }

    int is_type_prop = (g_atom_window_type != (Atom)-1 && g_atom_window_type != None
                        && property == g_atom_window_type);

    int ret = real(dpy, w, property, type, format, mode, data, nelements);

    if (is_type_prop && format == 32 && data && nelements >= 1) {
        Atom typeval = ((const Atom *)data)[0];
        char *tname = XGetAtomName(dpy, typeval);
        dbg("XChangeProperty _NET_WM_WINDOW_TYPE win=0x%lx -> %s",
            (unsigned long)w, tname ? tname : "?");
        if (is_popup_type(tname)) {
            Entry *e = slot(w);
            if (e) e->popup = 1;
            XClassHint h;
            const char *nm = g_popup_name[0] ? g_popup_name
                           : (e && e->name[0] ? e->name : "Unity");
            h.res_name  = (char *)nm;
            h.res_class = g_popup_class;
            dbg("  => rewriting WM_CLASS win=0x%lx to ('%s','%s')",
                (unsigned long)w, h.res_name, h.res_class);
            XSetClassHint(dpy, w, &h);   // goes through our hook above (records too)
        }
        if (tname) XFree(tname);
    }
    return ret;
}
