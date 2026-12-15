#!/bin/bash
# tests/linux/gui/run.sh [e1 e2 e3 e4 e5 e6]: the GUI milestones, headless.
#
# Every test here is a real PE32+ Windows program (built by tools/gui_build.sh with clang/lld and
# import libraries, no C runtime of its own) converted to a native Linux ELF and run against the
# SDL3 platform layer. SDL_VIDEODRIVER=offscreen / SDL_AUDIODRIVER=disk mean no display and no
# sound card are needed: the same code path a desktop takes, with the frame and the PCM captured
# to files that pngcheck.py / pcmcheck.py judge instead of eyes and ears.
set -u
cd "$(dirname "$0")/../../.." || exit 1
B=build/linux/gui; X=build/win; PY="python3 -I"
mkdir -p $B $X
# T_WINDOW / T_MENUBAR / T_HIGHLIGHT / ... : the same GetSysColor map theme.c uses, so a PNG
# assertion names a theme colour instead of a Win9x beige.  Classic table if no colors.toml.
eval "$($PY tests/linux/gui/omarchy_theme.py --export)"
eval "$($PY tests/linux/gui/omarchy_font.py --export)"
IMPL="e1 e2 e3 e4 e5 e6 e7 e8 e10 e11 e12 e13 e14 e15 e16 e17 e18 e19 e20 e21 e22 7zfm cpuz"         # a milestone is only green when its section below exists
want="${*:-${IMPL% 7zfm cpuz}}"                                        # 7zfm and cpuz need real EXEs, so they are opt-in
sel() { case " $want " in *" $1 "*) return 0;; esac; return 1; }
fails=0
ok()  { echo "ok   $*"; }
bad() { echo "FAIL  $*"; fails=1; }
for m in $want; do case " $IMPL " in *" $m "*) ;; *) bad "$m: no such milestone in $0";; esac; done

# a test program: build the PE, run it headless, keep its output in $B/<name>.log
# gui_exe <name> <source> <events> <seconds> [VAR=VALUE ...]  -> prints the log, returns its exit code
gui_exe() {
    local n=$1 src=$2 ev=$3 secs=$4; shift 4
    tools/gui_build.sh "$src" "$X/$n.exe" > "$B/$n.build" 2>&1 || { echo "FAIL  $n: build"; tail -5 "$B/$n.build"; return 90; }
    rm -f "$B/$n.png"
    local rc
    env SDL_VIDEODRIVER=offscreen DAISY_EVENTS="$ev" DAISY_SHOT="$B/$n.png" "$@" \
        timeout "$secs" tools/gui_run.sh "$X/$n.exe" > "$B/$n.log" 2>&1; rc=$?
    cat "$B/$n.log"
    return $rc
}

# ---- e1: a GDI window, a message loop, pixels ---------------------------------------------------
if sel e1; then
    echo "== e1 window"
    out=$(gui_exe e1 tests/linux/gui/e1_window.c "400:close" 120); rc=$?
    printf '%s\n' "$out" | tail -4
    if [ $rc -ne 0 ]; then bad "e1: exit $rc"
    elif ! printf '%s\n' "$out" | grep -qx 'e1 ok'; then bad "e1: the program did not report ok"
    elif ! printf '%s\n' "$out" | grep -q 'e1 client 200 x 120'; then bad "e1: client size"
    else
        $PY tests/linux/gui/pngcheck.py "$B/e1.png" 200x120 \
            count:0,0,200,40,cc0000,7000 solid:0,40,200,80,20b040 solid:0,80,200,120,2040d0 \
            ink:0,0,200,40,cc0000,60 \
            && ok "e1: three FillRect bands and TextOut glyphs, read back from the PNG" \
            || bad "e1: the captured frame does not match what WM_PAINT drew"
    fi
fi

# ---- e8: the menu bar -------------------------------------------------------------------------
# The bar is non-client: the client shrinks by its height while the window rect does not change,
# and the runtime paints the bar at the top of the window with the item labels. The pointer is
# scripted at (60,50) - client (20,10) of a window at (40,40) - which is over the File item, so the
# frame proves the hit test (that item lit, Help not) as well as the paint.
if sel e8; then
    echo "== e8 menu bar"
    # click File at desktop (60,50) - the bar - then the popup's first row: the popup drops from
    # the bar's bottom (surface y 20), so its first row is surface y 20..39, i.e. desktop y 60+30.
    out=$(gui_exe e8 tests/linux/gui/e8_menu.c "300:move:60,50 360:down:1 380:up:1 440:move:60,70 460:down:1 480:up:1 520:move:60,50 560:close" 120); rc=$?
    printf '%s\n' "$out" | grep -E '^e8 ' | tail -6
    if [ $rc -ne 0 ]; then bad "e8: exit $rc"
    elif ! printf '%s\n' "$out" | grep -qx 'e8 ok'; then bad "e8: the program reported failed checks"
    elif ! printf '%s\n' "$out" | grep -qx 'e8 command 1 id 102 keys 0'; then bad "e8: File > Open did not post WM_COMMAND 102"
    elif ! printf '%s\n' "$out" | grep -q 'client before .* after '; then bad "e8: no client measurement"
    else
        $PY tests/linux/gui/pngcheck.py "$B/e8.png" 320x200 \
            solid:0,20,320,200,ffffff \
            count:0,0,320,20,$T_MENUBAR,5000 \
            count:8,0,48,20,$T_HIGHLIGHT,100 \
            ink:8,0,48,20,$T_HIGHLIGHT,20 \
            ink:48,0,104,20,$T_MENUBAR,20 \
            absent:120,0,320,20,000000 \
            && ok "e8: the menu strip is painted, the File item is hot, and the client starts below it" \
            || bad "e8: the captured frame does not show the menu bar"
    fi
    # and the popup itself: a second run clicks File and leaves it open for the capture. Its
    # rectangle starts at the File item (8,20) and is 160 wide, 1 row tall for one item; the
    # frame must show the face, the border and the item text inside it.
    out=$(gui_exe e8 tests/linux/gui/e8_menu.c "300:move:60,50 360:down:1 380:up:1 440:move:60,70 560:close" 120); rc=$?
    if [ $rc -ne 0 ]; then bad "e8 popup: exit $rc"
    else
        $PY tests/linux/gui/pngcheck.py "$B/e8.png" 320x200 \
            count:8,20,168,40,$T_MENU,20 \
            count:8,20,168,40,$T_HIGHLIGHT,100 \
            ink:8,20,168,40,000000,10 \
            && ok "e8: the File popup is drawn below the bar with its item lit" \
            || bad "e8 popup: the captured frame does not show the popup"
    fi
    # keyboard alone, one level down: File's popup opened by the click, Down moves to the
    # Recent submenu row, Return opens the child popup, Return activates its only item: the
    # program sees WM_COMMAND 301, no WM_KEYDOWN.
    out=$(gui_exe e8 tests/linux/gui/e8_menu.c "300:move:60,50 360:down:1 380:up:1 440:keydown:0x28 480:keydown:0x0d 520:keydown:0x0d 560:close" 120); rc=$?
    if [ $rc -ne 0 ]; then bad "e8 keys: exit $rc"
    elif ! printf '%s\n' "$out" | grep -qx 'e8 command 1 id 301 keys 0'; then
        printf '%s\n' "$out" | grep -E '^e8 ' | tail -6; bad "e8 keys: Down + Return + Return did not reach File > Recent > One"
    else ok "e8: Down + Return descends into the Recent submenu and Return takes its item, keys swallowed"; fi
    # the child popup is painted: after the descent (and no second Return, which would activate
    # the child's item and close the menu) the frame has two popup faces - File's at y 20..60 and
    # Recent's below it at y 60..80 - with the row on the path lit at each level. The parent alone
    # is two rows tall, so a lit band at y 60..80 can only be the child.
    out=$(gui_exe e8 tests/linux/gui/e8_menu.c "300:move:60,50 360:down:1 380:up:1 440:keydown:0x28 480:keydown:0x0d 620:close" 120); rc=$?
    if [ $rc -ne 0 ]; then bad "e8 nested: exit $rc"
    else
        $PY tests/linux/gui/pngcheck.py "$B/e8.png" 320x200 \
            count:8,20,168,40,$T_MENU,20 \
            count:8,40,168,60,$T_HIGHLIGHT,100 \
            count:8,60,168,80,$T_MENU,20 \
            count:8,60,168,80,$T_HIGHLIGHT,100 \
            && ok "e8: the Recent submenu is drawn below File's popup, both rows on the path lit" \
            || bad "e8 nested: the captured frame does not show the child popup"
    fi
    # Right walks the bar to Help and switches the open popup; Return takes its About (201).
    out=$(gui_exe e8 tests/linux/gui/e8_menu.c "300:move:60,50 360:down:1 380:up:1 440:keydown:0x27 480:keydown:0x0d 520:close" 120); rc=$?
    if [ $rc -ne 0 ]; then bad "e8 arrows: exit $rc"
    elif ! printf '%s\n' "$out" | grep -qx 'e8 command 1 id 201 keys 0'; then
        printf '%s\n' "$out" | grep -E '^e8 ' | tail -6; bad "e8 arrows: Right did not switch to Help > About"
    else ok "e8: Right switches the open popup to Help, Return takes About"; fi
    # Right on a submenu row opens the submenu (it does not walk the bar): File's popup, Down to
    # Recent, Right opens Recent's child popup with its first row lit, Return takes One (301).
    out=$(gui_exe e8 tests/linux/gui/e8_menu.c "300:move:60,50 360:down:1 380:up:1 440:keydown:0x28 480:keydown:0x27 520:keydown:0x0d 560:close" 120); rc=$?
    if [ $rc -ne 0 ]; then bad "e8 right: exit $rc"
    elif ! printf '%s\n' "$out" | grep -qx 'e8 command 1 id 301 keys 0'; then
        printf '%s\n' "$out" | grep -E '^e8 ' | tail -6; bad "e8 right: Right on the Recent row did not open the submenu"
    else ok "e8: Right on a submenu row opens it, Return takes its item"; fi
    # Escape closes the popup: the frame is the plain client again (no popup face below the bar).
    out=$(gui_exe e8 tests/linux/gui/e8_menu.c "300:move:60,50 360:down:1 380:up:1 440:keydown:0x1b 560:close" 120); rc=$?
    if [ $rc -ne 0 ]; then bad "e8 esc: exit $rc"
    else
        $PY tests/linux/gui/pngcheck.py "$B/e8.png" 320x200 \
            solid:8,20,168,40,ffffff \
            && ok "e8: Escape closes the popup" \
            || bad "e8 esc: the popup is still painted after Escape"
    fi
    # Alt+letter: the mnemonic of "&File" is F.  Alt down, F down: the bar's File popup opens with
    # its first row lit, Return takes File > Open - and the program gets no WM_SYSKEYDOWN while
    # the menu is live (Windows hands those to the menu, not the window).
    out=$(gui_exe e8 tests/linux/gui/e8_menu.c "300:keydown:0x12 360:keydown:0x46 420:keydown:0x0d 460:keyup:0x46 480:keyup:0x12 520:close" 120 "DAISY_E8_ALT=1"); rc=$?
    if [ $rc -ne 0 ]; then bad "e8 alt: exit $rc"
    elif ! printf '%s\n' "$out" | grep -qx 'e8 command 1 id 102 keys 0'; then
        printf '%s\n' "$out" | grep -E '^e8 ' | tail -6; bad "e8 alt: Alt+F + Return did not take File > Open"
    else ok "e8: Alt+F opens File's popup, Return takes Open, WM_SYSKEYDOWN swallowed"; fi
    # the bar draws "File", not "&File": the '&' is the mnemonic marker, never a glyph.  Help's
    # first glyph sits at 8 + width("File") + 16 + 8.  Liberation Sans put that at 62; a 12 px
    # mono face is within a few pixels of the same, so the 58..70 band holds Help either way
    # and would miss it if the '&'s were painted (they add ~7 px and push Help to 69+).
    out=$(gui_exe e8 tests/linux/gui/e8_menu.c "300:move:60,50 560:close" 120); rc=$?
    if [ $rc -ne 0 ]; then bad "e8 mnemonic: exit $rc"
    else
        $PY tests/linux/gui/pngcheck.py "$B/e8.png" 320x200 \
            ink:58,0,70,20,$T_MENUBAR,5 \
            absent:80,0,90,20,000000 \
            && ok "e8: the bar paints the label's glyphs, with the '&' stripped" \
            || bad "e8 mnemonic: the bar drew the '&' as a glyph, shifting the labels right"
    fi
fi

# ---- e7: the list view's callback text, and the teardown order --------------------------------
if sel e7; then
    echo "== e7 list view"
    # comctl32.dll is the library the image list lives in (ImageList_Create is a native of ours) and the
    # fixture carries no copy: GetModuleHandleW answers the runtime's native handle for the name and
    # GetProcAddress resolves the export through it, exactly as a program without 7-Zip's file sees it.
    out=$(gui_exe e7 tests/linux/gui/e7_listview.c "600:close" 120); rc=$?
    printf '%s\n' "$out" | tail -4
    if [ $rc -ne 0 ]; then bad "e7: exit $rc"
    elif ! printf '%s\n' "$out" | grep -qx 'e7 ok'; then bad "e7: the program reported failed checks"
    elif ! printf '%s\n' "$out" | grep -q 'e7 items 2 dispinfo'; then bad "e7: the list view never asked for text"
    # DestroyWindow notifies the parent first (the list view is still there to answer
    # LVCF_WIDTH | LVCF_ORDER), and WM_NCDESTROY reaches child then parent.
    elif ! printf '%s\n' "$out" | grep -q 'e7 destroy col 1 width 120 order 0 alive 1 kid_nc 1 parent_nc 1 kid_first 1 kid_destroy 1'; then
        printf '%s\n' "$out" | grep -E '^e7 ' | tail -4
        bad "e7: teardown order - the parent's WM_DESTROY must run with its children alive, and WM_NCDESTROY must reach child then parent"
    else
        $PY tests/linux/gui/pngcheck.py "$B/e7.png" 240x160 \
            ink:0,18,240,36,$T_WINDOW,100 \
            ink:150,18,180,36,$T_WINDOW,60 \
            absent:0,18,8,36,00ff00 \
            count:8,18,24,36,00ff00,20 \
            && ok "e7: the list view asked for callback text and painted it, a stored subitem reads whole, and an item image draws from its image list at 8 px pad" \
            || bad "e7: the captured frame has no list text, no item image, or the stored subitem drew short"
    fi
fi

# ---- e16: the list view as a file panel - sorting, header clicks, and the open gestures --------
# The messages 7zFM's panel lives on: a header click arrives as LVN_COLUMNCLICK, LVM_SORTITEMS
# reorders through the program's own comparator (which reads the rows back while it runs, so an
# in-place sort would show it a half-permuted list), the focus follows its item, a double click is
# WM_LBUTTONDBLCLK -> NM_DBLCLK and VK_RETURN is LVN_KEYDOWN + NM_RETURN.
if sel e16; then
    echo "== e16 list view sorting and open gestures"
    out=$(gui_exe e16 tests/linux/gui/e16_lvsort.c \
        "300:move:100,48 320:down:1 340:up:1 400:move:100,48 420:down:1 440:up:1 500:move:100,70 520:down:1 540:up:1 560:down:1 580:up:1 700:keydown:0x0d 720:keyup:0x0d 800:close" 120); rc=$?
    printf '%s\n' "$out" | tail -4
    if [ $rc -ne 0 ]; then bad "e16: exit $rc"
    elif ! printf '%s\n' "$out" | grep -qx 'e16 ok'; then bad "e16: the program reported failed checks"
    else ok "e16: a header click is LVN_COLUMNCLICK, LVM_SORTITEMS sorts through the program's comparator without half-permuting the list, the focus follows its item, and a double click and Enter arrive as NM_DBLCLK and NM_RETURN"
    fi
fi

# ---- e10: window properties, and DrawEdge -----------------------------------------------------
# A property is per-window and per-name, and a name is either a string (matched case-
# insensitively) or an integer atom.  7zFM and comctl32 both hang state off windows this way, so a
# table that is not per-window is a wrong answer rather than a missing one.  The frame then proves
# DrawEdge is a 1px COLOR_WINDOWFRAME border with COLOR_BTNFACE inside (flat Omarchy chrome, not a
# Win9x bevel), and BF_ADJUST insets *r by one pixel per drawn side.
if sel e10; then
    echo "== e10 properties and DrawEdge"
    out=$(gui_exe e10 tests/linux/gui/e10_props.c "500:close" 120); rc=$?
    printf '%s\n' "$out" | tail -4
    if [ $rc -ne 0 ]; then bad "e10: exit $rc"
    elif ! printf '%s\n' "$out" | grep -qx 'e10 ok'; then bad "e10: the program reported failed checks"
    elif printf '%s\n' "$out" | grep -q 'MISSING'; then bad "e10: a function it imports is still a stub"
    else
        $PY tests/linux/gui/pngcheck.py "$B/e10.png" 200x160 \
            sample:10,25,$T_BORDER,0 sample:60,10,$T_BORDER,0 sample:109,25,$T_BORDER,0 sample:60,39,$T_BORDER,0 \
            sample:11,25,$T_BTNFACE,0 \
            sample:10,65,$T_BORDER,0 sample:109,65,$T_BORDER,0 sample:60,50,$T_BORDER,0 sample:60,79,$T_BORDER,0 \
            solid:20,20,100,30,$T_BTNFACE solid:20,60,100,70,$T_BTNFACE \
            && ok "e10: props round-trip by string and atom, stay per-window, and DrawEdge is a 1px theme border" \
            || bad "e10: the captured frame does not show the flat DrawEdge border"
    fi
fi

# ---- e11: GDI bitmap shapes --------------------------------------------------------------------
# CreateBitmapIndirect takes a BITMAP by pointer, so the x64 layout is the whole contract: the two
# WORDs after bmWidthBytes share one slot and bmBits sits at +24.  A wrong offset reads a LONG as
# the bits pointer and the blit is empty.  The source is 20x6: three red rows then three green, and
# the frame is asked for the band boundary exactly where the source rows put it.
if sel e11; then
    echo "== e11 GDI bitmap shapes"
    out=$(gui_exe e11 tests/linux/gui/e11_gdi.c "500:close" 120); rc=$?
    printf '%s\n' "$out" | tail -4
    if [ $rc -ne 0 ]; then bad "e11: exit $rc"
    elif ! printf '%s\n' "$out" | grep -qx 'e11 ok'; then bad "e11: the program reported failed checks"
    elif printf '%s\n' "$out" | grep -q 'MISSING'; then bad "e11: a function it imports is still a stub"
    else
        $PY tests/linux/gui/pngcheck.py "$B/e11.png" 160x100 \
            solid:10,10,30,13,dc0000 solid:10,13,30,16,00c800 \
            sample:10,12,dc0000,0 sample:10,13,00c800,0 \
            && ok "e11: a BITMAP round-trips through CreateBitmapIndirect and blits in source order" \
            || bad "e11: the captured frame does not show the two bands where the source rows put them"
    fi
fi

# ---- e12: the registry a program writes --------------------------------------------------
# 7zFM creates HKCU\Software\7-Zip and stores its layout there, so CreateKeyEx must succeed
# and the value must be readable again - by full path, by parent handle, with its type and
# the ERROR_MORE_DATA contract.  The fixture checks all of that and prints e12 ok.
if sel e12; then
    echo "== e12 registry overlay"
    out=$(gui_exe e12 tests/linux/gui/e12_registry.c "500:close" 120); rc=$?
    printf '%s\n' "$out" | tail -4
    if [ $rc -ne 0 ]; then bad "e12: exit $rc"
    elif ! printf '%s\n' "$out" | grep -qx 'e12 ok'; then bad "e12: the program reported failed checks"
    elif printf '%s\n' "$out" | grep -q 'MISSING'; then bad "e12: a function it imports is still a stub"
    else ok "e12: a created key is reopened by path and its values round-trip with type and size"
    fi
fi

# ---- e2: keyboard and mouse -----------------------------------------------------------------
if sel e2; then
    echo "== e2 input"
    out=$(gui_exe e2 tests/linux/gui/e2_input.c \
        "200:keydown:0x41 250:keyup:0x41 300:move:100,90 350:down:1 400:up:1 450:close" 120); rc=$?
    printf '%s\n' "$out" | grep -E '^e2 ' | tail -12
    if [ $rc -ne 0 ]; then bad "e2: exit $rc"
    elif ! printf '%s\n' "$out" | grep -qx 'e2 ok'; then bad "e2: the program reported failed checks"
    else
        printf '%s\n' "$out" | grep -q '^  FAIL' && bad "e2: a check failed" \
            || ok "e2: keydown/keyup, WM_CHAR, motion, buttons, GetAsyncKeyState, GetCursorPos"
    fi
fi

# ---- e3: sound ------------------------------------------------------------------------------
if sel e3; then
    echo "== e3 sound"
    rm -f "$B/e3.raw"
    out=$(gui_exe e3 tests/linux/gui/e3_audio.c "" 180 \
        "SDL_AUDIODRIVER=disk" "SDL_AUDIO_DISK_OUTPUT_FILE=$PWD/$B/e3.raw"); rc=$?
    printf '%s\n' "$out" | grep -E '^(e3|  ) ' | tail -20
    ch=$(printf '%s\n' "$out" | sed -n 's/.*device takes \([0-9]*\) ch.*/\1/p' | tail -1)
    if [ $rc -ne 0 ]; then bad "e3: exit $rc"
    elif ! printf '%s\n' "$out" | grep -qx 'e3 ok'; then bad "e3: the program reported failed checks"
    elif [ -z "$ch" ]; then bad "e3: the audio device never opened (no format line)"
    elif [ ! -s "$B/e3.raw" ]; then bad "e3: nothing was written to $B/e3.raw"
    else
        $PY tests/linux/gui/pcmcheck.py "$B/e3.raw" "$ch" \
            && ok "e3: both sawtooths, byte for byte, in order, in $B/e3.raw" \
            || bad "e3: the captured PCM is not what the program wrote"
    fi
fi

# ---- e4: gamepads ---------------------------------------------------------------------------
if sel e4; then
    echo "== e4 gamepads"
    # e4_lane <lane> <message> [VAR=VALUE ...]: run e4 and require it to have taken that lane
    e4_lane() {
        local lane=$1 what=$2 out rc; shift 2
        out=$(gui_exe e4 tests/linux/gui/e4_pad.c "" 120 "$@"); rc=$?
        printf '%s\n' "$out" | grep -E '^(e4|  [a-zA-Z])' | tail -24
        if [ $rc -ne 0 ]; then bad "$what"
        elif ! printf '%s\n' "$out" | grep -qx "e4 lane: $lane"; then bad "$what (the platform reported another lane)"
        else ok "$what"
        fi
    }
    e4_lane none "e4: with no pad, every call says not-connected and bad arguments stay a separate error"
    e4_lane pad "e4: a described pad reaches the Xbox mask, Y-up thumbs and byte-wide triggers" \
        "DAISY_XINPUT_VIRTUAL=a,b,start,du,lb,guide,lx:32000,ly:-12000,rx:-32768,lt:32767,rt:16384"
fi

# ---- e5: a third-party Win32 program, built by another toolchain ------------------------------
# The exe is committed (tests/linux/gui/fixtures/), compiled by zig 0.17.1 for
# x86_64-windows-gnu against mingw-w64's own <windows.h> and CRT: different compiler, different
# headers, a real import table, WinMainCRTStartup as the entry. Nothing here rebuilds it - that is
# the point - so this is the one lane that starts from a binary this repo did not produce.
if sel e5; then
    echo "== e5 foreign exe"
    exe=tests/linux/gui/fixtures/e5_gdi_demo.exe
    rm -f "$B/e5.png"
    out=$(env SDL_VIDEODRIVER=offscreen DAISY_EVENTS="400:close" DAISY_SHOT="$PWD/$B/e5.png" \
        timeout 120 tools/gui_run.sh "$exe" 2>&1); rc=$?
    printf '%s\n' "$out" | tail -5
    if [ ! -f "$exe" ]; then bad "e5: $exe is not in the tree"
    elif [ $rc -ne 0 ]; then bad "e5: exit $rc"
    elif ! printf '%s\n' "$out" | grep -qx 'e5 ok'; then bad "e5: the program did not report ok"
    elif printf '%s\n' "$out" | grep -q 'MISSING'; then bad "e5: a function it imports is still a stub"
    elif [ ! -s "$B/e5.png" ]; then bad "e5: no frame was captured"
    else
        $PY tests/linux/gui/pngcheck.py "$B/e5.png" 240x160 \
            solid:120,0,240,30,c81e28 solid:0,30,240,60,1e9e4a solid:0,60,240,90,2050c8 \
            ink:0,0,120,30,c81e28,40 \
            count:20,93,220,98,ff00ff,300 count:140,110,220,140,f0a000,2000 \
            diff:10,100,110,150,ffffff,80 \
            && ok "e5: a mingw-built GUI exe paints its bands, frames, ellipse and 3px line as native ELF" \
            || bad "e5: the captured frame is not what its WM_PAINT drew"
    fi
fi

# ---- e6: the smallest possible WinMain program, and the frame a desktop never got ---------------
# fixtures/e6_hello_win.exe is the hello-world Kevin built by hand with zig
# (cc -target x86_64-windows-gnu -Wl,--subsystem,windows -luser32 -lgdi32) and ran on his Hyprland
# desktop: the window opened and stayed black. The headless frame was correct all along, which is
# why this lane is a regression test for the pixels and not, on its own, for the window: the bug was
# that a 0x00RRGGBB surface (alpha byte 0) was uploaded as SDL_PIXELFORMAT_ARGB8888, so every frame
# reached the compositor fully transparent. plat.c asks for XRGB8888 now. An offscreen run cannot
# see presentation - DAISY_SHOT stamps alpha 255 into the PNG - so this lane proves WM_PAINT,
# GetClientRect, the brush work and TextOutA through WinMain/ShowWindow/UpdateWindow, and the note
# in PLAYTEST.md covers the window itself. Nothing here rebuilds the exe.
if sel e6; then
    echo "== e6 hello_win (WinMain, one WM_PAINT)"
    exe=tests/linux/gui/fixtures/e6_hello_win.exe
    rm -f "$B/e6.png"
    out=$(env SDL_VIDEODRIVER=offscreen DAISY_EVENTS="400:close" DAISY_SHOT="$PWD/$B/e6.png" \
        timeout 120 tools/gui_run.sh "$exe" 2>&1); rc=$?
    printf '%s\n' "$out" | tail -4
    if [ ! -f "$exe" ]; then bad "e6: $exe is not in the tree"
    elif [ $rc -ne 0 ]; then bad "e6: exit $rc"
    elif printf '%s\n' "$out" | grep -q 'MISSING'; then bad "e6: a function it imports is still a stub"
    elif [ ! -s "$B/e6.png" ]; then bad "e6: no frame was captured"
    else
        $PY tests/linux/gui/pngcheck.py "$B/e6.png" 640x360 \
            solid:0,0,640,40,1e3c8c solid:40,40,200,140,fad228 solid:200,40,640,140,1e3c8c \
            solid:0,140,640,165,1e3c8c solid:0,200,640,360,1e3c8c \
            ink:0,165,640,200,1e3c8c,400 \
            && ok "e6: blue client area, the yellow box at 40,40-200,140 and the TextOutA line" \
            || bad "e6: the captured frame is not what its WM_PAINT drew"
    fi
fi

# ---- e13: window/client geometry across a parent chain, and the system control classes --------
# A child's xy is in its parent's CLIENT space and a top-level client area starts below the menu
# bar; a routine that misses either drifts by that much per level, which is how 7zFM's rebar landed
# at (-256,-194) and got clipped away.  Every conversion is checked as an exact inverse, then the
# lowercase "combobox" class has to create and answer its CB_* messages, because a ComboBoxEx32
# whose combo cannot be created answers -1 to WM_CREATE and destroys itself, taking the path bar
# with it.  The frame proves the combo paints its own client area.
if sel e13; then
    echo "== e13 geometry and system controls"
    out=$(gui_exe e13 tests/linux/gui/e13_geometry.c "500:close" 120); rc=$?
    printf '%s\n' "$out" | tail -6
    if [ $rc -ne 0 ]; then bad "e13: exit $rc"
    elif ! printf '%s\n' "$out" | grep -qx 'e13 ok'; then bad "e13: the program reported failed checks"
    elif printf '%s\n' "$out" | grep -q 'MISSING'; then bad "e13: a function it imports is still a stub"
    elif [ ! -s "$B/e13.png" ]; then bad "e13: no frame was captured"
    else
        $PY tests/linux/gui/pngcheck.py "$B/e13.png" 200x200 \
            solid:21,121,92,124,$T_WINDOW solid:1,121,19,137,000000 sample:95,130,$T_BTNFACE,0 \
            && ok "e13: chain-exact window/client geometry, MapWindowPoints round-trips, the combobox class creates and paints" \
            || bad "e13: the captured frame does not show the combo box"
    fi
fi

# ---- e14: accelerator tables and scroll bar numbers -------------------------------------------
# An RT_ACCELERATOR table ends with FLASTKEY, not a zero entry, and its entries are 8 bytes
# internally while CreateAcceleratorTableW takes 6-byte ACCELs.  Reading with the wrong stride
# loses every entry after the first - 7zFM's Alt+F12 ("Folders History") is entry 1 of exactly two.
# The scripted keys are Ctrl down, F1 down/up (a modifier MISMATCH: the table's plain-F1 entry must
# not fire), Ctrl up, then Ctrl+X: two commands, in that order, ids 100 then 101.
if sel e14; then
    echo "== e14 accelerators and scroll bars"
    out=$(gui_exe e14 tests/linux/gui/e14_accel.c \
        "300:keydown:0x11 340:keydown:0x70 360:keyup:0x70 380:keyup:0x11 420:keydown:0x70 440:keyup:0x70 480:keydown:0x11 500:keydown:0x58 520:keyup:0x58 540:keyup:0x11 600:close" 120); rc=$?
    printf '%s\n' "$out" | grep -E '^e14 ' | tail -8
    if [ $rc -ne 0 ]; then bad "e14: exit $rc"
    elif ! printf '%s\n' "$out" | grep -qx 'e14 ok'; then bad "e14: the program reported failed checks"
    elif printf '%s\n' "$out" | grep -q 'MISSING'; then bad "e14: a function it imports is still a stub"
    elif ! printf '%s\n' "$out" | grep -qx 'e14 order 101 100'; then bad "e14: the two accelerator entries did not fire as expected"
    elif ! printf '%s\n' "$out" | grep -qx 'e14 scroll clamped 91'; then bad "e14: the scroll position was not clamped to max - (page - 1)"
    else ok "e14: 8-byte accelerator stride with FLASTKEY, exact modifier matching, WM_COMMAND routing, and per-window scroll bar state"
    fi
fi

# ---- e15: icons and image lists ---------------------------------------------------------------
# The image-list half of the icon path: the list view must keep one image list per LVSIL_* slot
# (SET answers the old handle, GET the current one) and must ask its program for a row's image
# through LVN_GETDISPINFOW when the row was inserted with I_IMAGECALLBACK.
if sel e15; then
    echo "== e15 icons and image lists"
    out=$(gui_exe e15 tests/linux/gui/e15_icons.c "500:close" 120); rc=$?
    printf '%s\n' "$out" | grep -E '^e15 ' | tail -8
    if [ $rc -ne 0 ]; then bad "e15: exit $rc"
    elif ! printf '%s\n' "$out" | grep -qx 'e15 ok'; then bad "e15: the program reported failed checks"
    elif printf '%s\n' "$out" | grep -q 'MISSING'; then bad "e15: a function it imports is still a stub"
    elif ! printf '%s\n' "$out" | grep -qx 'e15 imagelist prev 0000000000000000 get 0000000000001234'; then bad "e15: LVM_SET/GETIMAGELIST did not round-trip the small image list"
    elif ! printf '%s\n' "$out" | grep -qE '^e15 callback asked [1-9]'; then bad "e15: LVN_GETDISPINFOW was never asked for a callback image"
    else ok "e15: per-slot image lists and the LVN_GETDISPINFOW image callback"
    fi
fi

# ---- e17: GetSysColor is the Omarchy theme ----------------------------------------------------
# Three bands filled with GetSysColorBrush(COLOR_WINDOW / BTNFACE / HIGHLIGHT).  The printed
# COLORREFs must match theme.c's table (omarchy_theme.py --cref) and the PNG pixels must be the
# swapped RGB, so a missed BGR swap cannot hide.
if sel e17; then
    echo "== e17 Omarchy GetSysColor"
    out=$(gui_exe e17 tests/linux/gui/e17_theme.c "400:close" 120); rc=$?
    printf '%s\n' "$out" | grep -E '^e17 ' | tail -8
    win_c=$($PY tests/linux/gui/omarchy_theme.py --cref window)
    face_c=$($PY tests/linux/gui/omarchy_theme.py --cref btnface)
    hi_c=$($PY tests/linux/gui/omarchy_theme.py --cref highlight)
    if [ $rc -ne 0 ]; then bad "e17: exit $rc"
    elif ! printf '%s\n' "$out" | grep -qx 'e17 ok'; then bad "e17: the program reported failed checks"
    elif ! printf '%s\n' "$out" | grep -qx "e17 window $win_c"; then bad "e17: COLOR_WINDOW is not the theme ($win_c)"
    elif ! printf '%s\n' "$out" | grep -qx "e17 btnface $face_c"; then bad "e17: COLOR_BTNFACE is not the theme ($face_c)"
    elif ! printf '%s\n' "$out" | grep -qx "e17 highlight $hi_c"; then bad "e17: COLOR_HIGHLIGHT is not the theme ($hi_c)"
    else
        $PY tests/linux/gui/pngcheck.py "$B/e17.png" 200x120 \
            solid:0,0,200,40,$T_WINDOW \
            solid:0,40,200,80,$T_BTNFACE \
            solid:0,80,200,120,$T_HIGHLIGHT \
            && ok "e17: GetSysColor/GetSysColorBrush match the Omarchy theme, and the frame is those colours" \
            || bad "e17: the captured frame is not the theme's window/face/highlight bands"
    fi
fi

# ---- e18: DPI queries and resized_logical-style client size ----------------------------------
# An unaware process is 96 dpi.  SetProcessDPIAware plus DAISY_DPI=2 (a session the offscreen
# driver cannot measure) makes GetDpiForSystem/GetDpiForWindow answer 192.  The client of a
# 200x120 window stays 200x120: offscreen has no compositor, which is the 1:1 frame plat.c
# documents for DAISY_DPI, the same resized_logical path a real HiDPI session feeds with pixels.
if sel e18; then
    echo "== e18 DPI"
    out=$(gui_exe e18 tests/linux/gui/e18_dpi.c "400:close" 120 DAISY_DPI=2); rc=$?
    printf '%s\n' "$out" | grep -E '^e18 ' | tail -6
    if [ $rc -ne 0 ]; then bad "e18: exit $rc"
    elif ! printf '%s\n' "$out" | grep -qx 'e18 ok'; then bad "e18: the program reported failed checks"
    elif ! printf '%s\n' "$out" | grep -qx 'e18 unaware dpi 96'; then bad "e18: unaware GetDpiForSystem is not 96"
    elif ! printf '%s\n' "$out" | grep -qx 'e18 aware dpi 192'; then bad "e18: DAISY_DPI=2 did not make GetDpiForSystem 192"
    elif ! printf '%s\n' "$out" | grep -qx 'e18 window dpi 192 client 200 x 120'; then bad "e18: GetDpiForWindow/client size"
    else ok "e18: unaware is 96 dpi, aware+DAISY_DPI=2 is 192, client stays the logical 200x120"
    fi
fi

# ---- e19: the Omarchy UI/monospace font, antialiased -----------------------------------------
# GetTextFaceW on a fresh DC and on DEFAULT_GUI_FONT is fontconfig's monospace family (the same
# string `omarchy font current` prints).  CreateFontIndirectW stores lfFaceName at LOGFONTW +28.
# The frame is "File" in COLOR_MENUTEXT on COLOR_MENUBAR: glyph ink, plus antialiased edges
# (pixels that are a blend of face and text, which a 1-bit blit would not produce).
if sel e19; then
    echo "== e19 Omarchy font"
    out=$(gui_exe e19 tests/linux/gui/e19_font.c "400:close" 120); rc=$?
    printf '%s\n' "$out" | grep -E '^e19 ' | tail -8
    fam=$($PY tests/linux/gui/omarchy_font.py family)
    if [ $rc -ne 0 ]; then bad "e19: exit $rc"
    elif ! printf '%s\n' "$out" | grep -qx 'e19 ok'; then bad "e19: the program reported failed checks"
    elif ! printf '%s\n' "$out" | grep -qx "e19 face $fam"; then
        printf '%s\n' "$out" | grep -E '^e19 face '; bad "e19: GetTextFaceW is not '$fam'"
    elif ! printf '%s\n' "$out" | grep -qx "e19 stock $fam"; then bad "e19: DEFAULT_GUI_FONT is not '$fam'"
    elif ! printf '%s\n' "$out" | grep -qx 'e19 indirect DaisyTestFace'; then bad "e19: CreateFontIndirectW did not keep lfFaceName"
    else
        iw=$(printf '%s\n' "$out" | sed -n 's/^e19 i_w \([0-9]*\) m_w \([0-9]*\)$/\1/p')
        mw=$(printf '%s\n' "$out" | sed -n 's/^e19 i_w \([0-9]*\) m_w \([0-9]*\)$/\2/p')
        if [ "$T_FONT_MONO" = 1 ] && [ -n "$iw" ] && [ "$iw" != "$mw" ]; then
            bad "e19: Omarchy font is monospace but i_w $iw != m_w $mw"
        elif $PY tests/linux/gui/pngcheck.py "$B/e19.png" 200x80 \
                count:0,0,200,40,$T_MENUBAR,2000 \
                ink:8,4,80,36,$T_MENUBAR,20 \
                partial:8,4,80,36,$T_MENUBAR,$T_MENUTEXT,8; then
            ok "e19: GetTextFaceW is $fam, CreateFontIndirectW round-trips, File is inked and antialiased"
        else bad "e19: the captured frame has no File glyphs or no antialiased edges"
        fi
    fi
fi

# ---- e20: overlay scroll bars, 8 px, theme colours ------------------------------------------
# WS_VSCROLL does not steal client pixels (GetClientRect stays 200x120).  The layer paints an
# 8 px overlay on the right: COLOR_BTNFACE track, 1 px COLOR_WINDOWFRAME border, a
# COLOR_WINDOWFRAME thumb at the top (pos 0, page 25 of 100).  x=184 is still COLOR_WINDOW,
# which a 16 px Win9x elevator would have covered.
if sel e20; then
    echo "== e20 overlay scroll bars"
    out=$(gui_exe e20 tests/linux/gui/e20_scroll.c "400:close" 120); rc=$?
    printf '%s\n' "$out" | grep -E '^e20 ' | tail -6
    if [ $rc -ne 0 ]; then bad "e20: exit $rc"
    elif ! printf '%s\n' "$out" | grep -qx 'e20 ok'; then bad "e20: the program reported failed checks"
    elif ! printf '%s\n' "$out" | grep -qx 'e20 client 200 x 120'; then bad "e20: GetClientRect was inset by the bar"
    elif ! printf '%s\n' "$out" | grep -qx 'e20 sb 8'; then bad "e20: the program did not report the 8 px overlay"
    else
        $PY tests/linux/gui/pngcheck.py "$B/e20.png" 200x120 \
            sample:191,70,$T_WINDOW,0 \
            sample:184,70,$T_WINDOW,0 \
            sample:192,70,$T_BORDER,0 \
            sample:199,70,$T_BORDER,0 \
            sample:195,70,$T_BTNFACE,0 \
            sample:195,15,$T_BORDER,0 \
            && ok "e20: 8 px overlay bar in theme colours, client not inset, x=184 still window" \
            || bad "e20: the captured frame is not a thin theme-coloured overlay bar"
    fi
fi

# ---- e21: native ToolbarWindow32, dark-glyph contrast, CreateToolbarEx ------------------------
# A 16x16 dark-grey plus on magenta, AddMasked into an image list, one enabled button on a
# ToolbarWindow32 (the 7zFM construction).  CreateToolbarEx is the other construction and
# sits in the lower half.  Both bands must show glyph ink that is not COLOR_BTNFACE.
if sel e21; then
    echo "== e21 toolbar"
    out=$(gui_exe e21 tests/linux/gui/e21_toolbar.c "300:move:56,52 320:down:1 340:up:1 400:close" 120); rc=$?
    printf '%s\n' "$out" | grep -E '^e21 ' | tail -8
    if [ $rc -ne 0 ]; then bad "e21: exit $rc"
    elif ! printf '%s\n' "$out" | grep -qx 'e21 ok'; then bad "e21: the program reported failed checks"
    elif ! printf '%s\n' "$out" | grep -qx 'e21 buttons 1'; then bad "e21: ToolbarWindow32 button count"
    elif ! printf '%s\n' "$out" | grep -q 'e21 CreateToolbarEx '; then bad "e21: CreateToolbarEx did not return a window"
    else
        $PY tests/linux/gui/pngcheck.py "$B/e21.png" 320x80 \
            count:0,0,320,32,$T_BTNFACE,400 \
            ink:0,0,40,32,$T_BTNFACE,20 \
            count:0,40,320,72,$T_BTNFACE,400 \
            ink:0,40,40,72,$T_BTNFACE,20 \
            && ok "e21: native toolbar paints contrast glyphs on COLOR_BTNFACE, CreateToolbarEx is live" \
            || bad "e21: the captured frame has no toolbar glyph ink"
    fi
fi

# ---- e22: Button / Static / #32770 / SysTabControl32 (CPU-Z's window is a dialog of these) ------
if sel e22; then
    echo "== e22 dialog tab button static"
    out=$(gui_exe e22 tests/linux/gui/e22_dialog.c "400:cmove:64,214 420:cdown:1 440:cup:1 520:close" 120); rc=$?
    printf '%s\n' "$out" | grep -E '^e22 ' | tail -8
    if [ $rc -ne 0 ]; then bad "e22: exit $rc"
    elif ! printf '%s\n' "$out" | grep -qx 'e22 ok'; then bad "e22: the program reported failed checks"
    elif ! printf '%s\n' "$out" | grep -q 'e22 classes Button Static SysTabControl32 #32770'; then bad "e22: GetClassInfoExW"
    elif ! printf '%s\n' "$out" | grep -q 'e22 tabs 3 sel 0 -> 1'; then bad "e22: TCM_INSERTITEM / SETCURSEL"
    elif ! printf '%s\n' "$out" | grep -q 'e22 dlgitem ok'; then bad "e22: CreateDialogIndirectParamW / GetDlgItem"
    elif ! printf '%s\n' "$out" | grep -q 'e22 bm_click command .* id 1'; then bad "e22: BM_CLICK did not post WM_COMMAND 1"
    else
        $PY tests/linux/gui/pngcheck.py "$B/e22.png" 400x240 \
            count:0,0,400,240,$T_BTNFACE,15000 \
            ink:8,8,200,36,$T_BTNFACE,20 \
            ink:16,56,120,80,$T_BTNFACE,20 \
            ink:16,200,112,228,$T_BTNFACE,10 \
            && ok "e22: dialog classes paint theme face with tab/static/button ink, CreateDialogIndirectParamW is live" \
            || bad "e22: the captured frame has no dialog chrome"
    fi
fi

# ---- 7zfm: the real 7-Zip file manager, opened on a real archive, sorted, and closed three ways --
# Not part of the default suite: it needs a genuine 7zFM.exe (and its 7z.dll/7-zip.dll) which this
# repository does not carry.  With /tmp/7zip/7zFM.exe absent the section skips cleanly, so the
# default run stays self-contained.
# Each close path must exit 0 - not time out, not die on a signal - with the shot written
# automatically, no UNHANDLED exception, and no 'w64: MISSING' line (a stub answered a call the
# program made).  The frame is then judged region by region: the menu bar and the status bar are
# painted bands, the list view holds the archive's entries with icons, and the toolbar/rebar/path
# band is face colour rather than the black an unpainted surface leaves.
if sel 7zfm; then
    echo "== 7zfm the file manager end to end"
    Z7DIR=${DAISY_7ZIP:-/tmp/7zip}; AR=${DAISY_7Z_ARCHIVE:-/tmp/test_daisy.7z}
    if [ ! -x "$Z7DIR/7zFM.exe" ] && [ ! -f "$Z7DIR/7zFM.exe" ]; then
        echo "skip 7zfm: $Z7DIR/7zFM.exe not present (set DAISY_7ZIP to its directory)"
    else
        ZX=$B/7zFM; mkdir -p "$ZX"; ZX=$PWD/$ZX                    # DAISY_SHOT needs an absolute path
        DAISY_BUILD_ONLY=1 DAISY_PE_BASE=0x140000000 DAISY_DLLS="7z.dll 7-zip.dll" \
            tools/gui_run.sh "$Z7DIR/7zFM.exe" --offscreen > "$ZX/build.log" 2>&1 || bad "7zfm: build"
        ZEXE=$B/gui-7zFM/gui-7zFM
        [ -x "$ZEXE" ] || bad "7zfm: $ZEXE was not produced"
        # run_close <name> <events>  -> exit code in $rc, log in $ZX/<name>.log, shot $ZX/<name>.png
        run_close() {
            local n=$1 ev=$2
            rm -f "$ZX/$n.png"
            env SDL_VIDEODRIVER=offscreen W64_ROOT="${Z7DIR%/7zip}" DAISY_EVENTS="$ev" DAISY_SHOT="$ZX/$n.png" \
                timeout -s KILL 120 "$ZEXE" 'C:\daisy\test_daisy.7z' > "$ZX/$n.log" 2>&1
            return $?
        }
        # the sorted frame: click the Name column header, which is LVN_COLUMNCLICK -> 7zFM's sort
        SORT="900:move:168,175 1000:down:1 1020:up:1"
        for path in wmclose altf4 fexit; do
            case $path in
            wmclose) ev="1200:close";;
            altf4)   ev="$SORT 1200:keydown:0x12 1220:keydown:0x73 1240:keyup:0x73 1260:keyup:0x12";;
            fexit)   ev="$SORT 1200:keydown:0x12 1220:keydown:0x46 1240:keyup:0x46 1260:keyup:0x12 1400:keydown:0x26 1420:keyup:0x26 1500:keydown:0x0d 1520:keyup:0x0d";;
            esac
            run_close "$path" "$ev"; rc=$?
            if [ $rc -eq 124 ] || [ $rc -eq 137 ]; then bad "7zfm/$path: did not exit (timeout, $rc)"
            elif [ $rc -ge 128 ]; then bad "7zfm/$path: died on signal $((rc - 128))"
            elif [ $rc -ne 0 ]; then bad "7zfm/$path: exit $rc"
            elif grep -q 'UNHANDLED' "$ZX/$path.log"; then bad "7zfm/$path: an unhandled exception"
            elif grep -q 'w64: MISSING' "$ZX/$path.log"; then
                bad "7zfm/$path: $(grep -c 'w64: MISSING' "$ZX/$path.log") missing import(s): $(grep 'w64: MISSING' "$ZX/$path.log" | head -1)"
            elif ! grep -q "shot $ZX/$path.png 768x576" "$ZX/$path.log"; then bad "7zfm/$path: no 768x576 shot"
            else
                # region assertions on the real frame (768x576, boxes are x,y,W,H)
                #   menu bar   rows 0..15  face colour with glyphs in it
                #   toolbar    rows 24..47 face colour (drawn, not the calloc black)
                #   path bar   rows 56..79 the rebar band: mostly white (the combo) over face
                #                          colour - not black, which is an unpainted surface
                #   list view  rows 96..499 white rows: the archive's entries with icons
                #   status bar rows 556..575 face colour with text
                if $PY tests/linux/gui/pngcheck.py "$ZX/$path.png" 768x576 \
                        count:0,0,768,16,$T_MENUBAR,1000 \
                        ink:0,0,768,16,$T_MENUBAR,40 \
                        count:0,24,768,48,$T_BTNFACE,10000 \
                        ink:8,24,200,48,$T_BTNFACE,30 \
                        count:0,56,768,80,$T_WINDOW,1000 \
                        diff:0,56,768,80,000000,1000 \
                        count:0,96,768,500,$T_WINDOW,100000 \
                        diff:0,556,768,576,000000,1000; then
                    ok "7zfm/$path: exit 0, no MISSING, 768x576 shot with the menu bar, toolbar glyph ink, the path band, the list view's rows and the status bar"
                else bad "7zfm/$path: the shot's regions are wrong"
                fi
            fi
        done
    fi
fi

# ---- cpuz: CPU-Z 1.98 from the mounted Windows drive (opt-in, like 7zfm) -------------------------
# Copy is read-only from /mnt/windows into the ignored build dir.  cpuz.ini disables the
# Windows driver probes (PCI/DMI/Sensor/SMBus) so the CPU tab can fill from CPUID and the
# process can exit.  Tabs are walked with VK_RIGHT; the shot is theme-coloured chrome.
if sel cpuz; then
    echo "== cpuz CPU-Z"
    CPUZ_WIN="/mnt/windows/Program Files/CPUID/CPU-Z/cpuz.exe"
    CPUZ_DIR=$B/cpuz-src
    mkdir -p "$CPUZ_DIR"
    if [ ! -f "$CPUZ_DIR/cpuz.exe" ]; then
        if [ -f "$CPUZ_WIN" ]; then
            cp "$CPUZ_WIN" "$CPUZ_DIR/cpuz.exe"
        else
            echo "skip cpuz: $CPUZ_WIN not present"
            CPUZ_DIR=
        fi
    fi
    if [ -n "$CPUZ_DIR" ] && [ -f "$CPUZ_DIR/cpuz.exe" ]; then
        cp tests/linux/gui/cpuz.ini "$CPUZ_DIR/cpuz.ini"
        CPUZ_DIR=$(readlink -f "$CPUZ_DIR")
        DAISY_BUILD_ONLY=1 DAISY_PE_BASE=0x140000000 \
            tools/gui_run.sh "$CPUZ_DIR/cpuz.exe" --offscreen > "$B/cpuz.build" 2>&1 || bad "cpuz: build"
        ZEXE=$B/gui-cpuz/gui-cpuz
        if [ ! -x "$ZEXE" ]; then bad "cpuz: $ZEXE was not produced"
        else
            # VK_RIGHT (0x27) walks SysTabControl32; close is WM_CLOSE.
            TABS="800:keydown:0x27 820:keyup:0x27 1100:keydown:0x27 1120:keyup:0x27 1400:keydown:0x27 1420:keyup:0x27 1700:keydown:0x27 1720:keyup:0x27 2000:keydown:0x27 2020:keyup:0x27 2300:keydown:0x27 2320:keyup:0x27 2600:keydown:0x27 2620:keyup:0x27"
            rm -f "$B/cpuz.png" docs/omarchy-native/cpuz-cpu.png
            env SDL_VIDEODRIVER=offscreen W64_ROOT="$CPUZ_DIR" DAISY_EVENTS="$TABS 3000:close" \
                DAISY_SHOT="$PWD/docs/omarchy-native/cpuz-cpu.png" \
                timeout -s KILL 60 "$ZEXE" > "$B/cpuz.log" 2>&1
            rc=$?
            tail -20 "$B/cpuz.log"
            if [ $rc -eq 124 ] || [ $rc -eq 137 ]; then bad "cpuz: did not exit (timeout, $rc)"
            elif [ $rc -ge 128 ]; then bad "cpuz: died on signal $((rc - 128))"
            elif grep -q 'UNHANDLED' "$B/cpuz.log"; then bad "cpuz: an unhandled exception"
            elif grep -q 'w64: MISSING' "$B/cpuz.log"; then
                bad "cpuz: $(grep -c 'w64: MISSING' "$B/cpuz.log") missing import(s): $(grep 'w64: MISSING' "$B/cpuz.log" | head -3)"
            elif [ ! -f docs/omarchy-native/cpuz-cpu.png ]; then bad "cpuz: no shot"
            else
                cp docs/omarchy-native/cpuz-cpu.png "$B/cpuz.png"
                sz=$(grep -oE '[0-9]+x[0-9]+' "$B/cpuz.log" | tail -1)
                [ -n "$sz" ] || sz=$(python3 -I -c "import struct; p=open('build/linux/gui/cpuz.png','rb').read(); print('%dx%d'%struct.unpack('>II', p[16:24]))")
                # size is whatever CPU-Z created; require theme face + glyph ink, not Win9x beige
                if $PY tests/linux/gui/pngcheck.py "$B/cpuz.png" "$sz" \
                        count:0,0,40,40,$T_BTNFACE,50 \
                        ink:0,0,200,40,$T_BTNFACE,10 \
                        absent:0,0,80,40,d4d0c8; then
                    ok "cpuz: exit $rc, no MISSING, theme face chrome (not Win9x beige)"
                else bad "cpuz: the shot is not Omarchy chrome"
                fi
            fi
        fi
    fi
fi

exit $fails
