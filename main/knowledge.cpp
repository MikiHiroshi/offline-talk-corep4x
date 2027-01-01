#include "knowledge.h"
#include "library.h"
#include "sd_store.h"
#include "text_util.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <dirent.h>
#include <fcntl.h>
#include <unistd.h>
#ifdef ESP_PLATFORM
#include <esp_heap_caps.h>
#endif

// 1 行 1 件: 「言葉 言葉 / 言葉 言葉 = 答え」。空白で並べた言葉が全部含まれれば答える。/ は「または」
// 音声認識は漢字を取り違えるので、質問も言葉も読み（かな）に直して比べる
//
// 知識は microSD に置いたまま探す。PSRAM の余裕は約 120 KB しかなく、1 件約 400 バイトを載せると数百件で足りなくなるため。
// 起動時に knowledge*.txt をまとめ、読みを付けた索引 knowledge.idx を作る（中身が変わったときだけ）。質問のたびに索引を先頭から流し読みする
// 索引の 1 行: 答え \x1e 言い方 \x1e 言い方…、言い方 = 言葉 \x1d 言葉…、言葉 = 書いたまま \x1f 辞書の読み \x1f 正しい読み（辞書と違うときだけ）
namespace {
constexpr size_t BLOCK = 16384;   // ブロックは SD の DMA がそのまま書ける大きさと位置にそろえる
const char *INDEX = SD_FOLDER "/knowledge.idx", *NEW_INDEX = SD_FOLDER "/knowledge.new";
constexpr const char *FORMAT = "KIDX3";              // 索引の形や、読みの付け方を変えたら番号を上げる
char *area = nullptr;                                // [前のブロックの残り MAX_RECORD][ブロック BLOCK][終端]
int count = 0;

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

// 1 行ずつ渡す。長すぎる行は渡さない
template <class F> bool each_line(const char *path, F use) {
    const int fd = open(path, O_RDONLY);
    if (fd < 0) return false;
    char *const block = area + MAX_RECORD;
    size_t left = 0;
    bool skip = false;
    for (int n; (n = read(fd, block, BLOCK)) > 0;) {
        char *at = block - left, *const end = block + n;
        for (char *nl; (nl = static_cast<char *>(memchr(at, '\n', end - at))); at = nl + 1) {
            *nl = 0;
            if (!skip && !use(at, size_t(nl - at))) { close(fd); return true; }
            skip = false;
        }
        left = end - at;
        if (left >= MAX_RECORD) { left = 0; skip = true; }
        memmove(block - left, at, left);
    }
    if (left && !skip) { *block = 0; use(block - left, left); }
    close(fd);
    return true;
}

// knowledge.txt、knowledge_science.txt など。名前の順に並べる
std::vector<std::string> sources() {
    std::vector<std::string> names;
    if (DIR *d = opendir(SD_FOLDER)) {
        while (dirent *e = readdir(d)) {
            const std::string n = e->d_name;
            if (starts(n, "knowledge") && ends(n, ".txt")) names.push_back(n);
        }
        closedir(d);
    }
    std::sort(names.begin(), names.end());
    return names;
}

std::string record_of(std::string s) {
    if (!s.compare(0, 3, "\xEF\xBB\xBF")) s.erase(0, 3);   // メモ帳が付ける BOM
    while (!s.empty() && (s.back() == '\r' || s.back() == ' ')) s.pop_back();
    if (s.empty() || s[0] == '#') return {};
    replace_all(s, "　", " "); replace_all(s, "＝", "="); replace_all(s, "／", "/");
    const size_t eq = s.find('=');
    if (eq == std::string::npos) return {};
    const size_t from = s.find_first_not_of(' ', eq + 1);
    if (from == std::string::npos) return {};
    std::string out = s.substr(from);
    bool any = false;
    for (auto &way : split(s.substr(0, eq), "/")) {
        bool first = true;
        for (auto &word : split(way, " ")) {
            out += first ? WAY : KEY;
            const std::string by_dict = folded(spoken(word)), right = folded(speech_of(word));   // 辞書の読み違いは質問側でも同じように起きる。カナの聞き取りには正しい読みが要る
            out += word + KANA + by_dict;
            if (right != by_dict) out += KANA + right;
            first = false;
            any = true;
        }
    }
    return any && out.size() < MAX_RECORD - 1 ? out : std::string();
}

bool build_index(const std::vector<std::string> &names, unsigned sum) {
    FILE *out = fopen(NEW_INDEX, "wb");
    if (!out) return false;
    int n = 0;
    bool ok = fprintf(out, "%s %08x %8d\n", FORMAT, sum, 0) > 0;
    for (auto &name : names) each_line((std::string(SD_FOLDER "/") + name).c_str(), [&](char *line, size_t) {
        const std::string r = record_of(line);
        if (!r.empty()) { ok = fwrite(r.data(), 1, r.size(), out) == r.size() && fputc('\n', out) != EOF && ok; n++; }
        return true;
    });
    // 件数は最後に書く。途中で電源が切れたら 0 件のままなので、次の起動で作り直す
    ok = fseek(out, 0, SEEK_SET) == 0 && fprintf(out, "%s %08x %8d\n", FORMAT, sum, n) > 0 && ok;
    ok = fclose(out) == 0 && ok;
    if (!ok) { unlink(NEW_INDEX); return false; }
    unlink(INDEX);
    return rename(NEW_INDEX, INDEX) == 0;
}
}  // namespace

int knowledge_load(int *books) {
    count = *books = 0;
    if (!area) {
#ifdef ESP_PLATFORM
        area = static_cast<char *>(heap_caps_aligned_alloc(128, MAX_RECORD + BLOCK + 128, MALLOC_CAP_SPIRAM | MALLOC_CAP_DMA));
#else
        area = static_cast<char *>(malloc(MAX_RECORD + BLOCK + 128));
#endif
        if (!area) return 0;
    }
    *books = library_load(area);
    // 本体には時計がないので、更新日時ではなく中身で見分ける（FNV-1a）
    const auto names = sources();
    unsigned sum = 2166136261u;
    for (auto &name : names) {
        for (const char c : name) sum = (sum ^ uint8_t(c)) * 16777619u;
        const int fd = open((std::string(SD_FOLDER "/") + name).c_str(), O_RDONLY);
        for (int n; fd >= 0 && (n = read(fd, area + MAX_RECORD, BLOCK)) > 0;)
            for (int i = 0; i < n; i++) sum = (sum ^ uint8_t(area[MAX_RECORD + i])) * 16777619u;
        if (fd >= 0) close(fd);
    }
    auto read_count = [&] {
        each_line(INDEX, [&](char *head, size_t) {
            char want[32];
            snprintf(want, sizeof want, "%s %08x ", FORMAT, sum);
            count = starts(head, want) ? atoi(head + strlen(want)) : 0;
            return false;
        });
        return count > 0;
    };
    if (!names.empty() && !read_count() && build_index(names, sum)) read_count();
    return count;
}

bool knowledge_answer(const std::string &heard, std::string *answer, const std::string &kana) {
    std::string question = heard;
    replace_all(question, "首府", "首都");   // 聞き違えられやすい言葉
    if (calculate(question, answer)) return true;
    // 漢字を取り違えても、音声認識が別に出すカナは合っていることが多いので、両方で探す（「そ場ま周れ」とイソガバマワレ）
    const std::string q = folded(spoken(question)), q2 = kana.empty() ? q : folded(spoken(kana));
    const Question ask{question, q, q2};
    size_t best = 0;
    bool head = true;
    if (count) each_line(INDEX, [&](char *line, size_t) {
        if (head) { head = false; return true; }
        char *const ways = strchr(line, WAY);
        if (!ways) return true;
        *ways = 0;
        const size_t score = match_ways(ways + 1, ask);
        if (score > best) { best = score; *answer = line; }
        return true;
    });
    // 手で書いた知識があれば、そちらを使う。ただし「インディラ・ガンディー」に「ガンディー」の答えを返さないよう、
    // 名前が丸ごと質問にあって、手で書いた答えがその名前の話でなければ、図書館を使う
    std::string book, name;
    if (!library_answer(ask, &book, &name)) return best > 0;
    if (!best || (!name.empty() && !has(dotless(*answer), name.c_str()))) *answer = book;
    return true;
}
