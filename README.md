# pt/Term

pt/Term is a native AES terminal emulator in development for pt/OS.
`PTTERM.PRG` opens a GEM window with Terminal and Encoding menus.

## Terminal settings

The **Terminal** and **Encoding** menus apply to the top pt/Term window. Each
new window starts with **Auto** for both settings. The check marks show the
selected settings when you switch windows.

- **Terminal** offers **Auto**, **ANSI** and **Atari VT52**. Auto uses ANSI
  until it recognizes an Atari-specific escape sequence. A routed
  `EMUCON.TOS` launch selects Atari emulation immediately in Auto. Atari
  VT52 understands the Atari console sequences, ANSI CSI/OSC sequences,
  and TosWin2's ANSI color sequences `ESC 3` and `ESC 4`.
  For EmuCON sessions, Auto suppresses cursor-key escapes during raw input
  to preserve the BIOS line editor's keyboard behavior.
  Choose **ANSI** or **Atari VT52** to send that protocol's arrow keys to
  raw-mode commands started in EmuCON.
- **Encoding** offers **Auto**, **UTF-8** and **Atari ST**. Auto identifies
  the encoding from the first non-ASCII text it can classify. ASCII works
  in both encodings. For ambiguous output or programs that mix encodings,
  choose the desired encoding for that window.

## Kitty keyboard protocol

ANSI sessions support the [kitty keyboard protocol's disambiguation flag](https://sw.kovidgoyal.net/kitty/keyboard-protocol/#progressive-enhancement).
A program can query with `CSI ? u`, push flag 1 with `CSI > 1 u`, and pop it
with `CSI < u` when done. `CSI = flags ; mode u` changes the current flags.
Each session has independent stacks for the main and alternate screens.
An ANSI session starts with the legacy key encoding. Atari VT52 uses its
existing keyboard behavior, including in Auto when running EmuCON.

The disambiguation flag distinguishes keys such as Ctrl+I and Tab and
reports modified keys delivered by AES. The query returns the supported
active flag. Repeat/release events, alternate key codes and associated text
are outside this subset.

ANSI sessions send F11 and F12 for Atari Help and Undo, including when
the kitty protocol is disabled. The pinned pt/OS build maps PC F11 and
F12 to Help and Undo on PS/2, USB HID and virtio-input keyboards. Page Up
and Page Down produce keypad `(` and `)`. The QEMU smoke test checks these
mappings and distinguishes Shift+F11/F12 from Shift+F4/F5 on ARM, m68k
and x32.

## Build and stage

CI builds on Ubuntu 24.04 amd64 with the
[pTOS SDK 1.0.6 release](https://github.com/kelihlodversson/pTOS-toolchain/releases/tag/v1.0.6)
for its native 32-bit descriptor bindings. The version and package
checksums live in [`tools/ptos-toolchain.sha256`](tools/ptos-toolchain.sha256).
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
verifies its SHA-256, and applies the patch in `vendor/`. It limits parser
arguments and combining cells, validates UTF-8 scalar values, and routes the
kitty keyboard requests to the terminal model.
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
The model exposes hooks for future scrollback storage.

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

On pTOS, pt/Term allocates a Unix98 PTY from `V:/dev/ptmx` and shows the
unlocked slave path (`V:/dev/pts/<n>`) in the window title. A program can
open that endpoint directly or use it for standard I/O. pt/Term feeds
slave output into the terminal model and sends keyboard input in the active
encoding along with terminal replies back to the slave. The backend watches the nonblocking master
through `MU_IO` and drains final output before closing after hangup.

Starting shells with controlling terminals and job control depends on
[pTOS #1178](https://github.com/kelihlodversson/pTOS/issues/1178).
pTOS connects standard input, output and error to the PTY on a routed launch.

## AES event loop

The application consumes complete AES messages and dispatches input and
descriptor readiness from one native `evnt_multi` call. Session code can
register a 32-bit descriptor with `aes_loop_watch`, change its poll
interests with `aes_loop_set_events`, and remove it before closing with
`aes_loop_unwatch`. The I/O callback receives all returned poll bits,
including error, hangup and invalid descriptor. It should perform bounded
nonblocking work. The native application waits without a timer when idle.

## Terminal display

pt/Term draws into the AES window's retained back buffer with a virtual
VDI workstation. Window resize recalculates the cell grid and the PTY
window size. Incoming PTY output repaints the affected rows in one update,
including the old and new cursor positions. Scrolls repaint from the model.
The display uses libvterm's default, indexed and RGB colors and draws bold,
underline, reverse, conceal and strike attributes. The cursor is a steady bar.

The built-in pTOS bitmap font supplies the fixed-width glyphs. Unicode
characters outside its repertoire use the font's replacement glyph. Wide
characters reserve their terminal cells. Combining marks stay in the model
until the renderer supports a font with combining glyphs.

### Run

Copy the program and resource into the same directory on a pTOS volume.
Use a graphical pTOS installation that provides libaes, libvdi and their
runtime dependencies in the target-specific `GEMSYS/LIB` directory. Open `PTTERM.PRG` from the GEM desktop.

For console launches through `shel_write`, set `TOSRUN=C:\\PTTERM\\PTTERM.PRG`
in the desktop's environment on a pTOS build with `TOSRUN` support. AES sends
`VA_START` or the native `VA_STARTVE` directly to a running pt/Term and
starts pt/Term if it is absent.
A busy window stays open and pt/Term opens a new window for the incoming
session in the same process. Each window has its own PTY and terminal state.
Keyboard input follows the frontmost window, and closing one window ends
only its session. `VA_STARTVE` carries the program path and one
NUL-terminated string per argument. `shel_writeve` sends its `argv`
directly, including empty arguments and literal quotes. `shel_write`
includes the original GEMDOS tail alongside the parsed arguments. If the
data exceeds the AES message limit, `VA_START` carries the program path.
pt/Term returns
the PTY slave path in `AV_STARTED`, and AES starts the console program with
its original arguments, environment and working directory.

On pTOS builds with job control, each TOSRUN launch starts a session with
its own controlling PTY. The foreground group receives Ctrl-C, Ctrl-Z
and resize signals through that PTY. Closing the window hangs up its session.

With [pt/OS #1189](https://github.com/kelihlodversson/ptOS/issues/1189),
TOSRUN also binds BIOS device 2 to the session. The native `EMUCON.TOS` uses
raw input for its editor and restores the PTY settings before running external programs. EmuCON encodes its Atari ST
text as UTF-8 for the PTY, and pt/Term translates its VT52 display commands.

## QEMU smoke test

The Ubuntu jobs run `TESTAES.PRG` in ARM, m68k and x32 pTOS desktop guests.
The test exercises simultaneous AES messages and pipe I/O, hangup, a
reused descriptor numbered 40000, menu dispatch and window resize. With a
real PTY pair it checks glyph and color pixels in the AES back buffer,
master-to-slave keyboard
bytes and cursor replies, and final output after hangup. It also launches
the staged `PTTERM.PRG` with its resource, verifies a cursor query and reply
through its PTY, and checks that an AES close message exits successfully.
QEMU injects real keystrokes to verify the bytes sent before and after the
program restores legacy encoding. The boot disk holds the platform runtime
in `GEMSYS`. CI uploads `build/qemu/serial.log`.
The probe also launches a console program through `shel_write` and `TOSRUN`
on a cold start, in an existing idle window, and while a session is still
running. It checks separate PTY replies in both windows under the same AES
application ID. It closes the newer window and verifies that the original
session continues. The probe checks arguments, working directory,
environment and the program's exit status. It also checks that closing
the launcher's AES endpoint releases an unopened PTY and preserves a PTY
whose slave is already open.
With a job-control SDK, the probe also checks foreground-group selection,
a stopped background read, SIGALRM delivery after resume, and signal
delivery from the terminal.

With the ARM SDK prefix built as above and QEMU for ARM, dosfstools and
mtools installed, run:

```sh
make -C "$PTOS" -j2 virt-arm.elf
make TARGET=arm stage build/arm/TESTAES.PRG
python3 tests/smoke-qemu.py "$PTOS" dist/arm build/arm/TESTAES.PRG
```

For m68k or x32, pass `--target m68k` or `--target x32` and supply the
corresponding package and probe. Build `virt-m68k.elf` or `pc-x86_64.efi`
from the matching desktop configuration. The x32 guest uses OVMF.

The [project roadmap](https://github.com/kelihlodversson/pt-term/issues/1)
tracks libvterm, PTYs, the AES event loop and the VDI renderer.


To exercise the original EmuCON on a kernel with BIOS console redirection,
build `cli/emucon.tos` from that pt/OS checkout. Pass
`--emucon "$PTOS/cli/emucon.tos"` to the QEMU smoke test. QEMU sends
`help mkdir`, edits a directory name with Backspace, creates the directory,
then exits EmuCON. To capture the session before exit, also pass
`--screenshot build/qemu/emucon.ppm`.
