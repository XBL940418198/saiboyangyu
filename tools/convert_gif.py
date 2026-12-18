#!/usr/bin/env python3
"""把 GIF（或一组 JPG 帧）转成 240×240 RLE 场景文件。

用法:
    python tools/convert_gif.py 输入.gif release/scenes/robot.bin --ms 170
    python tools/convert_gif.py 输入.gif src/scene_robot.h SceneRobot --ms 170   # 旧版头文件输出
    python tools/convert_gif.py 帧目录/ release/scenes/x.bin --ms 180

输入要求：正方形最好（非正方形会按比例居中，两侧留黑）；
帧数不限；每一帧会被缩放到 240×240。

处理管线（顺序不能变）：
    1. 噪点基底清零：v<=15 归零，其余 (v-15)*1.06
       —— AI 生成图的「纯黑」其实有 JPEG 噪点，不做这步抹水印会留下可见色块
    2. Image.BOX 面积平均缩放到 240×240
    3. 按像素最大通道归一到 target（默认 205）
       —— 不能用整体乘法：那样最亮的通道先撞 255，色相会被冲掉
    4. RGB565 → RLE（每项 3 字节：颜色低/高 + 连续像素数）
"""

import argparse
import pathlib
import sys

from PIL import Image, ImageSequence

SIZE = 240
TARGET = 205
CAP = 6.0


def load_frames(source: pathlib.Path):
    """按顺序读出所有帧（RGB）。"""
    if source.is_dir():
        files = sorted(p for p in source.iterdir()
                       if p.suffix.lower() in (".jpg", ".jpeg", ".png"))
        if not files:
            sys.exit(f"{source} 里没有图片")
        return [Image.open(p).convert("RGB") for p in files]

    image = Image.open(source)
    frames = [frame.convert("RGB") for frame in ImageSequence.Iterator(image)]
    return frames or [image.convert("RGB")]


def fit_square(image: Image.Image) -> Image.Image:
    """缩放到 240×240。非正方形按比例居中，空出的地方填黑，保证整幅可见。"""
    image = image.point([0 if v <= 15 else min(255, int((v - 15) * 1.06))
                         for v in range(256)] * 3)
    width, height = image.size
    if width == height:
        return image.resize((SIZE, SIZE), Image.BOX)

    scale = SIZE / max(width, height)
    scaled = image.resize((max(1, round(width * scale)), max(1, round(height * scale))), Image.BOX)
    canvas = Image.new("RGB", (SIZE, SIZE), (0, 0, 0))
    canvas.paste(scaled, ((SIZE - scaled.size[0]) // 2, (SIZE - scaled.size[1]) // 2))
    return canvas


def normalize(image: Image.Image) -> Image.Image:
    """按像素最大通道提亮，保持通道比例（也就是保持色相）。"""
    pixels = image.load()
    for y in range(SIZE):
        for x in range(SIZE):
            r, g, b = pixels[x, y]
            peak = max(r, g, b)
            if peak <= 12:
                pixels[x, y] = (0, 0, 0)
                continue
            gain = min(CAP, TARGET / peak)
            pixels[x, y] = (min(255, int(r * gain)), min(255, int(g * gain)),
                            min(255, int(b * gain)))
    return image


def encode_rle(image: Image.Image) -> bytes:
    data = image.tobytes()
    words = (((data[i] & 0xF8) << 8) | ((data[i + 1] & 0xFC) << 3) | (data[i + 2] >> 3)
             for i in range(0, len(data), 3))
    words = list(words)

    out = bytearray()
    i = 0
    while i < len(words):
        color = words[i]
        run = 1
        while i + run < len(words) and words[i + run] == color and run < 255:
            run += 1
        out += bytes([color & 0xFF, color >> 8, run])
        i += run
    return bytes(out)


def write_binary(path, merged, offsets, frames, frame_ms):
    """写出固件读的 .bin：12 字节头 + 偏移表 + RLE 数据区，全部小端。"""
    header = bytearray(b"CFSC")
    header += frames.to_bytes(2, "little")
    header += frame_ms.to_bytes(2, "little")
    header += SIZE.to_bytes(2, "little")
    header += SIZE.to_bytes(2, "little")
    for offset in offsets:
        header += offset.to_bytes(4, "little")
    pathlib.Path(path).write_bytes(bytes(header) + merged)
    print(f"{path}: {frames} 帧, 头部 {len(header)} 字节, 数据 {len(merged)} 字节 "
          f"({len(merged) / 1024:.0f} KB)")


def main():
    parser = argparse.ArgumentParser(description="GIF → RLE 背景头文件")
    parser.add_argument("source", help="GIF 文件或帧目录")
    parser.add_argument("output", help="输出的 .h 路径")
    parser.add_argument("prefix", help="C++ 符号前缀，例如 SceneRobot")
    parser.add_argument("--ms", type=int, default=170, help="每帧毫秒数，默认 170")
    parser.add_argument("--note", default="", help="写进头文件注释的来源说明")
    args = parser.parse_args()

    frames = load_frames(pathlib.Path(args.source))
    blobs, offsets, total = [], [], 0
    for frame in frames:
        blob = encode_rle(normalize(fit_square(frame)))
        offsets.append(total)
        total += len(blob)
        blobs.append(blob)

    merged = b"".join(blobs)

    if pathlib.Path(args.output).suffix.lower() == ".bin":
        write_binary(args.output, merged, offsets, len(frames), args.ms)
        return

    lines = ["    " + "".join(f"0x{b:02x}," for b in merged[i:i + 16])
             for i in range(0, len(merged), 16)]
    offset_line = "    " + ", ".join(str(o) for o in offsets) + ","

    note = f"// {args.note}\n" if args.note else ""
    header = f'''#pragma once
#include <cstdint>

// {args.prefix}：{len(frames)} 帧 240×240 RGB565，每帧独立 RLE（颜色低/高 + 连续像素数）。
{note}// 由 tools/convert_gif.py 生成：噪点基底清零 → 面积平均缩放 → 按像素最大通道归一 → RLE。
constexpr uint16_t {args.prefix}Width = 240;
constexpr uint16_t {args.prefix}Height = 240;
constexpr uint8_t {args.prefix}FrameCount = {len(frames)};
constexpr uint16_t {args.prefix}FrameMs = {args.ms};
constexpr uint32_t {args.prefix}Size = {total};

constexpr uint32_t {args.prefix}Offsets[{args.prefix}FrameCount] = {{
{offset_line}
}};

constexpr uint8_t {args.prefix}Rle[{args.prefix}Size] = {{
{chr(10).join(lines)}
}};
'''
    pathlib.Path(args.output).write_text(header, encoding="utf-8")
    print(f"{args.output}: {len(frames)} 帧, {total} 字节 "
          f"({total / 1024:.0f} KB), 每帧约 {total // len(frames) / 1024:.1f} KB")


if __name__ == "__main__":
    main()
