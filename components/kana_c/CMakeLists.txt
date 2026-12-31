# Kana-C Mini (MIT, github.com/kyoro/kana-c-mini)。漢字かな交じり文 → かな。変更なし
idf_component_register(SRCS "src/jdict.c" "src/kana_c.c" "src/kana_num.c" INCLUDE_DIRS "include")
set_source_files_properties(src/jdict.c PROPERTIES COMPILE_OPTIONS "-O2")
