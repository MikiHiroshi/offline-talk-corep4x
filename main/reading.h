#pragma once
#include <string>
// 漢字かな交じり文 → 発音どおりのひらがな（Kana-C Mini、"dict" パーティションの 13.5 万語を直接参照）
bool reading_begin();
std::string reading_of(const std::string &text);
// 声に出すための読み。読み違えやすい言葉を speech_fix.h の表で直す
std::string speech_of(const std::string &text);
