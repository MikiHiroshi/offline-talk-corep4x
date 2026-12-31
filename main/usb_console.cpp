// USB シリアルからの試験用コマンド（1 行 1 件、UTF-8）。日常の操作には不要
//   ASK <文> / SAY <文> / PUT <名前> <バイト数> <CRC32>（microSD へ保存） / PCM <バイト数> の後に 16 kHz モノラル PCM / MIC <ms> / TALK 0|1 / MUTE 0|1 / INFO / FORGET / SHOT
#include "usb_console.h"
#include "app.h"
#include "sd_store.h"
#include <cstring>
#include <driver/usb_serial_jtag.h>
#include <driver/usb_serial_jtag_vfs.h>
#include <freertos/FreeRTOS.h>
#include <esp_heap_caps.h>
#include <freertos/idf_additions.h>
#include <freertos/queue.h>

static QueueHandle_t queue;

static void console_task(void *) {
    std::string line;
    char c;
    while (true) {
        if (usb_serial_jtag_read_bytes(&c, 1, portMAX_DELAY) != 1) continue;
        if (c == '\r') continue;
        if (c != '\n') { if (line.size() < 600) line += c; continue; }
        if (line.empty()) continue;
        if (line.compare(0, 4, "PUT ") == 0) { sd_receive(line.c_str() + 4); line.clear(); continue; }
        auto *cmd = new Command;
        const size_t space = line.find(' ');
        cmd->name = line.substr(0, space);
        if (space != std::string::npos) cmd->arg = line.substr(space + 1);
        line.clear();
        if (cmd->name == "PCM") {
            const int bytes = atoi(cmd->arg.c_str()) & ~1;
            bool ok = bytes > 0 && bytes <= 16000 * 2 * 15;
            if (ok) {
                cmd->pcm.resize(bytes / 2);
                auto *p = reinterpret_cast<uint8_t *>(cmd->pcm.data());
                for (int got = 0; ok && got < bytes;) {
                    const int n = usb_serial_jtag_read_bytes(p + got, bytes - got, pdMS_TO_TICKS(2000));
                    if (n <= 0) ok = false; else got += n;
                }
            }
            if (!ok) { printf("@ERR pcm\n"); delete cmd; continue; }
        }
        app.command_waiting = true;
        xQueueSend(queue, &cmd, portMAX_DELAY);
    }
}

bool usb_console_begin() {
    queue = xQueueCreate(4, sizeof(Command *));
    usb_serial_jtag_driver_config_t cfg = {.tx_buffer_size = 4096, .rx_buffer_size = 16384};
    if (!queue || usb_serial_jtag_driver_install(&cfg) != ESP_OK) return false;
    usb_serial_jtag_vfs_use_driver();
    return xTaskCreatePinnedToCoreWithCaps(console_task, "console", 6144, nullptr, 4, nullptr, 0, MALLOC_CAP_SPIRAM) == pdPASS;
}

bool usb_console_take(Command *out) {
    Command *cmd = nullptr;
    const bool got = xQueueReceive(queue, &cmd, 0) == pdTRUE;
    if (got) { *out = std::move(*cmd); delete cmd; }
    app.command_waiting = uxQueueMessagesWaiting(queue) > 0;
    return got;
}
