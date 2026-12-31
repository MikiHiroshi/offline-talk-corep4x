// PC で漢字の読みを試す: kana_test dict.bin < 文（1 行 1 件）
#include "kana_c.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
int main(int c, char **v) { static kana_reader_t r; static kana_workspace_t w; static char l[1024], o[2048]; FILE *f = fopen(v[c - 1], "rb"); fseek(f, 0, SEEK_END); long n = ftell(f); rewind(f); void *b = malloc(n); fread(b, 1, n, f);
    if (kana_open(&r, b, n)) return 2;
    while (fgets(l, sizeof l, stdin)) { l[strcspn(l, "\r\n")] = 0; int s = kana_convert(&r, &w, l, o, sizeof o, KANA_SPOKEN | KANA_NUMBERS | KANA_KEEP_ASCII); printf("%d %s -> %s\n", s, l, o); } return 0; }
