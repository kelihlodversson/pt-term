#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-only

set -euo pipefail

if [[ $# != 3 ]]; then
    echo "Usage: $0 PTOS_CHECKOUT {m68k|arm|x32} SDK_PREFIX" >&2
    exit 2
fi
ptos=$(cd -- "$1" && pwd)
prefix=$3
case $2 in
    m68k) config=virt-m68k-desktop; abi=M68K ;;
    arm)  config=virt-arm-desktop;  abi=ARM ;;
    x32)  config=pc-x86_64-desktop;  abi=X32 ;;
    *) echo "Unsupported pTOS target: $2" >&2; exit 2 ;;
esac

runtime="obj/ldso/runtime/GEMSYS/LIB/$abi"
libraries=(LD.SO LIBC.SO LIBCMPT.SO LIBFT2.SO LIBVDI.SO LIBAES.SO)
runtime_targets=()
for library in "${libraries[@]}"; do
    runtime_targets+=("$runtime/$library")
done
crt="$ptos/obj/pt-libc-build/./objs/elfcrt0.o"

"${MAKE:-make}" -C "$ptos" "${config}_defconfig"
"${MAKE:-make}" -C "$ptos" "-j${JOBS:-2}" "${runtime_targets[@]}" "$crt"

# Keep the platform development files in the SDK prefix, outside dist/.
headers=(
    libaes.h aesglobal.h obdefs.h rsdefs.h gemmenu.h fpoll_abi.h
    mform.h gem_lifecycle.h gem_shelw.h grect.h portab.h
    libvdi_display.h libvdi_surface.h libvdi_driver.h vdi_linea.h
)
install -d "$prefix/include" "$prefix/lib"
for header in "${headers[@]}"; do
    install -m 644 "$ptos/include/$header" "$prefix/include/"
done
install -m 644 "$ptos/lib/gemlib/mt_gem.h" "$ptos/lib/vdi/include/compiler.h" "$prefix/include/"
install -m 644 "$crt" "$prefix/lib/"
for library in "${libraries[@]}"; do
    link_name=$(printf '%s' "$library" | tr '[:upper:]' '[:lower:]')
    install -m 644 "$ptos/$runtime/$library" "$prefix/lib/$link_name"
done
