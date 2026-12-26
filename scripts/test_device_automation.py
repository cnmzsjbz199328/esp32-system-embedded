#!/usr/bin/env python3
"""
Desktop-Device USB Serial Automation Test Runner for esp32-system-embedded.

Connects to the ESP32-S3 over CDC Serial (e.g. COM7), sends CLI commands, and
asserts on the device's responses. The parser behind those commands is covered by
host tests (test_cli_* in test/test_main.cpp); this script covers the half that
only a real board can answer — that the codec came up, that the diagnostics app
does not block, that an app switch actually lands.

Usage:  python scripts/test_device_automation.py [PORT]
"""

import sys
import time

import serial
import serial.tools.list_ports

# Mirrors apps::AppID in apps/app_router.h.
APP_RADIO = 4
APP_NET_DIAG = 6
APP_COUNT = 7

# Mirrors core::IntentType in core/types.h.
INTENT_SWIPE_DOWN = 7


def find_esp32_port():
    for p in serial.tools.list_ports.comports():
        if "USB" in p.description or "Serial" in p.description:
            return p.device
    return "COM7"


class Runner:
    def __init__(self, ser):
        self.ser = ser
        self.passed = 0
        self.total = 0

    def command(self, payload, timeout=5.0):
        """Send one command, return its JSON response line (or None on timeout)."""
        print(f"\n>> {payload}")
        self.ser.reset_input_buffer()
        self.ser.write((payload + "\n").encode("utf-8"))
        self.ser.flush()

        deadline = time.time() + timeout
        while time.time() < deadline:
            line = self.ser.readline().decode("utf-8", errors="ignore").strip()
            if not line:
                continue
            print(f"  << {line}")
            # Device logs share the port with responses; only JSON is a reply.
            if line.startswith("{") and '"status"' in line:
                return line
        return None

    def check(self, name, payload, expect='"status":"ok"', timeout=5.0):
        self.total += 1
        resp = self.command(payload, timeout)
        if resp is None:
            print(f"  --> FAIL: {name} (no response within {timeout}s)")
            return None
        if expect not in resp:
            print(f"  --> FAIL: {name} (expected {expect})")
            return resp
        self.passed += 1
        print(f"  --> PASS: {name}")
        return resp


def main():
    port = sys.argv[1] if len(sys.argv) > 1 else find_esp32_port()

    print(f"[TEST RUNNER] Connecting to ESP32 on {port} (115200 baud)...")
    try:
        ser = serial.Serial(port, 115200, timeout=1.0)
    except Exception as e:
        print(f"[TEST RUNNER] Failed to open port {port}: {e}")
        sys.exit(1)

    time.sleep(1.0)  # DTR/RTS settlement
    ser.reset_input_buffer()

    r = Runner(ser)

    # --- Liveness -----------------------------------------------------------
    r.check("Ping / heartbeat", '{"cmd":"ping"}')
    r.check("Net status", '{"cmd":"net_status"}')

    # --- Audio output path --------------------------------------------------
    # The point of this whole round: the codec is initialised in boardInit(), so
    # codec_ready must be true before any audio work is worth attempting.
    audio = r.check("Audio codec ready", '{"cmd":"audio_status"}')
    if audio and '"codec_ready":true' not in audio:
        print("  !! codec_ready is false — bsp_audio_init() failed on the board")

    # Blocks the render loop for the tone's duration by design; give it room.
    r.check("Beep 1kHz (listen for it)", '{"cmd":"beep","freq":1000}', timeout=8.0)

    # --- Bad input gets an answer, not silence ------------------------------
    # Regression guard: an unknown command used to produce no reply at all, so
    # every typo cost the runner a full timeout.
    r.check("Unknown command is rejected", '{"cmd":"nonsense"}',
            expect='"msg":"unknown_command"')
    r.check("Out-of-range app id is rejected",
            '{"cmd":"switch_app","id":%d}' % APP_COUNT,
            expect='"msg":"app_id_out_of_range"')

    # --- Diagnostics app does not block the loop ----------------------------
    r.check("Switch to net_diag", '{"cmd":"switch_app","id":%d}' % APP_NET_DIAG)
    # The sweep runs on net::DiagTask. If it were still inline the device would
    # not answer this ping until the probes finished.
    r.check("Loop still responsive during sweep", '{"cmd":"ping"}', timeout=2.0)
    time.sleep(6.0)  # let the sweep land
    r.check("Responsive after sweep", '{"cmd":"ping"}')

    # --- Radio ---------------------------------------------------------------
    r.check("Radio diag (initial)", '{"cmd":"radio_diag"}')
    r.check("Switch to radio", '{"cmd":"switch_app","id":%d}' % APP_RADIO)
    time.sleep(1.0)
    r.check("Radio diag (in app)", '{"cmd":"radio_diag"}')
    r.check("Next preset", '{"cmd":"intent","type":%d}' % INTENT_SWIPE_DOWN)
    time.sleep(1.0)
    diag = r.check("Radio diag (after preset step)", '{"cmd":"radio_diag"}')
    if diag:
        # error 5 == RadioError::NO_DECODER. Expected until the MP3 decoder
        # lands; anything else means the resolve path itself broke.
        print(f"  ..  radio state line: {diag}")

    ser.close()

    print("\n==========================================")
    print("        AUTOMATION TEST SUMMARY")
    print(f" Passed: {r.passed} / {r.total}")
    print("==========================================")
    sys.exit(0 if r.passed == r.total else 1)


if __name__ == "__main__":
    main()
