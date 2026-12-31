#pragma once
#include "chibi_asr/chibi_asr.h"
#include <cstdint>
#include <vector>

struct Heard {
    std::string text, kana;      // 漢字かな交じり（表示用）と読み（対話用）
    double audio_s = 0;          // 発話の長さ
    int asr_ms = 0;              // 認識の計算時間
    int wait_ms = 0;             // 話し終わりと判定してから結果が出るまで
    bool ok = false;
};
bool listener_begin(chibi_asr::Recognizer *rec);
// 発話を 1 回聞き取って認識する。会話モードの終了や USB コマンドで中断したら ok = false
Heard listener_wait();
Heard listener_recognize(std::vector<int16_t> &&pcm);   // 録音済みの 16 kHz 音声を認識（USB 試験用）
struct MicReport { float rms = 0; int peak = 0; float zero_ratio = 0; int speech_frames = 0, frames = 0; };
MicReport listener_mic_check(int ms);
