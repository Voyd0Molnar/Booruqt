#!/bin/sh
# Copyright (c) 2026 re-v0
# SPDX-License-Identifier: MPL-2.0
#
# Builds an OpenBSD binary package (.tgz) from an installed staging tree.
# Runs on OpenBSD, after:
#   cmake --install build --prefix /usr/local   (with DESTDIR=<stage dir>)
#
# Usage: make-pkg.sh <version> <stage dir> <output dir>
#
# Writes <output dir>/blairqt-<version>-openbsd<release>.tgz, for example
# blairqt-1.2.11-openbsd80.tgz on OpenBSD 8.0. A package is tied to the
# release it was built on (its libraries' versions change between
# releases), and pkg_add refuses a package whose file name differs from
# the name inside it, so the release is a flavor of the package name, not
# a later rename. The package is not signed by the OpenBSD project:
# install it with
#   pkg_add -D unsigned ./blairqt-<version>-openbsd<release>.tgz

set -eu

if [ "$#" -ne 3 ]; then
    echo "usage: $0 <version> <stage dir> <output dir>" >&2
    exit 1
fi

version="$1"
stage="$2"
out="$3"
prefix=/usr/local
root="$stage$prefix"
pkgname="blairqt-${version}-openbsd$(uname -r | tr -d .)"

# An installed package's full name, for the default of a dependency.
installed() {
    name=$(pkg_info -q | grep -E "^$1-[0-9]" | head -n 1)
    if [ -z "$name" ]; then
        echo "$1 is not installed" >&2
        exit 1
    fi
    echo "$name"
}

qtbase=$(installed qt6-qtbase)
multimedia=$(installed qt6-qtmultimedia)

# pkg_create refuses a COMMENT longer than 60 characters.
comment="Qt6 booru gallery client with a tag-indexed library"
if [ "${#comment}" -gt 60 ]; then
    echo "COMMENT is ${#comment} characters, pkg_create allows 60" >&2
    exit 1
fi

plist=$(mktemp)
desc=$(mktemp)

cat > "$desc" <<EOF
Browse, search and download booru image boards. Downloads go into a
local library that is searchable by tag.
EOF

# The shared libraries the binary links against, as objdump -p (base
# system) lists them.
needed() {
    objdump -p "$1" | awk '$1 == "NEEDED" { print $2 }' | sort -u
}

{
    echo "@comment $pkgname built on OpenBSD $(uname -r)"
    # @wantlib for each library, at the version it was built with: pkg_add
    # then refuses a system whose library has another major version
    # instead of installing a binary that does not start.
    needed "$root/bin/blairqt" | sed -n 's/^lib\(.*\)\.so\.\([0-9]*\)\.\([0-9]*\)$/@wantlib \1.\2.\3/p'
    # Then every path in order, a directory before what it contains.
    # Directories of its own (share/blairqt and below) get a trailing
    # slash, so pkg_delete removes them; shared ones (share/applications,
    # share/icons/...) belong to other packages and are not listed.
    {
        (cd "$root" && find . -type d) | sed 's|^\./||' | grep -E '(^|/)blairqt(/|$)' \
            | awk '{ print $0 "/\t" $0 "/" }'
        (cd "$root" && find . -type f -o -type l) | sed 's|^\./||' \
            | awk '{ if ($0 ~ /^bin\//) print $0 "\t@bin " $0; else print $0 "\t" $0 }'
    } | LC_ALL=C sort | cut -f 2
} > "$plist"

if ! grep -q '^@wantlib Qt6Core\.' "$plist"; then
    echo "no @wantlib for Qt6Core: objdump found no NEEDED entries" >&2
    exit 1
fi

mkdir -p "$out"
pkg_create \
    -A "$(arch -s)" \
    -B "$stage" \
    -p "$prefix" \
    -D COMMENT="$comment" \
    -D FULLPKGPATH=graphics/blairqt \
    -D HOMEPAGE=https://gitlab.com/re-v0/blairqt \
    -d "$desc" \
    -f "$plist" \
    -P "x11/qt6/qtbase:qt6-qtbase-*:$qtbase" \
    -P "x11/qt6/qtmultimedia:qt6-qtmultimedia-*:$multimedia" \
    "$out/$pkgname.tgz"

rm -f "$plist" "$desc"
