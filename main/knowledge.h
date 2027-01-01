#pragma once
#include <string>
// 小さなモデルが苦手な「事実」と「計算」を補う。microSD の knowledge*.txt は利用者が書き足せる
// 索引を用意する（知識は RAM に載せない）。使える件数を返す
// books には図書館 library.idx の件数が入る
int knowledge_load(int *books);
// 確かな答えがあるときだけ true。kana は音声認識が出した読み（文字で質問したときは空）
bool knowledge_answer(const std::string &question, std::string *answer, const std::string &kana = {});
