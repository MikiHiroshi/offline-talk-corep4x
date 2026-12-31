#pragma once
#include <string>
// 声で教わったことを microSD の memory.txt に覚える。1 行 1 件、話した文のまま（例: 私の犬の名前はポチ）
//   覚える: 「覚えて。私の犬の名前はポチ」「私の犬の名前はポチだよ、覚えておいて」「覚えて」→「私の犬の名前はポチ」
//             「私の犬の名前はポチ」だけなら「覚えておこうか？」と確かめる
//   直す　: 「違う」「今のは忘れて」「犬の名前を忘れて」「全部忘れて」（確認する）「元に戻して」
//   使う　: 「私の犬の名前は何？」「何を覚えてる？」
int memory_load();                                                    // 読み込んだ件数
bool memory_answer(const std::string &heard, std::string *answer);    // 覚える・忘れる・思い出す発話なら true
bool memory_unknown(const std::string &heard, std::string *answer);   // 「私の〜は何？」で、まだ教わっていないとき true
void memory_end_talk();                                               // 会話を終えた（聞き返しの途中ならやめる）
std::string memory_repair(const std::string &text, const std::string &kana);   // 音声認識が落とした短い言葉（名前など）を、かなの結果から補う
