#include "speech.h"
#include "app.h"
#include "kana_text.h"
#include "KoyoriVoice.h"
#include <M5Unified.h>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <esp_heap_caps.h>
#include <esp_log.h>
#include <esp_timer.h>

static const char *TAG = "speech";
static koyori::Voice voice;

// 合成（24 kHz）を PSRAM のバッファに貯め、別タスクが 50 ms ずつスピーカーへ送る
namespace {
constexpr int RATE = 24000, CAP = RATE * 12, BLOCK = RATE / 20;
int16_t *pcm = nullptr;
std::atomic<int> made{0};
std::atomic<bool> finished{true}, player_busy{false};
std::atomic<int64_t> first_sound{0};
TaskHandle_t player = nullptr;

bool sink(const int16_t *p, int n) {
    const int at = made.load();
    if (!pcm || app.stop_speech || at + n > CAP) return false;
    memcpy(pcm + at, p, n * sizeof(int16_t));
    made = at + n;
    return true;
}

void player_task(void *) {
    while (true) {
        ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
        int at = 0;
        // 合成が再生に追いつかれて途切れないよう、先頭だけ 0.15 秒貯めてから始める
        while (!finished && made < RATE * 15 / 100) vTaskDelay(2);
        while (!app.stop_speech) {
            const int ready = made.load() - at;
            const bool done = finished.load();
            if (ready < BLOCK && !(done && ready > 0)) {
                if (done && ready <= 0 && at >= made) break;
                vTaskDelay(2);
                continue;
            }
            const int n = std::min(ready, BLOCK);
            float sum = 0;
            for (int i = 0; i < n; i += 4) sum += float(pcm[at + i]) * pcm[at + i];
            if (!first_sound) first_sound = esp_timer_get_time();
            if (app.muted) vTaskDelay(pdMS_TO_TICKS(n * 1000 / RATE));
            else M5.Speaker.playRaw(pcm + at, n, RATE, false, 1, 0);   // 2 つ先まで予約され、埋まっていれば待つ
            app.level = std::min(1.0f, std::sqrt(sum * 4 / n) / 6000.0f);
            at += n;
        }
        if (app.stop_speech) M5.Speaker.stop();
        while (!app.muted && M5.Speaker.isPlaying()) vTaskDelay(5);
        app.level = 0;
        player_busy = false;
    }
}

bool synthesize(const std::string &text, int depth = 0) {
    if (text.empty() || app.stop_speech) return true;
    if (voice.prepare(text)) return voice.play(sink);
    // 1 回 64 音素までなので、長ければ半分に分ける
    if (depth < 3 && voice.error().rfind("over", 0) == 0) {
        auto half = split_half(text);
        return synthesize(half.first, depth + 1) && synthesize(half.second, depth + 1);
    }
    ESP_LOGW(TAG, "prepare failed: %s", voice.error().c_str());
    return false;
}
}  // namespace

bool speech_begin() {
    auto sc = M5.Speaker.config();
    sc.sample_rate = 48000;
    sc.task_priority = 8;
    sc.dma_buf_count = 12;
    M5.Speaker.config(sc);
    auto mc = M5.Mic.config();
    mc.sample_rate = 16000;
    mc.task_priority = 8;   // 認識中（両コア・優先度 5）でも録音を落とさない
    mc.dma_buf_len = 256;
    mc.dma_buf_count = 16;
    M5.Mic.config(mc);
    return xTaskCreatePinnedToCore(player_task, "player", 6144, nullptr, 7, &player, 0) == pdPASS;
}

void speaker_open() {
    std::lock_guard<std::recursive_mutex> lock(app.board_mutex);
    if (M5.Mic.isEnabled()) M5.Mic.end();
    M5.Speaker.begin();
    M5.Speaker.setVolume(app.volume);
}
void mic_open() {
    std::lock_guard<std::recursive_mutex> lock(app.board_mutex);
    M5.Speaker.end();
    M5.Mic.begin();
}
void audio_close() {
    std::lock_guard<std::recursive_mutex> lock(app.board_mutex);
    M5.Mic.end();
    M5.Speaker.end();
}

static int64_t opened_at = 0, synth_us = 0;
static bool all_ok = true;

void speech_open() {
    app.stop_speech = false;
    speaker_open();
    // 話す間だけ確保する（聞き取り中は、この PSRAM を音声認識が使う）
    if (!pcm) pcm = static_cast<int16_t *>(heap_caps_malloc(CAP * sizeof(int16_t), MALLOC_CAP_SPIRAM));
    opened_at = esp_timer_get_time();
    synth_us = 0;
    all_ok = pcm != nullptr;
    made = 0;
    finished = false;
    first_sound = 0;
    player_busy = true;
    xTaskNotifyGive(player);
}
bool speech_add(const std::string &kana) {
    const int64_t t0 = esp_timer_get_time();
    for (auto &s : split_sentences(kana)) all_ok = synthesize(s) && all_ok;
    synth_us += esp_timer_get_time() - t0;
    return all_ok;
}
bool speech_close(SpeechStats *stats) {
    finished = true;
    while (player_busy) vTaskDelay(5);
    heap_caps_free(pcm);
    pcm = nullptr;
    if (stats) {
        stats->synth_ms = synth_us / 1000;
        stats->audio_ms = made.load() / (RATE / 1000);
        stats->first_ms = first_sound ? (first_sound - opened_at) / 1000 : -1;
    }
    return all_ok && !app.stop_speech;
}
bool speech_say(const std::string &kana, SpeechStats *stats) {
    speech_open();
    speech_add(kana);
    return speech_close(stats);
}
