// 図書館の目次を作る（PC 用）: library_build dict.bin library.txt library.idx
// library.txt は知識ノートと同じ形で、1 行 1 件、よく知られたものから順に並べる。読みは {織田信長|オダノブナガ} のように付ける
#include "../main/library.h"
#include "../main/reading.h"
#include "../main/speech_fix.h"
#include "../main/text_util.h"
#include "kana_c.h"
#include <algorithm>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <map>
static kana_reader_t reader;
static kana_workspace_t work;
std::string reading_of(const std::string &t) {
    static char out[4096];
    return kana_convert(&reader, &work, t.c_str(), out, sizeof out, KANA_SPOKEN | KANA_NUMBERS | KANA_KEEP_ASCII) < 0 ? "" : out;
}
std::string speech_of(const std::string &t) { return speech_safe(reading_of(speech_fix(t))); }

// {漢字|カナ} を、読みがなの印に置きかえる
static std::string marked(std::string s) {
    for (size_t a; (a = s.find('{')) != std::string::npos;) {
        const size_t bar = s.find('|', a), end = s.find('}', a);
        if (bar == std::string::npos || end == std::string::npos || bar > end) return {};
        s[a] = RUBY; s[bar] = RUBY_KANA; s[end] = RUBY_END;
    }
    return s;
}
int main(int, char **v) {
    std::ifstream in(v[1], std::ios::binary), text(v[2], std::ios::binary);
    const std::string dict((std::istreambuf_iterator<char>(in)), {});
    if (kana_open(&reader, dict.data(), dict.size()) != KANA_OK) return 2;
    struct Key { std::string text, by_dict, right; };
    struct Entry { std::string answer; std::vector<std::vector<Key>> ways; };
    std::vector<Entry> all;
    std::map<std::string, int> used;              // 言葉ごとの出番。珍しい言葉ほど良い見出しになる
    std::map<std::string, Key> known;
    int bad = 0;
    for (std::string line; std::getline(text, line);) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        const size_t eq = line.find(" = ");
        if (line.empty() || line[0] == '#' || eq == std::string::npos) continue;
        Entry e{marked(line.substr(eq + 3)), {}};
        for (auto &way : split(line.substr(0, eq), " / ")) {
            e.ways.emplace_back();
            for (auto &word : split(way, " ")) {
                auto it = known.find(word);
                if (it == known.end()) {
                    const std::string m = marked(word), t = ruby(m, false);
                    it = known.emplace(word, Key{dotless(t), folded(spoken(t)), folded(speech_of(ruby(m, true)))}).first;
                }
                e.ways.back().push_back(it->second);
                used[it->second.text]++;
            }
        }
        if (e.answer.empty() || e.ways.empty()) { bad++; continue; }
        all.push_back(std::move(e));
    }
    std::string records;
    std::vector<Posting> posts;
    const auto build = [&](unsigned base) {
        records.clear(); posts.clear();
        for (auto &e : all) {
            const uint32_t at = base + records.size();
            std::string r = e.answer;
            std::vector<uint32_t> heads;
            for (auto &way : e.ways) {
                const Key *rare = &way[0];
                for (size_t i = 0; i < way.size(); i++) {
                    const Key &k = way[i];
                    r += i ? KEY : WAY;
                    r += k.text + KANA + k.by_dict;
                    if (k.right != k.by_dict) r += KANA + k.right;
                    if (used[k.text] < used[rare->text]) rare = &k;
                }
                heads.push_back(key_hash(rare->text.c_str()));
                for (const std::string *s : {&rare->by_dict, &rare->right}) if (s->size() >= 9) heads.push_back(key_hash(s->c_str()));
            }
            if (r.size() >= MAX_RECORD) { fprintf(stderr, "長すぎる: %s\n", e.answer.c_str()); bad++; continue; }
            std::sort(heads.begin(), heads.end());
            heads.erase(std::unique(heads.begin(), heads.end()), heads.end());
            for (uint32_t h : heads) posts.push_back({h, at});
            records += r + '\n';
        }
    };
    build(0);
    const unsigned base = LIBRARY_HEAD + (posts.size() * sizeof(Posting) + 511) / 512 * 512;
    build(base);
    std::sort(posts.begin(), posts.end(), [](const Posting &a, const Posting &b) { return a.hash != b.hash ? a.hash < b.hash : a.at < b.at; });
    std::string head(LIBRARY_HEAD, '\0');
    snprintf(&head[0], 64, "%s %zu %zu\n", LIBRARY_FORMAT, all.size(), posts.size());
    std::string body(reinterpret_cast<const char *>(posts.data()), posts.size() * sizeof(Posting));
    body.resize(base - LIBRARY_HEAD);
    std::ofstream(v[3], std::ios::binary) << head << body << records;
    printf("%zu 件、目次 %zu、%.1f MB、除外 %d\n", all.size(), posts.size(), (head.size() + body.size() + records.size()) / 1e6, bad);
}
