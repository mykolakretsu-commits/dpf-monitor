#!/usr/bin/env python3
"""Check fixed FIELD_TEST USB commands. No arbitrary BLE/ECU passthrough."""
import argparse
import pathlib
import re
import time
from regen_export import RegenExport


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("port")
    parser.add_argument("--reset", action="store_true")
    parser.add_argument("--bind", action="store_true", help="Explicitly bind the observed saved Vgate GATT report")
    parser.add_argument("--adapter", action="store_true", help="Start actual ATI/ATRV on the bound peer")
    parser.add_argument("--ecu", action="store_true", help="Explicitly start ONE ECU read-only capture near the car")
    parser.add_argument("--live", action="store_true", help="Resume experimental live polling (0.6.0+)")
    parser.add_argument("--export-ecu-report", action="store_true", help="Read the saved ECU report; does not start a capture")
    parser.add_argument("--export-power-log", action="store_true", help="Export lifecycle journal (0.9.20+)")
    parser.add_argument("--export-regen-log", action="store_true", help="Export raw regeneration journal (0.8.4+)")
    parser.add_argument("--reference", choices=("active", "inactive"), help="Annotate USER observation in DPF Monitor; never changes ECU state")
    parser.add_argument("--require-adapter", action="store_true", help="Require an actual ELM identity and valid voltage")
    parser.add_argument("--require-battery", action="store_true", help="Require a real valid AXP2101 percentage (0.6.1+)")
    parser.add_argument("--navigation-test", action="store_true", help="Exercise the same UI navigation APIs through USB")
    parser.add_argument("--restart-test", action="store_true")
    parser.add_argument("--sleep-test", action="store_true", help="Legacy sleep/timer test with USB connected (0.7.0 through 0.9.19)")
    parser.add_argument("--expect-empty-history", action="store_true")
    parser.add_argument("--observe-seconds", type=int, default=70)
    parser.add_argument("--log", type=pathlib.Path)
    args = parser.parse_args()
    if sum((args.ecu, args.adapter, args.live)) > 1 or (args.require_adapter and (args.ecu or args.live)):
        parser.error("Choose adapter testing, a manual ECU capture, or live TEST polling")
    if not 0 <= args.observe_seconds <= 300:
        parser.error("--observe-seconds must be0–300")
    try:
        import serial
        from esptool.reset import HardReset
    except ImportError as error:
        parser.error(f"Activate ESP-IDF Python (pyserial/esptool required): {error}")
    port = serial.Serial(port=None, baudrate=115200, timeout=.1)
    port.port = args.port
    port.dtr = port.rts = False
    port.open()
    stream = None
    if args.log:
        args.log.parent.mkdir(parents=True, exist_ok=True)
        stream = args.log.open("wb")
    pending = bytearray()
    fatal = ("Failed to allocate priv TX buffer", "Draw bitmap failed", "Guru Meditation", "assert failed", "Stack canary", "Task watchdog got triggered")

    def lines():
        chunk = port.read(port.in_waiting or 1)
        if stream:
            stream.write(chunk)
            stream.flush()
        pending.extend(chunk)
        while b"\n" in pending:
            raw, _, tail = pending.partition(b"\n")
            pending[:] = tail
            text = raw.decode(errors="replace").strip()
            if any(marker in text for marker in fatal):
                raise RuntimeError(text)
            if any(marker in text for marker in ("dpf_field:", "field:", "adapter_profile:", "ecu_report:", "dpf_ble:", "dpf_keys:", "field_history:", "regen_raw:", "powerlog:")):
                print(text, flush=True)
            yield text

    def wait(marker, seconds=15):
        deadline = time.monotonic() + seconds
        while time.monotonic() < deadline:
            for text in lines():
                if marker in text:
                    return text
        raise RuntimeError(f"Timed out waiting for {marker!r}")

    def command(text, marker, seconds=15):
        port.write((text + "\n").encode("ascii"))
        return wait(marker, seconds)

    def status():
        line = command("status", "STATUS version=")
        value = dict(re.findall(r"(\w+)=([\w.,]+)", line))
        if value.get("version") not in ("0.4.0", "0.5.0", "0.6.0", "0.6.1", "0.7.0", "0.8.0", "0.8.1", "0.8.2", "0.8.3", "0.8.4", "0.9.0", "0.9.1", "0.9.2", "0.9.3", "0.9.4", "0.9.5", "0.9.6", "0.9.7", "0.9.8", "0.9.9", "0.9.10", "0.9.11", "0.9.12", "0.9.13", "0.9.14", "0.9.15", "0.9.16", "0.9.17", "0.9.18", "0.9.19", "0.9.20", "0.9.21", "0.9.22") or value.get("mode") not in ("FIELD_TEST", "MONITOR"):
            raise RuntimeError("Unexpected firmware; no further commands will be sent")
        if (args.ecu or args.export_ecu_report) and value.get("version") not in ("0.5.0", "0.6.0", "0.6.1", "0.7.0", "0.8.0", "0.8.1", "0.8.2", "0.8.3", "0.8.4", "0.9.0", "0.9.1", "0.9.2", "0.9.3", "0.9.4", "0.9.5", "0.9.6", "0.9.7", "0.9.8", "0.9.9", "0.9.10", "0.9.11", "0.9.12", "0.9.13", "0.9.14", "0.9.15", "0.9.16", "0.9.17", "0.9.18", "0.9.19", "0.9.20", "0.9.21", "0.9.22"):
            raise RuntimeError("ECU capture/report requires0.5.0 or newer; no USB action sent")
        if args.live and value.get("version") not in ("0.6.0", "0.6.1", "0.7.0", "0.8.0", "0.8.1", "0.8.2", "0.8.3", "0.8.4", "0.9.0", "0.9.1", "0.9.2", "0.9.3", "0.9.4", "0.9.5", "0.9.6", "0.9.7", "0.9.8", "0.9.9", "0.9.10", "0.9.11", "0.9.12", "0.9.13", "0.9.14", "0.9.15", "0.9.16", "0.9.17", "0.9.18", "0.9.19", "0.9.20", "0.9.21", "0.9.22"):
            raise RuntimeError("Live TEST requires0.6.0+; no USB action sent")
        if args.require_battery and (value.get("version") not in ("0.6.1", "0.7.0", "0.8.0", "0.8.1", "0.8.2", "0.8.3", "0.8.4", "0.9.0", "0.9.1", "0.9.2", "0.9.3", "0.9.4", "0.9.5", "0.9.6", "0.9.7", "0.9.8", "0.9.9", "0.9.10", "0.9.11", "0.9.12", "0.9.13", "0.9.14", "0.9.15", "0.9.16", "0.9.17", "0.9.18", "0.9.19", "0.9.20", "0.9.21", "0.9.22") or
                value.get("battery_available") != "1" or not 0 <= int(value.get("battery_percent", "-1")) <= 100):
            raise RuntimeError("Real battery percentage unavailable; inspect the on-device Battery explanation")
        if args.sleep_test and value.get("version") in ("0.9.20", "0.9.21", "0.9.22"):
            raise RuntimeError("This firmware parks until a new USB power edge or KEY3. See docs/auto-sleep.md.")
        if args.sleep_test and value.get("version") not in ("0.7.0", "0.8.0", "0.8.1", "0.8.2", "0.8.3", "0.8.4", "0.9.0", "0.9.1", "0.9.2", "0.9.3", "0.9.4", "0.9.5", "0.9.6", "0.9.7", "0.9.8", "0.9.9", "0.9.10", "0.9.11", "0.9.12", "0.9.13", "0.9.14", "0.9.15", "0.9.16", "0.9.17", "0.9.18", "0.9.19", "0.9.20", "0.9.21", "0.9.22"):
            raise RuntimeError("Sleep test requires0.7.0; no USB action sent")
        if args.expect_empty_history and (value["history"] != "0" or value["pending"] != "0"):
            raise RuntimeError("Unexpected history/pending data in initially unconfigured field build")
        if (args.export_regen_log or args.reference) and value.get("version") not in ("0.8.4", "0.9.0", "0.9.1", "0.9.2", "0.9.3", "0.9.4", "0.9.5", "0.9.6", "0.9.7", "0.9.8", "0.9.9", "0.9.10", "0.9.11", "0.9.12", "0.9.13", "0.9.14", "0.9.15", "0.9.16", "0.9.17", "0.9.18", "0.9.19", "0.9.20", "0.9.21", "0.9.22"):
            raise RuntimeError("Raw journal commands require0.8.4; no USB action sent")
        return value

    try:
        if args.reset:
            HardReset(port, uses_usb=True)()
            wait("USB field commands:")
        before = status()
        if args.reference:
            command("ref_" + args.reference, "REGEN_REFERENCE ")
        if args.export_ecu_report and not (args.ecu or args.live):
            if before.get("ecu_saved") != "1":
                raise RuntimeError("No saved ECU report; run ECU TEST near the vehicle first")
            command("report", "SAVED_ECU_REPORT_END")
        if args.export_power_log:
            command("powerlog", "POWER_LOG_END", seconds=25)
        if args.bind:
            response = command("bind", "ADAPTER_BIND ")
            if "ADAPTER_BIND SAVED" not in response:
                raise RuntimeError("Binding the observed report failed; inspect the on-device error")
        if args.navigation_test:
            command("next", "NAV source=USB")
            advanced = status()
            if before["version"] in ("0.9.17", "0.9.18", "0.9.19", "0.9.20", "0.9.21", "0.9.22"):
                order = ("0", "3", "1", "2")
            elif before["version"] == "0.9.16":
                order = ("0", "1", "2", "3")
            else:
                order = ("0", "1", "2")
            if advanced["screen"] != order[(order.index(before["screen"]) + 1) % len(order)]:
                raise RuntimeError("Next-screen action failed")
            command("prev", "NAV source=USB")
            if status()["screen"] != before["screen"]:
                raise RuntimeError("Previous-screen action failed")
            command("settings", "NAV source=USB")
            command("settings", "NAV source=USB")
            print("PASS: actual UI next/previous/settings methods (USB path)", flush=True)
        if args.restart_test:
            command("restart", "SAVE_RESTART committed")
            wait("USB field commands:")
            after = status()
            for key in ("history", "pending", "brightness", "night", "sound", "volume", "tiles"):
                if before[key] != after[key]:
                    raise RuntimeError(f"Saved field state changed: {key}")
            if before.get("sound_style") != after.get("sound_style"):
                raise RuntimeError("Saved sound style changed")
            print("PASS: saved field restart; settings preserved and no demo history imported", flush=True)
        if args.sleep_test:
            saved = status()
            command("sleep", "SLEEP_ENTER mode=LIGHT")
            direct_wake = False
            try:
                wait("SLEEP_WAKE reason=USB", seconds=4)
                direct_wake = True
                wait("USB field commands:")
            except (serial.SerialException, RuntimeError) as error:
                if isinstance(error, RuntimeError) and not str(error).startswith("Timed out waiting for"):
                    raise
                direct_wake = False
                # ESP32-S3 USJ can lose enumeration during Light-sleep. Reopen
                # the host transport, without issuing a reset command. macOS
                # may itself cause USB_UART_CHIP_RESET; retained RTC evidence
                # must prove the actual timer wake/USB decision happened first.
                port.close()
                pending.clear()
                deadline = time.monotonic() + 10
                while True:
                    try:
                        port.open()
                        break
                    except serial.SerialException:
                        if time.monotonic() >= deadline:
                            raise
                        time.sleep(.2)
                trace = wait("SLEEP_TRACE phase=", seconds=15)
                values = dict(re.findall(r"(\w+)=(\d+)", trace))
                if values.get("phase") != "4" or values.get("usb") != "2" or values.get("cause") != "4" or \
                        int(values.get("cycles", "0")) < 1 or not 500 <= int(values.get("elapsed_ms", "0")) <= 5000:
                    raise RuntimeError("RTC trace does not prove a real timer sleep and USB wake decision")
                wait("USB field commands:")
            after = status()
            for key in ("history", "pending", "brightness", "night", "sound", "volume", "tiles", "profile"):
                if saved[key] != after[key]:
                    raise RuntimeError(f"Saved state changed across actual sleep: {key}")
            if saved.get("sound_style") != after.get("sound_style"):
                raise RuntimeError("Saved sound style changed across actual sleep")
            if after.get("screen") != "0" or after.get("usb") != "1":
                raise RuntimeError("Sleep wake did not restore the USB-powered Dashboard")
            print("PASS: actual Light-sleep, USB wake, Dashboard restart and NVS preservation" if direct_wake else
                  "PASS: RTC proves actual Light-sleep/timer/USB wake; host USB transport reopened; NVS preserved", flush=True)
        if args.adapter:
            port.write(b"adapter\n")
        if args.ecu:
            port.write(b"ecu\n")
        if args.live:
            port.write(b"live\n")
        deadline = time.monotonic() + args.observe_seconds
        while time.monotonic() < deadline:
            for _ in lines():
                pass
        if args.export_ecu_report and (args.ecu or args.live):
            # Export after this explicit run, on the same USB connection. A
            # reopen can reset native USB and let auto-preflight save another report.
            command("report", "SAVED_ECU_REPORT_END")
        if args.export_regen_log:
            export = RegenExport()
            port.write(b"trace\n")
            export_deadline = time.monotonic() + 60
            while not export.complete and time.monotonic() < export_deadline:
                for row in lines():
                    if export.feed(row):
                        break
            result = export.result()
            print(f"PASS: complete raw journal export, {result['record_count']} rows; status meanings unverified", flush=True)
        final = status()
        if args.require_adapter and (final.get("elm") != "5" or final.get("voltage_available") != "1"):
            raise RuntimeError("Actual ELM identity/voltage not validated; check adapter power/range and saved result")
        print(f"PASS: FIELD_TEST USB checks and {args.observe_seconds}s observation", flush=True)
        print("Live TEST decoding needs comparison with reference DPF readings." if final.get("version") in ("0.6.0", "0.6.1", "0.7.0", "0.8.0", "0.8.1", "0.8.2", "0.8.3", "0.8.4", "0.9.0", "0.9.1", "0.9.2", "0.9.3", "0.9.4", "0.9.5", "0.9.6", "0.9.7", "0.9.8", "0.9.9", "0.9.10", "0.9.11", "0.9.12", "0.9.13", "0.9.14", "0.9.15", "0.9.16", "0.9.17", "0.9.18", "0.9.19", "0.9.20", "0.9.21", "0.9.22") else
              "DPF parameters remain unavailable until actual ECU mapping is validated.", flush=True)
    finally:
        port.close()
        if stream:
            stream.close()


if __name__ == "__main__":
    main()
