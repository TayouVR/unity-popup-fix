# unity-popup-fix

Fix for Unity 6000.0.67f1 popup/temporary windows (shader/material dropdowns,
context menus, tooltips) being decorated as if they were normal windows / dialogs
under KWin on X11 (via XWayland).

## Root cause

The editor embeds SDL 3.50.0 (X11 backend). Unity creates these popups as
**managed** windows (`override_redirect = False`) with `WM_TRANSIENT_FOR` set, and
only afterwards tags them with `_NET_WM_WINDOW_TYPE_POPUP_MENU`.

Because the window is *managed* and *transient*, KWin's managed-window type lookup
(which deliberately excludes `PopupMenu`) reads the type as `Unknown` and coerces it
to `Dialog` (confirmed live: KWin `queryWindowInfo` reports `type: 5` = Dialog,
`decorationPolicy: 2` = Server). KWin therefore draws a title bar on it. A genuine
X11 popup menu is an **override-redirect** window, which KWin tracks as an
*unmanaged* `PopupMenu` and never decorates.

Separately, SDL sets `XClassHint.res_name = res_class = <window title>` at creation,
so every window gets `WM_CLASS = ("Unity","Unity")` and popups carry no distinct
class for window rules.

## Fix

`unity-popupfix.so` is an `LD_PRELOAD` shim that:

1. **`XChangeProperty`** — when a window's `_NET_WM_WINDOW_TYPE` becomes a popup-ish
   type (`POPUP_MENU`, `DROPDOWN_MENU`, `TOOLTIP` by default), mark it as a popup
   and rewrite its `WM_CLASS` to a distinct class (default `UnityPopup`).
2. **`XMapWindow`** — just before a popup-marked window is first mapped, set
   `override_redirect = True` so KWin tracks it as an unmanaged popup menu (no
   decoration, correct popup stacking layer).

Normal windows and real dialogs are left untouched.

## Usage

Launch the editor through the wrapper so the shim is preloaded at process start.
**Do not launch through Unity Hub** — a Hub-spawned editor is a separate process
that does not inherit `LD_PRELOAD`.

```sh
nix run . -- /path/to/YourProject

# or explicitly
nix run . -- -projectPath /path/to/YourProject

# extra Unity args are passed through
nix run . -- /path/to/YourProject -logFile /tmp/u.log
```

The wrapper runs your real editor (default
`~/Unity/Hub/Editor/6000.0.67f1/Editor/Unity`, override with `UNITY_EDITOR`) inside
the `unityhub` FHS env with the shim preloaded. Your Unity install is not modified;
only the process you start this way (and its windows) is patched.

## Configuration (environment)

| var | default | meaning |
|---|---|---|
| `UNITY_POPUP_CLASS` | `UnityPopup` | `res_class` for popups |
| `UNITY_POPUP_NAME`  | *(keep original)* | `res_name` for popups |
| `UNITY_POPUP_TYPES` | `POPUP_MENU,DROPDOWN_MENU,TOOLTIP` | `_NET_WM_WINDOW_TYPE` suffixes treated as popup |
| `UNITY_POPUP_DEBUG` | unset | set to log decisions |
| `UNITY_POPUP_LOG`   | stderr | file for debug log |

Point your window manager at class `UnityPopup` if you want popup-specific rules.

## Verify

Open a shader/material dropdown in the editor, then `xprop` it. It should be
override-redirect (`xwininfo` → `Override Redirect State: yes`) with
`WM_CLASS = "Unity", "UnityPopup"`, and it should have no title bar.

## Dev

`nix develop` gives a shell with Ghidra, rizin, gdb, ltrace, X11 tools and the shim
build deps. `capture.sh` launches the editor on a throwaway Xvfb with the shim for
isolated testing. `emptyproj/` is a minimal project used for that.
