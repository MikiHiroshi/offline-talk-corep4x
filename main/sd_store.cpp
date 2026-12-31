#include "sd_store.h"
#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <driver/sdmmc_host.h>
#include <driver/usb_serial_jtag.h>
#include <esp_heap_caps.h>
#include <esp_rom_crc.h>
#include <esp_vfs_fat.h>
#include <fcntl.h>
#include <freertos/FreeRTOS.h>
#include <sdmmc_cmd.h>
#include <sys/stat.h>
#include <unistd.h>

static bool mounted = false;

bool sd_begin(std::string *why) {
    if (mounted) return true;
    sdmmc_host_t host = SDMMC_HOST_DEFAULT();
    host.slot = SDMMC_HOST_SLOT_1;
    host.flags = SDMMC_HOST_FLAG_1BIT;
    sdmmc_slot_config_t slot = SDMMC_SLOT_CONFIG_DEFAULT();
    slot.width = 1;
    slot.clk = GPIO_NUM_10;
    slot.cmd = GPIO_NUM_7;
    slot.d0 = GPIO_NUM_8;
    slot.flags |= SDMMC_SLOT_FLAG_INTERNAL_PULLUP;
    esp_vfs_fat_sdmmc_mount_config_t mount = {};
    mount.format_if_mount_failed = false;   // 利用者のカードを消さない
    mount.max_files = 4;
    mount.allocation_unit_size = 16384;
    sdmmc_card_t *card = nullptr;
    esp_err_t err = ESP_FAIL;
    for (const int khz : {int(SDMMC_FREQ_HIGHSPEED), int(SDMMC_FREQ_DEFAULT)}) {   // 40 MHz で駄目なら 20 MHz
        host.max_freq_khz = khz;
        err = esp_vfs_fat_sdmmc_mount("/sd", &host, &slot, &mount, &card);
        if (err == ESP_OK) break;
    }
    if (err != ESP_OK) {
        *why = err == ESP_FAIL ? "microSDの形式を読めません（FAT32が必要です）" : "microSDカードが見つかりません";
        printf("@SD error=%s\n", esp_err_to_name(err));
        return false;
    }
    printf("@SD ok name=%s freq=%dkHz size=%lluMB\n", card->cid.name, card->real_freq_khz,
           (unsigned long long)card->csd.capacity * card->csd.sector_size / 1048576);
    return mounted = true;
}

bool sd_receive(const char *args) {
    char name[48];
    unsigned size, want, crc = 0, got = 0;
    constexpr unsigned BLOCK = 32768, PIECE = 8192;   // USB の受信バッファー（16 KB）からあふれない単位で「+」を返す
    if (!mounted || sscanf(args, "%47[A-Za-z0-9_.-] %u %u", name, &size, &want) != 3) { printf("@ERR put\n"); return false; }
    mkdir(SD_FOLDER, 0777);
    const std::string path = std::string(SD_FOLDER "/") + name, part = path + ".new";
    auto *buf = static_cast<uint8_t *>(heap_caps_aligned_alloc(128, BLOCK, MALLOC_CAP_SPIRAM | MALLOC_CAP_DMA));
    const int fd = open(part.c_str(), O_WRONLY | O_CREAT | O_TRUNC);
    bool ok = buf && fd >= 0;
    if (ok) { printf("@GO\n"); fflush(stdout); }
    while (ok && got < size) {
        const unsigned n = std::min(size - got, BLOCK);
        for (unsigned h = 0; ok && h < n;) {
            const unsigned end = std::min(n, h / PIECE * PIECE + PIECE);
            int r = 0;
            for (int wait = 0; r <= 0 && wait < 6; wait++) {
                if (wait && got + h) { putchar('+'); fflush(stdout); }   // ログと重なって「+」が失われることがある
                r = usb_serial_jtag_read_bytes(buf + h, end - h, pdMS_TO_TICKS(1000));
            }
            if (r <= 0) { ok = false; break; }
            h += r;
            if (h == end && h < n) { putchar('+'); fflush(stdout); }   // 最後の 1 つは保存できてから返す
        }
        crc = esp_rom_crc32_le(crc, buf, n);
        if (!ok) { printf("\n@SD usb timeout at %u\n", got); break; }
        // 安価なカードは内部の整理で一時的に応答しないことがあるので、同じ位置から書き直す
        ok = false;
        for (int attempt = 0; !ok && attempt < 5; attempt++) {
            if (attempt) {
                printf("\n@SD write retry at %u errno=%d\n", got, errno);
                vTaskDelay(pdMS_TO_TICKS(300));
                lseek(fd, got, SEEK_SET);
            }
            ok = write(fd, buf, n) == int(n);
        }
        got += n;
        if (ok) { putchar('+'); fflush(stdout); }
    }
    if (fd >= 0) close(fd);
    heap_caps_free(buf);
    ok = ok && crc == want;
    if (ok) { unlink(path.c_str()); ok = rename(part.c_str(), path.c_str()) == 0; }
    else if (fd >= 0) unlink(part.c_str());
    printf("\n%s %s\n@DONE PUT\n", ok ? "@PUT ok" : "@ERR put", name);
    return ok;
}
