#!/usr/bin/env bash
# Removes everything install.sh put in place, including the service account.
set -euo pipefail
[ "$(id -u)" = 0 ] || { echo "run as root" >&2; exit 1; }
systemctl disable --now everywhere.service 2>/dev/null || true
rm -f /etc/systemd/system/everywhere.service /usr/local/bin/everywhered /usr/local/bin/es /usr/local/bin/everywhere /usr/local/bin/everywhere-gui /usr/local/lib/everywhere/libeverywhere-native-title.so /usr/local/bin/everywhere-search-in /usr/local/share/kio/servicemenus/everywhere-search-in.desktop /usr/local/share/applications/everywhere.desktop /usr/local/share/metainfo/everywhere.metainfo.xml /usr/local/share/gnome-shell/search-providers/everywhere-search-provider.ini /usr/local/share/dbus-1/services/everywhere.DesktopSearch.service /usr/local/share/icons/hicolor/scalable/apps/everywhere.svg /etc/sysusers.d/everywhere.conf
rm -f /usr/local/share/man/man1/{es,everywhere}.1 /usr/local/share/man/man8/everywhered.8 /usr/local/share/bash-completion/completions/{es,everywhere} /usr/local/share/zsh/site-functions/_{es,everywhere} /usr/local/share/fish/vendor_completions.d/{es,everywhere}.fish
rm -rf /usr/local/share/everywhere  # the interface translations
systemctl daemon-reload
rmdir /usr/local/lib/everywhere 2>/dev/null || true
if id everywhere >/dev/null 2>&1; then userdel everywhere; fi
# Not every system removes an account's group with it.
if getent group everywhere >/dev/null; then groupdel everywhere; fi
echo "removed"
