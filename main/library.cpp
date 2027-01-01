#include "library.h"
#include "sd_store.h"
#include "text_util.h"
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <fcntl.h>
#include <unistd.h>

#ifndef O_BINARY
#define O_BINARY 0   // Windows の試験用
#endif

namespace {
constexpr size_t BLOCK = LIBRARY_BLOCK, MAX_HITS = 256;
const char *PATH = SD_FOLDER "/library.idx";
int count = 0;
unsigned postings = 0;
char *area = nullptr;   // 知識ノートと共用の作業場所。同時には使わない
}

// 読みの書き方をそろえる。辞書は「てーこー」、音声認識は「テイコウ」と書くので、伸ばす音をどちらも「ー」にする
std::string folded(const std::string &original) {
    std::string kana = dotless(original);
    for (const auto &[from, to] : {std::pair{"ゔぁ", "ば"}, {"ゔぃ", "び"}, {"ゔぇ", "べ"}, {"ゔぉ", "ぼ"}, {"ゔ", "ぶ"}}) replace_all(kana, from, to);
    static const char *const row[] = {"あかさたなはまやらわがざだばぱゃぁ", "いきしちにひみりぎじびぴぃ", "うくすつぬふむゆるぐずぶぷゅぅ", "えけせてねへめれげぜでべぺぇ", "おこそとのほもよろごぞどぼぽょぉ"};
    std::string out;
    int vowel = -1;
    for (size_t i = 0; i < kana.size();) {
        const unsigned char c = kana[i];
        const size_t n = c < 0x80 ? 1 : c < 0xe0 ? 2 : c < 0xf0 ? 3 : 4;
        std::string ch = kana.substr(i, n);
        i += n;
        if (ch == "を") ch = "お"; else if (ch == "づ") ch = "ず"; else if (ch == "ぢ") ch = "じ";
        const bool longer = vowel >= 0 && (starts(row[vowel], ch.c_str()) || (vowel == 3 && ch == "い") || (vowel == 4 && ch == "う"));
        if (longer) ch = "ー";   // 母音は各行の先頭の字
        else if (ch != "ー") {
            vowel = -1;
            for (int v = 0; n == 3 && v < 5; v++) if (strstr(row[v], ch.c_str())) vowel = v;
        }
        out += ch;
    }
    return out;
}

// 読みが含まれるか。図書館の名前は数が多く、「昨日の（きのーの）」がバンドのキノー、「遊びをするか、たのしみ」の中が
// 交野市（かたのし）になるなど、偶然重なりやすい。4 文字以下の名前は書き取った字が合うときだけ、6 文字以下は文の始まりだけ認める
static bool heard_in(const std::string &q, const char *sound, bool name) {
    const size_t n = strlen(sound);
    if (n < 9 || (name && n < 15)) return false;
    return name && n < 21 ? !q.compare(0, n, sound) : q.find(sound) != std::string::npos;
}

size_t match_ways(char *way, const Question &q, bool library) {
    size_t best = 0;
    while (way) {
        char *const next_way = strchr(way, WAY);
        if (next_way) *next_way = 0;
        size_t length = 0;
        bool all = true;
        for (char *key = way; key && all;) {
            char *const next_key = strchr(key, KEY), *const sound = strchr(key, KANA);
            if (next_key) *next_key = 0;
            if (!sound) { all = false; break; }
            *sound = 0;
            char *const second = strchr(sound + 1, KANA), *const right = second ? second + 1 : sound + 1;
            if (second) *second = 0;
            const size_t n = strlen(right);
            // 「歯（は）」「血（ち）」のような短い読みはどこにでも現れるので、3 文字以上のときだけ読みで比べる
            const bool written = strstr(q.text.c_str(), key);
            all = written || heard_in(q.by_dict, sound + 1, library && key == way) || heard_in(q.by_ear, right, library && key == way);
            length += n * 2 + written;   // 「国歌」と「国花」のように読みが同じなら、字も合うほう
            key = next_key ? next_key + 1 : nullptr;
        }
        if (all) best = std::max(best, length);   // 条件が細かい項目を優先
        way = next_way ? next_way + 1 : nullptr;
    }
    return best;
}

int library_load(char *shared) {
    count = 0;
    area = shared;
    if (!area) return 0;
    const int fd = open(PATH, O_RDONLY | O_BINARY);
    if (fd < 0) return 0;
    const int n = read(fd, area, 512);
    close(fd);
    if (n != 512) return 0;
    area[511] = 0;
    char format[8] = {};
    if (sscanf(area, "%7s %d %u", format, &count, &postings) != 3 || strcmp(format, LIBRARY_FORMAT)) count = 0;
    return count;
}

bool library_answer(const Question &asked, std::string *answer, std::string *full_name) {
    const Question q{dotless(asked.text), asked.by_dict, asked.by_ear};
    if (!count) return false;
    // 「富士山の次に高い山は？」「東京以外の都市は？」は、その名前の説明では答えにならない
    for (const char *other : {"の次に", "以外の", "以外に", "よりも"}) if (has(q.text, other)) return false;
    size_t best = 0;
    std::string best_name;
    bool best_written = false;
    std::vector<uint32_t> want;
    auto add = [&](const std::string &s, size_t shortest) {
        for (size_t i = 0; i < s.size(); i += char_bytes(s[i]))
            prefix_hashes(s.c_str() + i, [&](size_t n, uint32_t h) { if (n >= shortest) want.push_back(h); });
    };
    add(q.text, 1);
    add(q.by_dict, 3);
    if (q.by_ear != q.by_dict) add(q.by_ear, 3);
    std::sort(want.begin(), want.end());
    want.erase(std::unique(want.begin(), want.end()), want.end());

    const int fd = open(PATH, O_RDONLY | O_BINARY);
    if (fd < 0) return false;
    std::vector<uint32_t> hits;
    lseek(fd, LIBRARY_HEAD, SEEK_SET);
    auto w = want.begin();
    for (unsigned left = postings; left && w != want.end();) {
        const int n = read(fd, area, std::min<size_t>(BLOCK, (left * sizeof(Posting) + 511) / 512 * 512));
        if (n <= 0) break;
        const unsigned here = std::min<unsigned>(left, n / sizeof(Posting));
        const Posting *const p = reinterpret_cast<const Posting *>(area), *const end = p + here;
        if (end[-1].hash >= *w)   // この区画に当たりがなければ、まるごと飛ばす
            for (const Posting *at = p; at < end && w != want.end();) {
                if (at->hash < *w) at++;
                else if (at->hash > *w) ++w;
                else { if (hits.size() < MAX_HITS) hits.push_back(at->at); at++; }
            }
        left -= here;
    }
    std::sort(hits.begin(), hits.end());   // 前へ前へと読むほうが、カードの読み出しが速い
    hits.erase(std::unique(hits.begin(), hits.end()), hits.end());
    bool found = false;
    for (const uint32_t at : hits) {
        const uint32_t from = at / 512 * 512, skip = at - from;
        if (lseek(fd, from, SEEK_SET) < 0) break;
        int n = read(fd, area, 1024);
        if (n <= int(skip)) break;
        char *line = area + skip, *nl = static_cast<char *>(memchr(line, '\n', n - skip));
        if (!nl && n == 1024) {
            const int more = read(fd, area + 1024, MAX_RECORD);
            if (more > 0) n += more;
            nl = static_cast<char *>(memchr(line, '\n', n - skip));
        }
        if (!nl) continue;
        *nl = 0;
        char *const ways = strchr(line, WAY);
        if (!ways) continue;
        *ways = 0;
        const std::string name(ways + 1, strcspn(ways + 1, "\x1f"));
        const size_t score = match_ways(ways + 1, q, true);
        if (!score) continue;
        // 書き取った名前と一致するもの → 長い名前（「井上健太」なら「井上健」より先）→ 条件が細かいもの → 先に並ぶもの（よく知られたもの）
        const bool written = has(q.text, name.c_str());
        bool better = !found || (written != best_written ? written : score > best);
        if (found && written && best_written && name != best_name) {
            if (has(name, best_name.c_str())) better = true;
            else if (has(best_name, name.c_str())) better = false;
        }
        if (better) { best = score; best_name = name; best_written = written; *answer = line; found = true; }
    }
    close(fd);
    *full_name = best_written && best_name.size() >= 15 ? best_name : std::string();
    return found;
}
