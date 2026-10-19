#!/usr/bin/env python3
"""Record the emulator's live audio stream (the one the panel page plays) to a WAV file.

  python3 tools/audio_stream_record.py ws://127.0.0.1:8765/ out.wav [--seconds N]

Connects to rs7000_boot's panel WebSocket (--panel-port), asks for audio with {"t":"audio","on":true} and writes every
"RSA1" block it receives until the emulator closes the connection, N seconds pass, or Ctrl-C.  Standard library only
(a minimal RFC 6455 client).  Prints the number of blocks and whether their sequence numbers had gaps (blocks the
emulator skipped because this client fell behind).
"""
import argparse
import base64
import os
import socket
import struct
import sys
import time
import wave
from urllib.parse import urlparse


def ws_connect(url, timeout=10.0):
    u = urlparse(url)
    host, port = u.hostname or "127.0.0.1", u.port or 80
    s = socket.create_connection((host, port), timeout=timeout)
    key = base64.b64encode(os.urandom(16)).decode()
    req = (f"GET {u.path or '/'} HTTP/1.1\r\nHost: {host}:{port}\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n"
           f"Sec-WebSocket-Key: {key}\r\nSec-WebSocket-Version: 13\r\nOrigin: http://127.0.0.1\r\n\r\n")
    s.sendall(req.encode())
    head = b""
    while b"\r\n\r\n" not in head:
        chunk = s.recv(4096)
        if not chunk:
            raise OSError("connection closed during the handshake")
        head += chunk
    status = head.split(b"\r\n", 1)[0]
    if b" 101 " not in status:
        raise OSError("handshake refused: " + status.decode(errors="replace"))
    return s, head.split(b"\r\n\r\n", 1)[1]


def ws_send_text(s, text):
    data = text.encode()
    mask = os.urandom(4)
    hdr = bytes([0x81])
    n = len(data)
    if n < 126:
        hdr += bytes([0x80 | n])
    elif n < 65536:
        hdr += bytes([0x80 | 126]) + struct.pack(">H", n)
    else:
        hdr += bytes([0x80 | 127]) + struct.pack(">Q", n)
    s.sendall(hdr + mask + bytes(b ^ mask[i % 4] for i, b in enumerate(data)))


class Reader:
    def __init__(self, s, buf):
        self.s, self.buf = s, buf

    def need(self, n):
        while len(self.buf) < n:
            chunk = self.s.recv(65536)
            if not chunk:
                raise EOFError
            self.buf += chunk

    def frame(self):
        self.need(2)
        b0, b1 = self.buf[0], self.buf[1]
        n, at = b1 & 0x7F, 2
        if n == 126:
            self.need(4); n = struct.unpack(">H", self.buf[2:4])[0]; at = 4
        elif n == 127:
            self.need(10); n = struct.unpack(">Q", self.buf[2:10])[0]; at = 10
        self.need(at + n)
        payload = self.buf[at:at + n]
        self.buf = self.buf[at + n:]
        return b0 & 0x0F, payload


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("url")
    ap.add_argument("out")
    ap.add_argument("--seconds", type=float, default=0, help="stop after this long (0 = until the emulator closes)")
    a = ap.parse_args()
    s, rest = ws_connect(a.url)
    ws_send_text(s, '{"t":"hello","ui":"audio-recorder","v":1}')
    ws_send_text(s, '{"t":"audio","on":true}')
    r = Reader(s, rest)
    pcm, blocks, gaps, last_seq, rate = [], 0, 0, None, 44100
    t_end = time.time() + a.seconds if a.seconds > 0 else None
    s.settimeout(1.0)
    try:
        while t_end is None or time.time() < t_end:
            try:
                op, payload = r.frame()
            except socket.timeout:
                continue
            if op == 8:
                break
            if op != 2 or len(payload) < 16 or payload[:4] != b"RSA1":
                continue
            rate, ch, seq = struct.unpack("<I", payload[4:8])[0], payload[8], struct.unpack("<I", payload[12:16])[0]
            if ch != 2:
                continue
            if last_seq is not None and seq != last_seq + 1:
                gaps += 1
            last_seq = seq
            pcm.append(payload[16:])
            blocks += 1
    except (EOFError, KeyboardInterrupt, ConnectionError):
        pass
    data = b"".join(pcm)
    with wave.open(a.out, "wb") as w:
        w.setnchannels(2); w.setsampwidth(2); w.setframerate(rate); w.writeframes(data)
    print(f"{blocks} blocks, {len(data) // 4} frames ({len(data) / 4 / rate:.2f} s) -> {a.out}; sequence gaps: {gaps}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
