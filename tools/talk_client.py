"""USB シリアルから CoreP4X_OfflineTalk を試験する。

  python tools/talk_client.py COM3 "ASK こんにちわ" "WAV test.wav" INFO
WAV は 16 kHz / 16 bit / モノラル。マイクを通さず、認識 → 返答 → 読み上げを実機で実行する。
"""
import sys
import time
import wave

import serial

sys.stdout.reconfigure(encoding="utf-8")


def main():
    port = serial.Serial()
    port.port, port.baudrate, port.timeout = sys.argv[1], 115200, 0.2
    port.dtr = port.rts = False   # つないだだけでリセットさせない
    port.open()

    def wait(marks, limit):
        end, buf = time.time() + limit, b""
        while time.time() < end:
            buf += port.readline()
            if buf.endswith(b"\n"):
                line = buf.decode("utf-8", "replace").rstrip()
                buf = b""
                if line:
                    print("   ", line, flush=True)
                if any(m in line for m in marks):
                    return True
        print("    （時間切れ）")
        return False

    for command in sys.argv[2:]:
        print(">", command, flush=True)
        name, _, arg = command.partition(" ")
        if name == "WAIT":   # 指定秒数だけログを見る
            wait(["\0"], float(arg))
            continue
        if name == "BOOT":   # 再起動の完了を待つ
            wait(["Returned from app_main", "@FATAL"], 25)
            continue
        if name == "WAV":
            with wave.open(arg) as w:
                assert (w.getframerate(), w.getsampwidth(), w.getnchannels()) == (16000, 2, 1), "16 kHz mono 16 bit"
                data = w.readframes(w.getnframes())
            port.write(f"PCM {len(data)}\n".encode())
            for i in range(0, len(data), 4096):
                port.write(data[i:i + 4096])
        else:
            port.write((command + "\n").encode("utf-8"))
        wait(["@DONE", "@FATAL", "@ERR"], 15)
    port.close()


if __name__ == "__main__":
    main()
