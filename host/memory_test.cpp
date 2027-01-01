// 覚える・忘れる・思い出す言い回しの試験（PC 用）: memory_test dict.bin < 発話（1 行 1 件、「## 」で始まる行は会話の切れ目と再起動）
#include "../main/knowledge.h"
#include "../main/speech_fix.h"
#include "../main/memory.h"
#include "../main/reading.h"
#include "kana_c.h"
#include <cstdio>
#include <iostream>
#include <iterator>
#include <fstream>
static kana_reader_t reader;
static kana_workspace_t work;
std::string reading_of(const std::string &t) {
    static char out[4096];
    return kana_convert(&reader, &work, t.c_str(), out, sizeof out, KANA_SPOKEN | KANA_NUMBERS | KANA_KEEP_ASCII) < 0 ? "" : out;
}
std::string speech_of(const std::string &t) { return speech_safe(reading_of(speech_fix(t))); }
int main(int, char **v) {
    std::ifstream in(v[1], std::ios::binary);
    const std::string dict((std::istreambuf_iterator<char>(in)), {});
    if (kana_open(&reader, dict.data(), dict.size()) != KANA_OK) return 2;
    int books;
    knowledge_load(&books); memory_load();
    for (std::string s, a; std::getline(std::cin, s);) {
        if (!s.compare(0, 2, "##")) { memory_end_talk(); printf("%s（再読込 %d 件）\n", s.c_str(), memory_load()); continue; }
        const size_t bar = s.find('|');   // 「漢字の結果|かなの結果」
        if (bar != std::string::npos) s = memory_repair(s.substr(0, bar), s.substr(bar + 1));
        a.clear();
        const char *by = memory_answer(s, &a) ? "記憶" : knowledge_answer(s, &a) ? "知識" : memory_unknown(s, &a) ? "未知" : "雑談";
        printf("%-6s %s → %s\n", by, s.c_str(), a.c_str());
    }
}
