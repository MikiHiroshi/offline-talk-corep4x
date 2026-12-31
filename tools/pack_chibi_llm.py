"""量子化した chibi-llm を microSD 用の 1 ファイルにまとめる
使い方: python pack_chibi_llm.py <モデルのフォルダー> <quantize_chibi_llm.py の出力 .npz> <出力 chibi_llm.bin>"""
import json
import struct
import sys
import zlib

import numpy as np

from quantize_chibi_llm import NAMES, load_weights


def pack_rows(Q, K, bits):
    """行ごとに詰めた重みと係数を並べる。並び方は components/chibi_llm/chibi_llm.c の説明と同じ"""
    R, C = Q.shape
    U = (Q.astype("i2") + (1 << (bits - 1))).astype("u1")
    if bits == 4:
        u = U.reshape(R, -1, 2, 16)
        data = (u[:, :, 0] | u[:, :, 1] << 4).reshape(R, -1)
    else:
        u = U.reshape(R, -1, 8, 16)
        w = [u[:, :, i] for i in range(8)]
        v0 = w[0] | w[1] << 3 | (w[4] >> 2) << 6 | (w[7] >> 2) << 7
        v1 = w[2] | w[3] << 3 | (w[4] & 3) << 6
        v2 = w[5] | w[6] << 3 | (w[7] & 3) << 6
        data = np.stack([v0, v1, v2], 2).reshape(R, -1)
    return np.concatenate([data.astype("u1"), K.view("u1")], 1).tobytes()


def main(folder, npz, out):
    w, z = load_weights(folder + "/model.safetensors"), np.load(npz)
    config = json.load(open(folder + "/config.json", encoding="utf-8"))
    vocab = json.load(open(folder + "/tokenizer.json", encoding="utf-8"))["model"]["vocab"]
    layers = 1 + max(int(k.split(".")[2]) for k in w if k.startswith("model.layers"))
    mem = bytearray()

    def put(b):
        mem.extend(b)
        mem.extend(bytes(-len(mem) % 128))

    def matrix(name):
        put(z[name + "|rs"].astype("<f4").tobytes())
        put(pack_rows(z[name + "|Q"], z[name + "|K"], int(z[name + "|bits"])))

    text = [t.encode() for t, _ in vocab]
    put(np.array([s for _, s in vocab], "<f4").tobytes())
    put(np.cumsum([0] + [len(t) for t in text]).astype("<u4").tobytes())
    put(b"".join(text))
    for l in range(layers):
        p = f"model.layers.{l}."
        put(w[p + "input_layernorm.weight"].astype("<f4").tobytes())
        put(w[p + "post_attention_layernorm.weight"].astype("<f4").tobytes())
        for n in ("q", "k", "v", "o", "gate", "up", "down"):
            matrix(p + NAMES[n])
    put(w["model.norm.weight"].astype("<f4").tobytes())
    matrix("lm_head")
    emb = w["model.embed_tokens.weight"]
    offset = -(-(4096 + len(mem)) // 4096) * 4096
    bits = [int(z[n + "|bits"]) for n in ("model.layers.0.self_attn.q_proj", "model.layers.0.mlp.gate_proj", "lm_head")]
    head = struct.pack("<4s8I4BI", b"CLM1", layers, emb.shape[1], w["model.layers.0.mlp.gate_proj.weight"].shape[0], emb.shape[0],
                       config["num_attention_heads"] if "num_attention_heads" in config else 8, len(mem), offset, sum(map(len, text)),
                       *bits, 0, zlib.crc32(bytes(mem)))
    with open(out, "wb") as f:
        f.write(head.ljust(4096, b"\0") + mem)
        f.write(bytes(offset - f.tell()))
        f.write(emb.astype("<f2").tobytes())
    print(f"{out}: RAM {len(mem) / 1e6:.2f} MB, 全体 {(offset + emb.size * 2) / 1e6:.2f} MB, bits {bits}")


if __name__ == "__main__":
    main(*sys.argv[1:])
