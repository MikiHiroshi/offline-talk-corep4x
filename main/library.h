#pragma once
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>
// 図書館: 数万件の知識を microSD の library.idx に置いたまま探す。目次は PC の host/library_build.cpp が作る
//
// 先頭 16 KB: 「KLIB2 件数 目次の数」。続いて目次 {言葉のハッシュ, 記録の位置} をハッシュ順に並べ、そのあとに記録（1 件 1 行）
// 質問に含まれる語の候補を全部ハッシュにして並べ、目次を先頭から 1 回だけ流し読みして突き合わせる。当たった記録だけを読む
constexpr char WAY = '\x1e', KEY = '\x1d', KANA = '\x1f';
constexpr char RUBY = '\x02', RUBY_KANA = '\x03', RUBY_END = '\x04';   // 答えの中の読みがな: \x02 織田信長 \x03 オダノブナガ \x04
struct Posting { uint32_t hash, at; };
constexpr size_t LIBRARY_HEAD = 16384, LIBRARY_BLOCK = 16384, MAX_RECORD = 4096, HASH_CHARS = 12;
constexpr const char *LIBRARY_FORMAT = "KLIB2";

inline size_t char_bytes(unsigned char c) { return c < 0x80 ? 1 : c < 0xe0 ? 2 : c < 0xf0 ? 3 : 4; }
// s の先頭から最大 HASH_CHARS 文字の FNV-1a。1 文字進むごとに use(文字数, ハッシュ) を呼ぶ
template <class F> void prefix_hashes(const char *s, F use) {
    uint32_t h = 2166136261u;
    for (size_t n = 1; *s && n <= HASH_CHARS; n++) {
        for (size_t k = char_bytes(*s); k && *s; k--) h = (h ^ uint8_t(*s++)) * 16777619u;
        use(n, h);
    }
}
inline uint32_t key_hash(const char *s) { uint32_t last = 0; prefix_hashes(s, [&](size_t, uint32_t h) { last = h; }); return last; }

std::string folded(const std::string &kana);   // 伸ばす音などの書き方をそろえた読み

// 読みがなの印が付いた答えから、画面に出す文（kana = false）か、声に出す文（true）を作る
inline std::string ruby(const std::string &s, bool kana) {
    std::string out;
    bool name = false, sound = false;
    for (const char c : s) {
        if (c == RUBY) name = true;
        else if (c == RUBY_KANA) { name = false; sound = true; }
        else if (c == RUBY_END) sound = false;
        else if (kana ? !name : !sound) out += c;
    }
    return out;
}

// 質問。text は書き取った文、by_dict はその読み、by_ear は音声認識が別に出したカナ
struct Question { std::string text, by_dict, by_ear; };
// 1 件の言い方（WAY で区切る）のうち、全部の言葉が質問に含まれるものの点数。なければ 0。line は書き換わる
size_t match_ways(char *ways, const Question &q, bool library = false);

int library_load(char *shared);                                              // 件数。ファイルがなければ 0。shared は LIBRARY_BLOCK バイトの作業場所
// full_name: 5 文字以上の名前がそのまま質問に書かれていたら、その名前
bool library_answer(const Question &q, std::string *answer, std::string *full_name);
