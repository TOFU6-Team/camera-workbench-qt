"""Run 20 local integration cases against the CMake camera executable."""

import argparse
import os
import hashlib
import json
from pathlib import Path
import secrets
import signal
import socket
import subprocess
import sys
import tempfile

from fixture import CASES, HOST, PORT, check, serve



VERSION = ["2.1.4.0", "SWB0002", "ALG0003", "DEV0004"]


def verify(case, exit_code, stdout):
    if case == "cancel":
        check(exit_code == 130 and not stdout.strip(), "expected cancellation without a result")
        return

    data = json.loads(stdout)
    check(isinstance(data, dict), "expected one JSON object")
    check(data.get("ip") == HOST, "unexpected device")
    check(data.get("loggedIn") is (case == "login"), "unexpected login state")
    check(bool(data.get("timestamp")), "missing timestamp")

    failed = case in ("denied", "rejected", "closed", "partial", "timeout")
    partial = case in ("limited", "badxor", "badmodel", "malformed", "model_timeout")
    check(exit_code == (1 if failed else 3 if partial else 0), "unexpected exit code")
    check(data.get("full") is (not failed and not partial), "unexpected completeness")

    missing_version = failed or case in ("badxor", "malformed")
    missing_model = failed or case in ("limited", "badmodel", "model_timeout")
    if missing_version:
        check(data.get("versions") is None and data.get("algorithmVersion") is None,
              "version data must not be reused")
    else:
        expected = VERSION.copy()
        if case == "empty":
            expected = ["（空）"] * 4
        if case == "utf8":
            expected[2] = "UTF-8 无法解码"
        if case == "nul":
            expected[2] = "AX"
        check(data.get("versions") == expected, "wrong version fields or order")
        check(data.get("algorithmVersion") == expected[2], "wrong algorithm version")

    if missing_model:
        for field in ("combination", "modelText", "bandText"):
            check(data.get(field) is None, "model data must not be reused")
    else:
        unknown = case == "unknown"
        check(data.get("combination") == (0xfe if unknown else 0x25), "wrong combination")
        check(("未知" if unknown else "无人机") in data.get("modelText", ""), "wrong model")
        check(("15" if unknown else "融合") in data.get("bandText", ""), "wrong band")

    if case == "denied":
        check("03" in data.get("issue", ""), "login denial was not reported")
        return
    check(not data.get("issue"), "unexpected connection error")
    expected_errors = {
        "limited": (None, "07"),
        "rejected": ("03", "03"),
        "badxor": ("校验", None),
        "badmodel": (None, "校验"),
        "malformed": ("长度", None),
        "timeout": ("超时", "超时"),
        "model_timeout": (None, "超时"),
        "closed": ("", ""),
        "partial": ("", ""),
    }
    errors = expected_errors.get(case, (None, None))
    for key, pattern in zip(("versionIssue", "modelIssue"), errors):
        actual = data.get(key)
        if pattern is None:
            check(not actual, "unexpected " + key)
        else:
            check(isinstance(actual, str) and actual and pattern in actual, "missing " + key)


def exercise(binary, listener, case, cancel_on_eof=False):
    # No user input is ever supplied to the endpoint or credential fields.
    login = case in ("login", "denied")
    user = "local_" + secrets.token_hex(4)
    password = secrets.token_hex(12)
    args = [str(binary), "query", HOST, "--json"]
    if cancel_on_eof:
        args.append("--cancel-on-eof")
    if login:
        args.extend(["--user", user, "--password-stdin"])
    with subprocess.Popen(args, stdin=subprocess.PIPE if login or cancel_on_eof else subprocess.DEVNULL,
                          stdout=subprocess.PIPE, stderr=subprocess.PIPE,
                          creationflags=subprocess.CREATE_NEW_PROCESS_GROUP if os.name == "nt" else 0) as client:
        # Keep the writer alive through communicate() for successful queries.
        writer, client.stdin = client.stdin, None
        try:
            if login:
                writer.write(password.encode("ascii") + b"\n")
                writer.flush()
                if not cancel_on_eof:
                    writer.close()
            peer, _ = listener.accept()
            with peer, peer.makefile("rb") as stream:
                peer.settimeout(7)
                def interrupt():
                    if cancel_on_eof:
                        peer.settimeout(2)
                        writer.close()
                    else:
                        client.send_signal(signal.CTRL_BREAK_EVENT if os.name == "nt" else signal.SIGINT)
                serve(peer, stream, case, user, password, interrupt)
            out, err = client.communicate(timeout=5)
        finally:
            if writer is not None:
                writer.close()
            if client.poll() is None:
                client.kill()

    if login:
        digest = hashlib.md5(password.encode("latin-1"), usedforsecurity=False).hexdigest()
        for token in (user, password, digest):
            check(token.encode("ascii") not in out + err, "login data appeared in client output")
    verify(case, client.returncode, out)


def check_pipe_startup(binary, listener):
    """Reject non-pipes, or cancel before connecting if the writer has gone."""
    args = [str(binary), "query", HOST, "--cancel-on-eof", "--json"]
    with tempfile.TemporaryFile() as regular:
        for source in (subprocess.DEVNULL, regular):
            result = subprocess.run(args, stdin=source, capture_output=True, timeout=10)
            check(result.returncode == 2 and b"--cancel-on-eof" in result.stdout,
                  "expected an input pipe diagnostic")
    reader, writer = os.pipe()
    os.close(writer)
    with os.fdopen(reader, "rb") as source:
        result = subprocess.run(args, stdin=source, capture_output=True, timeout=10)
        check(result.returncode == 130 and not result.stdout and not result.stderr,
              "closed input should cancel without output")
    listener.setblocking(False)
    try:
        pending, _ = listener.accept()
    except BlockingIOError:
        return
    else:
        pending.close()
        raise AssertionError("invalid or closed input started a connection")
    finally:
        listener.settimeout(10)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--binary", type=Path, required=True, help="locally built executable")
    parser.add_argument("--cancel-on-eof", action="store_true", help="test the opt-in pipe instead of console signals")
    args = parser.parse_args()
    binary = args.binary.resolve()
    if not binary.is_file():
        parser.error("missing camera executable")
    with socket.socket(socket.AF_INET, socket.SOCK_STREAM) as listener:
        if os.name != "nt":
            listener.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
        try:
            listener.bind((HOST, PORT))
            listener.listen(1)
        except OSError:
            parser.error("cannot bind 127.0.0.1:8888, no query started")
        listener.settimeout(10)
        if args.cancel_on_eof:
            check_pipe_startup(binary, listener)
            print("PASS pipe preflight: null, file, closed writer", flush=True)
        for case in CASES:
            try:
                exercise(binary, listener, case, args.cancel_on_eof)
            except AssertionError as exc:
                sys.exit(f"FAIL {case} ({exc})")
            except (OSError, ValueError, subprocess.SubprocessError) as exc:
                # Never print request bodies, login arguments, or raw program output.
                sys.exit(f"FAIL {case} ({type(exc).__name__})")
            print("PASS", case, flush=True)
    mode = "pipe EOF" if args.cancel_on_eof else "console signal"
    print(f"PASS {len(CASES)} loopback cases ({mode})")


if __name__ == "__main__":
    main()
