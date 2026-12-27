"""Check the Qt monitor against two synthetic cameras on loopback only."""
import os
import re
import subprocess
import sys
import threading

from loopback import Camera, FPS, make_source


def run(binary):
    frames, sdp = make_source()
    # End the stream twice so the second reconnect can be cancelled in the monitor.
    source = frames[:6 * FPS], sdp
    banner = subprocess.check_output(["ffmpeg", "-version"], timeout=10)
    scenario = "normal" if re.match(rb"ffmpeg version [nN]?[0-4][.]", banner) else "auth"
    with Camera(source, scenario) as feed, Camera(source, "denied") as denied:
        threads = []
        for server in (feed, denied):
            worker = threading.Thread(target=server.serve_forever, args=(0.05,))
            worker.start()
            threads.append(worker)
        try:
            env = dict(os.environ, QT_QPA_PLATFORM="offscreen")
            # On Windows the full sequence can exceed 78 s while stopping console
            # decoders and recorders. Keep all per-action and RTSP assertions.
            subprocess.run([binary, str(feed.server_address[1]), str(denied.server_address[1]), scenario],
                           check=True, timeout=115 if os.name == "nt" else 78, env=env)
        finally:
            for server in (feed, denied):
                server.stop.set()
                server.shutdown()
            for worker in threads:
                worker.join()
    # Initial connection, retry, explicit start, manual recording, encoding resume, final explicit start.
    if len(feed.sessions) != 6 or not all("PLAY" in s for s in feed.sessions):
        raise RuntimeError(f"expected six authorized RTSP connections, saw {feed.sessions}")
    if scenario == "auth" and not all("authorized" in s for s in feed.sessions):
        raise RuntimeError("lost temporary authorization during reconnect")
    if len(denied.sessions) != 1 or "401" not in denied.sessions[0]:
        raise RuntimeError(f"expected one denied session, saw {denied.sessions}")


if __name__ == "__main__":
    run(sys.argv[1])
