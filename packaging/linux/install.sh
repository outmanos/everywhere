#!/usr/bin/env bash
# Installs the Everywhere service and the `es` command from a release build, creates
# the service account, and starts the service. Run as root from the repository root,
# after `cargo build --release`.
set -euo pipefail
here="$(cd "$(dirname "$0")" && pwd)"
bin="${1:-$here/../../target/release}"
[ "$(id -u)" = 0 ] || { echo "run as root" >&2; exit 1; }
for f in everywhered es; do [ -x "$bin/$f" ] || { echo "missing $bin/$f: build first" >&2; exit 1; }; done

systemctl stop everywhere.service 2>/dev/null || true
install -Dm755 "$bin/everywhered" /usr/local/bin/everywhered
install -Dm755 "$bin/es" /usr/local/bin/es
# Manual pages, and completion of the switches in bash, zsh and fish (made by tools/cli_docs.py).
docs() { # <program> <manual section>
  install -Dm644 "$here/man/$1.$2" "/usr/local/share/man/man$2/$1.$2"
  [ -f "$here/completions/$1.bash" ] || return 0
  install -Dm644 "$here/completions/$1.bash" "/usr/local/share/bash-completion/completions/$1"
  install -Dm644 "$here/completions/_$1" "/usr/local/share/zsh/site-functions/_$1"
  install -Dm644 "$here/completions/$1.fish" "/usr/local/share/fish/vendor_completions.d/$1.fish"
}
docs es 1
docs everywhered 8
# The window is optional: it is installed when it has been built (`qmake6 gui/everywhere-gui.pro` in
# a build folder, then `make`; point GUI at the result to install it from elsewhere).
gui="${GUI:-$here/../../target/gui/everywhere}"
if [ -x "$gui" ]; then
  install -Dm755 "$gui" /usr/local/bin/everywhere
  docs everywhere 1
  # The window was everywhere-gui before it was everywhere.
  rm -f /usr/local/bin/everywhere-gui
  decoration="$(dirname "$gui")/native-decoration/libeverywhere-native-title.so"
  if [ -f "$decoration" ]; then
    install -Dm755 "$decoration" /usr/local/lib/everywhere/libeverywhere-native-title.so
  fi
  # The interface translations, when built (`python3 gui/translations/build_catalogs.py --output target/gui/translations`):
  # the window looks beside itself and in ../share/everywhere/translations.
  catalogs="$(dirname "$gui")/translations"
  if compgen -G "$catalogs/*.qm" >/dev/null; then
    rm -rf /usr/local/share/everywhere/translations
    install -d /usr/local/share/everywhere/translations
    install -m644 "$catalogs"/*.qm /usr/local/share/everywhere/translations/
  fi
  install -Dm644 "$here/everywhere.desktop" /usr/local/share/applications/everywhere.desktop
  install -Dm644 "$here/everywhere.metainfo.xml" /usr/local/share/metainfo/everywhere.metainfo.xml
  # GNOME's overview and KRunner ask the window's program over D-Bus; both only once the user turns it on.
  install -Dm644 "$here/gnome/everywhere-search-provider.ini" /usr/local/share/gnome-shell/search-providers/everywhere-search-provider.ini
  install -d /usr/local/share/dbus-1/services
  sed 's|/usr/bin/|/usr/local/bin/|' "$here/everywhere.DesktopSearch.service" > /usr/local/share/dbus-1/services/everywhere.DesktopSearch.service
  chmod 644 /usr/local/share/dbus-1/services/everywhere.DesktopSearch.service
  install -Dm644 "$here/../../gui/resources/everywhere-gradient.svg" /usr/local/share/icons/hicolor/scalable/apps/everywhere.svg
  kde="${KDE_HELPER:-$here/../../target/kde/everywhere-search-in}"
  if [ -x "$kde" ]; then
    install -Dm755 "$kde" /usr/local/bin/everywhere-search-in
    install -Dm644 "$here/kde/everywhere-search-in.desktop" /usr/local/share/kio/servicemenus/everywhere-search-in.desktop
  fi
fi
install -Dm644 "$here/everywhere.sysusers" /etc/sysusers.d/everywhere.conf
systemd-sysusers /etc/sysusers.d/everywhere.conf
install -Dm644 "$here/everywhere.service" /etc/systemd/system/everywhere.service
# The limits file is the administrator's: put the example there once, never overwrite it.
[ -e /etc/everywhere/everywhered.conf ] || install -Dm644 "$here/everywhered.conf" /etc/everywhere/everywhered.conf
# The servers' password hashes belong in a file only root reads (#108): move any still in the limits file, which every
# account can read, leaving a line that says a password is set. The service reads both files before it drops privileges.
conf=/etc/everywhere/everywhered.conf
secrets=/etc/everywhere/secrets.conf
if grep -Eq '^[[:space:]]*(http|etp)-password-sha256[[:space:]]*=' "$conf"; then
    ( umask 077; touch "$secrets" )
    chmod 600 "$secrets"
    grep -E '^[[:space:]]*(http|etp)-password-sha256[[:space:]]*=' "$conf" >> "$secrets"
    sed -E -i 's/^[[:space:]]*(http|etp)-password-sha256[[:space:]]*=.*$/\1-password-set = yes/' "$conf"
fi
[ ! -e "$secrets" ] || { chown root:root "$secrets"; chmod 600 "$secrets"; }
systemctl daemon-reload
systemctl enable --now everywhere.service
echo "installed. Try: es -n 10 <text>"
