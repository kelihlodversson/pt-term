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

# Use GEMlib's VDI block alongside the native AES declarations. The full
# classic mt_gem.h also declares a different AES API and types.
if ! vdi_abi=$(awk '
    /^#define VDI_CNTRLMAX[[:space:]]/ { copying = 1 }
    copying { print }
    copying && /^} VDIPB;$/ { have_block = 1 }
    have_block && /^void vdi[[:space:]]*\(VDIPB \*pb\);$/ { done = 1; exit }
    END { if (!done) exit 1 }
' "$ptos/lib/gemlib/mt_gem.h"); then
    echo 'Could not extract the public VDI parameter block from GEMlib.' >&2
    exit 1
fi

# Keep the platform development files in the SDK prefix, outside dist/.
headers=(
    libaes.h aesglobal.h obdefs.h rsdefs.h gemmenu.h fpoll_abi.h gemerror.h
    mform.h gem_lifecycle.h gem_shelw.h grect.h portab.h pty_abi.h aes_tosrun_abi.h
    libvdi_display.h libvdi_surface.h libvdi_driver.h vdi_linea.h
)
if [[ -f "$ptos/include/ptos_keycodes.h" ]]; then
    headers+=(ptos_keycodes.h)
fi
install -d "$prefix/include" "$prefix/lib"
for header in "${headers[@]}"; do
    install -m 644 "$ptos/include/$header" "$prefix/include/"
done
if [[ -f "$ptos/include/job_control.h" ]]; then
    install -m 644 "$ptos/include/"{job_control,mintsignal,pexecve,process_completion,process_fd_abi,ptos_job,ptos_process}.h "$prefix/include/"
fi
{
    cat <<'HEADER'
/* Native AES and the VDI client ABI from pTOS GEMlib's mt_gem.h. */
#ifndef PTOS_SDK_MT_GEM_H
#define PTOS_SDK_MT_GEM_H

#include <libaes.h>

#ifdef __cplusplus
extern "C" {
#endif

HEADER
    printf '%s\n' "$vdi_abi"
    cat <<'HEADER'

#ifdef __cplusplus
}
#endif

#endif
HEADER
} > "$prefix/include/mt_gem.h"
install -m 644 "$crt" "$prefix/lib/"
for library in "${libraries[@]}"; do
    link_name=$(printf '%s' "$library" | tr '[:upper:]' '[:lower:]')
    install -m 644 "$ptos/$runtime/$library" "$prefix/lib/$link_name"
done
