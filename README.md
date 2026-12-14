# pt/Term

pt/Term is a native AES terminal emulator in development for pTOS. The
current executable is a console build probe that exercises the SDK startup
objects and pt/libc by printing one line and returning a status.

## Build and stage

Install GNU Make and the [pTOS SDK 1.0.6](https://github.com/kelihlodversson/pTOS-toolchain/releases/tag/v1.0.6)
for each target you build. Put the SDK commands on `PATH`, or set
`CROSS_COMPILE` to an absolute tool prefix ending in a hyphen.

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

## Platform dependencies

The pinned SDK supplies the compiler, Binutils, startup objects and pt/libc.
Building a windowed version against an installed SDK also needs packaged
public libaes/libvdi headers, link libraries and a matching graphical pTOS
runtime. Those are dependencies for the [AES event loop](https://github.com/kelihlodversson/pt-term/issues/5) and
[VDI renderer](https://github.com/kelihlodversson/pt-term/issues/6). The [project roadmap](https://github.com/kelihlodversson/pt-term/issues/1) tracks
libvterm, PTYs, GEM resources and runtime distribution.
