// chibi-llm（Llama 型、6,670 万パラメータ）を ESP32-P4 で動かす推論エンジン。PC でもそのままビルドできる
// 重みは 3bit / 4bit（32 個ごとに int8 の係数、行ごとに float の係数）。埋め込み表だけは RAM に置かず、使う行をその都度読む
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif

#define CLM_HEADER_BYTES 4096
#define CLM_MAX_LAYERS 16
#define CLM_BATCH 12

typedef struct {
    char magic[4];                 // "CLM1"
    uint32_t layers, dim, ffn, vocab, heads;
    uint32_t mem_bytes;            // ヘッダーの直後から RAM に読み込む量
    uint32_t emb_offset;           // 埋め込み表（float16、1 行 dim*2 バイト）のファイル内の位置
    uint32_t tok_strings;          // 語の文字列の合計バイト数
    uint8_t bits_attn, bits_ffn, bits_head, pad;
    uint32_t mem_crc;              // mem 部分の CRC32
} ClmHeader;

typedef struct {
    // 埋め込みの行を float16 のまま読む。失敗したら false
    bool (*read_embedding)(void *user, int token, uint16_t *row);
    // [0, total) を分けて両コアで実行する。NULL なら 1 コア
    void (*parallel)(int total, int chunk, void (*fn)(void *ctx, int start, int end), void *ctx);
    void *(*alloc_big)(size_t bytes);    // PSRAM（64 バイト境界）
    void *(*alloc_fast)(size_t bytes);   // 内蔵 RAM（16 バイト境界）
    void (*before_head)(void *user);     // 最終段の重みを使う直前に呼ぶ（NULL 可）。貸し出した重みの復元を待つため
    void *user;
} ClmPlatform;

typedef struct { float temperature; int top_k; float top_p; float repeat_penalty; uint32_t seed; } ClmSampling;

const char *clm_open(const ClmHeader *header, const void *mem, int context, const ClmPlatform *platform);  // 成功なら NULL
int clm_tokenize(const char *utf8, int *ids, int max);          // 1 区切り分（先頭に空白記号を付ける）
int clm_token_text(int id, char *out, int max);                 // 出力した語 → UTF-8 のバイト列
bool clm_set_prompt(const int *ids, int count, int *evaluated); // 前回と共通の先頭は計算し直さない
int clm_next(const ClmSampling *sampling, const int *recent, int recent_count); // 次の語。2 = 文の終わり、負 = エラー
bool clm_accept(int id);                                        // 選んだ語を文脈に加えて次を計算する
void clm_head_region(const void **start, size_t *bytes);         // 最終段の重みの場所。計算していない間は他の用途に貸せる
int clm_context_used(void);
int clm_context_size(void);
const float *clm_logits(void);
bool clm_selftest(void);                                        // SIMD 版と C 版の計算が一致するか

#ifdef __cplusplus
}
#endif
