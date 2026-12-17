#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-only

set -eu
export LC_ALL=C

target=$1
readelf=$2
program=$3
interpreter=$4

case $target in
    m68k) machine=MC68000; order='big endian' ;;
    arm)  machine=ARM; order='little endian' ;;
    x32)  machine='Advanced Micro Devices X86-64'; order='little endian' ;;
    *)    printf 'Unknown target: %s\n' "$target" >&2; exit 1 ;;
esac

header=$("$readelf" -hW "$program")
program_headers=$("$readelf" -lW "$program")

if ! printf '%s\n' "$header" | awk -F ': *' -v machine="$machine" -v order="$order" '
    /^[[:space:]]*Class:/   { elf32 = ($2 == "ELF32") }
    /^[[:space:]]*Data:/    { endian = ($2 ~ (", " order "$")) }
    /^[[:space:]]*Type:/    { exec = ($2 ~ /^EXEC[[:space:]]/) }
    /^[[:space:]]*Machine:/ { arch = ($2 == machine) }
    END { exit !(elf32 && endian && exec && arch) }
'; then
    printf 'Unexpected ELF header for %s (%s)\n%s\n' "$target" "$program" "$header" >&2
    exit 1
fi

if ! printf '%s\n' "$program_headers" | grep -Fq "[Requesting program interpreter: $interpreter]"; then
    printf 'Expected the ptOS ELF interpreter %s\n%s\n' "$interpreter" "$program_headers" >&2
    exit 1
fi

dynamic=$("$readelf" -dW "$program")
needed=$(printf '%s\n' "$dynamic" | awk '/\(NEEDED\)/ { print $NF }')
for library in libaes.so libvdi.so libc.so; do
    if ! printf '%s\n' "$needed" | grep -Fxq "[$library]"; then
        printf 'Missing shared dependency %s in %s\n' "$library" "$program" >&2
        exit 1
    fi
done

if printf '%s\n' "$dynamic" | grep -Eq '\((RPATH|RUNPATH)\)'; then
    printf 'Unexpected library search path in %s\n' "$program" >&2
    exit 1
fi

if [ "$target" = arm ]; then
    attributes=$("$readelf" -AW "$program")
    if ! printf '%s\n' "$attributes" | grep -Eq 'Tag_CPU_arch: v7$' ||
       ! printf '%s\n' "$attributes" | grep -Eq 'Tag_CPU_arch_profile: Application$' ||
       ! printf '%s\n' "$attributes" | grep -Eq 'Tag_ABI_VFP_args: VFP registers$'; then
        printf 'Expected the ARMv7-A hard-float ABI\n%s\n' "$attributes" >&2
        exit 1
    fi
fi
