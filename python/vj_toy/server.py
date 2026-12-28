#!/usr/bin/env python3
"""
OpenLoops VJ Toy - Local SSE telemetry bridge and static web server.

Streams live OpenLoops Studio telemetry (MIDI active notes, detected chords,
beat/bar phase, and mixer channel peaks) over Server-Sent Events (/events) to
the bundled Three.js auto-VJ and live-coding canvas.

When OpenLoops Studio is not running (or --demo is passed), automatically
synthesizes musical demo telemetry so users can explore presets and live-code
visuals immediately with zero external dependencies.
"""

from __future__ import annotations

import argparse
from http import HTTPStatus
from http.server import SimpleHTTPRequestHandler, ThreadingHTTPServer
import json
import math
import os
import sys
import threading
import time
import urllib.parse
import webbrowser
from typing import Any

_VJ_DIR = os.path.dirname(os.path.realpath(__file__))
_PYTHON_DIR = os.path.dirname(_VJ_DIR)
if _PYTHON_DIR not in sys.path:
    sys.path.insert(0, _PYTHON_DIR)

from openloops import RpcError, Studio  # noqa: E402


_DEMO_PROGRESSION = [
    ("Fm7", 5, "min7", [53, 56, 60, 63], [41]),
    ("Dbmaj7", 1, "maj7", [49, 53, 56, 60], [37]),
    ("Abmaj7", 8, "maj7", [56, 60, 63, 67], [44]),
    ("Eb7", 3, "dom7", [51, 55, 58, 61], [39]),
]

_DEMO_ARP = [60, 63, 65, 67, 70, 72, 70, 67]


def synthesize_demo_telemetry(now: float, bpm: float = 124.0) -> dict[str, Any]:
    """Generate realistic musical telemetry when OpenLoops is not connected."""
    beats_per_sec = bpm / 60.0
    total_beats = now * beats_per_sec
    beat_idx = int(total_beats)
    bar = (beat_idx // 4) + 1
    beat = (beat_idx % 4) + 1
    beat_phase = total_beats - math.floor(total_beats)
    bar_phase = ((beat - 1) + beat_phase) / 4.0
    tick = int(total_beats * 48)

    prog_idx = (bar - 1) % len(_DEMO_PROGRESSION)
    chord_name, chord_root, chord_qual, pad_notes, bass_notes = _DEMO_PROGRESSION[prog_idx]

    # Trigger an arp note on 16th-note subdivisions
    sixteenth = int(total_beats * 4)
    arp_note = _DEMO_ARP[sixteenth % len(_DEMO_ARP)] + ((chord_root - 5) % 12 - 6 if sixteenth % 8 == 7 else 0)
    arp_gate = (total_beats * 4 - math.floor(total_beats * 4)) < 0.55
    lead_notes = [max(48, min(84, arp_note))] if arp_gate else []

    kick_env = math.exp(-beat_phase * 7.5)
    snare_env = math.exp(-beat_phase * 6.0) if beat in (2, 4) else 0.0
    hat_phase = (total_beats * 2.0) % 1.0
    hat_env = math.exp(-hat_phase * 10.0) * 0.45
    bass_env = 0.25 + 0.55 * math.exp(-((total_beats * 2.0) % 1.0) * 4.0)
    pad_env = 0.30 + 0.18 * (0.5 + 0.5 * math.sin(now * 1.1))
    lead_env = (0.65 * math.exp(-((total_beats * 4.0) % 1.0) * 5.0)) if arp_gate else 0.08

    master_l = min(1.0, 0.22 + 0.52 * kick_env + 0.22 * snare_env + 0.16 * lead_env)
    master_r = min(1.0, 0.22 + 0.50 * kick_env + 0.25 * snare_env + 0.18 * pad_env)

    all_notes = sorted(set(bass_notes + pad_notes + lead_notes))

    return {
        "connected": False,
        "demo": True,
        "bpm": bpm,
        "is_playing": True,
        "tick": tick,
        "bar": bar,
        "beat": beat,
        "beat_phase": round(beat_phase, 4),
        "bar_phase": round(bar_phase, 4),
        "global_active_notes": all_notes,
        "global_chord": chord_name,
        "global_chord_root": chord_root,
        "global_chord_quality": chord_qual,
        "tracks": [
            {
                "name": "Bass",
                "scope": "song",
                "active_notes": bass_notes,
                "last_root_key": bass_notes[0],
                "chord": "",
                "chord_root": -1,
                "chord_quality": "",
            },
            {
                "name": "Chords",
                "scope": "song",
                "active_notes": pad_notes,
                "last_root_key": pad_notes[0],
                "chord": chord_name,
                "chord_root": chord_root,
                "chord_quality": chord_qual,
            },
            {
                "name": "Lead",
                "scope": "song",
                "active_notes": lead_notes,
                "last_root_key": lead_notes[0] if lead_notes else -1,
                "chord": "",
                "chord_root": -1,
                "chord_quality": "",
            },
        ],
        "mixer_peaks": [
            {"index": 0, "name": "Master", "peak_l": round(master_l, 4), "peak_r": round(master_r, 4), "muted": False},
            {"index": 1, "name": "Drums", "peak_l": round(min(1.0, kick_env + 0.5 * snare_env + hat_env), 4),
             "peak_r": round(min(1.0, kick_env + 0.55 * snare_env + hat_env), 4), "muted": False},
            {"index": 2, "name": "Bass", "peak_l": round(bass_env, 4), "peak_r": round(bass_env * 0.96, 4), "muted": False},
            {"index": 3, "name": "Chords", "peak_l": round(pad_env, 4), "peak_r": round(pad_env * 1.05, 4), "muted": False},
            {"index": 4, "name": "Lead", "peak_l": round(lead_env, 4), "peak_r": round(lead_env * 0.9, 4), "muted": False},
        ],
    }


class TelemetryHub:
    """Polls OpenLoops RPC on one background thread and fans out frames to SSE clients."""

    def __init__(self, *, socket_path: str | None = None, fps: float = 30.0, force_demo: bool = False) -> None:
        self.socket_path = socket_path
        self.fps = max(5.0, min(60.0, float(fps)))
        self.force_demo = force_demo
        self._lock = threading.Lock()
        self._cond = threading.Condition(self._lock)
        self._start_time: float = time.monotonic()
        self._latest: dict[str, Any] = synthesize_demo_telemetry(0.0)
        self._seq: int = 0
        self._stop = threading.Event()
        self._studio: Studio | None = None
        self._last_connect_attempt: float = 0.0
        self._thread = threading.Thread(target=self._run, name="openloops-vj-poller", daemon=True)

    def start(self) -> None:
        self._thread.start()

    def stop(self) -> None:
        self._stop.set()
        with self._cond:
            self._cond.notify_all()
        self._close_studio()

    def _close_studio(self) -> None:
        if self._studio is not None:
            try:
                self._studio.close()
            except Exception:
                pass
            self._studio = None

    def _poll_once(self, now: float) -> dict[str, Any]:
        demo_t = max(0.0, now - self._start_time)
        if self.force_demo:
            return synthesize_demo_telemetry(demo_t)

        if self._studio is None:
            if now - self._last_connect_attempt >= 1.5:
                self._last_connect_attempt = now
                try:
                    st = Studio(socket_name=self.socket_path, timeout=0.4)
                    st.connect()
                    self._studio = st
                except Exception:
                    self._studio = None

        if self._studio is not None:
            try:
                data = self._studio.telemetry(active_only=False)
                data["connected"] = True
                data["demo"] = False
                return data
            except (RpcError, OSError, ValueError):
                self._close_studio()

        return synthesize_demo_telemetry(demo_t)

    def _run(self) -> None:
        period = 1.0 / self.fps
        while not self._stop.is_set():
            t0 = time.monotonic()
            frame = self._poll_once(t0)
            with self._cond:
                self._latest = frame
                self._seq += 1
                self._cond.notify_all()
            elapsed = time.monotonic() - t0
            sleep_time = period - elapsed
            if sleep_time > 0:
                self._stop.wait(sleep_time)

    def snapshot(self) -> dict[str, Any]:
        with self._lock:
            return dict(self._latest)

    def wait_next(self, last_seq: int, timeout: float = 1.0) -> tuple[int, dict[str, Any]]:
        with self._cond:
            if self._seq == last_seq and not self._stop.is_set():
                self._cond.wait(timeout=timeout)
            return self._seq, self._latest


def _make_handler(hub: TelemetryHub):
    class VjRequestHandler(SimpleHTTPRequestHandler):
        def __init__(self, *args, **kwargs):
            super().__init__(*args, directory=_VJ_DIR, **kwargs)

        def log_message(self, format: str, *args) -> None:
            # Keep terminal output quiet unless debugging
            return

        def end_headers(self) -> None:
            self.send_header("Cache-Control", "no-store")
            super().end_headers()

        def do_GET(self) -> None:
            parsed = urllib.parse.urlsplit(self.path)
            if parsed.path == "/events":
                self._handle_sse()
                return
            if parsed.path == "/api/state":
                payload = json.dumps(hub.snapshot()).encode("utf-8")
                self.send_response(HTTPStatus.OK)
                self.send_header("Content-Type", "application/json; charset=utf-8")
                self.send_header("Content-Length", str(len(payload)))
                self.end_headers()
                self.wfile.write(payload)
                return
            if parsed.path == "/":
                self.path = "/index.html"
            super().do_GET()

        def _handle_sse(self) -> None:
            self.send_response(HTTPStatus.OK)
            self.send_header("Content-Type", "text/event-stream; charset=utf-8")
            self.send_header("Cache-Control", "no-cache")
            self.send_header("Connection", "keep-alive")
            self.end_headers()

            seq = -1
            try:
                while not hub._stop.is_set():
                    seq, frame = hub.wait_next(seq, timeout=1.0)
                    msg = f"data: {json.dumps(frame, separators=(',', ':'))}\n\n".encode("utf-8")
                    self.wfile.write(msg)
                    self.wfile.flush()
            except (BrokenPipeError, ConnectionResetError, OSError):
                return

    return VjRequestHandler


def run_server(
    *,
    host: str = "127.0.0.1",
    port: int = 8787,
    fps: float = 30.0,
    socket_path: str | None = None,
    force_demo: bool = False,
    open_browser: bool = True,
) -> int:
    hub = TelemetryHub(socket_path=socket_path, fps=fps, force_demo=force_demo)
    hub.start()

    server = ThreadingHTTPServer((host, port), _make_handler(hub))
    server.daemon_threads = True
    actual_port = server.server_address[1]
    url = f"http://{host}:{actual_port}/"

    mode = "DEMO mode (synthesized music telemetry)" if force_demo else "LIVE mode (auto-connects to OpenLoops RPC, falls back to Demo)"
    print(f"OpenLoops VJ Toy running at {url}")
    print(f"  Telemetry: {mode} @ {hub.fps:.0f} Hz")
    print("  Shortcuts: [1-4] presets  [Ctrl+E] live-code  [H] hide HUD  [F] fullscreen  [Ctrl+C] quit")

    if open_browser:
        threading.Timer(0.35, lambda: webbrowser.open(url)).start()

    try:
        server.serve_forever()
    except KeyboardInterrupt:
        print("\nStopping OpenLoops VJ Toy...")
    finally:
        hub.stop()
        server.server_close()
    return 0


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description="OpenLoops Studio Three.js Auto-VJ & Live-Coding Toy")
    parser.add_argument("--host", default="127.0.0.1", help="Bind host (default: 127.0.0.1)")
    parser.add_argument("--port", type=int, default=8787, help="Bind port (default: 8787)")
    parser.add_argument("--fps", type=float, default=30.0, help="Telemetry poll rate in Hz (default: 30)")
    parser.add_argument("--socket", default=None, help="Explicit OpenLoops RPC Unix socket path")
    parser.add_argument("--demo", action="store_true", help="Force built-in Demo Mode telemetry")
    parser.add_argument("--no-browser", action="store_true", help="Do not automatically open the browser")
    args = parser.parse_args(argv)
    return run_server(
        host=args.host,
        port=args.port,
        fps=args.fps,
        socket_path=args.socket,
        force_demo=args.demo,
        open_browser=not args.no_browser,
    )


if __name__ == "__main__":
    raise SystemExit(main())
