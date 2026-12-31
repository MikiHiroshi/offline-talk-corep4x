#include "listener.h"
#include "app.h"
extern "C" {
#include "fvad.h"
}
#include "speech.h"
#include <M5Unified.h>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <esp_heap_caps.h>
#include <esp_log.h>
#include <esp_timer.h>
#include <freertos/semphr.h>

static const char *TAG = "listener";

namespace {
constexpr int RATE = 16000, FRAME = 480;           // 30 ms
constexpr int SLOTS = 8;                           // マイクの循環バッファ
constexpr int MAX_FRAMES = 12 * 1000 / 30;         // 1 回の発話は 12 秒まで
constexpr int PREROLL = 12;                        // 発話の前 360 ms も残す
constexpr int START_FRAMES = 4, START_WINDOW = 6;  // 180 ms 中 120 ms が声なら発話開始
constexpr int EARLY_FRAMES = 10;                   // 300 ms 黙ったら先に認識を始める
constexpr int END_FRAMES = 22;                     // 660 ms 黙ったら話し終わり
constexpr int LONG_FRAMES = 67;                    // 「覚えて」だけで止まったら、2 秒までは続きを待つ
constexpr int RESUME_FRAMES = 3;                   // 話し終わりと判断した後は、90 ms 続く声だけを続きとみなす

chibi_asr::Recognizer *recognizer = nullptr;
int16_t *slots = nullptr, *utterance = nullptr;
Fvad *vad = nullptr;

// 認識は専用タスクで行い、その間も録音と発話終了の判定を続ける
struct Job {
    std::vector<int16_t> pcm;
    std::atomic<bool> keep{true};
    Heard result;
    SemaphoreHandle_t done = xSemaphoreCreateBinary();
} job;
TaskHandle_t worker = nullptr;
bool running = false;

// 認識モデルは、内部の長さがちょうど 64 フレーム（録音で約 1.61〜1.65 秒）のときだけ、言葉が抜けたり結果が空になったりする。
// 計算の方法を変えても同じだったので、モデルのくせとみて、40 ms の無音を足して 65 フレームにする（2026-12-30 実測）
void avoid_bad_length(std::vector<int16_t> &pcm) {
    const int total = int(pcm.size()) + RATE;   // 認識器が前後に 0.5 秒ずつ無音を足す
    const int mel = (total - 400) / 160 + 1, half = (mel - 3) / 2 + 1, frames = (half - 3) / 2 + 1;
    if (frames == 64) pcm.resize(pcm.size() + 640, 0);
}

void recognize_into(Heard &out, std::vector<int16_t> &pcm, const std::atomic<bool> *keep) {
    out = Heard{};
    if (pcm.empty()) return;
    int peak = 1;
    for (auto v : pcm) peak = std::max(peak, std::abs(int(v)));
    const float gain = std::max(1.0f, std::min(32.0f, 0.7f * 32767.0f / peak));   // 小さい声を持ち上げる
    for (auto &v : pcm) v = int16_t(std::lrintf(v * gain));
    const int64_t t0 = esp_timer_get_time();
    try {
        avoid_bad_length(pcm);
        chibi_asr::RecognizeOptions opt;
        opt.ctc_only = true;
        opt.keep_going = keep;
        auto r = recognizer->recognize_i16(pcm.data(), int(pcm.size()), nullptr, opt);
        out.text = r.text.empty() ? r.ctc : r.text;
        out.kana = r.kana;
        out.ok = true;
    } catch (const chibi_asr::Cancelled &) {
    } catch (const std::exception &e) {
        ESP_LOGE(TAG, "asr: %s", e.what());
    }
    out.audio_s = double(pcm.size()) / RATE;
    out.asr_ms = (esp_timer_get_time() - t0) / 1000;
}

void worker_task(void *) {
    while (true) {
        ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
        recognize_into(job.result, job.pcm, &job.keep);
        std::vector<int16_t>().swap(job.pcm);   // 最大 384 KB。話すときのバッファーに譲る
        xSemaphoreGive(job.done);
    }
}
void run_job() {
    job.keep = true;
    running = true;
    xTaskNotifyGive(worker);
}
void start_job(const int16_t *pcm, int n) {
    try {
        job.pcm.assign(pcm, pcm + n);
    } catch (const std::bad_alloc &) {   // 再起動せず、この発話だけあきらめる（空の音声は「聞き取れなかった」になる）
        ESP_LOGE(TAG, "録音の写しを置くメモリがありません");
        job.pcm.clear();
    }
    run_job();
}
void cancel_job() {
    if (!running) return;
    job.keep = false;
    xSemaphoreTake(job.done, portMAX_DELAY);
    running = false;
}

bool heard_something(const Heard &h) {
    std::string t = h.text.empty() ? h.kana : h.text;
    for (const char *mark : {"。", "、", "？", "！", "_", " "})
        for (size_t at; (at = t.find(mark)) != std::string::npos;) t.erase(at, strlen(mark));
    return t.size() > 3;
}
// 「覚えて。」で一息ついた人の続きを待つ
bool wants_more(const Job &j) {
    std::string t = j.result.text;
    for (const char *mark : {"。", "、", "！", " ", "スタックちゃん"})
        for (size_t at; (at = t.find(mark)) != std::string::npos;) t.erase(at, strlen(mark));
    return t == "覚えて" || t == "おぼえて" || t == "覚えてね" || t == "覚えてください" || t == "覚えておいて";
}

float rms_of(const int16_t *p, int n) {
    int64_t sum = 0, mean = 0;
    for (int i = 0; i < n; i++) mean += p[i];
    mean /= n;
    for (int i = 0; i < n; i++) sum += (p[i] - mean) * (p[i] - mean);
    return std::sqrt(float(sum) / n);
}

// M5.Mic.record() は 2 つ先まで予約できる。戻った時点で 2 つ前のスロットは録音済み
struct MicReader {
    int64_t queued = 0;
    const int16_t *next() {
        while (true) {
            if (!M5.Mic.record(slots + (queued % SLOTS) * FRAME, FRAME, RATE)) { vTaskDelay(1); continue; }
            queued++;
            if (queued > 2) return slots + ((queued - 3) % SLOTS) * FRAME;
        }
    }
    void close() { while (M5.Mic.isRecording()) vTaskDelay(2); }
};
}  // namespace

bool listener_begin(chibi_asr::Recognizer *rec) {
    recognizer = rec;
    slots = static_cast<int16_t *>(heap_caps_malloc(SLOTS * FRAME * 2, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT));
    utterance = static_cast<int16_t *>(heap_caps_malloc((MAX_FRAMES + 1) * FRAME * 2, MALLOC_CAP_SPIRAM));
    vad = fvad_new();
    if (!slots || !utterance || !vad || fvad_set_sample_rate(vad, RATE) || fvad_set_mode(vad, 2)) return false;
    return xTaskCreatePinnedToCore(worker_task, "asr", 32768, nullptr, 5, &worker, 0) == pdPASS;
}

Heard listener_recognize(std::vector<int16_t> &&pcm) {
    job.pcm = std::move(pcm);
    run_job();
    xSemaphoreTake(job.done, portMAX_DELAY);
    running = false;
    return job.result;
}

Heard listener_wait() {
    mic_open();
    MicReader mic;
    for (int i = 0; i < 12; i++) mic.next();   // 切り替え直後 360 ms の雑音は捨てる
    fvad_reset(vad);
    fvad_set_sample_rate(vad, RATE);
    fvad_set_mode(vad, 2);
    // 周囲の音の大きさ。静かな側へは速く、うるさい側へはゆっくり追いかける
    float floor = 0;
    for (int i = 0; i < 8; i++) floor += rms_of(mic.next(), FRAME) / 8;
    floor = std::max(floor, 4.0f);

    bool speaking = false, early_ready = false;
    int count = 0, silence = 0, voiced = 0, resumed = 0;
    int64_t ended_at = 0;
    uint32_t history = 0;
    float speech_level = 0;
    Heard out;
    app.phase = Phase::Ready;
    printf("@LISTEN floor=%.0f\n", floor);
    while (app.talking && !app.command_waiting) {
        const int16_t *f = mic.next();
        const float rms = rms_of(f, FRAME);
        const bool voice = fvad_process(vad, f, FRAME) == 1 && rms > floor * 1.8f + 6 &&
                           (!speaking || rms > speech_level * 0.12f);
        app.level = std::min(1.0f, rms / (floor * 20 + 200));
        if (!speaking) {
            // 直前 PREROLL フレームだけを残して詰める
            if (count >= PREROLL) memmove(utterance, utterance + FRAME, (PREROLL - 1) * FRAME * 2), count = PREROLL - 1;
            memcpy(utterance + count++ * FRAME, f, FRAME * 2);
            floor += (rms - floor) * (rms < floor ? 0.2f : voice ? 0.002f : 0.02f);
            history = (history << 1 | voice) & ((1u << START_WINDOW) - 1);
            if (__builtin_popcount(history) >= START_FRAMES) {
                speaking = true;
                silence = 0;
                voiced = START_FRAMES;
                speech_level = rms;
                app.phase = Phase::Listening;
            }
            continue;
        }
        memcpy(utterance + count++ * FRAME, f, FRAME * 2);
        resumed = voice ? resumed + 1 : 0;
        if (voice && (silence < END_FRAMES || resumed >= RESUME_FRAMES)) {
            voiced += resumed > 1 && silence ? resumed : 1;
            silence = 0;
            ended_at = 0;
            speech_level = std::max(speech_level * 0.995f, rms);
            if (running) cancel_job();   // 続きがあったので、先読みした認識は捨てる
            early_ready = false;
            app.phase = Phase::Listening;
        } else if (++silence == EARLY_FRAMES && !early_ready) {
            start_job(utterance, count * FRAME);
            early_ready = true;
        }
        if (silence < END_FRAMES && count < MAX_FRAMES) continue;
        if (voiced < 6) {   // 物音とみなして待ち受けに戻る
            printf("@NOISE voiced=%d frames=%d level=%.0f floor=%.0f\n", voiced, count, speech_level, floor);
            cancel_job();
            speaking = early_ready = false;
            count = 0;
            history = 0;
            app.phase = Phase::Ready;
            continue;
        }
        if (!ended_at) ended_at = esp_timer_get_time();
        app.phase = Phase::Thinking;
        app.level = 0;
        if (!running) start_job(utterance, count * FRAME);
        // 認識が終わるまで録音を続ける。その間に話が続けば、つなげて認識し直す
        const bool full = count >= MAX_FRAMES;
        if (!full && uxSemaphoreGetCount(job.done) == 0) continue;
        if (!full && silence < LONG_FRAMES && wants_more(job)) { app.phase = Phase::Listening; continue; }
        xSemaphoreTake(job.done, portMAX_DELAY);
        running = false;
        out = job.result;
        // 部屋の雑音しだいで、はっきり話しても結果が空になることがある。前後に無音を足し、頭の雑音を減らしてもう一度だけ試す
        if (voiced >= 10 && !heard_something(out)) {
            printf("@RETRY voiced=%d frames=%d\n", voiced, count);
            const int skip = PREROLL / 2 * FRAME, n = count * FRAME - skip, pad = RATE / 4;
            try {
                job.pcm.assign(n + 2 * pad, 0);
                memcpy(job.pcm.data() + pad, utterance + skip, n * 2);
                run_job();
                xSemaphoreTake(job.done, portMAX_DELAY);
                running = false;
                out = job.result;
            } catch (const std::bad_alloc &) {}
            if (!heard_something(out)) app.set_note("うまく聞き取れませんでした。もう一度お願いします。");
        }
        out.wait_ms = (esp_timer_get_time() - ended_at) / 1000;
        break;
    }
    cancel_job();
    app.level = 0;
    mic.close();
    return out;
}

MicReport listener_mic_check(int ms) {
    MicReport r;
    mic_open();
    MicReader mic;
    for (int i = 0; i < 12; i++) mic.next();
    double sum = 0;
    int zero = 0;
    for (r.frames = 0; r.frames < ms / 30; r.frames++) {
        const int16_t *f = mic.next();
        const float rms = rms_of(f, FRAME);
        sum += rms * rms;
        for (int i = 0; i < FRAME; i++) { r.peak = std::max(r.peak, std::abs(int(f[i]))); zero += f[i] == 0; }
        r.speech_frames += fvad_process(vad, f, FRAME) == 1;
    }
    mic.close();
    r.rms = std::sqrt(sum / std::max(1, r.frames));
    r.zero_ratio = float(zero) / std::max(1, r.frames * FRAME);
    return r;
}
