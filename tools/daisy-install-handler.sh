#!/bin/bash
# daisy-install-handler.sh [--uninstall] [--root DIR]: make .exe files open with DAISY.
#
# Writes ~/.local/share/applications/daisy-open.desktop, registers it as the default handler for the
# four PE MIME types (user-level only: update-desktop-database + xdg-mime, no root, no binfmt_misc),
# and records the DAISY checkout in ~/.config/daisy/open.conf so a file manager gets it without env.
#
#   bash tools/daisy-install-handler.sh                 install, using this checkout
#   bash tools/daisy-install-handler.sh --root ~/src/daisy-linux
#   bash tools/daisy-install-handler.sh --uninstall     remove the desktop entry and its defaults
#
# --uninstall leaves ~/.cache/daisy alone (built programs); delete it by hand to free the space.
set -u
here=$(cd "$(dirname "$0")" && pwd)
root=$(cd "$here/.." && pwd)
open=$here/daisy-open
uninstall=0
while [ $# -gt 0 ]; do
  case $1 in
    --uninstall) uninstall=1; shift;;
    --root) [ $# -ge 2 ] || { echo "--root needs a directory"; exit 2; }; root=$(cd "$2" && pwd) || exit 2; shift 2;;
    -h|--help) sed -n '2,14p' "$0" | sed 's/^# \{0,1\}//'; exit 0;;
    *) echo "unknown option: $1"; exit 2;;
  esac
done

apps=${XDG_DATA_HOME:-$HOME/.local/share}/applications
confdir=${XDG_CONFIG_HOME:-$HOME/.config}/daisy
desktop=$apps/daisy-open.desktop
mimes="application/x-ms-dos-executable application/x-msdownload application/vnd.microsoft.portable-executable application/x-dosexec"

refresh() { command -v update-desktop-database >/dev/null && update-desktop-database "$apps" 2>/dev/null; return 0; }
stamp=$(date +%Y-%m-%d)

if [ "$uninstall" = 1 ]; then
  [ -f "$desktop" ] && cp -p "$desktop" "$desktop.bak-$stamp" && rm -f "$desktop" && echo "removed $desktop"
  refresh
  ml=${XDG_CONFIG_HOME:-$HOME/.config}/mimeapps.list
  if [ -f "$ml" ] && grep -q daisy-open.desktop "$ml"; then
    cp -p "$ml" "$ml.bak-$stamp"
    grep -v daisy-open.desktop "$ml.bak-$stamp" > "$ml"
    echo "dropped daisy-open.desktop from $ml (backup $ml.bak-$stamp)"
  fi
  for m in $mimes; do
    cur=$(xdg-mime query default "$m" 2>/dev/null)
    [ "$cur" = daisy-open.desktop ] && echo "warning: $m still defaults to daisy-open.desktop; set another with: xdg-mime default <app>.desktop $m"
  done
  echo "uninstalled. built programs remain in ${XDG_CACHE_HOME:-$HOME/.cache}/daisy"
  exit 0
fi

[ -f "$open" ] || { echo "missing $open"; exit 1; }
[ -f "$root/tools/gui_run.sh" ] || { echo "not a DAISY checkout: $root"; exit 1; }
chmod +x "$open"
mkdir -p "$apps" "$confdir" "${XDG_CACHE_HOME:-$HOME/.cache}/daisy"

# quote the Exec path: a checkout with a space in it still has to parse
q=$open
case $q in *" "*) q="\"$q\"";; esac
{
  echo '[Desktop Entry]'
  echo 'Type=Application'
  echo 'Name=DAISY Open'
  echo 'Comment=Run this Windows program as native Linux code (no Wine)'
  echo "Exec=$q %f"
  echo 'Icon=application-x-executable'
  echo 'Terminal=false'
  echo 'StartupNotify=false'
  echo 'Categories=System;Utility;'
  echo "MimeType=application/x-ms-dos-executable;application/x-msdownload;application/vnd.microsoft.portable-executable;application/x-dosexec;"
} > "$desktop"
echo "wrote $desktop"

{
  echo "# written by tools/daisy-install-handler.sh on $stamp"
  echo "DAISY_ROOT=$root"
} > "$confdir/open.conf"
echo "wrote $confdir/open.conf (DAISY_ROOT=$root)"

refresh
ml=${XDG_CONFIG_HOME:-$HOME/.config}/mimeapps.list
if [ -f "$ml" ] && ! grep -q daisy-open.desktop "$ml"; then
  cp -p "$ml" "$ml.bak-$stamp" && echo "backed up $ml -> $ml.bak-$stamp"
fi
for m in $mimes; do
  xdg-mime default daisy-open.desktop "$m" 2>/dev/null
  printf '%-46s -> %s\n' "$m" "$(xdg-mime query default "$m" 2>/dev/null)"
done
echo
echo "double-click a .exe now, or: $open /path/to/prog.exe"
echo "undo: bash $here/daisy-install-handler.sh --uninstall"
