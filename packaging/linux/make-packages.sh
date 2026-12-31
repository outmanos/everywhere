#!/usr/bin/env bash
# Builds everywhere_<version>_amd64.deb and everywhere-<version>-1.x86_64.rpm from the unpacked Linux tarball
# (the folder with bin/ and packaging/linux/). Needs dpkg-deb and rpmbuild. Usage:
#   packaging/linux/make-packages.sh <unpacked tarball folder> <version> <output folder>
set -euo pipefail
src="$(cd "$1" && pwd)"; ver="$2"; out="$(mkdir -p "$3" && cd "$3" && pwd)"
[[ "$ver" =~ ^[0-9A-Za-z.]+$ ]] || { echo "bad version: $ver" >&2; exit 1; }
for f in bin/everywhered bin/es bin/everywhere packaging/linux/everywhere.service; do
  [ -e "$src/$f" ] || { echo "missing $src/$f" >&2; exit 1; }
done
work="$(mktemp -d)"; trap 'rm -rf "$work"' EXIT

# One file tree for both formats: the same places the Arch package uses.
root="$work/root"
install -Dm755 "$src/bin/everywhered" "$root/usr/bin/everywhered"
install -Dm755 "$src/bin/es" "$root/usr/bin/es"
install -Dm755 "$src/bin/everywhere" "$root/usr/bin/everywhere"
if compgen -G "$src/bin/translations/*.qm" >/dev/null; then
  install -d "$root/usr/share/everywhere/translations"
  install -m644 "$src"/bin/translations/*.qm "$root/usr/share/everywhere/translations/"
fi
install -Dm644 "$src/packaging/linux/everywhere.desktop" "$root/usr/share/applications/everywhere.desktop"
install -Dm644 "$src/packaging/linux/everywhere.metainfo.xml" "$root/usr/share/metainfo/everywhere.metainfo.xml"
install -Dm644 "$src/packaging/linux/gnome/everywhere-search-provider.ini" "$root/usr/share/gnome-shell/search-providers/everywhere-search-provider.ini"
install -Dm644 "$src/packaging/linux/everywhere.DesktopSearch.service" "$root/usr/share/dbus-1/services/everywhere.DesktopSearch.service"
install -Dm644 "$src/gui/resources/everywhere-gradient.svg" "$root/usr/share/icons/hicolor/scalable/apps/everywhere.svg"
sed 's|/usr/local/bin/everywhered|/usr/bin/everywhered|' "$src/packaging/linux/everywhere.service" > "$work/everywhere.service"
install -Dm644 "$work/everywhere.service" "$root/usr/lib/systemd/system/everywhere.service"
install -Dm644 "$src/packaging/linux/everywhere.sysusers" "$root/usr/lib/sysusers.d/everywhere.conf"
install -Dm644 "$src/packaging/linux/everywhered.conf" "$root/etc/everywhere/everywhered.conf"
for program in es everywhere; do
  install -Dm644 "$src/packaging/linux/man/$program.1" "$root/usr/share/man/man1/$program.1"
  install -Dm644 "$src/packaging/linux/completions/$program.bash" "$root/usr/share/bash-completion/completions/$program"
  install -Dm644 "$src/packaging/linux/completions/_$program" "$root/usr/share/zsh/site-functions/_$program"
  install -Dm644 "$src/packaging/linux/completions/$program.fish" "$root/usr/share/fish/vendor_completions.d/$program.fish"
done
# Debian looks for zsh's completions in a folder of its own; a link serves both.
install -d "$root/usr/share/zsh/vendor-completions"
ln -s ../site-functions/_es ../site-functions/_everywhere "$root/usr/share/zsh/vendor-completions/"
install -Dm644 "$src/packaging/linux/man/everywhered.8" "$root/usr/share/man/man8/everywhered.8"
install -Dm644 "$src/LICENSE" "$root/usr/share/doc/everywhere/copyright"

# The steps after installing and before removing, the same for both: the account, the unit, the service.
post='
systemd-sysusers /usr/lib/sysusers.d/everywhere.conf || true
if [ -d /run/systemd/system ]; then
  systemctl daemon-reload || true
  systemctl enable everywhere.service || true
  systemctl restart everywhere.service || true
fi'
pre='
if [ -d /run/systemd/system ]; then
  systemctl disable --now everywhere.service || true
fi'

# --- .deb
deb="$work/deb"
cp -a "$root" "$deb"
install -d "$deb/DEBIAN"
size="$(du -sk "$root" | cut -f1)"
cat > "$deb/DEBIAN/control" <<CONTROL
Package: everywhere
Version: $ver
Section: utils
Priority: optional
Architecture: amd64
Installed-Size: $size
Depends: libqt6widgets6 | libqt6widgets6t64, systemd
Maintainer: Everywhere <noreply@users.noreply.github.com>
Homepage: https://github.com/outmanos/everywhere
Description: Instant file name search, in the spirit of voidtools Everything
 A service that keeps an index of every file name on the machine, the window
 and the es command line client that search it.
CONTROL
echo /etc/everywhere/everywhered.conf > "$deb/DEBIAN/conffiles"
printf '#!/bin/sh\nset -e\nif [ "$1" = configure ]; then%s\nfi\n' "$post" > "$deb/DEBIAN/postinst"
printf '#!/bin/sh\nset -e\nif [ "$1" = remove ]; then%s\nfi\n' "$pre" > "$deb/DEBIAN/prerm"
chmod 755 "$deb/DEBIAN/postinst" "$deb/DEBIAN/prerm"
dpkg-deb --root-owner-group --build "$deb" "$out/everywhere_${ver}_amd64.deb"

# --- .rpm
mkdir -p "$work/rpm"
cat > "$work/everywhere.spec" <<SPEC
%global debug_package %{nil}
%global __os_install_post %{nil}
AutoReqProv: no
Name: everywhere
Version: $ver
Release: 1
Summary: Instant file name search, in the spirit of voidtools Everything
License: GPL-3.0-or-later
URL: https://github.com/outmanos/everywhere
Requires: qt6-qtbase-gui, systemd
%description
A service that keeps an index of every file name on the machine, the window
and the es command line client that search it.
%install
mkdir -p %{buildroot}
cp -a $root/. %{buildroot}/
%files
/usr/bin/everywhered
/usr/bin/es
/usr/bin/everywhere
/usr/share/everywhere
/usr/share/applications/everywhere.desktop
/usr/share/metainfo/everywhere.metainfo.xml
/usr/share/gnome-shell/search-providers/everywhere-search-provider.ini
/usr/share/dbus-1/services/everywhere.DesktopSearch.service
/usr/share/icons/hicolor/scalable/apps/everywhere.svg
/usr/share/man/man1/es.1
/usr/share/man/man1/everywhere.1
/usr/share/man/man8/everywhered.8
/usr/share/bash-completion/completions/es
/usr/share/bash-completion/completions/everywhere
/usr/share/zsh/site-functions/_es
/usr/share/zsh/site-functions/_everywhere
/usr/share/zsh/vendor-completions
/usr/share/fish/vendor_completions.d/es.fish
/usr/share/fish/vendor_completions.d/everywhere.fish
/usr/lib/systemd/system/everywhere.service
/usr/lib/sysusers.d/everywhere.conf
%config(noreplace) /etc/everywhere/everywhered.conf
%license /usr/share/doc/everywhere/copyright
%post$post
%preun
if [ "\$1" = 0 ]; then$pre
fi
SPEC
rpmbuild -bb --define "_topdir $work/rpm" --define "_rpmdir $out" "$work/everywhere.spec"
find "$out" -name '*.rpm' -exec mv {} "$out"/ \; 2>/dev/null || true
ls -la "$out"
