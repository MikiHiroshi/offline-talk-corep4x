#include "face_ui.h"
#include "app.h"
#include <M5Unified.h>
#include <driver/usb_serial_jtag.h>
#include <algorithm>
#include <cmath>
#include <esp_heap_caps.h>
#include <esp_log.h>
#include <freertos/idf_additions.h>
#include <esp_random.h>
#include <esp_timer.h>

// tools/make_font.py が efontJA_24 から必要な文字だけを抜き出したもの
extern const uint8_t talk_font_data[] asm("_binary_talk_font_u8g2_start");
static const lgfx::U8g2font talk_font(talk_font_data);

namespace {
constexpr int W = 480, FACE_H = 250, TEXT_Y = 250, TEXT_H = 170, BAR_Y = 420, BAR_H = 60;
M5Canvas face(&M5.Display), panel(&M5.Display);
std::mutex dump_mutex;   // 試験用の画面取り出し中に描き替えない

struct Look { uint16_t accent; const char *label; };
uint16_t rgb(int r, int g, int b) { return M5.Display.color565(r, g, b); }
const uint16_t BG = TFT_BLACK;

Look look_of(Phase p) {
    switch (p) {
        case Phase::Boot: return {rgb(120, 130, 150), "準備しています"};
        case Phase::Sleep: return {rgb(120, 130, 150), "画面をタッチで会話スタート"};
        case Phase::Ready: return {rgb(90, 220, 140), "どうぞ、話しかけてください"};
        case Phase::Listening: return {rgb(80, 190, 255), "聞いています"};
        case Phase::Thinking: return {rgb(255, 200, 80), "考えています"};
        case Phase::Speaking: return {rgb(255, 140, 170), "お話し中（タッチで止める）"};
        default: return {rgb(255, 80, 80), "エラー"};
    }
}

// スタックチャンのオリジナルの顔。寸法と動きは m5stack-avatar（Shinya Ishikawa, MIT）の既定の Face / Eye / Mouth に合わせた。
// 本家は 320x240 なので 1.5 倍で描き、下に文字を置くため全体を上へ寄せている
struct Motion { float gaze_h = 0, gaze_v = 0; bool eye_open = true; int64_t next_gaze = 0, next_blink = 1000000; } motion;

void update_motion(int64_t now) {
    if (now >= motion.next_gaze) {   // 0.5〜2.4 秒ごとに視線を動かす
        motion.gaze_h = (esp_random() % 2001) / 1000.0f - 1;
        motion.gaze_v = (esp_random() % 2001) / 1000.0f - 1;
        motion.next_gaze = now + 500000 + 100000 * (esp_random() % 20);
    }
    if (now >= motion.next_blink) {  // 2.5〜4.4 秒開いて、0.3〜0.49 秒閉じる
        motion.eye_open = !motion.eye_open;
        motion.next_blink = now + (motion.eye_open ? 2500000 + 100000 * (esp_random() % 20) : 300000 + 10000 * (esp_random() % 20));
    }
}

void draw_face(float mouth_open, float t) {
    constexpr float S = 1.5f, TOP = -50;
    const float breath = std::sin(t * 2 * float(M_PI) / 3.3f);
    auto px = [](float v) { return int(std::lround(v)); };
    face.fillScreen(BG);
    // 口: 閉じると 90x4、開くほど縦に伸びて幅が狭くなる（最大 50x60）
    const float mh = 4 + 56 * mouth_open, mw = 50 + 40 * (1 - mouth_open);
    face.fillRect(px((163 - mw / 2) * S), px((148 - mh / 2 + breath * 5) * S + TOP), px(mw * S), px(mh * S), TFT_WHITE);
    // 目: 半径 8 の丸。左右で高さが 3 違うのも本家どおり。閉じると横線
    const float eyes[2][2] = {{90, 93}, {230, 96}};
    for (auto &e : eyes) {
        const float x = (e[0] + motion.gaze_h * 3) * S, y = (e[1] + breath * 3 + motion.gaze_v * 3) * S + TOP;
        if (motion.eye_open) face.fillSmoothCircle(px(x), px(y), px(8 * S), TFT_WHITE);
        else face.fillRect(px(x - 8 * S), px(y - 2 * S), px(16 * S), px(4 * S), TFT_WHITE);
    }
    face.pushSprite(0, 0);
}

// 日本語を幅で折り返して描く。入りきらなければ末尾を「…」にする
void draw_wrapped(const std::string &s, int x, int y, int width, int lines, int step) {
    std::string line;
    for (size_t i = 0; i < s.size() && lines > 0;) {
        const unsigned char c = s[i];
        const size_t n = c < 0x80 ? 1 : c < 0xe0 ? 2 : c < 0xf0 ? 3 : 4;
        const std::string ch = s.substr(i, n);
        if (panel.textWidth((line + ch).c_str()) > width) {
            if (lines == 1) { line += "…"; break; }
            panel.drawString(line.c_str(), x, y);
            y += step;
            lines--;
            line.clear();
        }
        line += ch;
        i += n;
    }
    if (lines > 0) panel.drawString(line.c_str(), x, y);
}

void draw_text_panel(Phase p) {
    std::string you, reply, note;
    {
        std::lock_guard<std::mutex> lock(app.text_mutex);
        you = app.you; reply = app.reply; note = app.note;
    }
    const Look look = look_of(p);
    panel.fillScreen(BG);
    panel.setFont(&talk_font);
    panel.setTextDatum(top_left);
    panel.setTextColor(rgb(130, 215, 200));
    if (!you.empty()) draw_wrapped("あなた: " + you, 16, 4, W - 32, 2, 28);
    panel.setTextColor(TFT_WHITE);
    if (!reply.empty()) draw_wrapped(reply, 16, 68, W - 32, 2, 32);
    else if (!note.empty()) draw_wrapped(note, 16, 68, W - 32, 2, 32);
    panel.setTextDatum(top_center);
    panel.setTextColor(look.accent);
    panel.drawString(look.label, W / 2, 142);
    panel.pushSprite(0, TEXT_Y);
}

void draw_bar() {
    auto &d = M5.Display;
    d.fillRect(0, BAR_Y, W, BAR_H, rgb(20, 28, 44));
    d.setFont(&talk_font);
    d.setTextDatum(middle_center);
    d.setTextColor(TFT_WHITE);
    for (int side : {0, 1}) {
        const int x = side ? W - 110 : 10;
        d.fillRoundRect(x, BAR_Y + 7, 100, BAR_H - 14, 12, rgb(45, 60, 90));
        d.drawString(side ? "音 ＋" : "音 −", x + 50, BAR_Y + BAR_H / 2);
    }
    const int v = app.volume;
    for (int i = 0; i < 10; i++)
        d.fillRoundRect(130 + i * 22, BAR_Y + 18, 16, 24, 4, v > i * 25 ? rgb(90, 220, 140) : rgb(50, 60, 80));
}

void handle_touch() {
    m5::touch_detail_t t;
    {
        std::lock_guard<std::recursive_mutex> lock(app.board_mutex);
        M5.update();
        t = M5.Touch.getDetail();
    }
    if (!t.wasPressed()) return;
    if (t.y >= BAR_Y - 6) {
        if (t.x < 120 || t.x > W - 120) {
            app.volume = std::max(0, std::min(250, app.volume + (t.x < 120 ? -25 : 25)));
            std::lock_guard<std::recursive_mutex> lock(app.board_mutex);
            M5.Speaker.setVolume(app.volume);
            draw_bar();
        }
        return;
    }
    const Phase p = app.phase;
    if (p == Phase::Boot || p == Phase::Error) return;
    if (p == Phase::Speaking) app.stop_speech = true;
    else app.talking = !app.talking;
}

void ui_task(void *) {
    uint32_t seen = UINT32_MAX;
    Phase shown = Phase::Error;
    float level = 0;
    draw_bar();
    while (true) {
        const int64_t now = esp_timer_get_time();
        handle_touch();
        const Phase p = app.phase;
        const uint32_t version = app.text_version;
        if (version != seen || p != shown) { draw_text_panel(p); seen = version; shown = p; }
        level += (app.level - level) * 0.6f;
        update_motion(now);
        const int64_t t0 = esp_timer_get_time();
        {
            std::lock_guard<std::mutex> lock(dump_mutex);
            draw_face(p == Phase::Speaking ? level : 0, now / 1e6f);
        }
        app.draw_ms = (esp_timer_get_time() - t0) / 1000;
        // 認識中は計算に両コアを譲るため、コマ数を落とす
        vTaskDelay(pdMS_TO_TICKS(p == Phase::Thinking ? 300 : app.computing ? 120 : p == Phase::Sleep ? 60 : 25));
    }
}
}  // namespace

bool face_ui_begin() {
    M5.Display.setRotation(0);
    M5.Display.fillScreen(BG);
    for (auto *c : {&face, &panel}) { c->setPsram(true); c->setColorDepth(16); }
    if (!face.createSprite(W, FACE_H) || !panel.createSprite(W, TEXT_H)) return false;
    return xTaskCreatePinnedToCoreWithCaps(ui_task, "ui", 8192, nullptr, 6, nullptr, 1, MALLOC_CAP_SPIRAM) == pdPASS;
}

void face_ui_dump() {
    std::lock_guard<std::mutex> lock(dump_mutex);
    printf("@SHOT %d %d\n", W, FACE_H + TEXT_H);
    fflush(stdout);
    for (auto *c : {&face, &panel}) {
        auto *p = static_cast<const uint8_t *>(c->getBuffer());
        for (size_t left = c->bufferLength(); left;) {
            const int n = usb_serial_jtag_write_bytes(p, std::min<size_t>(left, 2048), pdMS_TO_TICKS(1000));
            if (n <= 0) return;
            p += n;
            left -= n;
        }
    }
}
