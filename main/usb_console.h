#pragma once
#include <cstdint>
#include <string>
#include <vector>
struct Command { std::string name, arg; std::vector<int16_t> pcm; };
bool usb_console_begin();
bool usb_console_take(Command *out);   // 待っているコマンドを 1 つ取り出す
