// PC で chibi-llm の推論エンジンを試す: chibi_test chibi_llm.bin < 1 行 1 件の「区切り文」（\n は改行）。| で区切ると <s> / </s> を挟む
//   環境変数 TOKENS=1 で語の番号だけを出す
#include "chibi_llm.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
static FILE *file; static ClmHeader hd;
static bool emb(void *u, int t, uint16_t *r) { (void)u; fseek(file, hd.emb_offset + (long)t * hd.dim * 2, SEEK_SET); return fread(r, 2, hd.dim, file) == hd.dim; }
static void *alloc(size_t n) { char *p = malloc(n + 128); return (void *)(((uintptr_t)p + 127) & ~(uintptr_t)127); }
int main(int argc, char **argv) {
    file = fopen(argv[1], "rb"); if (argc < 2 || !file || fread(&hd, sizeof hd, 1, file) != 1) return 2;
    void *mem = alloc(hd.mem_bytes); fseek(file, CLM_HEADER_BYTES, SEEK_SET); if (fread(mem, 1, hd.mem_bytes, file) != hd.mem_bytes) return 2;
    ClmPlatform pf = {emb, NULL, alloc, alloc, NULL, NULL};
    const char *e = clm_open(&hd, mem, 320, &pf); if (e) { puts(e); return 3; }
    static char line[8192];
    while (fgets(line, sizeof line, stdin)) {
        char *w = line; for (char *r = line; *r && *r != '\n' && *r != '\r'; r++) if (r[0] == '\\' && r[1] == 'n') { *w++ = '\n'; r++; } else *w++ = *r;
        *w = 0;
        int ids[512], n = 0; ids[n++] = 1;
        for (char *p = strtok(line, "|"); p; p = strtok(NULL, "|")) { if (n > 1) ids[n++] = 2; const int k = clm_tokenize(p, ids + n, 500 - n); if (k < 0) return 4; n += k; }
        if (getenv("TOKENS")) { for (int i = 0; i < n; i++) printf("%d ", ids[i]); puts(""); continue; }
        int ev, out[64], m = 0; if (!clm_set_prompt(ids, n, &ev)) { puts("too long"); continue; }
        ClmSampling s = {0, 50, 0.9f, 1.1f, 0}; int recent[600]; memcpy(recent, ids, n * sizeof *ids);
        while (m < 48) { const int t = clm_next(&s, recent, n + m); if (t == 2 || t < 0) break; recent[n + m] = out[m] = t; m++; if (!clm_accept(t)) break; }
        for (int i = 0; i < m; i++) { char b[64]; fwrite(b, 1, clm_token_text(out[i], b, 64), stdout); }
        printf("  [in %d (計算 %d) out %d]\n", n, ev, m); fflush(stdout);
    }
    return 0;
}
