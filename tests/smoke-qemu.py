#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only

import argparse
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import time


PROBE_LINE = b"pt/Term AES+MU_IO probe passed"
BOOT_TIMEOUT = 60


def check_console(command, log):
    with log.open("wb") as output, log.open("rb") as console:
        with subprocess.Popen(command, stdin=subprocess.DEVNULL, stdout=output,
                              stderr=subprocess.STDOUT) as guest:
            try:
                deadline = time.monotonic() + BOOT_TIMEOUT
                pending = b""
                while time.monotonic() < deadline:
                    status = guest.poll()
                    lines = (pending + console.read()).split(b"\n")
                    pending = lines.pop()
                    for line in lines:
                        message = line.rstrip(b"\r")
                        if message == PROBE_LINE:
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
    parser = argparse.ArgumentParser(description="Run the ARM AES and MU_IO probe in a pTOS guest.")
    parser.add_argument("ptos", type=Path, help="pTOS checkout with virt-arm.elf built")
    parser.add_argument("package", type=Path, help="staged ARM pt/Term package")
    parser.add_argument("probe", type=Path, help="native TESTAES.PRG executable")
    parser.add_argument("--log", type=Path, default=Path("build/qemu/serial.log"))
    args = parser.parse_args()
    args.log.parent.mkdir(parents=True, exist_ok=True)

    try:
        kernel = args.ptos / "virt-arm.elf"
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
            for filename in ("PTTERM.PRG", "PTTERM.RSC", "PTCALL.APP"):
                shutil.copyfile(args.package / filename, program / filename)
            shutil.copyfile(args.probe, program / "PROBE.TTP")
            # Install the platform runtime on the guest disk, outside the app package.
            gems = disk.parent / "GEMSYS"
            shutil.copytree(args.ptos / "obj/ldso/runtime/GEMSYS", gems)
            subprocess.run(
                ["sh", args.ptos / "tools/mkhdisk.sh", disk, "33554432", auto, program, gems],
                check=True,
                stdout=subprocess.PIPE,
                stderr=subprocess.STDOUT,
            )

            check_console([
                "qemu-system-arm", "-M", "virt,highmem=off", "-cpu", "cortex-a7",
                "-m", "128", "-kernel", kernel,
                "-global", "virtio-mmio.force-legacy=false",
                "-drive", f"if=none,id=hd0,format=raw,file={disk}",
                "-device", "virtio-blk-device,drive=hd0",
                "-device", "virtio-gpu-device", "-nic", "none",
                "-display", "none", "-monitor", "none", "-serial", "stdio", "-no-reboot",
            ], args.log)
    except subprocess.CalledProcessError as error:
        print(error.stdout.decode(errors="replace"), file=sys.stderr, end="")
        parser.exit(1, f"Could not create the pTOS boot disk: {error}\n")
    except (OSError, RuntimeError) as error:
        parser.exit(1, f"QEMU smoke test failed: {error}. Serial log: {args.log}\n")

    print(f"pTOS ARM guest ran the pt/Term probe. Serial log: {args.log}")


if __name__ == "__main__":
    main()
