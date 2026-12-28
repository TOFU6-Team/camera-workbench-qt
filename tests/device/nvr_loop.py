"""Check the application against a recorder on the loopback interface, with no camera access."""
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile
import threading
from urllib.parse import urlsplit

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "video"))
from loopback import Camera, Session, make_source


class Recorder(Session):
    def consume(self):
        if self.pending.startswith(b"DESCRIBE ") and b"\r\n\r\n" in self.pending:
            target = self.pending.split(b" ", 2)[1].decode()
            url = urlsplit(target)
            self.fourth = url.path.endswith("/502") or "channel=5&" in url.query
            with self.server.guard:
                self.server.requests.append(url.path + ("?" + url.query if url.query else ""))
        return super().consume()

    def send_frame(self):
        if getattr(self, "fourth", False) and self.server.disconnect.exists():
            raise EOFError
        super().send_frame()


def main(binary, output):
    output = Path(output)
    output.mkdir(parents=True, exist_ok=True)
    source = make_source()
    old = re.match(rb"ffmpeg version [nN]?[0-4][.]", subprocess.check_output(["ffmpeg", "-version"]))
    # Exercise a real, wrapping saved-file notification even on hosts with short temp paths.
    prefix = "Recorder archive for the paused playback layout regression " + "long path " * 5
    with tempfile.TemporaryDirectory(prefix=prefix) as root, Camera(source, "normal" if old else "auth") as ok, Camera(source, "denied") as bad:
        ok.requests = []
        ok.disconnect = Path(root) / "disconnect"
        ok.RequestHandlerClass = Recorder
        workers = []
        for srv in (ok, bad):
            t = threading.Thread(target=srv.serve_forever, args=(0.05,))
            t.start()
            workers.append(t)
        try:
            subprocess.run([binary, str(ok.server_address[1]), str(bad.server_address[1]), root,
                            "legacy" if old else "auth"], check=True, timeout=55,
                           env=dict(os.environ, QT_QPA_PLATFORM="offscreen"))
        finally:
            for srv in (ok, bad):
                srv.stop.set()
                srv.shutdown()
            for t in workers:
                t.join()
        if not any("401" in session for session in bad.sessions):
            raise ValueError("the expected rejection did not arrive")
        if not old:
            prefix = "/Streaming/tracks/1201?starttime=20260103T0405"
            first = prefix + "06z&endtime=20260103T040806z"
            if first not in ok.requests or not any(x.startswith(prefix) and x != first for x in ok.requests):
                raise ValueError(("replay or continuation time", ok.requests))
            short = "/Streaming/tracks/701?starttime=20260103T040506z&endtime=20260103T040507z"
            if short not in ok.requests:
                raise ValueError(("one-second replay", ok.requests))
        for channel in (3, 4, 5):
            expected = (f"/Streaming/Channels/{channel}02" if old else
                        f"/cam/realmonitor?channel={channel}&subtype=1&unicast=true&proto=Onvif")
            if expected not in ok.requests:
                raise ValueError(("missing stream", channel, ok.requests))
        captures = sorted(Path(root).glob("*.mp4"), key=lambda p: -p.stat().st_size)
        channels = sorted(p.name.split("-", 1)[0] for p in captures)
        if channels != (["CH05", "CH12"] if old else ["CH05", "CH12", "CH12"]):
            raise ValueError(("recording channels", channels))
        for recording in captures:
            subprocess.run(["ffmpeg", "-nostdin", "-v", "error", "-xerror", "-i", str(recording),
                            "-map", "0:v:0", "-frames:v", "1", "-f", "null", "-"], check=True, timeout=12)
        for png in Path(root).glob("*.png"):
            (output / png.name).write_bytes(png.read_bytes())
        (output / "requests.txt").write_text("\n".join(ok.requests), encoding="utf-8")
        print("NVR passed", sorted(set(ok.requests)), "recorded bytes", captures[0].stat().st_size)


if __name__ == "__main__":
    main(*sys.argv[1:])
