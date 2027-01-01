// 知識ノートの試験（PC 用）: knowledge_test dict.bin < 質問（1 行 1 件）。出力: 答え（なければ空） TAB 読み
// 「読み:」で始まる行は、その文の読みだけを返す
#include "../main/knowledge.h"
#include "../main/library.h"
#include "../main/reading.h"
#include "../main/speech_fix.h"
#include "kana_c.h"
#include <cstdio>
#include <fstream>
#include <iostream>
#include <iterator>
static kana_reader_t reader;
static kana_workspace_t work;
std::string reading_of(const std::string &t) {
    static char out[4096];
    return kana_convert(&reader, &work, t.c_str(), out, sizeof out, KANA_SPOKEN | KANA_NUMBERS | KANA_KEEP_ASCII) < 0 ? "" : out;
}
std::string speech_of(const std::string &t) { return speech_safe(reading_of(speech_fix(t))); }
int main(int, char **v) {
    std::ifstream in(v[1], std::ios::binary);
    const std::string dict((std::istreambuf_iterator<char>(in)), {}), mark = "読み:";
    if (kana_open(&reader, dict.data(), dict.size()) != KANA_OK) return 2;
    int books;
    const int facts = knowledge_load(&books);
    fprintf(stderr, "%d 件\n", facts + books);
    for (std::string s, a; std::getline(std::cin, s);) {
        a.clear();
        if (!s.compare(0, mark.size(), mark)) a = s.substr(mark.size());
        else {
            const size_t tab = s.find('\t');   // 「質問 TAB 音声認識のカナ」
            knowledge_answer(s.substr(0, tab), &a, tab == std::string::npos ? "" : s.substr(tab + 1));
        }
        printf("%s\t%s\n", ruby(a, false).c_str(), a.empty() ? "" : reading_of(speech_fix(ruby(a, true))).c_str());
    }
}
