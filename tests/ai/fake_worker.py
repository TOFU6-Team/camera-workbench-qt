"""Local JSONL fixture for the Qt bridge. Uses only the Python standard library."""
import base64
import json
import sys
import time


def send(kind, **values):
    line = json.dumps(dict(v=1, type=kind, **values), ensure_ascii=False).encode("utf-8") + b"\n"
    # Include a UTF-8 sequence split across writes when sending a detection.
    cut = line.find("样".encode("utf-8")) + 1 or len(line) // 2
    sys.stdout.buffer.write(line[:cut])
    sys.stdout.buffer.flush()
    time.sleep(0.01)
    sys.stdout.buffer.write(line[cut:])
    sys.stdout.buffer.flush()


def main():
    config = json.loads(sys.stdin.buffer.readline())
    assert config["v"] == 1 and config["type"] == "init" and config["backend"] == "custom"
    case = config["version"]
    if case == "bad_ready":
        send("ready", backend="onnx", task=config["task"])
        return
    if case == "init_error":
        send("error", message="fixture init failure")
        return
    if case == "invalid":
        print("bad json", flush=True)
        return
    if case == "oversize":
        sys.stdout.buffer.write(b"X" * (1024 * 1024 + 1))
        sys.stdout.buffer.flush()
        return
    send("ready", backend=config["backend"], task=config["task"])
    for index, line in enumerate(sys.stdin.buffer, 1):
        frame = json.loads(line)
        assert frame["v"] == 1 and frame["type"] == "frame" and frame["id"] == index
        assert frame["width"] == 3 and frame["height"] == 2
        assert base64.b64decode(frame["rgb"], validate=True) == bytes(range(1, 19))
        box = dict(class_id=7, label="样本", score=0.75,
                   points=[[-0.5, 1], [1.5, 0], [3.5, 1], [1.5, 2]])
        if case == "exit":
            sys.exit(7)
        if case == "frame_error":
            send("error", message="fixture frame failure")
            return
        if case == "delay":
            time.sleep(0.15)
        if case == "bad_id":
            index += 1
        if case == "bad_point":
            box["points"][1] = [1.5, "0"]
        if case == "extreme_point":
            box["points"][1] = [1e30, 0]
        if case == "bad_score":
            box["score"] = 1.01
        if case == "bad_label":
            box["label"] = "样" * 101
        items = [box] if index == 1 else []
        if case == "too_many":
            items *= 301
        send("result", id=index, ms=7.5, detections=items)


if __name__ == "__main__":
    main()
