#!/usr/bin/env python3
"""Exercise fixed DPF Monitor USB desk commands, never adapter or ECU commands."""
import argparse
import pathlib
import re
import time


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("port", help="Explicit Waveshare port")
    parser.add_argument("--reset", action="store_true", help="Reset the board before checking")
    parser.add_argument("--sound", action="store_true", help="Play one short tone at the saved volume")
    parser.add_argument("--restart-test", action="store_true", help="Save/restart an active DEMO cycle then verify no duplicate interruption")
    parser.add_argument("--observe-seconds", type=int, default=70, help="Observe after checks (default70, range0–300)")
    parser.add_argument("--log", type=pathlib.Path, help="Save a private raw serial log")
    args = parser.parse_args()
    if not 0 <= args.observe_seconds <= 300:
        parser.error("--observe-seconds must be0–300")
    try:
        import serial
        from esptool.reset import HardReset
    except ImportError as error:
        parser.error(f"Activate ESP-IDF's Python environment (pyserial/esptool required): {error}")

    port = serial.Serial(port=None, baudrate=115200, timeout=0.1)
    port.port = args.port
    port.dtr = port.rts = False
    port.open()
    stream = None
    if args.log:
        args.log.parent.mkdir(parents=True, exist_ok=True)
        stream = args.log.open("wb")
    pending = bytearray()
    printed = ("DPF Monitor", "bench:", "dpf_audio:", "Memory ", "ui_preferences:", "internal DMA")
    fatal = ("Failed to allocate priv TX buffer", "Draw bitmap failed", "Guru Meditation", "assert failed", "Stack canary", "Task watchdog got triggered")

    def read_lines():
        chunk = port.read(port.in_waiting or 1)
        if stream:
            stream.write(chunk)
            stream.flush()
        pending.extend(chunk)
        while b"\n" in pending:
            raw, _, remainder = pending.partition(b"\n")
            pending[:] = remainder
            line = raw.decode(errors="replace").strip()
            if any(marker in line for marker in fatal):
                raise RuntimeError(line)
            if any(marker in line for marker in printed):
                print(line, flush=True)
            yield line

    def wait_for(marker, seconds=12):
        deadline = time.monotonic() + seconds
        while time.monotonic() < deadline:
            for line in read_lines():
                if marker in line:
                    return line
        raise RuntimeError(f"Timed out waiting for {marker!r}")

    def command(text, marker):
        port.write((text + "\n").encode("ascii"))
        return wait_for(marker)

    def status():
        line = command("status", "STATUS version=")
        values = dict(re.findall(r"(\w+)=([\w.,]+)", line))
        if values.get("version") != "0.3.0":
            raise RuntimeError("Unexpected firmware; no sound/restart commands will be sent")
        return values

    def wait_active(before):
        deadline = time.monotonic() + 25
        while before.get("pending") != "1" and time.monotonic() < deadline:
            until = time.monotonic() + 1
            while time.monotonic() < until:
                for _ in read_lines():
                    pass
            before = status()
        if before.get("pending") != "1":
            raise RuntimeError("Restart test needs an active automatic DEMO cycle")

    def saved_restart():
        line = command("restart", "SAVE_RESTART committed")
        cut = dict(re.findall(r"(\w+)=([\w.,]+)", line))
        wait_for("USB desk commands:")
        return cut, status()

    try:
        if args.reset:
            HardReset(port, uses_usb=True)()
            wait_for("USB desk commands:")
        before = status()
        command("selftest", "OFFLINE SELFTEST PASS")
        if args.sound:
            if before.get("volume") == "0":
                raise RuntimeError("Saved sound volume is0; use on-screen settings before listening test")
            command("sound", "Speaker tone sent; audibility requires listening")
        if args.restart_test:
            wait_active(before)
            cut, after = saved_restart()
            # The cycle can finish between STATUS and processing restart. Use
            # the authoritative saved state, then retry the new boot's cycle.
            if cut.get("pending") != "1":
                print("DEMO cycle completed before save; retrying a fresh cycle", flush=True)
                wait_active(after)
                cut, after = saved_restart()
            if cut.get("pending") != "1":
                raise RuntimeError("No active cycle was captured; rerun with --reset")
            if int(after["last_id"]) != int(cut["last_id"]) + 1 or after["last_outcome"] != "3":
                raise RuntimeError("Interrupted DEMO history did not restore exactly once")
            for key in ("brightness", "night", "sound", "volume", "tiles"):
                if after[key] != before[key]:
                    raise RuntimeError(f"Saved preference changed during restart: {key}")
            second_cut, again = saved_restart()
            if second_cut.get("pending") != "0":
                raise RuntimeError("New cycle began before inactive restart test; rerun with --reset")
            if again["last_id"] != second_cut["last_id"]:
                raise RuntimeError("Second restart duplicated the interrupted DEMO cycle")
            print("PASS: saved software restart, restored preferences and one interrupted record", flush=True)
        deadline = time.monotonic() + args.observe_seconds
        while time.monotonic() < deadline:
            for _ in read_lines():
                pass
        status()
        print(f"PASS: USB desk tests and {args.observe_seconds}s observation; audible/visual/cold-power checks remain manual", flush=True)
    finally:
        port.close()
        if stream:
            stream.close()


if __name__ == "__main__":
    main()
