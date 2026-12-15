# 7zFM as a native Omarchy app

Goal: 7-Zip File Manager under `w64/linux` looks indistinguishable from a native Omarchy (Hyprland)
app.  Each item is done only when a frame/pixel assertion or a suite rung proves it.  Screenshots
live in `docs/omarchy-native/`.

Status: `[ ]` open, `[x]` done (with the commit), `[~]` partial.

Theme on this machine (2026-12-15): **Tokyo Night**.  Palette is
`~/.local/state/omarchy/current/theme/colors.toml` (generated from `/usr/share/omarchy/themes/tokyo-night/`).
UI font: **JetBrainsMono Nerd Font** at alacritty size 9.  Hyprland active border: `#7aa2f7`.

Before frame (Win9x chrome, captured before any of this work): `docs/omarchy-native/before-7zfm.png`
— beige menu `d4d0c8`, white list `ffffff`, 3D-looking status/header, Liberation-style sans.

## The queue

1. `[x]` **GetSysColor / GetSysColorBrush read the Omarchy theme.** (`35cac3d`)
   Map `colors.toml` onto the 31 system colours (window, text, highlight, 3D face, borders, menu,
   scrollbar, header, status).  COLORREF stays 0x00BBGGRR; the layer swaps at `lg_fill_rect`.
   Fallback is the classic Win32 table if no `colors.toml` is found.
   Proof: `e17` prints COLOR_WINDOW / COLOR_BTNFACE / COLOR_HIGHLIGHT and the PNG bands are those
   colours (swapped to RGB).  `tests/linux/gui/omarchy_theme.py` is the same map the tests sample.
   Reload: `lg_theme_poll` from `lp_present` restats the file and dirties every window when mtime
   changes.

2. `[x]` **Chrome uses the system colours, not hardcoded Win9x beige.** (`35cac3d`)
   Menu bar / popup, list view (background, text, selection, header), combo, edit.  Class brushes
   of the form `(COLOR_WINDOW+1)` go through `lg_syscolor_rgb` so a missed BGR swap cannot paint
   `#261b1a` as the window.
   Proof: `e8` samples `$T_MENUBAR` / `$T_HIGHLIGHT`; `e7` inks against `$T_WINDOW`; `e13` combo
   field is `$T_WINDOW` and the drop button `$T_BTNFACE`; 7zFM shot regions use the same hex.

3. `[x]` **DrawEdge is a 1px theme border, not a 2px Win9x bevel.** (`35cac3d`)
   Raised and sunken draw the same COLOR_WINDOWFRAME line; BF_MIDDLE fills COLOR_BTNFACE;
   BF_ADJUST insets 1px.  comctl32's toolbar / status bar / rebar go through this, so they flatten
   without a per-control painter.
   Proof: `e10` samples the four sides of both boxes as `$T_BORDER`, the interior as `$T_BTNFACE`,
   and BF_ADJUST returns a 1px inset.  Pre-fix: distinct `ffffff` / `a0a0a0` bevels, 2px inset.

4. `[x]` **Window decorations are Hyprland's.** (`35cac3d`)
   `SDL_WINDOW_BORDERLESS`, `SDL_SetWindowBordered(false)`, and Wayland libdecor hints off, so SDL
   does not draw a fake title bar.  The window stays `SDL_WINDOW_RESIZABLE` so Hyprland tiles it.
   Proof: the flags are set in `lp_attach`; offscreen has no compositor so this is a no-op there.
   A live session shows Hyprland's `#7aa2f7` border and no SDL caption.

5. `[x]` **HiDPI: `resized_logical` plus a DPI test.** (`35cac3d`)
   Unaware `GetDpiForSystem` is 96.  `SetProcessDPIAware` + `DAISY_DPI=2` makes both
   `GetDpiForSystem` and `GetDpiForWindow` answer 192.  Offscreen has no compositor, so a 200x120
   window stays 200x120 (the 1:1 frame `plat.c` documents for `DAISY_DPI`).
   Proof: `e18`.

6. `[ ]` **Font: JetBrainsMono Nerd Font (or the current Omarchy UI/monospace font) at the right size, antialiased, for every control.**
   `lg_font` still hardcodes Liberation Sans at -12.  Alacritty is JetBrainsMono Nerd Font size 9
   (~12 px at 96 dpi, so the size is already right; the family is not).  `CreateFontIndirectW`
   ignores the face name.  Measurable: a glyph bbox / coverage sample of "File" on the menu bar
   that matches `fc-match "JetBrainsMono Nerd Font"`, and e8's mnemonic x-position remeasured.

7. `[ ]` **Thin scrollbars in theme colours.**
   This layer stores SB_HORZ/SB_VERT state but draws no bar.  comctl32 may draw its own through
   DrawEdge (now flat).  Need a frame that shows a 1px-border thumb in `$T_BORDER` / `$T_BTNFACE`,
   not a 16px Win9x elevator.

8. `[ ]` **Consistent padding matching walker/waybar.**
   Menu item pad is 8px, list cell pad is 4px, combo text pad is 4px.  Not yet measured against a
   native Omarchy menu.

9. `[ ]` **Toolbar button glyphs / 7zFM icons against the dark face.**
   Image lists are real (NIGHTQUEUE item 8) but toolbar bitmaps were authored for a light face.
   After the face goes `#24283b`, light-grey icons may vanish.  Proof: coloured pixels in the
   toolbar band of the 7zFM shot (Add/Extract) that are not `$T_BTNFACE`.

10. `[ ]` **Final side-by-side: `docs/omarchy-native/final.png`.**
    7zFM next to a native Omarchy app (Folio, or a themed terminal).  Create `OMARCHY-NATIVE.DONE`
    only when every item above is `[x]` and that PNG exists.

## Mapping (colors.toml -> GetSysColor)

| GetSysColor | toml key | Tokyo Night |
|---|---|---|
| COLOR_WINDOW / BACKGROUND | background | `#1a1b26` |
| COLOR_BTNFACE / MENU / MENUBAR | lighter_background | `#24283b` |
| COLOR_WINDOWTEXT / MENUTEXT / BTNTEXT | foreground | `#a9b1d6` |
| COLOR_HIGHLIGHT / MENUHILIGHT / HOTLIGHT / ACTIVEBORDER | accent | `#7aa2f7` |
| COLOR_HIGHLIGHTTEXT | background (Qt pairing: text on accent) | `#1a1b26` |
| COLOR_WINDOWFRAME / BTNSHADOW / BTNHIGHLIGHT / 3D* | muted | `#414868` |
| COLOR_APPWORKSPACE | dark_background | `#13141c` |
| COLOR_GRAYTEXT | dark_foreground | `#565f89` |

Highlight uses **accent**, not toml `selection` (`#292e42`): that band is too close to the
background for a list-view row.  Omarchy's Qt palette does the same (selected text on accent).

## How to prove a run

```
cd ~/src/daisy-omarchy
python3 -I tests/linux/gui/omarchy_theme.py --export
bash tests/linux/gui/run.sh
bash tests/linux/gui/run.sh 7zfm   # needs /tmp/7zip/7zFM.exe
```

`e17` is the colour contract.  `e18` is the DPI contract.  `e8`/`e10`/`e13`/`7zfm` are the chrome.
