#pragma once
#include <string>
#include <vector>
// 読み上げ用に文ごとに分ける（区切りの記号は残す）
std::vector<std::string> split_sentences(const std::string &text);
// UTF-8 の文字数の中央で 2 つに分ける
std::pair<std::string, std::string> split_half(const std::string &text);
