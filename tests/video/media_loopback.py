"""Check live audio, playback, patrol and segmentation with local video and silent PCMU."""
import os
from pathlib import Path
import subprocess
import sys
import threading

from loopback import Camera, make_source


def run(binary, folder):
    frames, sdp = make_source()
    legacy = b"ffmpeg version 4." in subprocess.check_output(["ffmpeg", "-version"])
    sdp += b"m=audio 0 RTP/AVP 0\r\na=rtpmap:0 PCMU/8000\r\na=control:trackID=1\r\n"
    with Camera((frames, sdp), "audio") as server:
        worker = threading.Thread(target=server.serve_forever, args=(0.05,))
        worker.start()
        try:
            env = dict(os.environ, QT_QPA_PLATFORM="offscreen", SDL_AUDIODRIVER="dummy",
                       SDL_AUDIO_DRIVER="dummy")
            if legacy:
                env["VIDEO_OLD_FFMPEG"] = "1"
            subprocess.run([binary, "--extensions", str(Path(folder).absolute()), server.base],
                           check=True, env=env, timeout=75)
        finally:
            server.stop.set()
            server.shutdown()
            worker.join()
    played = [session for session in server.sessions if "PLAY" in session]
    print("RTSP sessions", played)
    if len(played) != 7 or "INVALID" in sum(played, []):
        raise RuntimeError("Expected seven successful RTSP sessions")
    # Distinguish per-source audio restarts from global volume changes.
    for session in played[:2] + played[3:]:
        if "audio" not in session:
            raise RuntimeError("Missing requested PCMU track")
    # Some legacy RTSP clients cannot filter tracks during SETUP.
    if "audio" in played[2] and not legacy:
        raise RuntimeError("Audio was not disabled during reconnect")


if __name__ == "__main__":
    run(sys.argv[1], sys.argv[2])
