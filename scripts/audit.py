"""Check sources and the pinned NASA overview before exporting the Git bundle."""
import hashlib
import os
from pathlib import Path
import re
import subprocess
import sys


def git(*args):
    return subprocess.check_output(["git", *args])


root = Path(os.fsdecode(git("rev-parse", "--show-toplevel").strip()))
os.chdir(root)
allowed = {".gitignore", ".clang-format", ".gitattributes", "CMakeLists.txt", "run.sh", "run.cmd", "LICENSE", "README.md", "CONTRIBUTING.md",
           "CHANGELOG.md", "SECURITY.md", "Start.command", "Start.cmd"}
rules = {
    "src": {".cpp", ".h", ".hpp", ".in"}, "extensions": {".cmake", ".cpp", ".h"}, "tests": {".cpp", ".h", ".py"}, "scripts": {".py", ".sh", ".cmd", ".cpp"},
    "adapters": {".py", ".txt"}, "docs": {".md"}, ".github": {".md", ".yml", ".yaml"}
}
patterns = [
    (re.compile(r"/(?:Users|home)/[^/\s]+/"), "本机用户目录"),
    (re.compile(r"(?i)rtsps?://[^\s/]+@"), "带账号的地址"),
    (re.compile(r"-----BEGIN [A-Z ]*PRIVATE KEY-----"), "私钥"),
    (re.compile(r"(?:gh[pousr]_|github_pat_)[A-Za-z0-9_]{24,}"), "访问令牌"),
    (re.compile(r"(?i)\b(?:password|passwd|token|api_key)\s*[=:]\s*[\"'][^\"'\n]+[\"']"), "固定密码或令牌"),
]
issues = []
entries = git("ls-files", "--stage", "-z").split(b"\0")
for entry in filter(None, entries):
    metadata, name = entry.split(b"\t", 1)
    mode, oid, stage = metadata.decode("ascii").split()
    path = Path(os.fsdecode(name))
    if mode not in ("100644", "100755") or stage != "0":
        issues.append((path, "只接收普通源码文件"))
        continue
    # This is the sole binary asset in the source tree. Only allow NASA's unmodified JPEG.
    if path.as_posix() == "assets/blue-marble-200408.jpg" and mode == "100644":
        if hashlib.sha256(git("cat-file", "blob", oid)).hexdigest() != (
                "f76d7b94445e8975a755c849ddaa93ed07b7e01118fb0b7e6bc5546a68c18d5c"):
            issues.append((path, "全球概览图与已核对的 NASA 来源不符"))
        continue
    if str(path) not in allowed and path.suffix not in rules.get(path.parts[0], set()):
        issues.append((path, "请核对文件是否应进入源码仓库"))
        continue
    if int(git("cat-file", "-s", oid)) > 1024 * 1024:
        issues.append((path, "文件超过 1 MiB"))
        continue
    try:
        text = git("cat-file", "blob", oid).decode("utf-8")
    except UnicodeDecodeError:
        issues.append((path, "非 UTF-8 文本"))
        continue
    if "\0" in text:
        issues.append((path, "含二进制数据"))
    for pattern, reason in patterns:
        for match in pattern.finditer(text):
            issues.append((path, f"第 {text.count(chr(10), 0, match.start()) + 1} 行可能含{reason}"))

for path, message in issues:
    print(path, message, file=sys.stderr)
if issues or len(entries) < 2:
    sys.exit(1)
print(f"PASS · 已检查暂存区的 {len(entries)-1} 个文件")
