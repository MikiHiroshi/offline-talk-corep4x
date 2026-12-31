#pragma once
#include <cstddef>
// 先頭から順に読むだけの重みを、キャッシュの自動先読みの対象にする（最大 4 か所）
void prefetch_add(const void *start, size_t bytes);
