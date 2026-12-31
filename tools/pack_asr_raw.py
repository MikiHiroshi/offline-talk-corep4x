"""chibi-ASR の model.bin を、Flash から直接読める無圧縮の形に直す: python pack_asr_raw.py asr_f32.bin asr_raw.bin
入力は convert.py を --fp16-aux なしで実行したもの。先頭 4096 バイトがヘッダー、その後ろが重み（64 バイト境界を保つため）"""
import struct
import sys
import zlib

src = open(sys.argv[1], "rb").read()
magic, flags, raw_size, packed_size, crc = struct.unpack("<5I", src[:20])
data = src[32:32 + packed_size]
if flags & 1:
    data = zlib.decompress(data)
assert len(data) == raw_size and zlib.crc32(data) == crc and not flags & ~1, hex(flags)
open(sys.argv[2], "wb").write(struct.pack("<5I", magic, 0, raw_size, raw_size, crc).ljust(4096, b"\0") + data)
print("asr_raw:", raw_size + 4096, hex(raw_size + 4096))
