#!/usr/bin/env python3
"""Exercise a Qt camera client against a local synthetic RTSP/TCP stream.

Python 3.9+, ffmpeg (lavfi and libx264), ffprobe. No camera or media files needed.
The test executable uses --check-rtsp and a dynamic port on 127.0.0.1.
"""
import argparse
import base64
import json
import os
from pathlib import Path
import re
import select
import tempfile
import socketserver
import struct
import subprocess
import sys
import threading
import time

FPS = 12
WIDTH, HEIGHT = 640, 360


def make_source():
    raw = subprocess.check_output([
        "ffmpeg", "-nostdin", "-v", "error", "-f", "lavfi", "-i",
        f"testsrc2=size={WIDTH}x{HEIGHT}:rate={FPS}:duration=30",
        "-an", "-pix_fmt", "yuv420p", "-c:v", "libx264", "-preset", "ultrafast",
        "-tune", "zerolatency", "-threads", "2", "-g", str(FPS), "-x264-params",
        "aud=1:repeat-headers=1:scenecut=0:bframes=0:sliced-threads=0",
        "-f", "h264", "pipe:1"
    ], timeout=20)
    frames = []
    params = {}
    for nal in re.split(rb"\x00{2,3}\x01", raw):
        if not nal:
            continue
        kind = nal[0] & 31
        if kind == 9:  # access unit delimiter
            frames.append([])
        if kind in (7, 8):
            params[kind] = base64.b64encode(nal).decode("ascii")
        if frames:
            frames[-1].append(nal)
    if not frames or set(params) != {7, 8}:
        raise ValueError("The encoder did not emit H.264 access units and parameter sets")
    sdp = "\r\n".join([
        "v=0", "o=- 12 1 IN IP4 127.0.0.1", "s=Camera Workbench",
        "c=IN IP4 127.0.0.1", "t=0 0", "a=control:*", "m=video 0 RTP/AVP 96",
        "a=rtpmap:96 H264/90000", f"a=framerate:{FPS}",
        "a=fmtp:96 packetization-mode=1;sprop-parameter-sets=" + params[7] + "," + params[8],
        "a=control:trackID=0", ""
    ]).encode("ascii")
    return frames, sdp


def fragments(nal):
    """RFC 6184 single NAL or FU-A."""
    if len(nal) <= 1200:
        yield nal
        return
    for start in range(1, len(nal), 1198):
        end = min(start + 1198, len(nal))
        flags = (128 if start == 1 else 0) | (64 if end == len(nal) else 0)
        yield bytes([(nal[0] & 224) | 28, (nal[0] & 31) | flags]) + nal[start:end]


class Camera(socketserver.ThreadingTCPServer):
    def __init__(self, source, scenario="normal"):
        self.scenario = scenario
        self.frames, self.sdp = source
        self.stop = threading.Event()
        self.sessions = []
        self.guard = threading.Lock()
        super().__init__(("127.0.0.1", 0), Session)
        self.base = f"rtsp://127.0.0.1:{self.server_address[1]}/camera/"


class Session(socketserver.BaseRequestHandler):
    def handle(self):
        self.request.settimeout(2)
        self.pending = bytearray()
        self.started = None
        self.sequence = 1000
        self.channel = None
        self.audio_channel = None
        self.trace = []
        with self.server.guard:
            self.server.sessions.append(self.trace)
            self.ident = 17000 + len(self.server.sessions)
        try:
            while not self.server.stop.is_set():
                wait = 0.1
                if self.started is not None:
                    dt = self.started + self.index / FPS - time.monotonic()
                    if dt <= 0:
                        if self.index == len(self.server.frames):
                            return
                        self.send_frame()
                        continue
                    wait = min(dt, wait)
                if select.select([self.request], [], [], wait)[0]:
                    block = self.request.recv(16384)
                    if not block:
                        return
                    self.pending.extend(block)
                    if len(self.pending) > 65536:
                        raise ValueError("oversized request")
                    while self.consume():
                        pass
        except (OSError, EOFError):
            # A client may close TCP immediately after sending TEARDOWN.
            return
        except (ValueError, IndexError, KeyError):
            self.trace.append("INVALID")

    def consume(self):
        data = self.pending
        if len(data) < 4:
            return False
        if data[0] == 36:  # interleaved RTCP
            size = 4 + int.from_bytes(data[2:4], "big")
            if len(data) < size:
                return False
            del data[:size]
            return True
        end = data.find(b"\r\n\r\n")
        if end < 0:
            return False
        lines = data[:end].decode("ascii").split("\r\n")
        method = lines[0].split()[0]
        fields = {key.lower(): value.strip() for key, value in
                  (line.split(":", 1) for line in lines[1:])}
        size = int(fields.get("content-length", "0"))
        if size < 0:
            raise ValueError("negative content length")
        if len(data) < end + size + 4:
            return False
        del data[:end + size + 4]
        self.trace.append(method)
        if self.server.scenario == "silent":
            self.server.stop.wait(25)
            raise EOFError
        if self.server.scenario in ("auth", "denied") and method == "DESCRIBE":
            expected = "Basic " + base64.b64encode(b"view@er:stream@check").decode("ascii")
            if self.server.scenario == "denied" or fields.get("authorization") != expected:
                self.trace.append("401")
                response = ["RTSP/1.0 401 Unauthorized", f"CSeq: {int(fields['cseq'])}",
                            'WWW-Authenticate: Basic realm="Local test"', "Content-Length: 0", "", ""]
                self.request.sendall("\r\n".join(response).encode("ascii"))
                return True
            self.trace.append("authorized")
        reply = ["RTSP/1.0 200 OK", f"CSeq: {int(fields['cseq'])}"]
        body = b""
        if method == "OPTIONS":
            reply.append("Public: OPTIONS, DESCRIBE, SETUP, PLAY, GET_PARAMETER, TEARDOWN")
        elif method == "DESCRIBE":
            reply += ["Content-Type: application/sdp", "Content-Base: " + self.server.base]
            body = self.server.sdp
        elif method == "SETUP":
            transport = fields["transport"].lower()
            match = re.search(r"interleaved=(\d+)-(\d+)", transport)
            if not match or "rtp/avp/tcp" not in transport:
                raise ValueError("requires RTSP over TCP")
            if self.server.scenario == "audio" and "trackID=1" in lines[0]:
                self.audio_channel = int(match[1])
                self.trace.append("audio")
            else:
                self.channel = int(match[1])
            reply.append("Transport: RTP/AVP/TCP;unicast;" + match[0])
        elif method == "PLAY":
            if self.channel is None:
                raise ValueError("SETUP required")
            self.index = 0
            self.started = time.monotonic()
            reply += ["Range: npt=0.000-", "RTP-Info: url=" + self.server.base +
                      "trackID=0;seq=1000;rtptime=90000"]
        if self.channel is not None:
            reply.append(f"Session: {self.ident};timeout=60")
        reply += [f"Content-Length: {len(body)}", "", ""]
        self.request.sendall("\r\n".join(reply).encode("ascii") + body)
        if method == "TEARDOWN":
            raise EOFError
        return True

    def send_frame(self):
        parts = [part for nal in self.server.frames[self.index] for part in fragments(nal)]
        timestamp = 90000 + (90000 * self.index // FPS)
        for i, part in enumerate(parts):
            marker = 128 if i + 1 == len(parts) else 0
            header = struct.pack("!BBHBBHII", 36, self.channel, 12 + len(part),
                                 128, 96 | marker, self.sequence, timestamp, self.ident)
            self.request.sendall(header + part)
            self.sequence = (self.sequence + 1) & 65535
        if self.audio_channel is not None:
            # PCMU 0xff represents silence. Send only zeros after decoding.
            start, end = self.index * 8000 // FPS, (self.index + 1) * 8000 // FPS
            header = struct.pack("!BBHBBHII", 36, self.audio_channel, 12 + end - start,
                                 128, 0, 2000 + self.index, 8000 + start, self.ident + 50000)
            self.request.sendall(header + b"\xff" * (end - start))
        self.index += 1


def run_client(binary, folder, scenario="normal", source=None):
    with Camera(source or make_source(), scenario) as server:
        worker = threading.Thread(target=server.serve_forever, args=(0.05,))
        worker.start()
        try:
            env = dict(os.environ, QT_QPA_PLATFORM="offscreen", FFREPORT="file=report-%p-%t.log:level=48",
                       CAMERA_TEST_RTSP_AUTH="1" if scenario in ("auth", "denied") else "0")
            started = time.monotonic()
            status = subprocess.run([str(binary), "--check-rtsp", str(folder),
                                     str(server.server_address[1])], cwd=folder,
                                    env=env, timeout=40, capture_output=True)
            elapsed = time.monotonic() - started
            log = status.stdout + status.stderr
            if any(value in log for value in (b"stream%40check", b"stream@check", b"sample=local")):
                raise RuntimeError("Private fixture data in application log")
            if list(folder.glob("report-*.log")):
                raise RuntimeError("FFmpeg inherited a report file request")
            if scenario in ("denied", "silent"):
                if status.returncode != 5 or not server.sessions or any(folder.iterdir()) or elapsed > 21:
                    raise RuntimeError(f"Bad {scenario} failure state {status.returncode}, {elapsed:.1f} s")
                if scenario == "denied" and not any("401" in s for s in server.sessions):
                    raise RuntimeError("No RTSP authorization challenge")
                print("PASS", scenario, f"({elapsed:.2f} s)", log.decode("utf-8", "replace").strip())
                return
            if status.returncode:
                raise RuntimeError(f"Qt client exited with status {status.returncode}")
            print(log.decode("utf-8", "replace").strip())
        finally:
            server.stop.set()
            server.shutdown()
            worker.join()
    for commands in server.sessions:
        print("RTSP", " -> ".join(commands))
    played = [s for s in server.sessions if "PLAY" in s]
    if scenario == "auth" and any("authorized" not in s or "401" not in s for s in played):
        raise RuntimeError("Missing authorization in RTSP fixture")
    if len(played) != 2 or any(s.count("PLAY") != 1 or "INVALID" in s
                               or not {"DESCRIBE", "SETUP"}.issubset(s) for s in played):
        raise RuntimeError("Expected two RTSP sessions, one for preview and one for recording")


def inspect(folder):
    for ext, codec in [(".jpg", "mjpeg"), (".mp4", "h264")]:
        files = [p for p in folder.iterdir() if p.suffix.lower() == ext]
        if len(files) != 1 or files[0].is_symlink() or not files[0].is_file():
            raise RuntimeError(f"Expected one regular {ext} file")
        path = str(files[0])
        subprocess.run(["ffmpeg", "-nostdin", "-v", "error", "-xerror",
                        "-protocol_whitelist", "file", "-i", path, "-map", "0:v:0",
                        "-f", "null", "-"], check=True, timeout=20)
        result = json.loads(subprocess.check_output([
            "ffprobe", "-v", "error", "-protocol_whitelist", "file", "-count_frames",
            "-select_streams", "v:0", "-show_entries",
            "stream=codec_name,width,height,avg_frame_rate,duration,nb_read_frames",
            "-of", "json", path
        ], timeout=20))
        print("ffprobe", ext, json.dumps(result))
        stream = result["streams"][0]
        if (stream["codec_name"], stream["width"], stream["height"]) != (codec, WIDTH, HEIGHT):
            raise RuntimeError("Unexpected output codec or dimensions")
        minimum = 36 if codec == "h264" else 1
        if int(stream["nb_read_frames"]) < minimum:
            raise RuntimeError("No usable video frames")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("camera_binary", type=Path)
    parser.add_argument("empty_directory", type=Path)
    args = parser.parse_args()
    binary = args.camera_binary.resolve()
    if not binary.is_file() or not os.access(binary, os.X_OK):
        parser.error("Provide a compiled Qt test executable")
    folder = args.empty_directory.resolve()
    folder.mkdir(mode=0o700, parents=True, exist_ok=True)
    if any(folder.iterdir()):
        folder = Path(tempfile.mkdtemp(dir=folder))
    source = make_source()
    run_client(binary, folder, source=source)
    inspect(folder)
    banner = subprocess.check_output(["ffmpeg", "-version"], timeout=10)
    if not re.match(rb"ffmpeg version [nN]?[0-4][.]", banner):
        for scenario in ("auth", "denied", "silent"):
            path = folder / scenario
            path.mkdir()
            run_client(binary, path, scenario, source)
            if scenario == "auth":
                inspect(path)
    print("PASS: loopback RTSP, snapshot and recording")


if __name__ == "__main__":
    try:
        main()
    except (OSError, RuntimeError, ValueError, KeyError, IndexError, subprocess.SubprocessError) as exc:
        print(f"FAIL: {exc}", file=sys.stderr)
        sys.exit(1)
