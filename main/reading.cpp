#include "reading.h"
#include "kana_c.h"
#include "speech_fix.h"
#include <esp_heap_caps.h>
#include <esp_partition.h>

static kana_reader_t reader;
static kana_workspace_t *work = nullptr;
static char *out = nullptr;
constexpr size_t OUT_BYTES = 2048;

bool reading_begin() {
    const esp_partition_t *part = esp_partition_find_first(ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_ANY, "dict");
    const void *blob = nullptr;
    esp_partition_mmap_handle_t handle;
    if (!part || esp_partition_mmap(part, 0, part->size, ESP_PARTITION_MMAP_DATA, &blob, &handle) != ESP_OK) return false;
    work = static_cast<kana_workspace_t *>(heap_caps_malloc(sizeof *work, MALLOC_CAP_SPIRAM));
    out = static_cast<char *>(heap_caps_malloc(OUT_BYTES, MALLOC_CAP_SPIRAM));
    return work && out && kana_open(&reader, blob, part->size) == KANA_OK;
}

std::string reading_of(const std::string &text) {
    // 辞書が読み違えやすく、会話によく出る言い回しだけを先に直す
    static const char *fix[][2] = {
        {"お腹が空", "おなかがす"}, {"お腹空", "おなかす"}, {"腹が減", "はらがへ"}, {"へこ", "ヘコ"}, {"はは", "ハハ"}, {"今日は", "きょうわ"},
        {"〜", "ー"}, {"…", "、"}, {"!", "！"}, {"?", "？"}, {"\n", "。"}, {" ", "、"}, {"「", ""}, {"」", ""}, {"『", ""}, {"』", ""}, {"（", "、"}, {"）", "、"},
    };
    std::string s = text;
    for (auto &row : fix) {
        const std::string from = row[0], to = row[1];
        for (size_t at = 0; (at = s.find(from, at)) != std::string::npos; at += to.size()) s.replace(at, from.size(), to);
    }
    if (kana_convert(&reader, work, s.c_str(), out, OUT_BYTES, KANA_SPOKEN | KANA_NUMBERS | KANA_KEEP_ASCII) < 0) return {};
    return out;
}

std::string speech_of(const std::string &text) { return speech_safe(reading_of(speech_fix(text))); }
