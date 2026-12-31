// CoreP4X Offline Talk: 各モジュールで共有する状態
#pragma once
#include <atomic>
#include <cstdint>
#include <mutex>
#include <string>

enum class Phase : int { Boot, Sleep, Ready, Listening, Thinking, Speaking, Error };

struct App {
    std::atomic<Phase> phase{Phase::Boot};
    std::atomic<bool> talking{false};        // 会話モード（画面タップで切り替え）
    std::atomic<bool> stop_speech{false};    // 発話を途中で止める要求
    std::atomic<bool> command_waiting{false};// USB からの試験コマンドが待っている
    std::atomic<bool> computing{false};      // 返事を計算中（画面のコマ数を落とす）
    std::atomic<int> draw_ms{0};             // 顔 1 コマの描画時間（試験用）
    std::atomic<float> level{0};             // 0..1。聞き取り中はマイク、発話中は口の開き
    std::atomic<int> volume{170};            // 0..255
    std::atomic<bool> muted{false};          // USB 試験用。合成だけして音を出さない

    std::mutex text_mutex;                   // 以下 3 つを守る
    std::string you, reply, note;
    std::atomic<uint32_t> text_version{0};

    std::recursive_mutex board_mutex;        // M5.update() とマイク／スピーカー切り替えの I2C を直列化

    void set_text(const std::string *y, const std::string *r, const std::string *n) {
        {
            std::lock_guard<std::mutex> lock(text_mutex);
            if (y) you = *y;
            if (r) reply = *r;
            if (n) note = *n;
        }
        text_version++;
    }
    void set_note(const std::string &n) { set_text(nullptr, nullptr, &n); }
};
extern App app;
