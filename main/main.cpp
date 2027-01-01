// CoreP4X_OfflineTalk — インターネットなしで話す小型パーソナル AI
// 対象: M5Stack CoreP4X（ESP32-P4 rev v3.x, Flash 16 MB, PSRAM 32 MB）/ ESP-IDF v5.5.7
//
//   マイク → 発話検出(libfvad) → chibi-ASR(CTC) → chibi-llm(6,670 万パラメータ) → Kana-C Mini(読み) → Koyori-TTS Nano → スピーカー
//
// 設計のポイント
//   - 対話モデルは microSD から PSRAM へ読み込む。認識モデルは Flash から直接読み、PSRAM を対話モデルに譲る
//   - 話し終わりを待つ 0.66 秒の間に認識を先に始め、返事は 1 文できるごとに読み上げて、待ち時間を隠す
//   - 小さなモデルが苦手な事実と計算は、microSD の knowledge.txt と四則計算で補う
#include "app.h"
#include "brain.h"
#include "face_ui.h"
#include "knowledge.h"
#include "library.h"
#include "listener.h"
#include "memory.h"
#include "prefetch.h"
#include "reading.h"
#include "sd_store.h"
#include "speech.h"
#include "usb_console.h"
#include "chibi_asr/kernels.h"
#include <M5Unified.h>
#include <esp_heap_caps.h>
#include <esp_log.h>
#include <esp_rom_sys.h>
#include <esp_timer.h>
#include <cstring>
#include <memory>
#include <nvs.h>
#include <nvs_flash.h>

App app;
static const char *TAG = "talk";
static std::unique_ptr<chibi_asr::Recognizer> recognizer;
static TaskHandle_t talk_handle = nullptr;

static unsigned free_kb(uint32_t caps) { return heap_caps_get_free_size(caps) / 1024; }

static void fail(const std::string &why) {
    ESP_LOGE(TAG, "%s", why.c_str());
    app.set_note(why);
    app.phase = Phase::Error;
    while (true) { printf("@FATAL %s\n", why.c_str()); vTaskDelay(pdMS_TO_TICKS(3000)); }
}

// 返事を作り、1 文できるごとに読み上げる（全文を待たないので、声が早く出る）
static void answer(const std::string &heard, const std::string &kana, int heard_ms) {
    struct Lend { ~Lend() { brain_lend(); } } lend_after;   // 話し終わったら、また音声認識に貸す
    app.phase = Phase::Thinking;
    BrainStats lm;
    std::string shown;
    bool opened = false;
    auto say = [&](const std::string &sentence) {
        if (app.stop_speech && opened) return;
        shown += ruby(sentence, false);
        app.set_text(nullptr, &shown, nullptr);
        const std::string voice = speech_of(ruby(sentence, true));
        printf("@SENTENCE %s | %s\n", ruby(sentence, false).c_str(), voice.c_str());
        if (!opened) { speech_open(); app.phase = Phase::Speaking; opened = true; }
        speech_add(voice);
    };
    if (!brain_reply(heard, kana, say, &lm) && !opened) say("ごめんね。もう一度言ってくれる？");
    const int64_t t_prepare = esp_timer_get_time();
    brain_prepare();
    const int prepare_ms = (esp_timer_get_time() - t_prepare) / 1000;
    SpeechStats tts;
    const bool said = speech_close(&tts);
    printf("@REPLY %s\n", shown.c_str());
    printf("@TIME lm_prompt=%d lm_first=%d lm_total=%d in=%d out=%d known=%d tts_first=%d tts_synth=%d tts_audio=%d said=%d total_to_voice=%d prepare=%d "
           "free_int=%uKB free_psram=%uKB min_psram=%uKB\n",
           lm.prompt_ms, lm.first_ms, lm.total_ms, lm.prompt_tokens, lm.reply_tokens, lm.from_knowledge, tts.first_ms, tts.synth_ms, tts.audio_ms, said,
           heard_ms + lm.first_ms + tts.first_ms, prepare_ms, free_kb(MALLOC_CAP_INTERNAL), free_kb(MALLOC_CAP_SPIRAM),
           unsigned(heap_caps_get_minimum_free_size(MALLOC_CAP_SPIRAM) / 1024));
}

// 句読点だけ、1 文字だけの認識結果は物音とみなす
static bool meaningful(const std::string &text) {
    std::string s = text;
    for (const char *mark : {"。", "、", "？", "！", " "})
        for (size_t at; (at = s.find(mark)) != std::string::npos;) s.erase(at, strlen(mark));
    return s.size() > 3;
}

static void handle_heard(const Heard &h) {
    const std::string heard = h.text.empty() ? h.kana : memory_repair(h.text, h.kana), none;
    printf("@HEARD text=%s kana=%s audio=%.2f asr=%d wait=%d pool_left=%uKB min_psram=%uKB\n", h.text.c_str(), h.kana.c_str(), h.audio_s,
           h.asr_ms, h.wait_ms, unsigned(chibi_asr::extra_pool_min_free() / 1024), unsigned(heap_caps_get_minimum_free_size(MALLOC_CAP_SPIRAM) / 1024));
    if (!h.ok || !meaningful(heard)) return;
    if (heard != h.text) printf("@REPAIR %s\n", heard.c_str());
    app.set_text(&heard, &none, &none);
    answer(heard, h.kana, h.wait_ms);
}

static void run_command(Command &c) {
    const std::string none;
    if (c.name == "ASK") {
        app.set_text(&c.arg, &none, &none);
        answer(c.arg, none, 0);
    } else if (c.name == "SAY") {
        app.phase = Phase::Speaking;
        SpeechStats s;
        const std::string kana = speech_of(c.arg);
        printf("@KANA %s\n", kana.c_str());
        const bool ok = speech_say(kana, &s);
        printf("@SAY ok=%d first=%d synth=%d audio=%d\n", ok, s.first_ms, s.synth_ms, s.audio_ms);
    } else if (c.name == "PCM") {
        app.phase = Phase::Thinking;
        Heard h = listener_recognize(std::move(c.pcm));
        h.wait_ms = h.asr_ms;
        handle_heard(h);
    } else if (c.name == "MIC") {
        const MicReport r = listener_mic_check(std::max(300, std::min(10000, atoi(c.arg.c_str()))));
        printf("@MIC rms=%.1f peak=%d zero=%.3f speech=%d/%d\n", r.rms, r.peak, r.zero_ratio, r.speech_frames, r.frames);
    } else if (c.name == "TALK") app.talking = c.arg == "1";
    else if (c.name == "MUTE") app.muted = c.arg == "1";
    else if (c.name == "SHOT") {   // SHOT = 待ち受けの顔、SHOT 0.8 = 口を 0.8 開いた顔
        app.phase = c.arg.empty() ? Phase::Ready : Phase::Speaking;
        app.level = atof(c.arg.c_str());
        vTaskDelay(pdMS_TO_TICKS(600));
        face_ui_dump();
        app.level = 0;
    }
    else if (c.name == "FORGET") { brain_forget(); brain_prepare(); brain_lend(); }
    else if (c.name != "INFO") printf("@ERR unknown command\n");
    if (c.name == "INFO") {
        printf("@WEIGHTS %s draw=%dms\n", brain_check() ? "ok" : "BROKEN", app.draw_ms.load());
        brain_lend();   // スタックの残り（バイト）と内蔵 RAM の最大の空きブロック
        for (const char *name : {"talk", "asr", "asr_w", "player", "ui", "console"})
            if (TaskHandle_t t = xTaskGetHandle(name)) printf("@STACK %s left=%u\n", name, (unsigned)uxTaskGetStackHighWaterMark(t));
        printf("@INT largest=%u min_free=%u\n", (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT),
               (unsigned)heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL));
    }
    printf("@DONE %s talking=%d volume=%d free_int=%uKB free_psram=%uKB\n", c.name.c_str(), app.talking.load(),
           app.volume.load(), free_kb(MALLOC_CAP_INTERNAL), free_kb(MALLOC_CAP_SPIRAM));
}

static int stored_volume(int set = -1) {
    nvs_handle_t h;
    int32_t v = 170;
    if (nvs_open("talk", NVS_READWRITE, &h) != ESP_OK) return v;
    if (set >= 0) { nvs_set_i32(h, "volume", set); nvs_commit(h); }
    else nvs_get_i32(h, "volume", &v);
    nvs_close(h);
    return v;
}

static void talk_task(void *) {
    ulTaskNotifyTake(pdTRUE, portMAX_DELAY);   // モデルの読み込みを待つ
    int saved = app.volume;
    bool was_talking = false;
    while (true) {
        Command c;
        if (usb_console_take(&c)) { run_command(c); continue; }
        if (app.volume != saved) stored_volume(saved = app.volume);
        if (!app.talking) {
            if (was_talking) { printf("@TALK off\n"); audio_close(); memory_end_talk(); brain_forget(); brain_prepare(); brain_lend(); }   // 会話を終えたらマイクを切り、直前の会話を忘れる
            was_talking = false;
            app.phase = Phase::Sleep;
            vTaskDelay(pdMS_TO_TICKS(20));
            continue;
        }
        was_talking = true;
        const Heard h = listener_wait();
        if (h.ok) handle_heard(h);
    }
}

static void alloc_failed(size_t bytes, uint32_t caps, const char *) {
    if (!(caps & MALLOC_CAP_SPIRAM)) return;   // 内蔵 RAM が足りないときは PSRAM に切り替わるだけ
    esp_rom_printf("@ALLOC failed %u bytes caps=0x%x free_int=%u free_psram=%u largest_psram=%u\n", unsigned(bytes), unsigned(caps),
                   unsigned(heap_caps_get_free_size(MALLOC_CAP_INTERNAL)), unsigned(heap_caps_get_free_size(MALLOC_CAP_SPIRAM)),
                   unsigned(heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM)));
}

extern "C" void app_main() {
    heap_caps_register_failed_alloc_callback(alloc_failed);
    if (nvs_flash_init() != ESP_OK) { nvs_flash_erase(); nvs_flash_init(); }
    auto cfg = M5.config();
    cfg.internal_mic = true;
    cfg.internal_spk = true;
    M5.begin(cfg);
    const bool pie = chibi_asr::pie_self_test(true);
    chibi_asr::set_num_threads(2);
    // 補助タスクの 24 KB スタックは、内蔵 RAM が空いている今のうちに確保する（失敗すると認識が永久に待つ）
    chibi_asr::parallel_for_chunks(2, 1, [](int, int) {});
    if (!xTaskGetHandle("asr_w")) fail("認識用の補助タスクを作れません");
    app.volume = stored_volume();
    app.set_note("モデルを読み込んでいます");
    if (!usb_console_begin() || !face_ui_begin()) fail("画面の準備に失敗しました");
    if (!speech_begin()) fail("音声合成の準備に失敗しました");

    const int64_t t0 = esp_timer_get_time();
    std::string why;
    if (!reading_begin()) fail("読みの辞書を開けません");
    try {
        auto model = chibi_asr::map_model_partition("asr");
        prefetch_add(model.data, model.size);
        recognizer = std::make_unique<chibi_asr::Recognizer>(std::move(model), 64 * 1024);
    } catch (const std::exception &e) {
        fail(std::string("音声認識モデル: ") + e.what());
    }
    if (!listener_begin(recognizer.get())) fail("マイクの準備に失敗しました");
    // 会話タスクのスタックは、対話モデルが内蔵 RAM を使う前に確保する
    // 計算の補助タスク asr_w はコア 1 にいる。会話タスクも同じコアに置くと 2 コアで分担できず、返事が 2 倍遅くなる
    if (xTaskCreatePinnedToCore(talk_task, "talk", 20480, nullptr, 6, &talk_handle, 0) != pdPASS)
        fail("会話タスクを作れません（内蔵 RAM 不足）");
    const int64_t t1 = esp_timer_get_time();
    if (!sd_begin(&why)) fail(why);
    if (!brain_begin(recognizer->staging(), recognizer->staging_bytes(), &why, [](int percent) { app.set_note("モデルを読み込んでいます " + std::to_string(percent) + "%"); })) fail(why);
    const int64_t t2 = esp_timer_get_time();
    int books;
    const int facts = knowledge_load(&books), learned = memory_load();
    brain_lend();
    printf("@BOOT asr=%d llm=%d knowledge=%d+%d+%d/%dms pie=%d free_int=%uKB free_psram=%uKB\n", int((t1 - t0) / 1000), int((t2 - t1) / 1000),
           facts, books, learned, int((esp_timer_get_time() - t2) / 1000), pie, free_kb(MALLOC_CAP_INTERNAL), free_kb(MALLOC_CAP_SPIRAM));

    app.phase = Phase::Speaking;
    app.set_note("こんにちは。画面をさわると、お話しできるよ。");
    speech_say("こんにちわ。がめんをさわると、おはなしできるよ。");
    audio_close();
    app.phase = Phase::Sleep;
    xTaskNotifyGive(talk_handle);   // 準備完了
}
