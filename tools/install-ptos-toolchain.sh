#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-only

set -euo pipefail

case ${1:-} in
    m68k|arm|x86-64) package="ptos-sdk-$1" ;;
    *) echo "Usage: $0 {m68k|arm|x86-64}" >&2; exit 2 ;;
esac

if ! command -v dpkg >/dev/null || [[ $(dpkg --print-architecture) != amd64 ]]; then
    echo 'The pinned pTOS SDK packages require an amd64 APT host.' >&2
    exit 1
fi

manifest=$(cd -- "$(dirname -- "$0")" && pwd)/ptos-toolchain.sha256
version=$(sed -n 's/^# release: //p' "$manifest")
if [[ ! $version =~ ^[0-9]+\.[0-9]+\.[0-9]+$ ]]; then
    echo "Invalid release version in $manifest" >&2
    exit 1
fi

file="${package}_${version}_amd64.deb"
checksum=$(awk -v file="$file" '$2 == file { print $1 }' "$manifest")
if [[ ! $checksum =~ ^[0-9a-f]{64}$ ]]; then
    echo "Missing or invalid checksum for $file" >&2
    exit 1
fi

scratch=$(mktemp -d)
trap 'rm -rf -- "$scratch"' EXIT
chmod 0755 "$scratch"
curl --fail --silent --show-error --location --retry 3 \
    "https://github.com/kelihlodversson/pTOS-toolchain/releases/download/v$version/$file" \
    -o "$scratch/$file"
chmod 0644 "$scratch/$file"
printf '%s  %s\n' "$checksum" "$file" | (cd -- "$scratch" && sha256sum --check -)

admin=()
if [[ $(id -u) != 0 ]]; then
    admin=(sudo)
fi
"${admin[@]}" apt-get update -qq
"${admin[@]}" apt-get install -y --allow-downgrades --no-install-recommends "$scratch/$file"
installed=$(dpkg-query -W -f='${Version}' "$package")
if [[ $installed != "$version" ]]; then
    echo "$package: expected $version, installed $installed" >&2
    exit 1
fi
printf '%s %s\n' "$package" "$installed"
