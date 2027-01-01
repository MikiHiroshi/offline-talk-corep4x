#pragma once
#include <cstdint>
#include <functional>
#include <string>
struct BrainStats { int prompt_ms = 0, first_ms = 0, total_ms = 0, prompt_tokens = 0, reply_tokens = 0; bool from_knowledge = false; };
// chibi-llm（6,670 万パラメータ）を microSD から PSRAM へ読み込む。progress は 0〜100
// scratch は内蔵 RAM の作業場所。音声認識と同時には動かないので、認識器のものを共用する
bool brain_begin(void *scratch, size_t scratch_bytes, std::string *why, const std::function<void(int)> &progress);
// 返事を作る。1 文できるたびに say を呼ぶ
bool brain_reply(const std::string &heard, const std::string &kana, const std::function<void(const std::string &)> &say, BrainStats *stats);
void brain_lend();     // 最終段の重みの場所（約 3.3 MB）を音声認識に貸す。brain_reply が自動で取り戻す
bool brain_check();    // 試験用: 貸し借りの後も重みが元どおりか
void brain_forget();    // 会話の記憶を消す
bool brain_prepare();   // 次の発話に備えて、変わらない部分を先に計算する（話している間に呼ぶ）
