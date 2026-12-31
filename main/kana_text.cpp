#include "kana_text.h"
#include <cstdint>

// UTF-8 を 1 文字ずつ取り出す
static size_t next_char(const std::string &s, size_t i, uint32_t *cp) {
    const unsigned char c = s[i];
    size_t n = c < 0x80 ? 1 : c < 0xe0 ? 2 : c < 0xf0 ? 3 : 4;
    if (i + n > s.size()) n = 1;
    *cp = n == 1 ? c : c & (0x7f >> n);
    for (size_t k = 1; k < n; k++) *cp = *cp << 6 | (s[i + k] & 0x3f);
    return n;
}

std::vector<std::string> split_sentences(const std::string &text) {
    static const char *marks[] = {"。", "！", "？"};
    std::vector<std::string> out;
    size_t start = 0;
    for (size_t i = 0; i + 3 <= text.size();) {
        uint32_t cp;
        const size_t n = next_char(text, i, &cp);
        i += n;
        for (auto *m : marks)
            if (n == 3 && text.compare(i - 3, 3, m) == 0) { out.push_back(text.substr(start, i - start)); start = i; }
    }
    if (start < text.size()) out.push_back(text.substr(start));
    return out;
}

std::pair<std::string, std::string> split_half(const std::string &text) {
    size_t i = 0;
    uint32_t cp;
    while (i < text.size() / 2) i += next_char(text, i, &cp);
    // 小さいかな・長音から始まらないようにずらす
    while (i < text.size()) {
        const size_t n = next_char(text, i, &cp);
        if (!(cp == 0x30fc || cp == 0x3083 || cp == 0x3085 || cp == 0x3087 || cp == 0x3063 || cp == 0x3093)) break;
        i += n;
    }
    return {text.substr(0, i), text.substr(i)};
}
