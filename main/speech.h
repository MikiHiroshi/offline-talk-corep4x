#pragma once
#include <cstdint>
#include <string>
struct SpeechStats { int first_ms = 0; int synth_ms = 0; int audio_ms = 0; };
bool speech_begin();
// 返事を 1 文ずつ受け取りながら話す: open → add（文ごと）→ close（話し終わるまで待つ）
void speech_open();
bool speech_add(const std::string &kana);
bool speech_close(SpeechStats *stats = nullptr);
// かなの文章を合成しながら再生する。最後まで話し終えたら true（app.stop_speech で中断）
bool speech_say(const std::string &kana, SpeechStats *stats = nullptr);
void speaker_open();   // マイクとスピーカーは同じ I2S を共有するので、使う前に切り替える
void mic_open();
void audio_close();
