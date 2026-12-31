"""M5GFX の efontJA_24 から、画面に使う文字だけを抜き出した U8g2 フォントを作る。

  python tools/make_font.py <lgfx_efont_ja.c> <chibi-asr の config.json> main/talk_font.u8g2
"""
import json
import re
import sys
from pathlib import Path

ESC = {"n": 10, "t": 9, "r": 13, "a": 7, "b": 8, "f": 12, "v": 11, "\\": 92, '"': 34, "'": 39, "?": 63}


def c_bytes(source, name):
    """C の文字列リテラルで書かれた配列をバイト列に戻す"""
    start = source.index(f"{name}[")
    size = int(source[start:].split("[")[1].split("]")[0])
    body = source[source.index("=", start):source.index(";\n", start)] if ";\n" in source[start:] else source[start:]
    out = bytearray()
    for lit in re.findall(r'"((?:[^"\\]|\\.)*)"', body, re.S):
        for m in re.finditer(r"\\([0-7]{1,3})|\\(.)|([^\\])", lit, re.S):
            out.append(int(m[1], 8) if m[1] else ESC[m[2]] if m[2] else ord(m[3]))
    out += bytes(size - len(out))   # 文字列の終端の 0
    assert len(out) == size, (len(out), size)
    return bytes(out)


def main():
    font_c, config, out = map(Path, sys.argv[1:4])
    font = c_bytes(font_c.read_text(encoding="latin-1"), "lgfx_efont_ja_24")
    start = 23 + int.from_bytes(font[21:23], "big")
    # 索引表は「最初のブロックまでの距離」から大きさが分かる
    pos = start + int.from_bytes(font[start:start + 2], "big")
    glyphs = {}
    while (code := int.from_bytes(font[pos:pos + 2], "big")):
        glyphs[code] = font[pos:pos + font[pos + 2]]
        pos += font[pos + 2]
    tokens = "".join(json.loads(config.read_text(encoding="utf-8"))["text_tokens"])
    ui = "".join(p.read_text(encoding="utf-8") for p in out.parent.glob("*.cpp"))

    def level1(ch):
        try:
            b = ch.encode("shift_jis")
        except UnicodeEncodeError:
            return False
        return len(b) == 2 and 0x8140 <= int.from_bytes(b, "big") <= 0x9872
    kana = "".join(map(chr, range(0x3041, 0x30FF)))
    want = {ord(c) for c in tokens if level1(c)} | {ord(c) for c in ui + kana + "、。！？「」…"}
    codes = sorted(c for c in want if c in glyphs)
    blocks = [codes[i:i + 64] for i in range(0, len(codes), 64)]
    table, body, distance = bytearray(), bytearray(), 4 * len(blocks)
    for i, block in enumerate(blocks):
        data = b"".join(glyphs[c] for c in block)
        table += distance.to_bytes(2, "big") + (0xFFFF if i == len(blocks) - 1 else block[-1]).to_bytes(2, "big")
        body += data
        distance = len(data)
    out.write_bytes(font[:start] + table + body + bytes(2))
    print(f"{len(glyphs)} -> {len(codes)} 文字, {len(font)} -> {out.stat().st_size} バイト")


if __name__ == "__main__":
    main()
