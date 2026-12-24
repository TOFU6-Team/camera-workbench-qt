#!/usr/bin/env python3
"""Run the SQL dialog against a new disposable PostgreSQL instance on loopback."""
import argparse
import os
from pathlib import Path
import secrets
import shutil
import socket
import subprocess
import tempfile


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("binary", type=Path, help="path to the sql_workspace test executable")
    ap.add_argument("output", type=Path, help="new directory for screenshots and sample exports")
    ap.add_argument("--bin", type=Path, help="PostgreSQL bin directory (otherwise use PATH)")
    ap.add_argument("--share", type=Path, help="override PostgreSQL share directory")
    ap.add_argument("--lib", type=Path, help="override PostgreSQL module directory")
    args = ap.parse_args()
    if os.name != "posix" or os.getuid() == 0:
        ap.error("Run as an unprivileged macOS or Linux user")
    app = args.binary.resolve(strict=True)
    if not app.is_file() or not os.access(app, os.X_OK):
        ap.error("Expected an executable sql_workspace")
    bindir = args.bin
    if not bindir:
        init = shutil.which("initdb")
        if not init:
            ap.error("Specify the server's bin directory with --bin")
        bindir = Path(init).parent
    bindir = bindir.resolve(strict=True)
    # Avoid inheriting client options that could select a different server.
    env = {k: v for k, v in os.environ.items() if not k.startswith(("PG", "TOFU6_SQL_"))}
    with tempfile.TemporaryDirectory(dir="/tmp", prefix="tofu-pg-") as tmp:
        root = Path(tmp)
        data = root / "data"
        secret = secrets.token_hex(20)
        pw = root / "pw"
        pw.write_text(secret, encoding="ascii")
        pw.chmod(0o600)
        database = "tofu_qa_" + secrets.token_hex(6)
        user = "tofu_fixture"
        with socket.socket() as sock:
            sock.bind(("127.0.0.1", 0))
            port = str(sock.getsockname()[1])
        cmd = [bindir / "initdb", "-D", data, "--no-sync", "-U", user, "--encoding=UTF8",
               "--locale=C", "--auth-local=trust", "--auth-host=scram-sha-256", "--pwfile", pw]
        if args.share:
            cmd.extend(["-L", args.share.resolve(strict=True)])
        subprocess.run(cmd, env=env, check=True)
        pw.unlink()
        ctl = [bindir / "pg_ctl", "-D", data, "-w"]
        # Write paths as quoted config values, never as shell options to pg_ctl.
        if args.lib:
            modules = str(args.lib.resolve(strict=True))
            if any(c in modules for c in "\n\r\\'"):
                ap.error("Unsupported characters in PostgreSQL module path")
            with (data / "postgresql.conf").open("a") as config:
                config.write(f"\ndynamic_library_path = '{modules}'\n")
        options = f"-p {port} -h 127.0.0.1 -k {tmp} -c jit=off"
        args.output.mkdir(parents=True, exist_ok=False)
        try:
            subprocess.run([*ctl, "-l", root / "postgres.log", "-o", options, "start"],
                           env=env, check=True, cwd=tmp)
            subprocess.run([bindir / "createdb", "-h", tmp, "-p", port, "-U", user, database],
                           env=env, check=True)
            env.update(QT_QPA_PLATFORM="offscreen", TOFU6_SQL_PORT=port,
                       TOFU6_SQL_SECRET=secret, TOFU6_SQL_DB=database)
            subprocess.run([app, args.output.absolute(), "PostgreSQL"], env=env, check=True, timeout=160)
        finally:
            if (data / "postmaster.pid").exists():
                subprocess.run([*ctl, "-m", "fast", "stop"], env=env, check=True)


if __name__ == "__main__":
    main()
