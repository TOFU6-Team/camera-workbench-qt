#!/usr/bin/env python3
"""Summarize the Qt test builds' identifier-only interaction records."""
import argparse
import csv
import sys
from collections import Counter, defaultdict
from pathlib import Path


# Qt creates these navigation buttons for file choosers and scrollable tab bars.
QT_CONTROLS = {
    "ScrollLeftButton", "ScrollRightButton", "backButton", "forwardButton",
    "detailModeButton", "listModeButton", "newFolderButton", "toParentButton",
}


def main():
    parser = argparse.ArgumentParser(description="汇总独立目录内的按钮、开关和菜单操作记录")
    parser.add_argument("directory", type=Path)
    parser.add_argument("output", type=Path, help="输出的 TSV 文件，须位于记录目录之外")
    parser.add_argument("--strict", action="store_true", help="发现未经触发的业务入口时退出码为 1")
    args = parser.parse_args()
    if args.directory.resolve() in args.output.resolve().parents:
        parser.error("输出文件必须与原始记录分开放置")
    seen = defaultdict(lambda: defaultdict(set))
    for file in sorted(args.directory.glob("*.tsv")):
        test = file.stem.rsplit("-", 1)[0]
        for line in file.read_text(encoding="utf-8").splitlines():
            event, name = line.split("\t")
            if name not in QT_CONTROLS:
                seen[name][event].add(test)
    if not seen:
        parser.error("未找到有效操作记录，请在测试构建时启用 CAMERA_UI_TRACE")
    counts = Counter()
    args.output.parent.mkdir(parents=True, exist_ok=True)
    with args.output.open("w", newline="", encoding="utf-8-sig") as stream:
        out = csv.writer(stream, delimiter="\t")
        out.writerow(("控件标识", "核验结果", "观察到的信号或事件", "触发测试程序"))
        for name, events in sorted(seen.items()):
            direct = events.keys() & {"clicked", "triggered", "pressed"}
            tests = sorted(set().union(*(events[k] for k in direct)))
            if "clicked" in direct:
                state = "点击"
            elif "triggered" in direct:
                state = "菜单执行"
            elif "pressed" in direct:
                state = "按下"
            elif (name == "btnAlarm" and "shown" not in events and
                  all("video_front" in events.get(e, ()) for e in ("alarmHighlight", "alarmNormal", "alarmStopped"))):
                state = "原版隐藏指示灯，模拟信号启停和变色"
            elif name == "right5" and "toggled" in events:
                state = "用户管理权限随管理员身份联动，独立复选框禁用"
            else:
                state = "未见直接操作"
                print(name, file=sys.stderr)
            counts[state] += 1
            out.writerow((name, state, ", ".join(sorted(events)), ", ".join(tests)))
    print(f"合计 {len(seen)} 个不同标识")
    for key, count in counts.items():
        print(key, count)
    return 1 if args.strict and counts["未见直接操作"] else 0


if __name__ == "__main__":
    sys.exit(main())
