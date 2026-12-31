#include "prefetch.h"
#include <cstdint>
#include <esp32p4/rom/cache.h>

// ROM の関数を直接使う（ESP-IDF に公開 API がないため）。対話モデルの 1 語が 164 → 129 ms になった
void prefetch_add(const void *start, size_t bytes) {
    static l1_dcache_l2_autoload_config c = {};
    static int used = 0;
    if (used >= 4) return;
    const uint32_t from = uint32_t(start) & ~127u, size = bytes & ~127u;
    c.order = CACHE_AUTOLOAD_POSITIVE;
    c.trigger = CACHE_AUTOLOAD_BOTH_TRIGGER;
    switch (used++) {
        case 0: c.ena0 = 1; c.addr0 = from; c.size0 = size; break;
        case 1: c.ena1 = 1; c.addr1 = from; c.size1 = size; break;
        case 2: c.ena2 = 1; c.addr2 = from; c.size2 = size; break;
        default: c.ena3 = 1; c.addr3 = from; c.size3 = size; break;
    }
    Cache_Disable_L2_Cache_Autoload();
    Cache_Disable_L1_DCache_Autoload();
    Cache_Config_L2_Cache_Autoload(&c);
    Cache_Config_L1_DCache_Autoload(&c);
    Cache_Enable_L2_Cache_Autoload();
    Cache_Enable_L1_DCache_Autoload();
}
