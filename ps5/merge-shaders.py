#!/usr/bin/env python3
"""The Bigs 2 - merge shader lists into the one the PS5 title ships (docs/PS5.md).

  ps5/merge-shaders.py CACHE_FOLDER... ps5/shader-seed.local

Each folder holds 54540830.xsh (the game's shaders) and the pipelines made with them,
54540830.fbo.vk.xpso (host render targets) or 54540830.fsi.vk.xpso (FSI) or both, from
cache/shaders/shareable of a PC or PS5 play session with the same SDK. The last argument is the
folder to write.
"""
import pathlib
import struct
import sys

SHADERS = "54540830.xsh"
PIPELINES = {"54540830.fbo.vk.xpso": 0, "54540830.fsi.vk.xpso": 1}  # and the API number in each
SHADER_HEADER = b"XESH" + struct.pack(">I", 0x20261017)
PIPELINE_VERSION = 0x20260228
PIPELINE_SIZE = 68  # PipelineStoredDescription: its hash, then the description


def read_shaders(path):
    data = path.read_bytes()
    if data[:8] != SHADER_HEADER:
        sys.exit(f"{path}: not a shader list of this SDK version")
    records, at = {}, 8
    while at + 12 <= len(data):
        key, count = struct.unpack_from("<QI", data, at)
        end = at + 12 + (count & 0x7FFFFFFF) * 4
        if end > len(data):
            break  # cut short when the game was closed
        records[key] = data[at:end]
        at = end
    return records


def pipeline_header(api):
    return b"XEPS" + struct.pack("<I", api) + struct.pack(">I", PIPELINE_VERSION)


def read_pipelines(path, api):
    data = path.read_bytes()
    if data[:12] != pipeline_header(api):
        sys.exit(f"{path}: not a pipeline list of this SDK version")
    body = data[12:]
    count = len(body) // PIPELINE_SIZE
    return [body[i * PIPELINE_SIZE:(i + 1) * PIPELINE_SIZE] for i in range(count)]


def main():
    if len(sys.argv) < 3:
        sys.exit(__doc__)
    shaders, pipelines = {}, {name: {} for name in PIPELINES}
    for folder in map(pathlib.Path, sys.argv[1:-1]):
        shaders.update(read_shaders(folder / SHADERS))
        for name, api in PIPELINES.items():
            if (folder / name).exists():
                before = len(pipelines[name])
                pipelines[name].update(dict.fromkeys(read_pipelines(folder / name, api)))
                print(f"{folder}: {len(pipelines[name]) - before} new pipelines in {name}")
    out = pathlib.Path(sys.argv[-1])
    out.mkdir(parents=True, exist_ok=True)
    (out / SHADERS).write_bytes(SHADER_HEADER + b"".join(shaders.values()))
    for name, api in PIPELINES.items():
        # After the stored hash: the vertex shader's hash and modification, then the pixel shader's.
        usable = [p for p in pipelines[name]
                  if all(key == 0 or key in shaders for key in struct.unpack_from("<8xQ8xQ", p))]
        if usable:
            (out / name).write_bytes(pipeline_header(api) + b"".join(usable))
        print(f"{out}: {len(shaders)} shaders, {len(usable)} pipelines in {name}")


if __name__ == "__main__":
    main()
