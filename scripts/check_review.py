"""Cross-check a local review directory against recorded Qt signals. No application is started."""
import argparse
import csv
import re
from collections import Counter
from pathlib import Path


def read(base, name, width):
    with (base / (name + ".tsv")).open(encoding="utf-8-sig", newline="") as stream:
        head, *rows = csv.reader(stream, delimiter="\t")
    if len(head) != width or not rows or any(len(row) != width for row in rows):
        raise ValueError(f"{name} 列数不符或为空")
    return rows


def require(condition, message):
    if not condition:
        raise ValueError(message)


def check_differences(source, document):
    """Require each published exception to identify the correct original control."""
    expected = {i: (r[2], r[4]) for i, r in enumerate(source, 1)
                if r[4] in {"未开放", "部分实现", "差异保留", "缺失", "实现差异"}}
    found = {}
    section = ""
    for line in document.read_text(encoding="utf-8").splitlines():
        if line.startswith("## "):
            section = line.split()[1]
        row = re.match(r"^\| (\d+) `([^`]+)`", line)
        if row:
            index = int(row[1])
            require(index not in found, f"差异表重复编号 {index}")
            found[index] = (row[2].rsplit(".", 1)[-1], section)
    mismatches = sorted(i for i in found.keys() | expected.keys() if expected.get(i) != found.get(i))
    require(not mismatches, f"差异表编号、标识或分类不符 {mismatches}")
    print(f"逐项核对 {len(expected)} 条已披露差异")


def compare_current(linked, directory):
    # Match new runs by test executable, signal and widget, never by old PID or row number.
    require(directory.is_dir(), "本轮操作记录目录不存在")
    found = set()
    for path in directory.glob("*.tsv"):
        program = path.stem.rsplit("-", 1)[0]
        for row in path.read_text(encoding="utf-8").splitlines():
            found.add((program, row))
    missing = []
    for app, form, key, _, name, event, relative, _, _ in linked:
        program = Path(relative).stem.rsplit("-", 1)[0]
        if (program, event + "\t" + name) not in found:
            missing.append(f"{app} {form}.{key} → {program} {event} {name}")
    require(not missing, f"本轮记录缺少 {len(missing)} 条关联，前五条 {missing[:5]}")
    print(f"本轮独立复测匹配 {len(linked)} 条关联，测试程序、事件与控件名称一致")


def check(base, differences=None, current_trace=None):
    source = read(base, "原版条目核对", 9)
    signals = read(base, "按钮记录", 4)
    linked = read(base, "逐钮关联", 9)
    groups = read(base, "分组核对", 5)
    expected = Counter(AI_Smart_camera=312, Tofu7_48M_Management=25)
    require(Counter(row[0] for row in source) == expected, "原版基线条目数量变化，请重新核对两个安装包")
    controls = {tuple(row[:3]): row for row in source}
    require(len(controls) == len(source), "原版表中存在重复标识")
    actions = {row[0]: row for row in signals}
    require(len(actions) == len(signals), "新版事件表存在重复标识")
    require(not any(row[1] == "未见直接操作" for row in signals), "存在未触发的业务入口")
    relevant = {k for k, row in controls.items() if row[4] == "相关动作"}
    require(len(relevant) == len(linked) and relevant == {tuple(r[:3]) for r in linked},
            "关联表与原版相关动作不一致")
    grouped = Counter(k[1:] for k, row in controls.items() if row[4] == "分组测试")
    require(grouped == Counter(tuple(r[:2]) for r in groups), "分组表存在遗漏或重复")
    require(all(r[2].strip() and r[3].strip() and r[4].strip() for r in groups), "分组表缺少证据或限制")
    trace = (base / "trace").resolve()
    require(trace.parent == base.resolve(), "记录目录位置异常")
    lines = {}
    for app, form, key, _, name, event, relative, number, location in linked:
        label = f"{app} {form}.{key}"
        require(location == controls[(app, form, key)][7], f"{label} 原版定位不一致")
        path = (base / relative).resolve()
        require(path.parent == trace and path.suffix == ".tsv", f"{label} 无效记录路径")
        if path not in lines:
            lines[path] = path.read_text(encoding="utf-8").splitlines()
        line = int(number)
        require(1 <= line <= len(lines[path]) and lines[path][line-1] == event + "\t" + name,
                f"{label} 找不到所指的原始事件")
        require(name in actions and event in actions[name][2].split(", ") and
                path.stem.rsplit("-", 1)[0] in actions[name][3].split(", "),
                f"{label} 事件与触发程序不匹配")
    if current_trace:
        require(current_trace.resolve() != trace, "请选择本轮独立生成的记录目录")
        compare_current(linked, current_trace)
    if differences:
        check_differences(source, differences)
    print(f"原版 {len(source)} 项，历史对照表 {len(signals)} 个标识")
    print(f"相关动作 {len(linked)} 条，对应 {len(set(r[4] for r in linked))} 个不同控件，分组 {len(groups)} 条")
    print("已核对事件出处和分组范围，功能结果及硬件行为需另行验证。")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description="只读核对本机原版对照表、分组和逐钮信号")
    parser.add_argument("directory", type=Path, help="本机验收目录，含四张 TSV 和 trace 子目录")
    parser.add_argument("--differences", type=Path, help="选填与本机资料配套的差异说明 Markdown")
    parser.add_argument("--current-trace", type=Path, help="选填本轮完整 CTest 新生成的事件目录")
    args = parser.parse_args()
    try:
        check(args.directory, args.differences, args.current_trace)
    except (ValueError, OSError, csv.Error) as err:
        parser.error(str(err))
