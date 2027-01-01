#pragma once
#include "reading.h"
#include <cstring>
#include <string>
#include <vector>
// 日本語（UTF-8）の文字列を扱う小さな道具
inline std::vector<std::string> split(const std::string &s, const std::string &mark) {
    std::vector<std::string> out;
    for (size_t a = 0; a <= s.size();) {
        size_t b = s.find(mark, a);
        if (b == std::string::npos) b = s.size();
        if (b > a) out.push_back(s.substr(a, b - a));
        a = b + mark.size();
    }
    return out;
}
inline void replace_all(std::string &s, const char *from, const char *to) {
    for (size_t at = 0; (at = s.find(from, at)) != std::string::npos; at += strlen(to)) s.replace(at, strlen(from), to);
}
inline bool has(const std::string &s, const char *word) { return s.find(word) != std::string::npos; }
inline bool starts(const std::string &s, const char *word) { return !s.compare(0, strlen(word), word); }
inline bool ends(const std::string &s, const char *word) {
    const size_t n = strlen(word);
    return s.size() >= n && !s.compare(s.size() - n, n, word);
}
// 「マイケル・ジャクソン」と、聞き取りの「マイケルジャクソン」を同じに扱う
inline std::string dotless(std::string s) { replace_all(s, "・", ""); return s; }
// 比べるための読み（かな）。句読点は除く
inline std::string spoken(const std::string &text) {
    std::string s = reading_of(text);
    for (const char *mark : {"。", "、", "？", "！", "?", " "}) replace_all(s, mark, "");
    return s;
}
