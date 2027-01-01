#include "brain.h"
#include "app.h"
#include "chibi_llm.h"
#include "chibi_asr/kernels.h"
#include "knowledge.h"
#include "library.h"
#include "memory.h"
#include "prefetch.h"
#include "sd_store.h"
#include <algorithm>
#include <atomic>
#include <cstring>
#include <esp_cache.h>
#include <esp_heap_caps.h>
#include <esp_random.h>
#include <esp_rom_crc.h>
#include <esp_timer.h>
#include <fcntl.h>
#include <freertos/FreeRTOS.h>
#include <freertos/idf_additions.h>
#include <freertos/semphr.h>
#include <unistd.h>
#include <vector>

namespace {
constexpr int CONTEXT = 216, MAX_REPLY = 40, KEEP_TURNS = 4, TYPICAL_INPUT = 20;
const char *HEAD = "以下は、タスクを説明する指示です。要求を適切に満たす応答を書きなさい。";
// 学習に使われたキャラクター表と同じ項目・語順で書くと、口調が安定する
const char *CARD = "名前はスタックちゃん、年齢は五歳、一人称はぼく、口調は明るくくだけた口調（〜だよ、〜だね、〜かな）、"
                   "性格はやさしくて元気な手のひらサイズのロボット、好きなものはおしゃべり、プリン、苦手なものは水にぬれること。";
ClmHeader header;
int model_fd = -1, restore_fd = -1;   // 並行して読むので、読み取り位置を共有しない別々のハンドルにする
uint8_t *sector = nullptr;
struct Turn { std::string user, reply; };
std::vector<Turn> history;

bool read_embedding(void *, int token, uint16_t *row) {
    const int bytes = header.dim * 2;
    if (lseek(model_fd, header.emb_offset + token * bytes, SEEK_SET) < 0 || read(model_fd, sector, bytes) != bytes) return false;
    memcpy(row, sector, bytes);
    return true;
}
void both_cores(int total, int chunk, void (*fn)(void *, int, int), void *ctx) {
    chibi_asr::parallel_for_chunks(total, chunk, [=](int a, int b) { fn(ctx, a, b); });
}
void *alloc_big(size_t n) { return heap_caps_aligned_alloc(128, (n + 127) & ~127, MALLOC_CAP_SPIRAM); }
uint8_t *arena = nullptr;
size_t arena_left = 0;
void *alloc_fast(size_t n) {
    n = (n + 63) & ~63;
    if (n <= arena_left) { arena_left -= n; return arena + arena_left; }
    return heap_caps_aligned_alloc(64, n, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
}

// 最終段の重みの貸し借り。聞き取り中は音声認識の作業場所になり、考え始めたら microSD から読み直す。
// 最終段は計算の最後にだけ使うので、読み直しは質問文の計算と並行して終わる
uint8_t *head_data = nullptr;
size_t head_bytes = 0;
uint32_t head_offset = 0, head_crc = 0;
std::atomic<bool> lent{false}, restore_ok{true};
SemaphoreHandle_t restored = nullptr;
TaskHandle_t restore_handle = nullptr;
bool waiting = false;

bool reload(size_t from, size_t to) {
    if (from >= to) return true;
    if (lseek(restore_fd, head_offset + from, SEEK_SET) != off_t(head_offset + from)) return false;
    for (size_t at = from; at < to; at += 32768) {
        const int n = std::min<size_t>(32768, to - at);
        if (read(restore_fd, head_data + at, n) != n) return false;
    }
    return true;
}
void restore_task(void *) {
    while (true) {
        ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
        // 音声認識が書いた古い内容がキャッシュから書き戻されないよう、先に捨てる
        esp_cache_msync(head_data, head_bytes, ESP_CACHE_MSYNC_FLAG_DIR_M2C);
        // 書かれたのは、先頭から使われた所まで（直後にヒープの管理情報が付く）と、末尾の番兵だけ
        const size_t used = std::min(head_bytes, (chibi_asr::extra_pool_used_end() + 4096 + 4095) & ~size_t(4095));
        restore_ok = reload(0, used) && reload(std::max(used, head_bytes - 4096), head_bytes);
        xSemaphoreGive(restored);
    }
}
void take_back() {
    if (!lent) return;
    chibi_asr::set_extra_pool(nullptr, 0);
    lent = false;
    waiting = true;
    xTaskNotifyGive(restore_handle);
}
void wait_head(void *) {
    if (!waiting) return;
    xSemaphoreTake(restored, portMAX_DELAY);
    waiting = false;
}

// 学習時と同じ書式で、カード + 残している会話 + 今の発話を語の列にする
bool build_prompt(const std::string &heard, std::vector<int> *ids) {
    ids->assign(1, 1);
    int buf[CONTEXT + 64];
    auto add = [&](const std::string &s) {
        const int n = clm_tokenize(s.c_str(), buf, CONTEXT + 64);
        if (n > 0) ids->insert(ids->end(), buf, buf + n);
        return n > 0;
    };
    std::string part = HEAD;
    for (size_t i = 0; i <= history.size(); i++) {
        const std::string &user = i < history.size() ? history[i].user : heard;
        part += "\n\n### 指示:\n";
        if (i == 0) part += std::string("キャラクター：") + CARD + "\n\n相手の発話：";
        part += user + "\n\n### 応答:\n";
        if (i < history.size()) part += history[i].reply;
        if (!add(part)) return false;
        if (i < history.size()) ids->push_back(2);
        part.clear();
    }
    return true;
}

bool ends_sentence(const std::string &s) {
    for (const char *m : {"。", "！", "？", "!", "?", "\n"})
        if (s.size() >= strlen(m) && !s.compare(s.size() - strlen(m), std::string::npos, m)) return true;
    return false;
}
void trim(std::string &s) {
    while (!s.empty() && (s.front() == ' ' || s.front() == '\n')) s.erase(0, 1);
    while (!s.empty() && (s.back() == ' ' || s.back() == '\n')) s.pop_back();
}
void remember(const std::string &user, const std::string &reply) {
    history.push_back({user, reply});
    // 古い会話を捨てても、残りの計算結果は clm_set_prompt が使い回す
    if (history.size() > KEEP_TURNS) history.erase(history.begin());
}
}  // namespace

bool brain_begin(void *scratch, size_t scratch_bytes, std::string *why, const std::function<void(int)> &progress) {
    arena = static_cast<uint8_t *>(scratch);
    arena_left = scratch_bytes;
    sector = static_cast<uint8_t *>(heap_caps_aligned_alloc(128, CLM_HEADER_BYTES, MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL));
    model_fd = open(SD_FOLDER "/chibi_llm.bin", O_RDONLY);
    restore_fd = open(SD_FOLDER "/chibi_llm.bin", O_RDONLY);
    if (model_fd < 0 || restore_fd < 0) { *why = "microSDにchibi_llm.binがありません"; return false; }
    if (!sector || read(model_fd, sector, CLM_HEADER_BYTES) != CLM_HEADER_BYTES) { *why = "モデルを読めません"; return false; }
    memcpy(&header, sector, sizeof header);
    heap_caps_free(sector);
    sector = static_cast<uint8_t *>(heap_caps_aligned_alloc(128, 1024, MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL));
    if (memcmp(header.magic, "CLM1", 4) || header.dim * 2 > 1024) { *why = "モデルの形式が違います"; return false; }
    auto *mem = static_cast<uint8_t *>(alloc_big(header.mem_bytes));
    if (!mem || !sector) { *why = "PSRAMが足りません"; return false; }
    uint32_t crc = 0;
    for (uint32_t at = 0, last = 101; at < header.mem_bytes;) {
        const int n = std::min<uint32_t>(65536, header.mem_bytes - at);
        if (read(model_fd, mem + at, n) != n) { *why = "モデルの読み込みに失敗しました"; return false; }
        crc = esp_rom_crc32_le(crc, mem + at, n);
        at += n;
        const uint32_t percent = uint64_t(at) * 100 / header.mem_bytes;
        if (percent / 5 != last / 5) progress(last = percent);
    }
    if (crc != header.mem_crc) { *why = "モデルが壊れています"; return false; }
    if (!clm_selftest()) { *why = "計算の自己診断に失敗しました"; return false; }
    const ClmPlatform platform = {read_embedding, both_cores, alloc_big, alloc_fast, wait_head, nullptr};
    if (const char *e = clm_open(&header, mem, CONTEXT, &platform)) { *why = std::string("対話モデル: ") + e; return false; }
    prefetch_add(mem, header.mem_bytes);
    const void *start = nullptr;
    clm_head_region(&start, &head_bytes);
    // DMA で直接読み直せるよう、ファイル内の位置もメモリも 4096 の倍数だけずれた範囲に限る（端数は貸さない）
    const size_t skip = (static_cast<const uint8_t *>(start) - mem + 4095) & ~size_t(4095), end = static_cast<const uint8_t *>(start) - mem + head_bytes;
    head_bytes = (end - skip) & ~size_t(4095);
    head_data = mem + skip;
    head_offset = CLM_HEADER_BYTES + skip;
    head_crc = esp_rom_crc32_le(0, head_data, head_bytes);
    restored = xSemaphoreCreateBinary();
    if (!restored || xTaskCreatePinnedToCoreWithCaps(restore_task, "restore", 4096, nullptr, 7, &restore_handle, 0, MALLOC_CAP_SPIRAM) != pdPASS) {
        *why = "モデルの読み直しの準備に失敗しました";
        return false;
    }
    // キャラクターの説明は毎回同じなので、先に計算しておく（最初の返事を待たせない）
    if (!brain_prepare()) { *why = "対話モデルの準備に失敗しました"; return false; }
    return true;
}

bool brain_check() {   // 試験用: 読み直した重みが元と同じか
    take_back();
    wait_head(nullptr);
    return restore_ok && esp_rom_crc32_le(0, head_data, head_bytes) == head_crc;
}
void brain_lend() {
    if (lent) return;
    wait_head(nullptr);
    chibi_asr::set_extra_pool(head_data, head_bytes);
    lent = true;
}
void brain_forget() { history.clear(); }

// 次の発話が何であっても変わらない部分（説明・これまでの会話・「指示:」の見出し）を先に計算しておく。
// 話している間は計算が空くので、その時間を使う。次の返事では、新しく聞いた言葉の分だけ計算すればよい
bool brain_prepare() {
    take_back();
    std::vector<int> a, b;
    while (true) {
        if (!build_prompt("あ", &a) || !build_prompt("今", &b)) return false;
        if (int(a.size()) + MAX_REPLY + TYPICAL_INPUT <= CONTEXT || history.empty()) break;
        history.erase(history.begin());
    }
    size_t same = 0;
    while (same < a.size() && same < b.size() && a[same] == b[same]) same++;
    return same > 0 && clm_set_prompt(a.data(), int(same), nullptr);
}

bool brain_reply(const std::string &heard, const std::string &kana, const std::function<void(const std::string &)> &say, BrainStats *st) {
    const int64_t t0 = esp_timer_get_time();
    auto ms = [&] { return int((esp_timer_get_time() - t0) / 1000); };
    std::string known;
    // 声で教わったこと → 知識ノートと計算 → 「まだ教わっていない」の順に当てはめ、どれでもなければ雑談として考える
    if (memory_answer(heard, &known) || knowledge_answer(heard, &known, kana) || memory_unknown(heard, &known)) {   // 事実と計算は、あやふやに作らず決まった答えを返す
        st->from_knowledge = true;
        st->first_ms = ms();
        say(known);
        remember(heard, ruby(known, false));
        st->total_ms = ms();
        return true;
    }
    take_back();
    struct Busy { Busy() { app.computing = true; } ~Busy() { app.computing = false; } } busy;
    std::vector<int> ids;
    if (!build_prompt(heard, &ids)) return false;
    while (int(ids.size()) + MAX_REPLY > CONTEXT && !history.empty()) {
        history.erase(history.begin());
        if (!build_prompt(heard, &ids)) return false;
    }
    if (int(ids.size()) + MAX_REPLY > CONTEXT || !clm_set_prompt(ids.data(), ids.size(), &st->prompt_tokens)) return false;

    st->prompt_ms = ms();
    if (!restore_ok) return false;
    ClmSampling sampling = {0.4f, 40, 0.9f, 1.1f, esp_random() | 1};
    std::vector<int> recent = ids;
    std::string all, sentence;
    char text[64];
    for (int n = 0; n < MAX_REPLY; n++) {
        const int id = clm_next(&sampling, recent.data(), recent.size());
        sampling.seed = 0;
        if (id == 2 || id < 0) break;
        recent.push_back(id);
        st->reply_tokens++;
        sentence.append(text, clm_token_text(id, text, sizeof text));
        if (ends_sentence(sentence)) {
            trim(sentence);
            if (sentence.size() > 3) {
                if (all.empty()) st->first_ms = ms();
                all += sentence;
                say(sentence);
            }
            sentence.clear();
        }
        if (!clm_accept(id)) break;
    }
    trim(sentence);
    if (all.empty() && !sentence.empty()) { st->first_ms = ms(); all = sentence + "。"; say(all); }   // 句点のない返事
    st->total_ms = ms();
    if (all.empty()) return false;
    remember(heard, all);
    return true;
}
