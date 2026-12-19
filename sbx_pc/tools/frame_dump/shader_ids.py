"""Colors a frame dump's draw_ids by shader, as --shader_id_view does live.

A frame dump holds draw_ids.pfm: each pixel the frame.json number of the
draw that wrote it last (-1: none), for the frame's 3D view. This writes
shader_ids.png (the same colors as --shader_id_view's mode 1, with edges
between IDs darkened) and shader_ids.txt (the legend, most pixels first),
and answers which draw and shaders a pixel is.

Usage:
  py shader_ids.py <dump folder> [--by ps|draw|vs] [--at X Y]

--by: color by pixel shader (default), by draw, or by vertex shader.
--at: the draw at pixel (X, Y) of draw_ids (top-left origin), with its
shaders and render state. Pure Python, no packages.
"""

import argparse
import json
import os
import struct
import sys
import zlib


def read_pfm(path):
    with open(path, "rb") as f:
        kind = f.readline().strip()
        width, height = map(int, f.readline().split())
        scale = float(f.readline())
        data = f.read()
    channels = 3 if kind == b"PF" else 1
    fmt = "<" if scale < 0 else ">"
    values = struct.unpack(fmt + "%df" % (width * height * channels), data[:width * height * channels * 4])
    ids = [0] * (width * height)
    for row in range(height):  # bottom to top in the file
        y = height - 1 - row
        base = row * width * channels
        for x in range(width):
            v = values[base + x * channels]
            ids[y * width + x] = -1 if v < 0 else int(v)
    return width, height, ids


def fold(h):
    return (h ^ (h >> 32)) & 0xFFFFFFFF


def id_color(i):
    """passes_debug.cpp's ShaderIdColor and shaders/shader_id_view.frag's IdColor."""
    h = i & 0xFFFFFFFF
    h ^= h >> 16
    h = (h * 0x7FEB352D) & 0xFFFFFFFF
    h ^= h >> 15
    h = (h * 0x846CA68B) & 0xFFFFFFFF
    h ^= h >> 16
    return tuple(int(round((0.2 + 0.8 * ((h >> (8 * c)) & 0xFF) / 255.0) * 255)) for c in range(3))


def write_png(path, width, height, rgb_rows):
    raw = b"".join(b"\x00" + bytes(row) for row in rgb_rows)
    def chunk(tag, data):
        c = struct.pack(">I", len(data)) + tag + data
        return c + struct.pack(">I", zlib.crc32(tag + data) & 0xFFFFFFFF)
    with open(path, "wb") as f:
        f.write(b"\x89PNG\r\n\x1a\n")
        f.write(chunk(b"IHDR", struct.pack(">IIBBBBB", width, height, 8, 2, 0, 0, 0)))
        f.write(chunk(b"IDAT", zlib.compress(raw, 6)))
        f.write(chunk(b"IEND", b""))


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("dump")
    ap.add_argument("--by", choices=["ps", "draw", "vs"], default="ps")
    ap.add_argument("--at", nargs=2, type=int, metavar=("X", "Y"))
    args = ap.parse_args()
    ids_path = os.path.join(args.dump, "draw_ids.pfm")
    if not os.path.exists(ids_path):
        sys.exit("no draw_ids.pfm in %s (the frame had no 3D view, or the dump is older)" % args.dump)
    frame = json.load(open(os.path.join(args.dump, "frame.json")))
    draws = frame["draws"]
    width, height, ids = read_pfm(ids_path)

    def shader(draw, stage):
        s = draws[draw].get(stage) if 0 <= draw < len(draws) else None
        return int(s["hash"], 16) if s and s.get("hash") else 0

    if args.at:
        x, y = args.at
        if not (0 <= x < width and 0 <= y < height):
            sys.exit("(%d, %d) is outside draw_ids (%dx%d)" % (x, y, width, height))
        d = ids[y * width + x]
        if d < 0:
            print("(%d, %d): no draw" % (x, y))
            return
        draw = draws[d]
        print("(%d, %d): draw %d" % (x, y, d))
        print("  ps %016X  vs %016X" % (shader(d, "ps"), shader(d, "vs")))
        print("  render state:", json.dumps(draw.get("render_state")))
        print("  textures:", [t.get("file") for t in draw.get("textures", [])])
        print("  describe.py %s --draw %d  for the rest" % (args.dump, d))
        return

    def key_of(d):
        if args.by == "draw":
            return d
        return shader(d, "vs" if args.by == "vs" else "ps")

    def color_of(key, d):
        if args.by == "draw":
            return id_color(fold(shader(d, "ps")) ^ (((d + 1) * 0x9E3779B9) & 0xFFFFFFFF))
        return id_color(fold(key))

    legend = {}
    color_cache = {}
    rows = []
    for y in range(height):
        row = bytearray(width * 3)
        for x in range(width):
            d = ids[y * width + x]
            if d < 0:
                continue
            k = key_of(d)
            c = color_cache.get(d)
            if c is None:
                c = color_of(k, d)
                color_cache[d] = c
            e = legend.setdefault(k, {"color": c, "ps": set(), "vs": set(), "draws": set(), "pixels": 0})
            e["pixels"] += 1
            e["draws"].add(d)
            right = ids[y * width + x + 1] if x + 1 < width else d
            below = ids[(y + 1) * width + x] if y + 1 < height else d
            if right != d or below != d:
                c = tuple(int(v * 0.35) for v in c)
            row[3 * x:3 * x + 3] = bytes(c)
        rows.append(row)
    for e in legend.values():
        for d in e["draws"]:
            e["ps"].add(shader(d, "ps"))
            e["vs"].add(shader(d, "vs"))
    png = os.path.join(args.dump, "shader_ids.png")
    write_png(png, width, height, rows)
    lines = ["Shader IDs by %s, %dx%d (draw_ids.pfm). Color, pixel shader(s), vertex shader(s), "
             "draws, pixels." % ({"ps": "pixel shader", "draw": "draw", "vs": "vertex shader"}[args.by],
                                  width, height)]
    for k, e in sorted(legend.items(), key=lambda kv: -kv[1]["pixels"]):
        lines.append("#%02X%02X%02X  ps %s  vs %s  draws %s  %d px" % (
            e["color"] + (" ".join("%016X" % h for h in sorted(e["ps"])),
                          " ".join("%016X" % h for h in sorted(e["vs"])),
                          " ".join(str(d) for d in sorted(e["draws"])[:12]) +
                          (" ..." if len(e["draws"]) > 12 else ""),
                          e["pixels"])))
    txt = os.path.join(args.dump, "shader_ids.txt")
    open(txt, "w", newline="\n").write("\n".join(lines) + "\n")
    print("wrote %s and %s (%d IDs)" % (png, txt, len(legend)))


if __name__ == "__main__":
    main()
