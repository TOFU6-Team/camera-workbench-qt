"""可运行的 PyTorch 接口样例。固定卷积查找红色区域，未使用训练数据。

运行 python adapters/example_custom.py local/demo.pth 创建测试权重。
接入自训模型时替换网络结构、预处理和输出解码，保留 load(config) 签名。
"""
from pathlib import Path
import sys
import torch


def load(config):
    if config["task"] != "detect":
        raise ValueError("此样例仅演示普通检测框，请选择 detect")
    device = torch.device(config["device"])
    model = torch.nn.Conv2d(3, 1, 1, bias=False)
    weights = torch.load(config["model"], map_location="cpu", weights_only=True)
    model.load_state_dict(weights, strict=True)
    model.to(device).eval()

    @torch.inference_mode()
    def predict(image_rgb):
        # HWC uint8 RGB -> NCHW float32. A trained network may also require resizing.
        pixels = torch.from_numpy(image_rgb).permute(2, 0, 1).unsqueeze(0)
        response = model(pixels.to(device=device, dtype=torch.float32) / 255)[0, 0]
        ys, xs = torch.where(response >= max(0.5, config["conf"]))
        if xs.numel() == 0:
            return []
        x1, x2 = int(xs.min()), int(xs.max()) + 1
        y1, y2 = int(ys.min()), int(ys.max()) + 1
        return [{"class_id": 0, "label": "红色区域示例", "score": float(response.max()),
                 "points": [[x1, y1], [x2, y1], [x2, y2], [x1, y2]]}]

    return predict


def fixture(path):
    path.parent.mkdir(parents=True, exist_ok=True)
    with path.open("xb") as output:
        torch.save({"weight": torch.tensor([1., -0.5, -0.5]).view(1, 3, 1, 1)}, output)
    print(path.resolve())


if __name__ == "__main__":
    if len(sys.argv) != 2:
        sys.exit("python adapters/example_custom.py --demo  /  python adapters/example_custom.py local/demo.pth")
    if sys.argv[1] != "--demo":
        fixture(Path(sys.argv[1]))
    else:
        from PIL import Image, ImageDraw

        root = Path("local") / "ai-demo"
        root.mkdir(parents=True, exist_ok=True)
        if (root / "input.png").exists() or (root / "demo.pth").exists():
            sys.exit("示例目录已有文件，未覆盖。可在本地推理页面点击「填入示例」。")
        image = Image.new("RGB", (768, 432), (20, 38, 53))
        draw = ImageDraw.Draw(image)
        for x in range(0, 768, 48):
            draw.line((x, 0, x, 431), (28, 50, 68))
        for y in range(0, 432, 48):
            draw.line((0, y, 767, y), (28, 50, 68))
        draw.ellipse((100, 139, 254, 293), fill=(38, 155, 188))
        draw.rounded_rectangle((368, 136, 591, 295), radius=14, fill=(246, 59, 69))
        with (root / "input.png").open("xb") as f:
            image.save(f, format="PNG")
        fixture(root / "demo.pth")
