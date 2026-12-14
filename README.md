# pt/Term

pt/Term is a native AES terminal emulator in development for pTOS. The
current executable is a console build probe that exercises pTOS's native ELF
startup and the SDK's pt/libc by printing one line and returning a status.

## Build and stage

CI builds on Ubuntu 24.04 amd64 with the same SDK release and package
checksums as [pTOS CI](https://github.com/kelihlodversson/pTOS/blob/4eebafafa1ec929fd67daaecdbf13ea1a2fb64fb/tools/ptos-toolchain.sha256).
The pin lives in [`tools/ptos-toolchain.sha256`](tools/ptos-toolchain.sha256).
On Ubuntu 24.04 amd64 with GNU Make and curl installed, install the pinned SDK
for your target. The x32 SDK uses the package suffix `x86-64`.

```sh
bash tools/install-ptos-toolchain.sh m68k
bash tools/install-ptos-toolchain.sh arm
bash tools/install-ptos-toolchain.sh x86-64
```

For an SDK installed separately, put its commands on `PATH` or set
`CROSS_COMPILE` to the absolute tool prefix ending in a hyphen.

| `TARGET` | SDK command prefix | Application ABI |
| --- | --- | --- |
| `m68k` | `m68k-unknown-ptos-prgelf-` | Big-endian ELF32, 68020–68060 code, cdecl |
| `arm` | `arm-unknown-ptos-elf-` | Little-endian ELF32, ARMv7-A AAPCS hard-float |
| `x32` (default) | `x86_64-unknown-ptos-elfx32-` | Little-endian ELF32, x86-64 ILP32 |

```sh
make TARGET=m68k check stage
make TARGET=arm check stage
make TARGET=x32 check stage
make test
```

`check` verifies the native ELF format and target ABI properties using the SDK's
`readelf`. `stage` writes `PTTERM.TOS` and the GPLv3 license to
`dist/<target>/`. `make test` compiles and runs the same entry point with the
host C compiler and needs no SDK. GitHub Actions runs the host test and builds
and uploads each architecture separately.

To run the probe, copy the matching `PTTERM.TOS` to a pTOS volume and start it
from the native console. A successful run prints `pt/Term SDK build probe`.

## QEMU smoke test

The ARM job also runs the staged program in a pTOS `virt-arm-aspace` guest.
It boots a small FAT disk with the ARM binary in the `AUTO` folder, waits for
the probe's line on the serial console, and uploads the console log.

To repeat the test locally, use the pTOS revision recorded in
[`build.yml`](.github/workflows/build.yml). With the ARM SDK, kconfiglib 14.1.0,
QEMU for ARM, dosfstools and mtools installed, run the following from the
pt/Term directory. Set `PTOS` to the path to your pTOS checkout.

```sh
git -C "$PTOS" submodule update --init lib/pt-libc
make -C "$PTOS" virt-arm-aspace_defconfig
make -C "$PTOS" -j2 virt-arm.elf
make TARGET=arm check stage
python3 tests/smoke-qemu.py "$PTOS" dist/arm/PTTERM.TOS
```

The smoke test writes `build/qemu/serial.log`. The Makefile links a small
static ELF entry point because SDK 1.0.4 provides the libc entry routine in
`libc.a` and defaults to the legacy startup object.

## Platform dependencies

The pinned SDK supplies the compiler, Binutils, startup objects and pt/libc.
Building a windowed version against an installed SDK also needs packaged
public libaes/libvdi headers, link libraries and a matching graphical pTOS
runtime. Those are dependencies for the [AES event loop](https://github.com/kelihlodversson/pt-term/issues/5) and
[VDI renderer](https://github.com/kelihlodversson/pt-term/issues/6). The [project roadmap](https://github.com/kelihlodversson/pt-term/issues/1) tracks
libvterm, PTYs, GEM resources and runtime distribution.
