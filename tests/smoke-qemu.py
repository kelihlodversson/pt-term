#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only

import argparse
import json
from pathlib import Path
import shutil
import socket
import subprocess
import sys
import tempfile
import time


EMUCON_READY = b"EmuCON ready for QEMU keyboard input"
EMUCON_INPUT = b"EmuCON accepted QEMU keyboard input"
EMUCON_PASS = b"EmuCON interactive probe passed"
KITTY_READY = b"CSI u mode ready for QEMU keyboard input"
LEGACY_READY = b"Legacy mode ready for QEMU keyboard input"
KITTY_PASS = b"CSI u QEMU keyboard probe passed"
PROBE_LINE = b"pt/Term AES+MU_IO probe passed"
BOOT_TIMEOUT = 60


def qmp_command(stream, command, **arguments):
    stream.write(json.dumps({"execute": command, "arguments": arguments}).encode() + b"\n")
    while response := stream.readline():
        message = json.loads(response)
        if "return" in message:
            return message["return"]
        if "error" in message:
            raise RuntimeError(f"QMP {command} failed: {message['error']}")
    raise RuntimeError(f"QMP closed during {command}")


def send_keys(path, chords, screenshot=None):
    with socket.socket(socket.AF_UNIX) as qmp:
        qmp.settimeout(3)
        qmp.connect(str(path))
        with qmp.makefile("rwb", buffering=0) as stream:
            if "QMP" not in json.loads(stream.readline()):
                raise RuntimeError("Missing QMP greeting")
            qmp_command(stream, "qmp_capabilities")
            if screenshot:
                qmp_command(stream, "screendump", filename=str(screenshot.resolve()))
            for chord in chords:
                keys = (chord,) if isinstance(chord, str) else chord
                qmp_command(stream, "send-key", keys=[{"type": "qcode", "data": key} for key in keys],
                            **{"hold-time": 80})
                time.sleep(0.12)


def check_console(command, log, qmp, target, exercise_emucon, screenshot):
    with log.open("wb") as output, log.open("rb") as console:
        with subprocess.Popen(command, stdin=subprocess.DEVNULL, stdout=output,
                              stderr=subprocess.STDOUT) as guest:
            try:
                deadline = time.monotonic() + BOOT_TIMEOUT
                pending = b""
                emucon_passed = False
                kitty_passed = False
                while time.monotonic() < deadline:
                    status = guest.poll()
                    lines = (pending + console.read()).split(b"\n")
                    pending = lines.pop()
                    for line in lines:
                        message = line.rstrip(b"\r")
                        if message == KITTY_READY:
                            keys = ["esc", ("ctrl", "i"), "tab", ("alt", "a"), ("shift", "up"),
                                    "f3", ("shift", "f4"), "delete", "backspace", "a",
                                    ("ctrl", "tab"), ("shift", "ret"), ("ctrl", "backspace"), "ret"]
                            if target == "x32":
                                keys += ["f11", "f12", ("shift", "f4"), ("shift", "f5"),
                                         ("shift", "f11"), ("shift", "f12")]
                            send_keys(qmp, keys)
                        elif message == LEGACY_READY:
                            keys = [("ctrl", "i"), "esc"]
                            if target == "x32":
                                keys += ["f11", "f12", ("shift", "f11"), ("shift", "f12")]
                            send_keys(qmp, keys)
                        elif message == KITTY_PASS:
                            kitty_passed = True
                        elif message == EMUCON_READY:
                            time.sleep(0.5)
                            send_keys(qmp, [*"help", "spc", *"mkdir", "ret",
                                            *"mkdir", "spc", *"biosqx", "backspace", *"emu", "ret"])
                        elif message == EMUCON_INPUT:
                            send_keys(qmp, [*"exit", "ret"], screenshot)
                        elif message == EMUCON_PASS:
                            emucon_passed = True
                        if message == PROBE_LINE:
                            if not kitty_passed:
                                raise RuntimeError("The CSI u keyboard probe did not run")
                            if exercise_emucon and not emucon_passed:
                                raise RuntimeError("The EmuCON interactive probe did not run")
                            return
                        if message.startswith(b"pt/Term AES+MU_IO probe failed"):
                            raise RuntimeError(message.decode(errors="replace"))
                        if message == b"System halted!":
                            raise RuntimeError("pTOS halted before the probe ran")
                    if status is not None:
                        raise RuntimeError(f"QEMU exited with status {status} before the probe ran")
                    time.sleep(0.1)
                raise RuntimeError(f"probe output missing after {BOOT_TIMEOUT}s")
            finally:
                if guest.poll() is None:
                    guest.terminate()
                    try:
                        guest.wait(timeout=5)
                    except subprocess.TimeoutExpired:
                        guest.kill()


def main():
    parser = argparse.ArgumentParser(description="Run the native AES and MU_IO probe in a pTOS guest.")
    parser.add_argument("ptos", type=Path, help="pTOS checkout with the guest kernel built")
    parser.add_argument("package", type=Path, help="staged pt/Term package for the guest")
    parser.add_argument("probe", type=Path, help="native TESTAES.PRG executable")
    parser.add_argument("--target", choices=("arm", "m68k", "x32"), default="arm")
    parser.add_argument("--ovmf-code", type=Path, default=Path("/usr/share/OVMF/OVMF_CODE_4M.fd"))
    parser.add_argument("--ovmf-vars", type=Path, default=Path("/usr/share/OVMF/OVMF_VARS_4M.fd"))
    parser.add_argument("--log", type=Path, default=Path("build/qemu/serial.log"))
    parser.add_argument("--emucon", type=Path, help="stock EMUCON.TOS built from the pt/OS checkout")
    parser.add_argument("--screenshot", type=Path, help="capture the EmuCON session before EXIT")
    args = parser.parse_args()
    args.log.parent.mkdir(parents=True, exist_ok=True)

    try:
        kernels = {"arm": "virt-arm.elf", "m68k": "virt-m68k.elf", "x32": "pc-x86_64.efi"}
        kernel = args.ptos / kernels[args.target]
        if not kernel.is_file():
            raise FileNotFoundError(f"missing pTOS guest kernel {kernel}")

        with tempfile.TemporaryDirectory(prefix="pt-term-qemu-") as directory:
            disk = Path(directory) / "disk.img"
            auto = disk.parent / "AUTO"
            auto.mkdir()
            # pTOS launches .PRG entries in AUTO and identifies ELF by its header.
            shutil.copyfile(args.probe, auto / "TESTAES.PRG")
            shutil.copyfile(args.package / "PTTERM.RSC", auto / "PTTERM.RSC")
            program = disk.parent / "PTTERM"
            program.mkdir()
            for filename in ("PTTERM.PRG", "PTTERM.RSC"):
                shutil.copyfile(args.package / filename, program / filename)
            shutil.copyfile(args.probe, program / "PROBE.TTP")
            # Install the platform runtime on the guest disk, outside the app package.
            gems = disk.parent / "GEMSYS"
            shutil.copytree(args.ptos / "obj/ldso/runtime/GEMSYS", gems)
            files = [auto, program, gems]
            qmp = disk.parent / "qmp.sock"
            if args.emucon:
                emucon = program / "EMUCON.TOS"
                shutil.copyfile(args.emucon, emucon)
            if args.target == "x32":
                efi = disk.parent / "EFI"
                (efi / "BOOT").mkdir(parents=True)
                shutil.copyfile(kernel, efi / "BOOT/BOOTX64.EFI")
                files.append(efi)
                variables = disk.parent / "vars.fd"
                shutil.copyfile(args.ovmf_vars, variables)
                guest = [
                    "qemu-system-x86_64", "-machine", "pc", "-cpu", "qemu64,+pdpe1gb", "-m", "256",
                    "-drive", f"if=pflash,format=raw,readonly=on,file={args.ovmf_code}",
                    "-drive", f"if=pflash,format=raw,file={variables}",
                    "-drive", f"format=raw,file={disk}",
                ]
            else:
                arm = args.target == "arm"
                guest = [
                    f"qemu-system-{args.target}", "-M", "virt,highmem=off" if arm else "virt",
                    "-cpu", "cortex-a7" if arm else "m68040", "-m", "128", "-kernel", kernel,
                    "-global", "virtio-mmio.force-legacy=false",
                    "-drive", f"if=none,id=hd0,format=raw,file={disk}",
                    "-device", "virtio-blk-device,drive=hd0", "-device", "virtio-gpu-device",
                ]
            guest += ["-qmp", f"unix:{qmp},server=on,wait=off"]
            if args.target != "x32":
                guest += ["-device", "virtio-keyboard-device"]
            if args.screenshot:
                args.screenshot.parent.mkdir(parents=True, exist_ok=True)
            subprocess.run(
                ["sh", args.ptos / "tools/mkhdisk.sh", disk, "33554432", *files],
                check=True,
                stdout=subprocess.PIPE,
                stderr=subprocess.STDOUT,
            )

            check_console([
                *guest, "-nic", "none",
                "-display", "none", "-monitor", "none", "-serial", "stdio", "-no-reboot",
            ], args.log, qmp, args.target, bool(args.emucon), args.screenshot)
    except subprocess.CalledProcessError as error:
        print(error.stdout.decode(errors="replace"), file=sys.stderr, end="")
        parser.exit(1, f"Could not create the pTOS boot disk: {error}\n")
    except (OSError, RuntimeError) as error:
        parser.exit(1, f"QEMU smoke test failed: {error}. Serial log: {args.log}\n")

    print(f"pTOS {args.target} guest ran the pt/Term probe. Serial log: {args.log}")


if __name__ == "__main__":
    main()
