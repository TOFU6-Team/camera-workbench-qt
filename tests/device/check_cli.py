"""Offline CLI acceptance checks."""
import json
import subprocess
import sys


def require(ok, what):
    if not ok:
        raise RuntimeError(what)


def run(*args, value=b"", code=0):
    result = subprocess.run([sys.argv[1], *args, "--json"], capture_output=True, input=value, timeout=15)
    require(result.returncode == code, f"{args[0]} exited {result.returncode}, expected {code}")
    return json.loads(result.stdout)


def parse_samples():
    demo = run("demo")
    require(demo["example"] and len(demo["replies"]) == 2, "expected both examples")
    frame = b"EB 90 00 00 00 0B 1E 00 02 00 25 32 FA 90\n"
    report = run("inspect", value=frame)
    require(report["fields"] == demo["replies"][0]["fields"], "mismatched fields")
    require(run("inspect", value=frame.rstrip() + b"\r\n")["fields"] == report["fields"], "CRLF input")
    # Invalid input must fail before any connection attempt.
    invalid = run("query", "127.0.0.1", "--user", "fixture", "--password-stdin",
                  value=b"\xff\n", code=2)
    require("UTF-8" in invalid.get("issue", ""), "invalid UTF-8 accepted")
    require(run("inspect", "0", code=2).get("issue"), "malformed frame was accepted")
    require(run("inspect", value=b" " * 262145, code=2).get("issue"), "missing input limit")
    require(run("query", "192.0.2", code=2).get("issue"), "expected an IPv4 error")
    print("PASS · CLI 合成示例、标准输入、错误输入与长度限制")


if __name__ == "__main__":
    parse_samples()
