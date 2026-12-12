// unity-popupfix.c
//
// LD_PRELOAD shim for the Unity 6000.0.67f1 editor (SDL 3.50.0, X11) that makes
// Unity's popup/temporary windows (shader/material dropdowns, context menus,
// tooltips) real override-redirect popup menus, instead of managed+transient
// windows that the compositor miscategorizes.
//
// Root cause
// ----------
// Unity creates these popups as *managed* windows (override_redirect = False)
// with WM_TRANSIENT_FOR set, and only afterwards tags them with
// _NET_WM_WINDOW_TYPE_POPUP_MENU. Because they are managed and transient, the
// compositor (e.g. KWin) cannot recognize them as popup menus: KWin's
// managed-window type lookup deliberately excludes PopupMenu, so the type reads
// as Unknown and the window is coerced to Dialog/Normal. The popup then gets
// treated like a normal window, matched by window rules aimed at normal windows
// (e.g. forced title bars), or tiled and mispositioned by tiling compositors.
//
// A genuine X11 popup menu is an *override-redirect* window, which the compositor
// tracks as an unmanaged PopupMenu: floating, undecorated, and outside the reach
// of window rules aimed at normal windows.
//
// What the shim does
// ------------------
// 1. XChangeProperty: when a window's _NET_WM_WINDOW_TYPE becomes a popup-ish
//    type (POPUP_MENU / DROPDOWN_MENU / TOOLTIP by default), mark it as a popup.
// 2. XMapWindow: just before a popup-marked window is first mapped, set
//    override_redirect = True so the compositor tracks it as an unmanaged popup
//    menu.
//
// Config via environment (all optional):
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

typedef struct { Window w; int popup; } Entry;

static Entry g_wins[MAXW];
static Atom g_atom_window_type = (Atom)-1;   // -1 = not interned yet
static char g_types[512] = "POPUP_MENU,DROPDOWN_MENU,TOOLTIP";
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
    const char *t = getenv("UNITY_POPUP_TYPES");
    if (t && *t) { strncpy(g_types, t, sizeof(g_types) - 1); }
    g_debug = getenv("UNITY_POPUP_DEBUG") != NULL;
}

static Entry *find(Window w) {
    for (int i = 0; i < MAXW; i++) if (g_wins[i].popup && g_wins[i].w == w) return &g_wins[i];
    return NULL;
}
static void mark(Window w) {
    if (find(w)) return;
    for (int i = 0; i < MAXW; i++) if (!g_wins[i].popup) {
        g_wins[i].popup = 1;
        g_wins[i].w = w;
        return;
    }
}
static void unmark(Window w) {
    Entry *e = find(w);
    if (e) { e->popup = 0; e->w = 0; }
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
// so the compositor tracks it as an unmanaged popup menu.
int XMapWindow(Display *dpy, Window w) {
    static int (*real)(Display *, Window) = NULL;
    if (!real) real = dlsym(RTLD_NEXT, "XMapWindow");
    init_once();
    if (find(w)) {
        XSetWindowAttributes a;
        a.override_redirect = True;
        XChangeWindowAttributes(dpy, w, CWOverrideRedirect, &a);
        dbg("XMapWindow: override_redirect on popup win=0x%lx", (unsigned long)w);
    }
    return real(dpy, w);
}

// When a popup window is destroyed, free its slot so the table does not fill up
// over a long editor session. XDestroySubwindows destroys every child of w.
int XDestroyWindow(Display *dpy, Window w) {
    static int (*real)(Display *, Window) = NULL;
    if (!real) real = dlsym(RTLD_NEXT, "XDestroyWindow");
    init_once();
    if (find(w)) {
        unmark(w);
        dbg("XDestroyWindow: unmarked popup win=0x%lx", (unsigned long)w);
    }
    return real(dpy, w);
}

int XDestroySubwindows(Display *dpy, Window w) {
    static int (*real)(Display *, Window) = NULL;
    if (!real) real = dlsym(RTLD_NEXT, "XDestroySubwindows");
    init_once();
    // The destroyed children are unknown to us here, but any of them that we
    // marked can be dropped by scanning before the call: after the real call
    // their XIDs are gone. Simplest correct approach is to clear every slot,
    // since the only windows we track are transient popups.
    //
    // To stay precise we ask the server for w's children first.
    Window root, parent, *kids = NULL;
    unsigned int nkids = 0;
    if (XQueryTree(dpy, w, &root, &parent, &kids, &nkids) && kids) {
        for (unsigned int i = 0; i < nkids; i++) {
            if (find(kids[i])) {
                unmark(kids[i]);
                dbg("XDestroySubwindows: unmarked popup win=0x%lx", (unsigned long)kids[i]);
            }
        }
        XFree(kids);
    }
    return real(dpy, w);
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
            mark(w);
            dbg("  => marked popup win=0x%lx", (unsigned long)w);
        }
        if (tname) XFree(tname);
    }
    return ret;
}
