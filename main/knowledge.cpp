#include "knowledge.h"
#include "sd_store.h"
#include "text_util.h"
#include <cmath>
#include <cstdio>
#include <cstdlib>

// 1 行 1 件: 「言葉 言葉 / 言葉 言葉 = 答え」。空白で並べた言葉が全部含まれれば答える。/ は「または」
// 音声認識は漢字を取り違えるので、質問も言葉も読み（かな）に直して比べる
namespace {
struct Key { std::string text, kana; };
struct Entry { std::vector<std::vector<Key>> ways; std::string answer; };
std::vector<Entry> entries;

// 「12たす3」「三かける四」などの四則計算。数は漢数字（千まで）と算用数字
bool number_at(const std::string &s, size_t &i, double *value) {
    static const char *digit[] = {"〇", "一", "二", "三", "四", "五", "六", "七", "八", "九"};
    double total = 0, unit = 0;
    bool any = false;
    while (i < s.size()) {
        if (isdigit((unsigned char)s[i])) {
            char *end;
            unit = strtod(s.c_str() + i, &end);
            i = end - s.c_str();
            any = true;
            continue;
        }
        int d = -1;
        for (int k = 0; k < 10; k++) if (!s.compare(i, 3, digit[k])) d = k;
        const double scale = !s.compare(i, 3, "十") ? 10 : !s.compare(i, 3, "百") ? 100 : !s.compare(i, 3, "千") ? 1000 : 0;
        if (d < 0 && scale == 0) break;
        if (scale) { total += (unit ? unit : 1) * scale; unit = 0; } else unit = d;
        i += 3;
        any = true;
    }
    *value = total + unit;
    return any;
}
bool calculate(std::string s, std::string *answer) {
    static const char *fullwidth[] = {"０", "１", "２", "３", "４", "５", "６", "７", "８", "９"};
    char to[2] = {};
    for (int k = 0; k < 10; k++) { to[0] = char('0' + k); replace_all(s, fullwidth[k], to); }
    replace_all(s, " ", ""); replace_all(s, ",", "");
    static const struct { const char *word; char op; } words[] = {
        {"足す", '+'}, {"たす", '+'}, {"タス", '+'}, {"プラス", '+'}, {"＋", '+'}, {"+", '+'},
        {"引く", '-'}, {"ひく", '-'}, {"マイナス", '-'}, {"−", '-'}, {"-", '-'},
        {"掛ける", '*'}, {"かける", '*'}, {"×", '*'}, {"*", '*'}, {"割る", '/'}, {"わる", '/'}, {"÷", '/'},
    };
    for (auto &w : words) {
        const size_t at = s.find(w.word);
        if (at == std::string::npos || at == 0) continue;
        // 演算の言葉の直前まで続く数を探す
        for (size_t a = 0; a < at; a++) {
            size_t i = a, j = at + strlen(w.word);
            double x, y;
            if ((s[a] & 0xC0) == 0x80 || !number_at(s, i, &x) || i != at || !number_at(s, j, &y)) continue;
            if (w.op == '/' && y == 0) { *answer = "0で割ることはできないんだよ。"; return true; }
            const double r = w.op == '+' ? x + y : w.op == '-' ? x - y : w.op == '*' ? x * y : x / y;
            if (std::fabs(r) > 999999) return false;
            char text[96];
            const bool whole = std::fabs(r - std::round(r)) < 1e-9;
            if (whole) snprintf(text, sizeof text, "答えは%s%.0fだよ。", r < 0 ? "マイナス" : "", std::fabs(r));
            else snprintf(text, sizeof text, "だいたい%s%.2fだよ。", r < 0 ? "マイナス" : "", std::fabs(r));
            *answer = text;
            return true;
        }
    }
    return false;
}
}  // namespace

int knowledge_load() {
    entries.clear();
    FILE *f = fopen(SD_FOLDER "/knowledge.txt", "r");
    if (!f) return 0;
    char line[512];
    while (fgets(line, sizeof line, f) && entries.size() < 2000) {
        std::string s = line;
        if (!s.compare(0, 3, "\xEF\xBB\xBF")) s.erase(0, 3);   // メモ帳が付ける BOM
        while (!s.empty() && (s.back() == '\n' || s.back() == '\r' || s.back() == ' ')) s.pop_back();
        replace_all(s, "　", " "); replace_all(s, "＝", "="); replace_all(s, "／", "/");
        const size_t eq = s.find('=');
        if (s.empty() || s[0] == '#' || eq == std::string::npos) continue;
        Entry e;
        e.answer = s.substr(eq + 1);
        e.answer.erase(0, e.answer.find_first_not_of(' ') == std::string::npos ? e.answer.size() : e.answer.find_first_not_of(' '));
        for (auto &way : split(s.substr(0, eq), "/")) {
            std::vector<Key> keys;
            for (auto &word : split(way, " ")) keys.push_back({word, spoken(word)});
            if (!keys.empty()) e.ways.push_back(keys);
        }
        if (!e.ways.empty() && !e.answer.empty()) entries.push_back(std::move(e));
    }
    fclose(f);
    return int(entries.size());
}

bool knowledge_answer(const std::string &heard, std::string *answer) {
    std::string question = heard;
    replace_all(question, "首府", "首都");   // 聞き違えられやすい言葉
    if (calculate(question, answer)) return true;
    const std::string q = spoken(question);
    size_t best = 0;
    for (auto &e : entries)
        for (auto &way : e.ways) {
            size_t length = 0;
            bool all = true;
            for (auto &k : way) {
                // 「歯（は）」「血（ち）」のような短い読みはどこにでも現れるので、3 文字以上のときだけ読みで比べる
                all = all && (question.find(k.text) != std::string::npos || (k.kana.size() >= 9 && q.find(k.kana) != std::string::npos));
                length += k.kana.size();
            }
            if (all && length > best) { best = length; *answer = e.answer; }   // 条件が細かい項目を優先
        }
    return best > 0;
}
