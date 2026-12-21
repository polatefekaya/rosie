"""Background streams connecting to Voxtype's status CLI, audio.sock IPC, and pause state."""

import collections
import json
import math
import os
import re
import socket
import struct
import subprocess
import threading
import time

RUNTIME_DIR = os.environ.get("XDG_RUNTIME_DIR") or f"/run/user/{os.getuid()}"
VOXTYPE_DIR = os.path.join(RUNTIME_DIR, "voxtype")
AUDIO_SOCK_PATH = os.path.join(VOXTYPE_DIR, "audio.sock")
LAST_TEXT_PATH = os.path.join(VOXTYPE_DIR, "last_text")
LAST_NOTICE_PATH = os.path.join(VOXTYPE_DIR, "last_notice.json")
PAUSED_FLAG_PATH = os.path.join(VOXTYPE_DIR, "paused")
PAUSE_BUFFER_PATH = os.path.join(VOXTYPE_DIR, "pause_buffer.txt")
VOXTYPE_CONF_PATH = os.path.expanduser("~/.config/voxtype/config.toml")


def file_mtime(path: str) -> float:
    try:
        return os.path.getmtime(path)
    except OSError:
        return 0.0


def read_text_file(path: str) -> str:
    try:
        with open(path, "r", encoding="utf-8") as f:
            return f.read().strip()
    except OSError:
        return ""


def is_paused() -> bool:
    return os.path.exists(PAUSED_FLAG_PATH)


def load_max_duration_secs(path: str = VOXTYPE_CONF_PATH) -> int:
    try:
        with open(path, "r", encoding="utf-8") as f:
            match = re.search(r"^\s*max_duration_secs\s*=\s*(\d+)", f.read(), re.MULTILINE)
            if match:
                return int(match.group(1))
    except OSError:
        pass
    return 180


class AudioStreamState:
    """Thread-safe ring buffer of normalized mic amplitudes from Voxtype's audio.sock."""

    def __init__(self, num_bars: int = 26):
        self.num_bars = num_bars
        self._lock = threading.Lock()
        self._levels = collections.deque([0.0] * num_bars, maxlen=num_bars)
        self._db = -90.0

    def reset(self) -> None:
        with self._lock:
            self._levels = collections.deque([0.0] * self.num_bars, maxlen=self.num_bars)
            self._db = -90.0

    def push_frame(self, lo: float, hi: float, db: float) -> None:
        db_norm = max(0.0, min(1.0, (db + 56.0) / 48.0))
        amp = max(abs(lo), abs(hi))
        amp_norm = max(0.0, min(1.0, math.pow(amp * 4.4, 0.62)))
        level = max(db_norm * 0.85, amp_norm)
        with self._lock:
            self._levels.append(level)
            self._db = db

    def snapshot(self) -> tuple[list[float], float]:
        with self._lock:
            return list(self._levels), self._db


def start_status_follower(on_state) -> threading.Thread:
    """Stream `voxtype status --follow --format json` events in a daemon thread."""

    def _run():
        while True:
            try:
                proc = subprocess.Popen(
                    ["voxtype", "status", "--follow", "--format", "json"],
                    stdout=subprocess.PIPE,
                    stderr=subprocess.DEVNULL,
                    text=True,
                    bufsize=1,
                )
                assert proc.stdout is not None
                for line in proc.stdout:
                    line = line.strip()
                    if not line:
                        continue
                    try:
                        data = json.loads(line)
                    except json.JSONDecodeError:
                        continue
                    state = data.get("alt") or data.get("class") or "idle"
                    on_state(state)
                proc.wait()
            except Exception:
                pass
            time.sleep(1.5)

    thread = threading.Thread(target=_run, daemon=True)
    thread.start()
    return thread


def start_audio_follower(audio_state: AudioStreamState, sock_path: str = AUDIO_SOCK_PATH) -> threading.Thread:
    """Connect to Voxtype's 16-byte `<Ifff` audio frame Unix socket."""

    def _run():
        while True:
            sock = None
            try:
                if not os.path.exists(sock_path):
                    time.sleep(0.5)
                    continue
                sock = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
                sock.settimeout(2.0)
                sock.connect(sock_path)
                buf = b""
                while True:
                    try:
                        chunk = sock.recv(4096)
                    except socket.timeout:
                        continue
                    if not chunk:
                        break
                    buf += chunk
                    while len(buf) >= 16:
                        _seq, lo, hi, db = struct.unpack("<Ifff", buf[:16])
                        buf = buf[16:]
                        audio_state.push_frame(lo, hi, db)
            except Exception:
                pass
            finally:
                if sock is not None:
                    try:
                        sock.close()
                    except OSError:
                        pass
            time.sleep(1.0)

    thread = threading.Thread(target=_run, daemon=True)
    thread.start()
    return thread
