#!/bin/sh
set -eu

PATH=/usr/bin:/bin:/usr/sbin:/sbin
label=local.dota-fans
binary=/Library/PrivilegedHelperTools/$label
plist=/Library/LaunchDaemons/$label.plist
state=/private/var/run/$label

case "$1" in
install)
  plutil -lint "macos/$label.plist"
  .build/dota-fans status
  ;;
uninstall) ;;
*) exit 2 ;;
esac

if launchctl print "system/$label" >/dev/null 2>&1; then
  launchctl bootout --wait "system/$label"
fi
if [ -x "$binary" ]; then
  "$binary" recover
fi

if [ "$1" = install ]; then
  install -o root -g wheel -m 755 .build/dota-fans "$binary"
  install -o root -g wheel -m 644 "macos/$label.plist" "$plist"
  launchctl bootstrap system "$plist"
  launchctl print "system/$label" >/dev/null
else
  if [ -s "$state" ]; then
    echo "Cannot uninstall: fan recovery is pending in $state" >&2
    exit 1
  fi
  rm -f "$plist" "$binary" "$state"
fi
