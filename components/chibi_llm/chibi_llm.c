#include "chibi_llm.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>

#define GROUP 32          // 係数 1 つが受け持つ重みの数
#define ALIGN_UP(x) (((x) + 127u) & ~127u)   // L2 キャッシュの 1 行

typedef struct { int rows, cols, bits, stride; const float *row_scale; const uint8_t *data; } Matrix;
typedef struct { const float *norm1, *norm2; Matrix q, k, v, o, gate, up, down; } Layer;

static ClmHeader hd;
static ClmPlatform pf;
static Layer layer[CLM_MAX_LAYERS];
static Matrix head;
static const float *final_norm;
static int head_dim, ctx_size, used;
static int *ctx_ids;

// 語彙
static const float *tok_score;
static const uint32_t *tok_offset;
static const char *tok_text;
static uint16_t *tok_hash;
static float unk_score;
#define HASH_SIZE 65536

// 作業領域
static int8_t *key8, *val8;             // [層][ヘッド][位置][head_dim]
static float *key_scale, *val_scale;    // 同じ並びで 1 ベクトル 1 個
static float *rope;                     // [位置][head_dim/2][cos,sin]
static float *bx, *bh, *bq, *bk, *bv, *bo, *bg, *bu, *logits;
static int8_t *qx;                      // 量子化した入力 [T][最大列数]
static int32_t *qz;                     // グループごとの補正（ゼロ点 × 入力の和）[T][最大列数/32]
static uint8_t *unpacked[2];
static float sigmoid_table[1026];
#ifdef CLM_PROFILE
int64_t esp_timer_get_time(void);
int64_t clm_prof[8];
#define T0 int64_t t0_ = esp_timer_get_time();
#define T1(i) clm_prof[i] += esp_timer_get_time() - t0_;
#else
#define T0
#define T1(i)
#endif

/* ---- 行の内積 ----
 * 3bit: 128 個 = 48 バイト。V0..V2 の各バイトは下位から 3bit×2 個、残りの 2bit。3 つ目の重みの最上位は V2 側の余りに入れる
 *   並び順: V0 の 2 個、V1 の 2 個 + 余り、V2 の 2 個 + 余り。V0 の余り bit0 が V1 側、bit1 が V2 側の最上位
 * 4bit: 32 個 = 16 バイト。下位、上位の順。値はどちらも符号なし（ゼロ点は 4 / 8） */
static void clm_unpack_q3_c(const uint8_t *w, uint8_t *out, int blocks) {
    for (; blocks > 0; blocks--, w += 48, out += 128)
        for (int i = 0; i < 16; i++) {
            const int a = w[i], b = w[16 + i], c = w[32 + i];
            out[i] = a & 7; out[16 + i] = (a >> 3) & 7;
            out[32 + i] = b & 7; out[48 + i] = (b >> 3) & 7; out[64 + i] = (b >> 6) | ((a >> 6) & 1) << 2;
            out[80 + i] = c & 7; out[96 + i] = (c >> 3) & 7; out[112 + i] = (c >> 6) | (a >> 7) << 2;
        }
}
static void clm_unpack_q4_c(const uint8_t *w, uint8_t *out, int groups) {
    for (; groups > 0; groups--, w += 16, out += 32)
        for (int i = 0; i < 16; i++) { out[i] = w[i] & 15; out[16 + i] = w[i] >> 4; }
}
static int32_t clm_row_u8_c(const uint8_t *w, const int8_t *x, const int32_t *zero, const int8_t *scale, int groups) {
    int32_t sum = 0;
    for (int g = 0; g < groups; g++, w += GROUP, x += GROUP) {
        int32_t d = 0;
        for (int i = 0; i < GROUP; i++) d += (int)w[i] * x[i];
        sum += (d - zero[g]) * scale[g];
    }
    return sum;
}
static int32_t clm_row_q3_c(const uint8_t *w, const int8_t *x, const int32_t *zero, const int8_t *scale, int blocks) {
    uint8_t t[4096]; clm_unpack_q3_c(w, t, blocks); return clm_row_u8_c(t, x, zero, scale, blocks * 4);
}
static int32_t clm_row_q4_c(const uint8_t *w, const int8_t *x, const int32_t *zero, const int8_t *scale, int groups) {
    uint8_t t[4096]; clm_unpack_q4_c(w, t, groups); return clm_row_u8_c(t, x, zero, scale, groups);
}
static int32_t clm_dot_s8_c(const int8_t *a, const int8_t *b, int vectors) {
    int32_t s = 0; for (int i = 0; i < vectors * 16; i++) s += a[i] * b[i]; return s;
}
#ifdef __riscv      // 実機は PIE SIMD 版（rows_p4.S）。C 版は起動時の答え合わせに使う
int32_t clm_row_q3(const uint8_t *w, const int8_t *x, const int32_t *zero, const int8_t *scale, int blocks);
int32_t clm_row_q4(const uint8_t *w, const int8_t *x, const int32_t *zero, const int8_t *scale, int groups);
int32_t clm_row_u8(const uint8_t *w, const int8_t *x, const int32_t *zero, const int8_t *scale, int groups);
void clm_unpack_q3(const uint8_t *w, uint8_t *out, int blocks);
void clm_unpack_q4(const uint8_t *w, uint8_t *out, int groups);
int32_t clm_dot_s8(const int8_t *a, const int8_t *b, int vectors);
#else
#define clm_row_q3 clm_row_q3_c
#define clm_row_q4 clm_row_q4_c
#define clm_row_u8 clm_row_u8_c
#define clm_unpack_q3 clm_unpack_q3_c
#define clm_unpack_q4 clm_unpack_q4_c
#define clm_dot_s8 clm_dot_s8_c
#endif

bool clm_selftest(void) {
    static uint8_t w[96] __attribute__((aligned(16))), u[2][256] __attribute__((aligned(16)));
    static int8_t x[256] __attribute__((aligned(16))), k[8];
    int32_t z[8];
    uint32_t r = 12345;
    for (int round = 0; round < 50; round++) {
        for (int i = 0; i < 96; i++) w[i] = (r = r * 1664525u + 1013904223u) >> 24;
        for (int i = 0; i < 256; i++) x[i] = (int8_t)((r = r * 1664525u + 1013904223u) >> 24);
        for (int i = 0; i < 8; i++) { k[i] = (int8_t)(w[i] ^ x[i]); z[i] = x[i] * 97; }
        clm_unpack_q3(w, u[0], 2); clm_unpack_q3_c(w, u[1], 2);
        if (memcmp(u[0], u[1], 256) || clm_row_q3(w, x, z, k, 2) != clm_row_q3_c(w, x, z, k, 2)) return false;
        if (clm_row_u8(u[0], x, z, k, 8) != clm_row_u8_c(u[1], x, z, k, 8)) return false;
        clm_unpack_q4(w, u[0], 6); clm_unpack_q4_c(w, u[1], 6);
        if (memcmp(u[0], u[1], 192) || clm_row_q4(w, x, z, k, 6) != clm_row_q4_c(w, x, z, k, 6)) return false;
        if (clm_dot_s8(x, x + 128, 8) != clm_dot_s8_c(x, x + 128, 8)) return false;
    }
    return true;
}

static int core_index(void) {
#ifdef __riscv
    int id;
    __asm__ volatile("csrr %0, mhartid" : "=r"(id));
    return id & 1;
#else
    return 0;
#endif
}

static void run_parallel(int total, int chunk, void (*fn)(void *, int, int), void *ctx) {
    if (pf.parallel) pf.parallel(total, chunk, fn, ctx); else fn(ctx, 0, total);
}

static float quantize(const float *x, int n, int8_t *q) {
    float top = 0;
    for (int i = 0; i < n; i++) { const float a = fabsf(x[i]); if (a > top) top = a; }
    const float s = top / 127.0f + 1e-12f, inv = 1.0f / s;
    for (int i = 0; i < n; i++) { const float v = x[i] * inv; q[i] = (int8_t)(int)(v >= 0 ? v + 0.5f : v - 0.5f); }
    return s;
}

typedef struct { const Matrix *m; const float *scale; float *out; int frames, out_stride; } MulJob;

static void mul_rows(void *arg, int start, int end) {
    const MulJob *j = arg;
    const Matrix *m = j->m;
    const int groups = m->cols / GROUP, packed = m->stride - groups;
    uint8_t *tmp = unpacked[core_index()];
    for (int r = start; r < end; r++) {
        const uint8_t *w = m->data + (size_t)r * m->stride;
        const int8_t *k = (const int8_t *)w + packed;
        if (j->frames == 1) {
            const int32_t a = m->bits == 3 ? clm_row_q3(w, qx, qz, k, groups / 4) : clm_row_q4(w, qx, qz, k, groups);
            j->out[r] = a * (m->row_scale[r] * j->scale[0]);
            continue;
        }
        if (m->bits == 3) clm_unpack_q3(w, tmp, groups / 4); else clm_unpack_q4(w, tmp, groups);
        for (int t = 0; t < j->frames; t++)
            j->out[t * j->out_stride + r] = clm_row_u8(tmp, qx + t * m->cols, qz + t * groups, k, groups) * (m->row_scale[r] * j->scale[t]);
    }
}

// x[T][cols] を量子化し、複数の行列（同じ入力）を掛ける
static void quantize_input(const float *x, int frames, int cols, int bits, float *scale) {
    const int groups = cols / GROUP, zero = 1 << (bits - 1);
    T0
    for (int t = 0; t < frames; t++) {
        int8_t *q = qx + t * cols;
        scale[t] = quantize(x + t * cols, cols, q);
        for (int g = 0; g < groups; g++) {
            int32_t s = 0;
            for (int i = 0; i < GROUP; i++) s += q[g * GROUP + i];
            qz[t * groups + g] = s * zero;
        }
    }
    T1(6)
}
static void multiply(const Matrix *m, const float *scale, float *out, int frames) {
    MulJob j = {m, scale, out, frames, m->rows};
    T0 run_parallel(m->rows, m->rows / 8, mul_rows, &j)   /* 画面などに割り込まれたコアを待たないよう、細かく分ける */; T1(m->cols == (int)hd.ffn ? 0 : m->rows == (int)hd.ffn ? 1 : m->rows == (int)hd.vocab ? 2 : 3)
}

static void rms_norm(const float *x, const float *g, float *out, int n) {
    float s = 0;
    for (int i = 0; i < n; i++) s += x[i] * x[i];
    s = 1.0f / sqrtf(s / n + 1e-5f);
    for (int i = 0; i < n; i++) out[i] = x[i] * s * g[i];
}

static float sigmoid(float x) {
    if (x <= -16) return 0;
    if (x >= 16) return 1;
    const float p = (x + 16) * 32;
    const int i = (int)p;
    return sigmoid_table[i] + (sigmoid_table[i + 1] - sigmoid_table[i]) * (p - i);
}

typedef struct { int layer, pos, frames; } AttnJob;

static void rotate(float *v, int pos) {
    const int half = head_dim / 2;
    const float *r = rope + pos * head_dim;
    for (int i = 0; i < half; i++) {
        const float a = v[i], b = v[half + i], c = r[2 * i], s = r[2 * i + 1];
        v[i] = a * c - b * s;
        v[half + i] = b * c + a * s;
    }
}

static void attention_heads(void *arg, int start, int end) {
    const AttnJob *j = arg;
    const int hdim = head_dim, dim = hd.dim;
    float score[ctx_size];
    int8_t q8[128] __attribute__((aligned(16)));
    for (int h = start; h < end; h++) {
        const size_t base = ((size_t)j->layer * hd.heads + h) * ctx_size;
        int8_t *K = key8 + base * hdim, *V = val8 + base * hdim;
        float *KS = key_scale + base, *VS = val_scale + base;
        for (int t = 0; t < j->frames; t++) {
            const int p = j->pos + t;
            float *k = bk + t * dim + h * hdim;
            rotate(k, p);
            KS[p] = quantize(k, hdim, K + p * hdim);
            VS[p] = quantize(bv + t * dim + h * hdim, hdim, V + p * hdim);
        }
        for (int t = 0; t < j->frames; t++) {
            const int p = j->pos + t;
            float *q = bq + t * dim + h * hdim, *out = bo + t * dim + h * hdim, top = -1e30f, sum = 0;
            rotate(q, p);
            const float qs = quantize(q, hdim, q8) / sqrtf(hdim);
            for (int i = 0; i <= p; i++) {
                score[i] = clm_dot_s8(q8, K + i * hdim, hdim / 16) * (qs * KS[i]);
                if (score[i] > top) top = score[i];
            }
            for (int i = 0; i <= p; i++) { score[i] = score[i] < top - 12 ? 0 : expf(score[i] - top); sum += score[i]; }
            memset(out, 0, hdim * sizeof *out);
            for (int i = 0; i <= p; i++) {
                const float a = score[i] / sum;
                if (a < 2e-4f) continue;               // 寄与が見えないほど小さい位置は飛ばす
                const float s = a * VS[i];
                const int8_t *v = V + i * hdim;
                for (int d = 0; d < hdim; d++) out[d] += s * v[d];
            }
        }
    }
}

static void gate_rows(void *arg, int start, int end) {
    (void)arg;
    for (int i = start; i < end; i++) bg[i] = bg[i] * sigmoid(bg[i]) * bu[i];
}

static float half_to_float(uint16_t h) {
    union { uint32_t u; float f; } v;
    const uint32_t e = (h >> 10) & 31, m = h & 1023, s = (uint32_t)(h & 0x8000) << 16;
    if (e == 0) { v.f = m * 5.9604645e-8f; v.u |= s; return v.f; }
    v.u = s | (e + 112) << 23 | m << 13;
    return v.f;
}

static bool forward(const int *ids, int frames, bool want_logits) {
    const int dim = hd.dim, ffn = hd.ffn, pos = used;
    float scale[CLM_BATCH];
    uint16_t *row = (uint16_t *)unpacked[0];
    for (int t = 0; t < frames; t++) {
        if (!pf.read_embedding(pf.user, ids[t], row)) return false;
        for (int i = 0; i < dim; i++) bx[t * dim + i] = half_to_float(row[i]);
    }
    for (uint32_t l = 0; l < hd.layers; l++) {
        const Layer *L = &layer[l];
        for (int t = 0; t < frames; t++) rms_norm(bx + t * dim, L->norm1, bh + t * dim, dim);
        quantize_input(bh, frames, dim, L->q.bits, scale);
        multiply(&L->q, scale, bq, frames);
        multiply(&L->k, scale, bk, frames);
        multiply(&L->v, scale, bv, frames);
        AttnJob a = {(int)l, pos, frames};
        { T0 run_parallel(hd.heads, 1, attention_heads, &a); T1(4) }
        quantize_input(bo, frames, dim, L->o.bits, scale);
        multiply(&L->o, scale, bh, frames);
        for (int i = 0; i < frames * dim; i++) bx[i] += bh[i];
        for (int t = 0; t < frames; t++) rms_norm(bx + t * dim, L->norm2, bh + t * dim, dim);
        quantize_input(bh, frames, dim, L->gate.bits, scale);
        multiply(&L->gate, scale, bg, frames);
        multiply(&L->up, scale, bu, frames);
        { T0 run_parallel(frames * ffn, (frames * ffn + 1) / 2, gate_rows, NULL); T1(5) }
        quantize_input(bg, frames, ffn, L->down.bits, scale);
        multiply(&L->down, scale, bh, frames);
        for (int i = 0; i < frames * dim; i++) bx[i] += bh[i];
    }
    memcpy(ctx_ids + used, ids, frames * sizeof *ids);
    used += frames;
    if (want_logits) {
        rms_norm(bx + (frames - 1) * dim, final_norm, bh, dim);
        if (pf.before_head) pf.before_head(pf.user);
        quantize_input(bh, 1, dim, head.bits, scale);
        multiply(&head, scale, logits, 1);
    }
    return true;
}

/* ---- 語彙（Unigram、バイト単位の予備つき）---- */
static uint32_t hash_text(const char *s, int n) {
    uint32_t h = 2166136261u;
    for (int i = 0; i < n; i++) h = (h ^ (uint8_t)s[i]) * 16777619u;
    return (h ^ h >> 15) & (HASH_SIZE - 1);
}
static int find_token(const char *s, int n) {
    for (uint32_t h = hash_text(s, n);; h = (h + 1) & (HASH_SIZE - 1)) {
        const int id = tok_hash[h];
        if (id == 0xFFFF) return -1;
        if ((int)(tok_offset[id + 1] - tok_offset[id]) == n && !memcmp(tok_text + tok_offset[id], s, n)) return id;
    }
}
static int utf8_length(uint8_t c) { return c < 0x80 ? 1 : c < 0xE0 ? 2 : c < 0xF0 ? 3 : 4; }

int clm_tokenize(const char *utf8, int *ids, int max) {
    static const char SPACE[] = "\xE2\x96\x81";
    const int raw = (int)strlen(utf8);
    char *s = malloc(raw * 3 + 8);
    int n = 0, count = 0;
    if (!s) return -1;
    memcpy(s, SPACE, 3); n = 3;
    for (int i = 0; i < raw; i++) if (utf8[i] == ' ') { memcpy(s + n, SPACE, 3); n += 3; } else s[n++] = utf8[i];
    float *best = malloc((n + 1) * sizeof *best);
    int *from = malloc((n + 1) * sizeof *from), *tok = malloc((n + 1) * sizeof *tok);
    if (!best || !from || !tok) { free(s); free(best); free(from); free(tok); return -1; }
    for (int i = 0; i <= n; i++) best[i] = -1e30f;
    best[0] = 0;
    for (int i = 0; i < n; i += utf8_length((uint8_t)s[i])) {
        if (best[i] < -1e29f) continue;
        const int first = utf8_length((uint8_t)s[i]);
        bool single = false;
        for (int e = i + first; e <= n && e - i <= 64; e += utf8_length((uint8_t)s[e])) {
            const int id = find_token(s + i, e - i);
            if (id >= 0) {
                if (e - i == first) single = true;
                const float v = best[i] + tok_score[id];
                if (v > best[e]) { best[e] = v; from[e] = i; tok[e] = id; }
            }
            if (e == n) break;
        }
        const int e = i + first > n ? n : i + first;
        if (!single && best[i] + unk_score > best[e]) { best[e] = best[i] + unk_score; from[e] = i; tok[e] = -1; }
    }
    for (int e = n; e > 0; e = from[e]) count += tok[e] >= 0 ? 1 : e - from[e];
    int w = count;
    for (int e = n; e > 0; e = from[e]) {
        if (tok[e] >= 0) { if (--w < max) ids[w] = tok[e]; }
        else for (int b = e - 1; b >= from[e]; b--) if (--w < max) ids[w] = 8 + (uint8_t)s[b];   // <0x00> = 8
    }
    free(s); free(best); free(from); free(tok);
    return count <= max ? count : -1;
}

int clm_token_text(int id, char *out, int max) {
    if (id < 8 || id >= (int)hd.vocab || max < 1) return 0;
    if (id < 8 + 256) { out[0] = (char)(id - 8); return 1; }
    int n = 0;
    for (uint32_t i = tok_offset[id]; i < tok_offset[id + 1] && n < max; ) {
        if (!memcmp(tok_text + i, "\xE2\x96\x81", 3)) { out[n++] = ' '; i += 3; } else out[n++] = tok_text[i++];
    }
    return n;
}

/* ---- 公開関数 ---- */
static const uint8_t *cursor;
static const void *take(size_t bytes) { const void *p = cursor; cursor += ALIGN_UP(bytes); return p; }
static Matrix take_matrix(int rows, int cols, int bits) {
    Matrix m = {rows, cols, bits, cols / 8 * bits + cols / GROUP, NULL, NULL};
    m.row_scale = take(rows * sizeof(float));
    m.data = take((size_t)rows * m.stride);
    return m;
}

const char *clm_open(const ClmHeader *header, const void *mem, int context, const ClmPlatform *platform) {
    hd = *header; pf = *platform;
    if (memcmp(hd.magic, "CLM1", 4) || hd.layers > CLM_MAX_LAYERS || hd.dim % 128 || hd.ffn % 128) return "bad header";
    head_dim = hd.dim / hd.heads; ctx_size = context; used = 0;
    cursor = mem;
    tok_score = take(hd.vocab * 4); tok_offset = take((hd.vocab + 1) * 4); tok_text = take(hd.tok_strings);
    for (uint32_t l = 0; l < hd.layers; l++) {
        Layer *L = &layer[l];
        L->norm1 = take(hd.dim * 4); L->norm2 = take(hd.dim * 4);
        L->q = take_matrix(hd.dim, hd.dim, hd.bits_attn); L->k = take_matrix(hd.dim, hd.dim, hd.bits_attn);
        L->v = take_matrix(hd.dim, hd.dim, hd.bits_attn); L->o = take_matrix(hd.dim, hd.dim, hd.bits_attn);
        L->gate = take_matrix(hd.ffn, hd.dim, hd.bits_ffn); L->up = take_matrix(hd.ffn, hd.dim, hd.bits_ffn);
        L->down = take_matrix(hd.dim, hd.ffn, hd.bits_ffn);
    }
    final_norm = take(hd.dim * 4); head = take_matrix(hd.vocab, hd.dim, hd.bits_head);
    if ((size_t)(cursor - (const uint8_t *)mem) != hd.mem_bytes) return "size mismatch";

    const size_t kv = (size_t)hd.layers * hd.heads * ctx_size;
    key8 = pf.alloc_big(kv * head_dim); val8 = pf.alloc_big(kv * head_dim);
    key_scale = pf.alloc_big(kv * 4); val_scale = pf.alloc_big(kv * 4);
    rope = pf.alloc_big((size_t)ctx_size * head_dim * 4); ctx_ids = pf.alloc_big(ctx_size * sizeof(int));
    tok_hash = pf.alloc_big(HASH_SIZE * 2); logits = pf.alloc_big(hd.vocab * 4);
    const size_t wide = (size_t)CLM_BATCH * hd.ffn, narrow = (size_t)CLM_BATCH * hd.dim;
    float **narrow_buf[] = {&bx, &bh, &bq, &bk, &bv, &bo};
    for (int i = 0; i < 6; i++) if (!(*narrow_buf[i] = pf.alloc_big(narrow * 4))) return "no memory (work)";
    bg = pf.alloc_big(wide * 4); bu = pf.alloc_big(wide * 4); qx = pf.alloc_fast(wide);
    qz = pf.alloc_fast(wide / GROUP * 4); unpacked[0] = pf.alloc_fast(hd.ffn); unpacked[1] = pf.alloc_fast(hd.ffn);
    if (!key8 || !val8 || !key_scale || !val_scale || !rope || !ctx_ids || !tok_hash || !logits || !bg || !bu || !qx || !qz || !unpacked[0] || !unpacked[1])
        return !qx || !qz || !unpacked[0] || !unpacked[1] ? "no internal memory" : "no memory";
    for (int p = 0; p < ctx_size; p++)
        for (int i = 0; i < head_dim / 2; i++) {
            const float a = p / powf(10000.0f, 2.0f * i / head_dim);
            rope[p * head_dim + 2 * i] = cosf(a); rope[p * head_dim + 2 * i + 1] = sinf(a);
        }
    for (int i = 0; i < 1026; i++) sigmoid_table[i] = 1.0f / (1.0f + expf(-(i / 32.0f - 16.0f)));
    memset(tok_hash, 0xFF, HASH_SIZE * 2);
    unk_score = 0;
    for (uint32_t id = 0; id < hd.vocab; id++) {
        if (tok_score[id] < unk_score) unk_score = tok_score[id];
        if (id < 8 + 256) continue;            // 特別な語とバイト語は、文字列としては探さない
        uint32_t h = hash_text(tok_text + tok_offset[id], tok_offset[id + 1] - tok_offset[id]);
        while (tok_hash[h] != 0xFFFF) h = (h + 1) & (HASH_SIZE - 1);
        tok_hash[h] = (uint16_t)id;
    }
    unk_score -= 10;
    return NULL;
}

typedef struct { int from, skip, count; } ShiftJob;

// 位置 from+skip から count 個の K/V を from へ詰める。K は位置の回転が掛かっているので、ずれた分だけ回し戻す
static void shift_heads(void *arg, int start, int end) {
    const ShiftJob *j = arg;
    const int hdim = head_dim, half = head_dim / 2;
    const float *r = rope + j->skip * hdim;
    float v[128];
    for (int h = start; h < end; h++) {
        const size_t base = (size_t)h * ctx_size;
        for (int i = 0; i < j->count; i++) {
            const size_t to = base + j->from + i, at = to + j->skip;
            const int8_t *k = key8 + at * hdim;
            for (int d = 0; d < half; d++) {
                const float a = k[d], b = k[half + d], c = r[2 * d], s = r[2 * d + 1];
                v[d] = a * c + b * s;
                v[half + d] = b * c - a * s;
            }
            key_scale[to] = key_scale[at] * quantize(v, hdim, key8 + to * hdim);
            memmove(val8 + to * hdim, val8 + at * hdim, hdim);
            val_scale[to] = val_scale[at];
        }
    }
}
static void shift_context(int from, int skip, int count) {
    ShiftJob j = {from, skip, count};
    run_parallel(hd.layers * hd.heads, 8, shift_heads, &j);
    memmove(ctx_ids + from, ctx_ids + from + skip, count * sizeof *ctx_ids);
}

bool clm_set_prompt(const int *ids, int count, int *evaluated) {
    if (count < 1 || count > ctx_size) return false;
    int same = 0;
    while (same < used && same < count - 1 && ctx_ids[same] == ids[same]) same++;
    // 古い会話を抜いた続きが今の文脈に残っていれば、位置だけずらして使い回す
    int best = 0, skip = 0;
    for (int d = 1; same + d < used; d++) {
        int run = 0;
        while (same + d + run < used && same + run < count - 1 && ctx_ids[same + d + run] == ids[same + run]) run++;
        if (run > best) { best = run; skip = d; }
    }
    if (best >= 8) { shift_context(same, skip, best); same += best; }
    used = same;
    if (evaluated) *evaluated = count - same;
    while (used < count) {
        const int n = count - used < CLM_BATCH ? count - used : CLM_BATCH;
        if (!forward(ids + used, n, used + n == count)) return false;
    }
    return true;
}

bool clm_accept(int id) { return used < ctx_size && forward(&id, 1, true); }

int clm_next(const ClmSampling *s, const int *recent, int recent_count) {
    static uint32_t rng;
    if (s->seed) rng = s->seed;
    for (int i = 0; i < recent_count; i++) {     // 同じ語は 1 回だけ下げる
        bool seen = false;
        for (int k = 0; k < i && !seen; k++) seen = recent[k] == recent[i];
        float *z = &logits[recent[i]];
        if (!seen) *z = *z > 0 ? *z / s->repeat_penalty : *z * s->repeat_penalty;
    }
    int top[64], n = 0;
    const int k = s->top_k < 1 ? 1 : s->top_k > 64 ? 64 : s->top_k;
    for (int i = 0; i < (int)hd.vocab; i++) {
        if (i < 8 && i != 2) continue;
        if (n == k && logits[i] <= logits[top[n - 1]]) continue;
        int p = n < k ? n++ : n - 1;
        for (; p > 0 && logits[top[p - 1]] < logits[i]; p--) top[p] = top[p - 1];
        top[p] = i;
    }
    if (s->temperature <= 0) return top[0];
    float prob[64], sum = 0, keep = 0;
    for (int i = 0; i < n; i++) sum += prob[i] = expf((logits[top[i]] - logits[top[0]]) / s->temperature);
    int m = 0;
    while (m < n && keep < s->top_p * sum) keep += prob[m++];
    rng = rng * 1664525u + 1013904223u;
    float r = (rng >> 8) / 16777216.0f * keep;
    for (int i = 0; i < m; i++) if ((r -= prob[i]) <= 0) return top[i];
    return top[0];
}
void clm_head_region(const void **start, size_t *bytes) { *start = head.data; *bytes = (size_t)head.rows * head.stride & ~127u; }
int clm_context_used(void) { return used; }
int clm_context_size(void) { return ctx_size; }
const float *clm_logits(void) { return logits; }
