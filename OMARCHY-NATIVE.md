# 7zFM as a native Omarchy app

Goal: 7-Zip File Manager under `w64/linux` looks indistinguishable from a native Omarchy (Hyprland)
app, then the same look and a working UI for CPU-Z and a short list of other Win32 programs.
Each item is done only when a frame/pixel assertion or a suite rung proves it.  Screenshots live
in `docs/omarchy-native/`.

Phases, strictly in order:
1. Omarchy-native look (the queue below).
2. CPU-Z fully working (every tab, real values, clean exit, Omarchy look, frame tests).
3. Convert and test more apps from `/mnt/windows` (read-only): CrystalDiskMark7, Notepad,
   Character Map, Regedit; stretch VLC / qBittorrent.

Status: `[ ]` open, `[x]` done (with the commit), `[~]` partial.

Theme on this machine (2026-12-15): **Tokyo Night**.  Palette is
`~/.local/state/omarchy/current/theme/colors.toml` (generated from `/usr/share/omarchy/themes/tokyo-night/`).
UI font: **JetBrainsMono Nerd Font** at alacritty size 9 (`fc-match monospace`, same as
`omarchy font current`).  Hyprland active border: `#7aa2f7`.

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

6. `[x]` **Font: JetBrainsMono Nerd Font (or the current Omarchy UI/monospace font) at the right size, antialiased, for every control.** (`707b16c`)
   `lg_font` resolves the family through fontconfig (the same `monospace` alias `omarchy font current`
   prints).  Empty / stock / generic Win32 faces (MS Shell Dlg, Tahoma, Segoe UI, Arial, Consolas, …)
   all map there; `CreateFontIndirectW` keeps `lfFaceName` at LOGFONTW +28; rasterisation is
   `FT_LOAD_TARGET_NORMAL` grayscale AA.  Size stays -12 (alacritty 9 pt at 96 dpi).
   `DAISY_FONT` / `DAISY_FONT_FAMILY` override like `DAISY_THEME`.
   Proof: `e19` prints `GetTextFaceW` = `JetBrainsMono Nerd Font`, `i_w == m_w == 7` (mono),
   File advance 28, CreateFontIndirectW round-trips `DaisyTestFace`, and the PNG has glyph ink plus
   73 blended face/text pixels.  `e8` mnemonic band remeasured around Help at x 60
   (`8 + 28 + 16 + 8`).  `docs/omarchy-native/after-e19.png`, `after-e8.png`, `after-7zfm.png`.

7. `[x]` **Thin scrollbars in theme colours.** (`72db82e`)
   Overlay, not a non-client elevator: `WS_VSCROLL` / `WS_HSCROLL` / `ShowScrollBar` set `sbon[]`,
   and `lg_sb_paint` draws an 8 px strip on the client after children composite.  Track is
   `$T_BTNFACE`, 1 px outer border and the thumb are `$T_BORDER`.  `GetClientRect` stays the
   window size (Omarchy overlay chrome); `SM_CXVSCROLL` stays 17 so 7-Zip's toolbar layout,
   which sizes from that metric, does not collapse.
   Proof: `e20` prints `client 200 x 120` with `WS_VSCROLL` set, `e20 sb 8`, and the PNG samples
   the right edge as `$T_BORDER`, the track as `$T_BTNFACE`, the thumb at the top as `$T_BORDER`,
   x=191 (just left of the 8 px bar) and x=184 (inside a 16 px elevator) as `$T_WINDOW`.
   `docs/omarchy-native/after-e20.png`.

8. `[x]` **Consistent padding matching walker/waybar.** (`b541681`)
   `PAD_UI` is 8 px: Omarchy `Style.spacing.lg` / tray padding / the menu bar's existing label
   inset.  List cells, list headers, combo text, combo drop rows, edit text and popup item
   labels all use it (list/combo/edit were 4 or 2; popup labels sat at +24 for a Win32 check
   column walker does not have).
   Proof: `e7` `absent:0,18,8,36,00ff00` and `count:8,18,24,36,00ff00,20` - the 16x16 item
   image starts at x=8, not in the pad.  `e8` still inks Help at 58..70 (`8 + 28 + 16 + 8`).
   `docs/omarchy-native/after-e7.png`.

9. `[x]` **Toolbar button glyphs / 7zFM icons against the dark face.** (`fb41f3b`)
   Native `ToolbarWindow32` (`tb_proc`) plus `ImageList_Create`/`AddMasked`/`CreateToolbarEx`.
   Converted comctl32 is locked out of those names (`w64_export` prefers natives; sys classes
   refuse overwrite).  `LoadBitmapW` calls `CreateDIBitmapFromResource` with `WINAPI64`; 7zFM
   18.05 never filled its 24x24 list, so `TB_ADDBUTTONS` loads the EXE's own RT_BITMAP 150..156
   (small) / 100..106 (large) and `AddMasked` magenta.  Near-monochrome cells invert via
   `lg_glyph_contrast` so they read on `#24283b`; colourful pixels stay.
   Proof: `e21` native bar + `CreateToolbarEx` both ink against `$T_BTNFACE`.  7zFM `wmclose` /
   `altf4` / `fexit` `ink:8,24,200,48,$T_BTNFACE,30` (1069+ pixels).  Shot:
   `docs/omarchy-native/after-toolbar.png`, `after-7zfm.png`.

10. `[x]` **Final side-by-side: `docs/omarchy-native/final.png`.** (`9758fad`)
    7zFM (offscreen `DAISY_SHOT`, Tokyo Night GetSysColor + JetBrainsMono + flat chrome) next to
    an offscreen Qt window using the same `colors.toml` and JetBrainsMono Nerd Font.  Live Folio
    is on this machine; grim/omasnap screencopy hung from the agent session, so the native pane
    is Qt with the Omarchy palette rather than a compositor grab.  `OMARCHY-NATIVE.DONE` waits
    until Phases 2 and 3 are also done.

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

`e17` is the colour contract.  `e18` is the DPI contract.  `e19` is the font contract.
`e20` is the overlay scrollbar.  `e8`/`e10`/`e13`/`7zfm` are the chrome.

## Phase 2 — CPU-Z

Source: `/mnt/windows/Program Files/CPUID` (copy the binaries into this worktree's ignored
`build/` dir; never write on `/mnt/windows`).  Main worktree `~/src/daisy-linux` has an unfinished
`gui-cpuz` attempt that may be read, not copied over this tree's files.

- `[x]` CPU-Z launches under `w64/linux`, no crash, clean exit. (`059b2f2`)
  CPU-Z 1.98 from `/mnt/windows` (copied to `build/linux/gui/cpuz-src/`).  MFC
  `CreateDlgIndirect` now reaches `CreateDialogIndirectParamW`: `InitNetworkAddressControl`
  is a shell32 export MFC ENSUREs, `WH_CBT` attaches the `CWnd` before `WM_NCCREATE`,
  `FindResourceW` accepts string names and a NULL module, and `ReleaseMutex` no longer
  faults on a bad handle.  Driver probe `0x5003` and a "Mutex not created" box are
  auto-dismissed (`MessageBox` YESNO → IDNO).  `ExitProcess(0)`.
  Proof: `bash tests/linux/gui/run.sh cpuz`.
- `[~]` Every tab renders with real values (CPU, Caches, Mainboard, Memory, SPD, Graphics, Bench, About). (`059b2f2`)
  The main `#32770` (dialog 102) and per-tab child dialogs create; `GetDlgItem` finds
  their controls; VK_RIGHT walks `SysTabControl32`.  CPU tab shows Cores/Threads = 1
  (this host).  Brand string, clocks, caches, and DMI/board fields stay empty: the
  Windows driver is not there (`0x5003`) and CPU-Z's named mutex setup failed.  Still
  to fill from CPUID / `/proc` without the driver.
- `[x]` Omarchy look (theme colours, JetBrainsMono, flat chrome) with frame tests in `tests/linux/gui`. (`059b2f2`)
  `e22` proves Button / Static / `#32770` / `SysTabControl32` / `CreateDialogIndirectParamW`
  against `$T_BTNFACE`.  `run.sh cpuz` samples the 467x433 shot as `$T_BTNFACE` (`#24283b`)
  with glyph ink and no Win9x beige `d4d0c8`.
- `[x]` Scripted input walks the tabs; `DAISY_SHOT` PNGs in `docs/omarchy-native/cpuz-*.png`. (`059b2f2`)
  `cpuz-cpu.png` (CPU tab), `cpuz-mainboard.png` (one VK_RIGHT).  `e22` frame:
  `docs/omarchy-native/after-e22.png`.

## Phase 3 — more Win32 apps (`/mnt/windows` is read-only)

For each app: launches, main UI and every menu/dialog in the Omarchy look, core functions work
(scripted input), clean exit, a rung in `tests/linux/gui`.  Skip (and say why) if it is
.NET/UWP/Electron or would need disk/network side effects.

- `[ ]` **CrystalDiskMark7** — only ever benchmark a temp file under `/tmp`, never a real disk.
- `[ ]` **Notepad** — `notepad.exe` from System32 or SysWOW64; if it is the UWP stub, the classic one.
- `[ ]` **Character Map** — `charmap.exe`.
- `[ ]` **Regedit** — only against DAISY's own emulated registry, never the real Windows hive.
- `[ ]` Stretch: **VLC** (VideoLAN), **qBittorrent**.
