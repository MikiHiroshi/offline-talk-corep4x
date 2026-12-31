"""chibi-llm (6,670 万パラメータ) を 3 bit / 4 bit に量子化する
使い方: python quantize_chibi_llm.py <モデルのフォルダー> <出力 .npz> [Attention,FFN,最終段 の bit 数 = 4,3,3]

GPTQ 方式。calibration_ja.json の会話を実際に流して「どの重みがよく効くか」を測り、丸めの誤差が答えに出にくい
ように、残りの重みで打ち消しながら 1 列ずつ決める。単純に丸めると 3 bit では日本語が壊れる。
係数は 32 重みごとの int8 と、行ごとの float の 2 段にして、行内の大小の差に合わせている。
最後に、量子化前との次の語の確率の差 (KL) と、いちばん確率の高い語が一致した割合を表示する。"""
import json
import pathlib
import struct
import sys
import time

import numpy as np

GROUP = 32
NAMES = {"q": "self_attn.q_proj", "k": "self_attn.k_proj", "v": "self_attn.v_proj", "o": "self_attn.o_proj",
         "gate": "mlp.gate_proj", "up": "mlp.up_proj", "down": "mlp.down_proj"}
HEADS = 8
HEAD_TEXT = "<s>以下は、タスクを説明する指示です。要求を適切に満たす応答を書きなさい。"


def load_weights(path):
    raw = pathlib.Path(path).read_bytes()
    size = struct.unpack("<Q", raw[:8])[0]
    out = {}
    for name, info in json.loads(raw[8:8 + size]).items():
        if name == "__metadata__":
            continue
        a, b = info["data_offsets"]
        part = raw[8 + size + a:8 + size + b]
        if info["dtype"] == "BF16":
            x = (np.frombuffer(part, "<u2").astype("<u4") << 16).view("<f4")
        else:
            x = np.frombuffer(part, {"F32": "<f4", "F16": "<f2"}[info["dtype"]]).astype("f4")
        out[name] = x.reshape(info["shape"]).copy()
    return out


def chat_text(card, messages):
    """学習時と同じ書式。messages は 相手, 自分, 相手, 自分, …"""
    text = HEAD_TEXT
    for i, m in enumerate(messages):
        if i % 2:
            text += "\n\n### 応答:\n" + m + "</s>"
        else:
            text += "\n\n### 指示:\n" + (f"キャラクター：{card}\n\n相手の発話：{m}" if i == 0 and card else m)
    return text + "\n\n### 応答:\n"


def group_scale(W, bits, weight):
    """W: 行×GROUP。重みつき二乗誤差が最小になる係数（負も可）を探す"""
    lo, hi = -(1 << (bits - 1)), (1 << (bits - 1)) - 1
    peak = W[np.arange(len(W)), np.abs(W).argmax(1)][:, None]
    best, scale = np.full((len(W), 1), 1e30, "f4"), np.zeros((len(W), 1), "f4")
    for t in np.linspace(.5, 1.04, 10):
        for d in (lo, hi):
            s = peak * float(t) / d
            s = np.where(s == 0, 1e-9, s)
            q = np.clip(np.rint(W / s), lo, hi)
            den = (weight * q * q).sum(1, keepdims=True)
            fit = np.where(den > 0, (weight * q * W).sum(1, keepdims=True) / np.maximum(den, 1e-20), s).astype("f4")
            err = (weight * (W - q * fit) ** 2).sum(1, keepdims=True)
            better = err < best
            best, scale = np.where(better, err, best), np.where(better, fit, scale)
    return scale


def gptq(W, H, bits, damp=.02):
    """W: 行×列、H: 入力の相関。返り値は (整数の重み, 32 重みごとの係数, 行ごとの係数)"""
    rows, cols = W.shape
    lo, hi, diag = -(1 << (bits - 1)), (1 << (bits - 1)) - 1, np.arange(cols)
    W = np.asfortranarray(W).astype("f4").copy()
    H = H.astype("f8").copy()
    H[diag, diag] += damp * H[diag, diag].mean() + 1e-8
    inv = np.linalg.inv(H)
    U = np.linalg.cholesky((inv + inv.T) / 2).T.astype("f4")
    weight = H[diag, diag].astype("f4")
    first = np.concatenate([group_scale(W[:, c:c + GROUP], bits, weight[None, c:c + GROUP]) for c in range(0, cols, GROUP)], 1)
    row_scale = (np.abs(first).max(1, keepdims=True) * 1.08 / 127).astype("f4")
    Q, K = np.zeros((rows, cols), "i1"), np.zeros((rows, cols // GROUP), "i1")
    for g, c in enumerate(range(0, cols, GROUP)):
        k = np.clip(np.rint(group_scale(W[:, c:c + GROUP], bits, weight[None, c:c + GROUP]) / row_scale), -127, 127)
        k = np.where(k == 0, 1, k)
        K[:, g] = k[:, 0]
        s, E = (k * row_scale)[:, 0], np.zeros((rows, GROUP), "f4")
        for j in range(GROUP):
            q = np.clip(np.rint(W[:, c + j] / s), lo, hi)
            Q[:, c + j] = q
            E[:, j] = (W[:, c + j] - q * s) / U[c + j, c + j]
            W[:, c + j:c + GROUP] -= np.outer(E[:, j], U[c + j, c + j:c + GROUP])
        W[:, c + GROUP:] -= E @ U[c:c + GROUP, c + GROUP:]
    return Q, K, row_scale[:, 0]


def dequant(Q, K, row_scale):
    return (Q.reshape(len(Q), -1, GROUP) * (K[:, :, None] * row_scale[:, None, None])).reshape(Q.shape).astype("f4")


def int8(x, on=True):
    """実機と同じく、入力を 1 ベクトルごとに int8 へ丸める"""
    if not on:
        return x
    s = np.abs(x).max(-1, keepdims=True) / 127 + 1e-12
    return np.rint(x / s) * s


def rms_norm(v, gain):
    return v / np.sqrt((v * v).mean(-1, keepdims=True) + 1e-5) * gain


def run_layer(w, layer, seqs, W, act, stats=None):
    """全部の会話を 1 層に通す。stats があれば、各行列の入力の相関を集める"""
    p, out = f"model.layers.{layer}.", []

    def mul(name, x):
        x = int8(x, act)
        if stats is not None:
            stats[name] = stats.get(name, 0) + x.T @ x
        return x @ W[name].T

    for x in seqs:
        n, dim = len(x), x.shape[1] // HEADS
        a = np.outer(np.arange(n), 1 / 10000 ** (np.arange(0, dim, 2) / dim))
        a = np.concatenate([a, a], 1)
        cos, sin = np.cos(a).astype("f4"), np.sin(a).astype("f4")
        rot = lambda v: v * cos + np.concatenate([-v[..., dim // 2:], v[..., :dim // 2]], -1) * sin
        h = rms_norm(x, w[p + "input_layernorm.weight"])
        q, k, v = [mul(c, h).reshape(n, HEADS, dim).transpose(1, 0, 2) for c in "qkv"]
        k, v = int8(rot(k), act), int8(v, act)
        A = rot(q) @ k.transpose(0, 2, 1) / float(np.sqrt(dim))
        A = np.where(np.triu(np.ones((n, n), bool), 1), -1e30, A)
        A = np.exp(A - A.max(-1, keepdims=True))
        A /= A.sum(-1, keepdims=True)
        x = x + mul("o", (A @ v).transpose(1, 0, 2).reshape(n, -1))
        h = rms_norm(x, w[p + "post_attention_layernorm.weight"])
        g = mul("gate", h)
        out.append(x + mul("down", (g / (1 + np.exp(-g))) * mul("up", h)))
    return out


def log_softmax(z):
    z = z - z.max(-1, keepdims=True)
    return z - np.log(np.exp(z).sum(-1, keepdims=True))


def main(folder, out, bits="4,3,3"):
    from tokenizers import Tokenizer
    attn_bits, ffn_bits, head_bits = map(int, bits.split(","))
    start, w = time.time(), load_weights(folder + "/model.safetensors")
    tok, emb = Tokenizer.from_file(folder + "/tokenizer.json"), w["model.embed_tokens.weight"]
    talks = json.load(open(pathlib.Path(__file__).with_name("calibration_ja.json"), encoding="utf-8"))

    def inputs(which):
        for r in talks:
            if r["set"] == which:
                m = r["msgs"]
                yield emb[tok.encode(chat_text(r["card"], m[:-1]) + m[-1] + "</s>", add_special_tokens=False).ids]

    xs, ts = list(inputs("calib")), list(inputs("test"))
    exact, res = list(ts), {}   # exact: 量子化しない場合の途中の値
    for layer in range(1 + max(int(k.split(".")[2]) for k in w if k.startswith("model.layers"))):
        p = f"model.layers.{layer}."
        W, Wq, stats = {n: w[p + NAMES[n] + ".weight"] for n in NAMES}, {}, {}
        exact = run_layer(w, layer, exact, W, False)
        run_layer(w, layer, xs, W, True, stats)
        for n in NAMES:
            b = ffn_bits if n in ("gate", "up", "down") else attn_bits
            r = gptq(W[n], stats["q" if n in "kv" else n], b)
            res[p + NAMES[n]], Wq[n] = (*r, b), dequant(*r)
        # 次の層は、量子化した層の出力を見て決める（誤差が積み重なるのを防ぐ）
        xs, ts = run_layer(w, layer, xs, Wq, True), run_layer(w, layer, ts, Wq, True)
        print(f"layer {layer}: {time.time() - start:.0f} s", flush=True)
    norm = lambda seqs: [rms_norm(x, w["model.norm.weight"]) for x in seqs]
    xs, ts, exact, head = norm(xs), norm(ts), norm(exact), w["lm_head.weight"]
    X = int8(np.concatenate(xs))
    r = gptq(head, X.T @ X, head_bits)
    res["lm_head"], head_q, kl, same = (*r, head_bits), dequant(*r), [], []
    for a, b in zip(exact, ts):   # 先頭 70 語は毎回ほぼ同じ説明文なので、比較から外す
        a, b = log_softmax(a[70:] @ head.T), log_softmax(int8(b[70:]) @ head_q.T)
        kl.append((np.exp(a) * (a - b)).sum(-1))
        same.append(a.argmax(-1) == b.argmax(-1))
    print(f"KL {np.concatenate(kl).mean():.4f}  最有力の語の一致 {np.concatenate(same).mean():.3f}  {time.time() - start:.0f} s")
    np.savez(out, **{k + "|" + n: v for k, t in res.items() for n, v in zip(("Q", "K", "rs", "bits"), t)})


if __name__ == "__main__":
    main(*sys.argv[1:])
