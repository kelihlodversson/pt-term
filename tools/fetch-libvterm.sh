#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-only

set -eu

version=$1
destination=$2
checksum=09156f43dd2128bd347cbeebe50d9a571d32c64e0cf18d211197946aff7226e0
archive="libvterm-$version.tar.gz"
scratch=$(mktemp -d)
trap 'rm -rf -- "$scratch"' EXIT
if [ -n "${LIBVTERM_ARCHIVE:-}" ]; then
    cp "$LIBVTERM_ARCHIVE" "$scratch/$archive"
else
    curl --fail --silent --show-error --location --retry 3 \
        "https://www.leonerd.org.uk/code/libvterm/$archive" -o "$scratch/$archive"
fi

if command -v sha256sum >/dev/null; then
    actual=$(sha256sum "$scratch/$archive")
else
    actual=$(shasum -a 256 "$scratch/$archive")
fi
if [ "${actual%% *}" != "$checksum" ]; then
    echo "$archive: SHA-256 mismatch" >&2
    exit 1
fi

tar -xzf "$scratch/$archive" -C "$scratch"
patch -s -d "$scratch/libvterm-$version" -p1 < vendor/libvterm-bounds.patch
mkdir -p "$destination"
cp -R "$scratch/libvterm-$version/." "$destination/"
touch "$destination/.ready"
