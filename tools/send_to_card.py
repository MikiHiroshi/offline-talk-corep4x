"""CoreP4X に差した microSD の /CoreP4X フォルダーへ、USB 経由でファイルを送る（カードを抜かずに済む）
  python tools/send_to_card.py COM3 chibi_llm.bin sdcard/CoreP4X/knowledge.txt
書き換えた後は、本体を再起動すると読み込まれる"""
import os
import sys
import time
import zlib

import serial

BLOCK = 8192   # 本体の受信バッファーからあふれない大きさ
port = serial.Serial()
port.port, port.baudrate, port.timeout, port.write_timeout = sys.argv[1], 115200, 10, 20
port.dtr = port.rts = False
port.open()
for path in sys.argv[2:]:
    data = open(path, "rb").read()
    name = os.path.basename(path)
    port.reset_input_buffer()
    port.write(f"PUT {name} {len(data)} {zlib.crc32(data)}\n".encode())
    line = b""
    while b"@GO" not in line and b"@ERR" not in line:
        line = port.readline()
        if not line:
            sys.exit("応答がありません")
    if b"@ERR" in line:
        sys.exit(f"{name}: カードに書けません")
    start = time.time()
    for at in range(0, len(data), BLOCK):
        port.write(data[at:at + BLOCK])
        log = b""
        while not log.endswith(b"+"):   # 「+」= 1 ブロック受け取った。ログが混ざっても読み飛ばす
            c = port.read(1)
            log += c
            if not c or b"@ERR put" in log:
                sys.exit(f"{name}: {at} バイト目で止まりました {log[-80:].decode(errors='replace')}")
    while not (b"@PUT ok" in line or b"@ERR put" in line):
        line = port.readline()
        if not line:
            sys.exit(f"{name}: 完了の応答がありません")
    print(line.decode(errors="replace").strip(), f"{len(data) / 1e6:.1f} MB, {time.time() - start:.0f} 秒", flush=True)
