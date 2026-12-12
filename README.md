# unity-popup-fix

Fix for Unity 6000.0.67f1 popup/temporary windows (shader/material dropdowns,
context menus, tooltips) being **miscategorized** by the window manager under X11
(via XWayland), which makes them misbehave — e.g. getting decorated as normal
windows, or being tiled/mispositioned by tiling compositors.

## Root cause

The editor embeds SDL 3.50.0 (X11 backend). Unity creates these popups as
**managed** windows (`override_redirect = False`) with `WM_TRANSIENT_FOR` set, and
only afterwards tags them with `_NET_WM_WINDOW_TYPE_POPUP_MENU`.

Because the window is *managed* and *transient*, KWin's managed-window type lookup
(which deliberately excludes `PopupMenu`) reads the type as `Unknown` and coerces it
to `Dialog` / `Normal` (confirmed live: KWin `queryWindowInfo` reports `type: 5` =
Dialog for a shader dropdown). A genuine X11 popup menu is an **override-redirect**
window, which KWin would instead track as an *unmanaged* `PopupMenu`.

### Why the miscategorization hurts

The wrong type isn't just cosmetic — it changes how the compositor treats the
window, and the visible symptom depends on your setup:

- **With a window rule that targets normal windows**, the popup is caught by it.
  For example, a rule like "always draw a title bar on normal windows" (used to give
  CSD apps a server-side title bar) will also slap a title bar onto Unity's
  dropdowns, because they look like normal windows to the rule engine.
- **On tiling compositors (sway and friends)** a managed/transient popup may be
  treated as a new tile: the compositor tries to fit the "window" into the layout
  and moves/resizes it instead of leaving it floating in place — so a dropdown can
  end up tiled somewhere it doesn't belong.
- Even by default (no custom rules), the popup is a *managed* window rather than a
  proper override-redirect menu, so it participates in focus/stacking behavior that
  menus shouldn't.

By making the popups true override-redirect menus, KWin/compositors recognize them
as `PopupMenu` and handle them the way menus are supposed to be handled: floating,
undecorated, and excluded from window rules aimed at normal windows.

Separately, SDL sets `XClassHint.res_name = res_class = <window title>` at creation,
so every window gets `WM_CLASS = ("Unity","Unity")` and popups carry no distinct
class for window rules.

## Fix

`unity-popupfix.so` is an `LD_PRELOAD` shim that:

1. **`XChangeProperty`** — when a window's `_NET_WM_WINDOW_TYPE` becomes a popup-ish
   type (`POPUP_MENU`, `DROPDOWN_MENU`, `TOOLTIP` by default), mark it as a popup
   and rewrite its `WM_CLASS` to a distinct class (default `UnityPopup`).
2. **`XMapWindow`** — just before a popup-marked window is first mapped, set
   `override_redirect = True` so the compositor tracks it as an unmanaged popup
   menu (floating, correct stacking layer, and not matched by window rules aimed at
   normal windows).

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
