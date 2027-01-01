#!/usr/bin/env bash
# Prints the PKGBUILD that is attached to a release: it downloads the package that was built for the release, checks it,
# and installs it, so nothing is compiled. A fixed address always gives the one of the latest release.
# Usage: release-pkgbuild.sh <version> <everywhere-version-1-x86_64.pkg.tar.zst>
set -euo pipefail

version="$1"
sum="$(sha256sum "$2" | cut -d' ' -f1)"
here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"

# What the package is and needs, as where it was built. (Without its notes on the service, which would be a second file: the
# command in the README starts it.)
grep -E "^(# Maintainer|pkgname=|pkgrel=|pkgdesc=|arch=|url=|license=|depends=|backup=)" "$here/PKGBUILD" |
  sed "s/^pkgname=.*/&\npkgver=$version/"
sed -n '/^optdepends=(/,/)$/p' "$here/PKGBUILD"
cat <<EOF
options=('!strip' '!debug')
source=("\$url/releases/download/v\$pkgver/\$pkgname-\$pkgver-\$pkgrel-x86_64.pkg.tar.zst")
sha256sums=('$sum')
EOF
cat <<'EOF'

package() {
  cp -a etc usr "$pkgdir/"
}
EOF
