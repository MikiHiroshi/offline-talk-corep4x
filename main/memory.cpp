#include "memory.h"
#include "sd_store.h"
#include "text_util.h"
#include <cstdio>
#include <sys/stat.h>
#include <unistd.h>

// 何を覚えるかは、言い回しの規則だけで決める。小さな対話モデルに任せると、言っていないことまで覚えてしまう
namespace {
constexpr size_t MAX_FACTS = 300, MAX_BYTES = 300;
const char *PATH = SD_FOLDER "/memory.txt", *NEW_PATH = SD_FOLDER "/memory.new", *OLD_PATH = SD_FOLDER "/memory_old.txt";
const char *HEADER = "# スタックちゃんが、声で教わって覚えたこと（UTF-8）。1 行に 1 つ、「なになには、なになに」の形で書き足しても使えます。\n";

struct Fact {
    std::string text, subject, predicate;   // 「私の犬の名前」「ポチ」
    std::vector<std::string> words;         // 主語の言葉（私を除く）
    bool mine = false;                      // 「私」についてのこと
    std::string action;                     // 「京都に住んでいる」の「住んでいる」
    bool verb = false;                      // 動詞や形容詞で終わる
    bool liking = false;                    // 「好き」「嫌い」で終わる
};
std::vector<Fact> facts, before;            // before は「元に戻して」用
std::string comments;
enum class Ask { None, WhatToLearn, ForgetAll, Offer } ask = Ask::None;
std::string offered;                        // 「覚えておこうか？」と聞いた文
bool just_learned = false, can_undo = false;

std::vector<std::string> letters(const std::string &s) {
    std::vector<std::string> out;
    for (size_t i = 0; i < s.size();) {
        const unsigned char c = s[i];
        const size_t n = c < 0x80 ? 1 : c < 0xe0 ? 2 : c < 0xf0 ? 3 : 4;
        out.push_back(s.substr(i, n));
        i += n;
    }
    return out;
}
bool is_kanji(const std::string &c) { return c.size() == 3 && c >= "一" && c <= "\xE9\xBF\xBF"; }

bool cut_end(std::string &s, std::initializer_list<const char *> words) {
    bool any = false;
    for (bool again = true; again;) {
        again = false;
        for (const char *w : words)
            if (s.size() > strlen(w) && ends(s, w)) { s.resize(s.size() - strlen(w)); any = again = true; break; }
    }
    return any;
}
bool cut_start(std::string &s, std::initializer_list<const char *> words) {
    bool any = false;
    for (bool again = true; again;) {
        again = false;
        for (const char *w : words)
            if (starts(s, w)) { s.erase(0, strlen(w)); any = again = true; break; }
    }
    return any;
}

// 自分の呼び方をそろえる
std::string same_person(std::string s) {
    for (const char *me : {"わたくし", "わたし", "あたし", "僕", "ぼく", "俺", "おれ", "うちの"}) replace_all(s, me, !strcmp(me, "うちの") ? "私の" : "私");
    for (const char *dog : {"ワンちゃん", "わんちゃん", "愛犬", "飼い犬"}) replace_all(s, dog, "犬");
    replace_all(s, "犬の種類", "犬の犬種");
    replace_all(s, "私は誰", "私の名前は何");
    return s;
}

// 主語と述語の境目の「は」（なければ「が」）。「私のはさみは」のような、言葉の途中の「は」は選ばない
size_t topic_at(const std::string &s) {
    for (const char *mark : {"は", "が"})
        for (size_t at = 3; (at = s.find(mark, at)) != std::string::npos; at += 3)
            if (!ends(s.substr(0, at), "の") && at + 3 < s.size()) return at;
    return std::string::npos;
}

bool parse(std::string s, Fact *f) {
    replace_all(s, "、", ""); replace_all(s, " ", ""); replace_all(s, "　", "");
    cut_start(s, {"ねえ", "えっと", "えーと", "あのね", "じゃあ", "それと", "あと", "スタックちゃん"});
    cut_end(s, {"。", "！", "!"});
    if (s.size() > MAX_BYTES || ends(s, "？") || ends(s, "?")) return false;
    // 言い切りの形にそろえる。「です」「だよ」が付いていたなら、名詞などで終わっている
    const bool noun = cut_end(s, {"っていうんだよ", "っていうんだ", "っていいます", "といいます", "というんだよ", "なんですよ", "なんだよね", "なんだよ", "なんです", "なんだ",
                                  "ですよ", "ですね", "です", "だからね", "だから", "だよね", "だよ", "だね", "だ"});
    cut_end(s, {"んですよ", "んです", "んだよ", "よ", "ね"});
    for (auto &p : {std::pair<const char *, const char *>{"でいます", "でいる"}, {"ています", "ている"}, {"があります", "がある"}, {"がいます", "がいる"}, {"にいます", "にいる"}})
        if (ends(s, p.first)) s = s.substr(0, s.size() - strlen(p.first)) + p.second;
    const size_t at = topic_at(s);
    if (at == std::string::npos) return false;
    f->text = s;
    f->subject = s.substr(0, at);
    f->predicate = s.substr(at + 3);
    const std::string subject = same_person(f->subject);
    f->mine = starts(subject, "私");
    f->words.clear();
    std::string rest = f->mine ? subject.substr(3) : subject;
    for (const char *m : {"の", "と", "に", "で"}) if (ends(rest, m)) rest.resize(rest.size() - 3);
    for (auto &w : split(rest, "の")) f->words.push_back(w);
    // 述語の最後の部分（動詞など）
    size_t cut = 0;
    for (const char *m : {"に", "を", "で", "が", "へ", "と"}) {
        const size_t p = f->predicate.rfind(m);
        // 「住んで」の「で」のように、動詞の途中の文字では切らない
        if (p != std::string::npos && p >= 3 && p + 3 < f->predicate.size() && !ends(f->predicate.substr(0, p), "ん")) cut = std::max(cut, p + 3);
    }
    f->action = f->predicate.substr(cut);
    bool kanji = false;
    for (auto &c : letters(f->action)) kanji = kanji || is_kanji(c);
    f->verb = false;
    f->liking = ends(f->action, "好き") || ends(f->action, "嫌い") || ends(f->action, "きらい");
    if (!noun && !f->liking) {
        for (const char *e : {"しい", "いい", "ない", "たい"}) f->verb = f->verb || ends(f->action, e);
        if (kanji || cut) for (const char *e : {"る", "う", "く", "す", "つ", "む", "ぶ", "ぐ", "た", "い"}) f->verb = f->verb || ends(f->action, e);
    }
    return !f->subject.empty() && !f->predicate.empty();
}

// 「私」を「あなた」に言いかえて、文にする
std::string say(const Fact &f, const char *noun_end, const char *verb_end) {
    std::string s = same_person(f.subject) + "は、" + f.predicate;
    replace_all(s, "私", "あなた");
    return s + (f.verb ? verb_end : noun_end);
}

bool save() {
    FILE *out = fopen(NEW_PATH, "w");
    if (!out) return false;
    bool ok = fputs(comments.empty() ? HEADER : comments.c_str(), out) >= 0;
    for (auto &f : facts) ok = fprintf(out, "%s\n", f.text.c_str()) > 0 && ok;
    ok = fflush(out) == 0 && fsync(fileno(out)) == 0 && ok;
    ok = fclose(out) == 0 && ok;
    if (!ok) return false;
    // 書き終えてから入れ替える。途中で電源が切れても、前の版か新しい版が必ず残る
    unlink(OLD_PATH);
    rename(PATH, OLD_PATH);
    return rename(NEW_PATH, PATH) == 0;
}
bool commit(std::vector<Fact> next) {
    std::vector<Fact> was = facts;
    facts = std::move(next);
    if (!save()) { facts = std::move(was); return false; }
    before = std::move(was);
    can_undo = true;
    return true;
}
const char *SAVE_FAILED = "ごめんね。カードに書きこめなくて、覚えられなかったよ。";

bool contains(const std::string &text, const std::string &kana, const std::string &word) {
    if (text.find(word) != std::string::npos) return true;
    const std::string k = spoken(word);   // 短い読みはどこにでも現れるので、3 文字以上のときだけ
    return k.size() >= 9 && kana.find(k) != std::string::npos;
}

bool learn(const std::string &said, std::string *answer) {
    // 「。」で区切れた文を 1 つずつ。「私の犬の名前は。ポチ」のように途中で切れたものはつなぐ
    std::vector<Fact> next = facts, added;
    std::string part;
    for (auto &piece : split(said, "。")) {
        part += piece;
        if (ends(part, "は") || ends(part, "が")) continue;
        Fact f;
        if (parse(part, &f)) added.push_back(f);
        part.clear();
    }
    if (added.empty()) return false;
    bool changed = false;
    for (auto &f : added) {
        for (size_t i = 0; i < next.size();) {
            // 同じことについて言い直したら、新しいほうに置きかえる。「私は〜が好き」はいくつあってもよい
            const bool moved = f.mine && next[i].mine && f.words.empty() && next[i].words.empty() &&
                               ((has(f.action, "住") && has(next[i].action, "住")) || (has(f.action, "勤") && has(next[i].action, "勤")));
            const bool same = f.words.empty() ? next[i].text == f.text || moved : next[i].mine == f.mine && next[i].words == f.words;
            if (same) { changed = changed || next[i].predicate != f.predicate; next.erase(next.begin() + i); }
            else i++;
        }
        next.push_back(f);
    }
    if (next.size() > MAX_FACTS) { *answer = "ごめんね。もういっぱいで、覚えられないよ。なにか、忘れさせてくれる？"; return true; }
    if (!commit(next)) { *answer = SAVE_FAILED; return true; }
    *answer = changed ? "覚えなおしたよ。" : "覚えたよ。";
    for (auto &f : added) *answer += say(f, f.liking ? "なんだね。" : "だね。", "んだね。");
    just_learned = true;
    return true;
}

bool forget(std::string what, bool was_learned, std::string *answer) {
    if (facts.empty()) { *answer = "まだ、なにも覚えていないよ。"; return true; }
    for (const char *w : {"全部", "ぜんぶ", "全て", "すべて"})
        if (has(what, w)) {
            ask = Ask::ForgetAll;
            *answer = "覚えたことが、" + std::to_string(facts.size()) + "個あるよ。本当に、全部忘れていい？";
            return true;
        }
    what = same_person(what);
    replace_all(what, "、", "");
    cut_end(what, {"。", "のことを", "のことは", "って", "を", "は", "のこと"});
    std::vector<Fact> next, gone;
    bool last = what.empty();
    for (const char *w : {"今の", "いまの", "さっきの", "それ", "これ", "最後の"}) last = last || starts(what, w);
    if (last && was_learned) { *answer = commit(before) ? "わかった。今のは、忘れたよ。" : SAVE_FAILED; return true; }   // 置きかえる前の内容に戻る
    if (last) { next = facts; gone.push_back(next.back()); next.pop_back(); }
    else {
        const std::string rest = starts(what, "私の") ? what.substr(6) : what;
        const auto words = split(rest, "の");
        for (auto &f : facts) {
            const std::string text = same_person(f.text), kana = spoken(text);
            bool all = !words.empty();
            for (auto &w : words) all = all && contains(text, kana, w);
            (all ? gone : next).push_back(f);
        }
        if (gone.empty()) { *answer = "それは、もともと覚えていないよ。"; return true; }
    }
    if (!commit(next)) { *answer = "ごめんね。カードに書きこめなくて、忘れられなかったよ。"; return true; }
    *answer = gone.size() == 1 ? say(gone[0], "、", "、") + "というのを、忘れたよ。" : std::to_string(gone.size()) + "個、忘れたよ。";
    return true;
}

bool is_question(const std::string &s) {
    for (const char *w : {"？", "?", "何", "なに", "なん", "どこ", "いつ", "誰", "だれ", "どれ", "どんな", "どの", "どっち", "いくつ", "っけ", "教えて", "おしえて", "知ってる", "わかる", "覚えてる", "覚えている", "覚えています"})
        if (has(s, w)) return true;
    // 「誕生日はいつ」が「誕生日は立」のように、最後の短い言葉だけ聞き違えられることがある
    const size_t topic = s.rfind("は");
    if (topic != std::string::npos && topic && topic + 6 >= s.size()) return true;
    return ends(s, "ですか") || ends(s, "ますか");
}

bool recall(const std::string &heard, std::string *answer) {
    std::string q = same_person(heard);
    replace_all(q, "。", ""); replace_all(q, "、", "");
    if (!is_question(q)) return false;
    // 「あなたの名前は？」はスタックちゃん自身への質問
    for (const char *you : {"あなた", "君", "きみ", "スタックちゃん"}) if (has(q, you)) return false;
    const std::string kana = spoken(q);
    const bool about_me = has(q, "私");
    size_t best = 0;
    std::vector<const Fact *> found;
    for (auto &f : facts) {
        size_t score = 0;
        if (f.words.empty()) {   // 「私は京都に住んでいる」: 動詞の漢字か読みが質問にあれば答える
            if (!about_me) continue;
            for (auto &c : letters(f.action)) if (is_kanji(c) && has(q, c.c_str())) score += 3;
            const std::string k = spoken(f.action);
            if (!score && k.size() >= 9 && kana.find(k.substr(0, 9)) != std::string::npos) score = 3;
        } else {
            // 「趣味は何？」だけでは、スタックちゃんへの質問かもしれない
            if (f.mine && f.words.size() == 1 && !about_me) continue;
            for (auto &w : f.words) {
                if (!contains(q, kana, w)) { score = 0; break; }
                score += w.size() * 2;
            }
        }
        if (!score || score < best) continue;
        if (score > best) found.clear();
        best = score;
        found.push_back(&f);
    }
    if (found.empty()) return false;
    answer->clear();
    for (size_t i = found.size() > 3 ? found.size() - 3 : 0; i < found.size(); i++) *answer += say(*found[i], "だよ。", "よ。");
    return true;
}

// 「覚えて」と言わずに「私の犬の名前はポチ」と教えてくれたとき。聞き違いかもしれないので、勝手には覚えず確かめる
bool offer(const std::string &heard, std::string *answer) {
    Fact f;
    if (has(heard, "。") && heard.find("。") + 3 < heard.size()) return false;
    if (is_question(heard) || !parse(heard, &f) || !f.mine || f.verb || f.words.empty()) return false;
    bool lasting = f.words.size() >= 2;
    for (const char *w : {"名前", "誕生日", "趣味", "仕事", "年齢", "出身", "血液型", "星座", "住所"}) lasting = lasting || f.words.back() == w;
    if (!lasting) return false;
    for (auto &g : facts)
        if (g.words == f.words && g.mine && g.predicate == f.predicate) { *answer = "うん、覚えているよ。" + say(f, "だよね。", "よね。"); return true; }
    offered = heard;
    ask = Ask::Offer;
    *answer = say(f, "だね。", "んだね。") + "覚えておこうか？";
    return true;
}

bool yes(const std::string &s) {
    for (const char *w : {"はい", "うん", "いいよ", "いいです", "お願い", "そう", "忘れて", "覚えて", "おぼえて", "OK", "オーケー"}) if (starts(s, w)) return true;
    return false;
}
// 「覚えて」という頼みを探す。「覚えてる？」「覚えています」は頼みではない
size_t request_at(const std::string &s, size_t *length) {
    for (const char *w : {"覚えて", "おぼえて", "憶えて", "覚えと", "おぼえと", "忘れないで", "わすれないで"})
        for (size_t at = 0; (at = s.find(w, at)) != std::string::npos; at += strlen(w)) {
            const std::string next = s.substr(at + strlen(w));
            if (starts(next, "る") || starts(next, "た") || starts(next, "な") || (starts(next, "い") && !starts(next, "いて"))) continue;
            *length = strlen(w);
            return at;
        }
    // 「覚えて、私の…」が「覚え私の…」と縮んで聞こえることがある
    for (const char *w : {"覚え私", "覚え僕", "覚え俺", "覚え。", "覚え、"}) if (starts(s, w)) { *length = 6; return 0; }
    return std::string::npos;
}
}  // namespace

std::string memory_repair(const std::string &text, const std::string &kana) {
    // 「私の猫の名前はタマ」が「私の猫の名前は。」になっても、かなの結果には「ナマエワタマ」と残っていることが多い
    std::string s = text;
    cut_end(s, {"。", "、", "？", "！"});
    const size_t at = s.rfind("は");
    if (at == std::string::npos || at < 6) return text;
    const auto rest = letters(s.substr(at + 3));
    if (rest.size() > 1) return text;
    auto before_topic = letters(spoken(s.substr(0, at)));
    if (before_topic.size() > 3) before_topic.erase(before_topic.begin(), before_topic.end() - 3);
    std::string key;
    for (auto &c : before_topic) {   // ひらがな → カタカナ
        if (c >= "ぁ" && c <= "ゖ") {
            const int code = ((c[1] & 0x3F) << 6 | (c[2] & 0x3F)) + 0x60;
            key += {char(0xE3), char(0x80 | (code >> 6 & 0x3F)), char(0x80 | (code & 0x3F))};
        } else key += c;
    }
    std::string sound = kana;
    for (const char *mark : {"_", "。", "、", "？", "！", " "}) replace_all(sound, mark, "");
    const size_t p = sound.rfind(key + "ワ");
    if (key.empty() || p == std::string::npos) return text;
    const std::string tail = sound.substr(p + key.size() + 3);
    const size_t n = letters(tail).size();
    if (n < 2 || n > 12) return text;
    static const char *asks[][2] = {{"ナニ", "何？"}, {"ナン", "何？"}, {"イツ", "いつ？"}, {"ドコ", "どこ？"}, {"ダレ", "誰？"}};
    for (auto &a : asks) if (starts(tail, a[0]) && n <= 6) return s.substr(0, at + 3) + a[1];
    return rest.empty() || !is_kanji(rest[0]) ? s.substr(0, at + 3) + tail : text;
}

int memory_load() {
    facts.clear();
    comments.clear();
    FILE *f = fopen(PATH, "r");
    if (!f) f = fopen(NEW_PATH, "r");   // 入れ替えの途中で電源が切れたとき
    if (!f) f = fopen(OLD_PATH, "r");
    if (!f) return 0;
    char line[512];
    while (fgets(line, sizeof line, f) && facts.size() < MAX_FACTS) {
        std::string s = line;
        if (starts(s, "\xEF\xBB\xBF")) s.erase(0, 3);
        while (!s.empty() && strchr("\r\n \t", s.back())) s.pop_back();
        Fact fact;
        if (s.empty()) continue;
        if (s[0] == '#' || !parse(s, &fact)) { comments += s + "\n"; continue; }   // 読めない行も消さずに残す
        facts.push_back(fact);
    }
    fclose(f);
    return int(facts.size());
}
void memory_end_talk() { ask = Ask::None; just_learned = false; }

bool memory_answer(const std::string &heard, std::string *answer) {
    std::string s = heard;
    replace_all(s, " ", "");
    const Ask asked = ask;
    const bool was_learned = just_learned;
    ask = Ask::None;
    just_learned = false;

    if (asked == Ask::ForgetAll) {
        if (yes(s)) *answer = commit({}) ? "わかった。全部、忘れたよ。" : "ごめんね。カードに書きこめなくて、忘れられなかったよ。";
        else *answer = "わかった。忘れないで、おぼえておくね。";
        return true;
    }
    if (asked == Ask::Offer) {   // 「うん」なら覚える。言い直しや別の話なら、そのまま下へ
        std::string only = s;
        cut_end(only, {"。", "、", "！"});
        if (yes(s) && only.size() <= 36 && !has(s, "忘れて") && learn(offered, answer)) return true;
        for (const char *no : {"いいえ", "いや", "だめ", "ダメ", "やめ", "いらない", "覚えなくて", "違う", "ちがう", "大丈夫"})
            if (starts(s, no)) { *answer = "わかった。覚えないでおくね。"; return true; }
    }
    if (can_undo && (has(s, "元に戻して") || has(s, "もとに戻して"))) {
        *answer = commit(before) ? "わかった。もとに戻したよ。" : "ごめんね。カードに書きこめなくて、戻せなかったよ。";
        return true;
    }
    if (was_learned && (starts(s, "違う") || starts(s, "ちがう") || starts(s, "違い") || has(s, "取り消") || has(s, "間違"))) {
        ask = Ask::WhatToLearn;
        *answer = commit(before) ? "ごめんね、今のは忘れたよ。もう一度、教えてくれる？" : "ごめんね。カードに書きこめなかったよ。";
        return true;
    }

    size_t length = 0, at = request_at(s, &length);
    if (at != std::string::npos) {
        std::string head = s.substr(0, at), tail = s.substr(at + length);
        cut_start(tail, {"おいてください", "おいてほしい", "おいてくれる", "おいて", "いてください", "いてほしい", "いて", "ください", "くれますか", "くれる", "くれない", "もらえる", "ほしいことがある", "ほしい", "てね",
                         "んだけど", "けど", "のは", "ね", "よ", "な", "。", "、", "？", "！"});
        cut_end(head, {"ということを", "ってことを", "っていうのを", "って", "のを", "ことを", "を", "だと", "と", "、", "。", "これ", "ちゃんと", "絶対"});
        // 前後の長いほうが、覚えてほしい内容
        if (learn(tail.size() > head.size() ? tail : head, answer)) return true;
        ask = Ask::WhatToLearn;
        *answer = head.size() + tail.size() > 18 ? "ごめんね、うまく聞きとれなかったよ。私の夢は世界一周、みたいに教えてくれる？" : "うん。なにを、覚えればいい？";
        return true;
    }
    for (const char *w : {"忘れて", "わすれて"}) {
        const size_t p = s.find(w);
        if (p == std::string::npos) continue;
        const std::string next = s.substr(p + strlen(w));
        bool order = next.empty();
        for (const char *e : {"。", "ね", "ください", "いい", "よ", "ほしい", "くれ", "！"}) order = order || starts(next, e);
        if (order) return forget(s.substr(0, p), was_learned, answer);
    }
    if (asked == Ask::WhatToLearn) {
        for (const char *w : {"なんでもない", "何でもない", "やっぱり", "やめ", "もういい", "大丈夫"})
            if (has(s, w)) { *answer = "わかった。また、いつでも教えてね。"; return true; }
        if (!is_question(s) && learn(s, answer)) return true;
    }
    // 「何を覚えてる？」「覚えていることを教えて」
    if (has(s, "覚えてる") || has(s, "覚えている") || has(s, "覚えています") || has(s, "覚えたこと")) {
        if (recall(s, answer)) return true;
        if (starts(s, "何") || starts(s, "なに") || starts(s, "どんな") || starts(s, "覚え") || starts(s, "今")) {
            if (facts.empty()) { *answer = "まだ、なにも覚えていないよ。覚えて、と言ってから教えてね。"; return true; }
            *answer = std::to_string(facts.size()) + "個、覚えているよ。";
            if (facts.size() > 3) *answer += "新しいものから、3つ言うね。";
            for (size_t i = 0; i < 3 && i < facts.size(); i++) *answer += say(facts[facts.size() - 1 - i], "。", "。");
            return true;
        }
        *answer = "ごめんね。それは、まだ覚えていないよ。";
        return true;
    }
    if (recall(s, answer)) return true;
    return offer(s, answer);
}

bool memory_unknown(const std::string &heard, std::string *answer) {
    std::string s = same_person(heard);
    replace_all(s, "。", ""); replace_all(s, "、", "");
    if (!starts(s, "私の")) return false;
    bool asks = ends(s, "は");
    for (const char *w : {"は何", "はなに", "はなん", "は誰", "はどこ", "はいつ", "を教えて", "を知ってる", "は？", "はどんな"}) asks = asks || has(s, w);
    if (!asks) return false;
    // 知らないのに作り話をしないよう、対話モデルには渡さない
    *answer = "ごめんね。それは、まだ教えてもらっていないよ。覚えて、と言ってから、教えてくれる？";
    return true;
}
