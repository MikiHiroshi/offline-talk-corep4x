#pragma once
#include <string>
// 漢字かな交じり文 → 発音どおりのひらがな（Kana-C Mini、"dict" パーティションの 13.5 万語を直接参照）
bool reading_begin();
std::string reading_of(const std::string &text);
