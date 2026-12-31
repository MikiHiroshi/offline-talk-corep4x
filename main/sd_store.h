#pragma once
#include <cstddef>
#include <cstdint>
#include <string>
// microSD（1 ビット SDMMC）。フォーマットは決して行わない
#ifndef SD_FOLDER
#define SD_FOLDER "/sd/CoreP4X"
#endif
bool sd_begin(std::string *why);
// USB から送られてくるファイルを SD_FOLDER に保存する（別名で書き、照合できてから入れ替える）
bool sd_receive(const char *args);
