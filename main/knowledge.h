#pragma once
#include <string>
// 小さなモデルが苦手な「事実」と「計算」を補う。microSD の knowledge.txt は利用者が書き足せる
int knowledge_load();                                              // 読み込んだ件数
bool knowledge_answer(const std::string &question, std::string *answer);   // 確かな答えがあるときだけ true
