# pt/Term

pt/Term is a native AES terminal emulator in development for pTOS. The
current build probe starts AES, queries VDI, loads its GEM dialog and
exercises the terminal model and its reply queue.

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
`stage` writes `PTTERM.PRG`, `PTTERM.RSC`, `LICENSE` and libvterm's MIT
notice `VTERM.LIC` under `dist/<target>/`. GitHub Actions uploads those
files for each target. The host tests run without the target SDK.

## Terminal engine

The build fetches the [upstream libvterm 0.3.3 source archive](https://www.leonerd.org.uk/code/libvterm/),
verifies its SHA-256, and applies the bounds patch in `vendor/`. The patch
limits parser arguments and combining cells and validates UTF-8 scalar values.
The release archive includes the generated character tables. The same C sources
are compiled directly for the host and for each pTOS ABI. Set
`LIBVTERM_ARCHIVE` to an already downloaded archive for an offline build. The
same checksum verification applies.

Each terminal model owns its UTF-8 parser, state, screen and a 4 KiB outbound
queue. Feed PTY bytes into the model, then peek and consume the bytes actually
written to the PTY. Queue overflow fails the session and preserves bytes
already queued. Grid size is capped at 200 rows, 256 columns and 32,768 cells.
The model exposes screen cells, cursor, palette and completed titles, and
forwards damage, moves, bell, resize, terminal properties and scrollback hooks.
The application will supply scrollback storage and rendering.

`make test` covers split text and control input, Unicode widths and combining
marks, colors, alternate screen, resize, scrollback callbacks, generated
replies and bounded output. The ARM QEMU smoke test also exercises a live
parser and cursor-position reply in the shipped `PTTERM.PRG`.

## PTY sessions

`make test` exercises the Unix98 session backend on Linux and macOS. It
launches the requested program with a controlling terminal, foreground
process group, working directory and environment. The backend exposes
nonblocking poll interests and keeps child output buffered when the terminal
needs to drain replies. The caller collects child exit separately from
terminal EOF, so it can render final output after the child exits. TERM
defaults to `dumb` until pt/Term ships its terminfo entry.

The host tests cover simultaneous sessions, canonical and raw input,
SIGWINCH, Ctrl-C and Ctrl-Z, launch failures, hangup, final output, and a
descriptor above 32767 on Linux when the host limit permits it.

`PTTERM.PRG` currently runs the GEM and terminal-model probe. Native PTY
sessions depend on [pTOS #1178](https://github.com/kelihlodversson/pTOS/issues/1178)
for controlling terminals and job control. They also need the public pt/libc
PTY allocation and child lifecycle interfaces. The native SDK build leaves
the host POSIX backend out until those interfaces are available.

### Run

Copy the program and resource into the same directory on a pTOS volume.
Use a graphical pTOS installation that provides libaes, libvdi and their
runtime dependencies in the target-specific `GEMSYS/LIB` directory. Open `PTTERM.PRG` from the GEM desktop.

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
