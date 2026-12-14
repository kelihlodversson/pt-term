# pt/Term

pt/Term is a native AES terminal emulator in development for pTOS. The
current build probe starts AES, queries the VDI display, loads its GEM dialog
and prints a success line after releasing the resource and AES session.

## Build and stage

CI builds on Ubuntu 24.04 amd64 with the same SDK release and package
checksums as [pTOS CI](https://github.com/kelihlodversson/pTOS/blob/4eebafafa1ec929fd67daaecdbf13ea1a2fb64fb/tools/ptos-toolchain.sha256).
The pin lives in [`tools/ptos-toolchain.sha256`](tools/ptos-toolchain.sha256).
On Ubuntu 24.04 amd64 with GNU Make, Python 3 and curl installed, install the
pinned compiler SDK for your target.

| `TARGET` | SDK package suffix | SDK command prefix | Application ABI |
| --- | --- | --- | --- |
| `m68k` | `m68k` | `m68k-unknown-ptos-prgelf-` | Big-endian ELF32, 68020–68060 code, cdecl |
| `arm` | `arm` | `arm-unknown-ptos-elf-` | Little-endian ELF32, ARMv7-A AAPCS hard-float |
| `x32` (default) | `x86-64` | `x86_64-unknown-ptos-elfx32-` | Little-endian ELF32, x86-64 ILP32 |

For an ARM build with a GEM SDK already installed at `$GEM_SDK`:

```sh
bash tools/install-ptos-toolchain.sh arm
make TARGET=arm GEM_SDK="$GEM_SDK" check stage
make test
```

`GEM_SDK` points to a prefix with public headers in `include/` and
the link libraries and `elfcrt0.o` in `lib/`. It defaults to
`build/sdk/<target>/`. The app build uses those installed files.
`CROSS_COMPILE` can select an absolute compiler prefix ending in a hyphen.

The compiler SDK package currently leaves the GEM development files to the
platform. To prepare a prefix from the pTOS revision in
[`build.yml`](.github/workflows/build.yml), set `PTOS` to a separate checkout
of that revision. With kconfiglib 14.1.0 installed, run:

```sh
git -C "$PTOS" submodule update --init lib/pt-libc lib/freetype lib/gemlib
bash tools/build-gem-sdk.sh "$PTOS" arm build/sdk/arm
make TARGET=arm check stage
```

`check` verifies the ELF ABI, pTOS interpreter and shared dependencies.
`stage` writes `PTTERM.TOS`, `PTTERM.RSC` and the GPLv3 license under
`dist/<target>/`. GitHub Actions uploads those three files for each target.
The host test builds and runs the console probe without the target SDK.

### Run

Copy the program and resource into the same directory on a pTOS volume.
Use a graphical pTOS installation that provides libaes, libvdi and their
runtime dependencies in the target-specific `GEMSYS/LIB` directory. Start
`PTTERM.TOS` from the native console. A successful run prints
`pt/Term SDK build probe`.

## QEMU smoke test

The ARM job starts the staged ELF and GEM resource in a pTOS
`virt-arm-desktop` guest. The boot disk holds the platform runtime in
`GEMSYS` and the staged program and resource side by side in `AUTO`.
The test waits for the probe's output and uploads `build/qemu/serial.log`.

With the ARM SDK prefix built as above and QEMU for ARM, dosfstools and
mtools installed, run:

```sh
make -C "$PTOS" -j2 virt-arm.elf
python3 tests/smoke-qemu.py "$PTOS" dist/arm
```

The [project roadmap](https://github.com/kelihlodversson/pt-term/issues/1)
tracks libvterm, PTYs, the AES event loop and the VDI renderer.
