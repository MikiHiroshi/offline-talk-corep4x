#!/bin/sh
# モデルを取得して、Flash と microSD に入れる形へ変換する
#   sh tools/prepare_models.sh <作業フォルダ> <Chibi-ASR_for_M5CoreP4X のフォルダ>
# できるもの: models/asr_raw.bin（Flash 0x2D0000） と models/chibi_llm.bin（microSD）。
# 読みの辞書 dict.bin は Kana-C Mini の配布物をそのまま使う（README「自分でビルドする」）
set -e
here=$(cd "$(dirname "$0")" && pwd); work=$1; asr_repo=$2
mkdir -p "$work/weights/asr" "$work/weights/llm" "$work/models"
hf=https://huggingface.co/simulacra-inc
for f in model.safetensors config.json; do curl -fL -o "$work/weights/asr/$f" "$hf/chibi-asr/resolve/main/$f"; done
for f in model.safetensors config.json tokenizer.json; do curl -fL -o "$work/weights/llm/$f" "$hf/chibi-llm/resolve/main/$f"; done
sha256sum -c <<E
6378aa24c831f9c434f64a1d6a0872f0bc737d952b0146788dac3ce676b6557e  $work/weights/asr/model.safetensors
4618792a438741dac742430d9ec3639b125b801eb4c4f920ea391401c892afeb  $work/weights/llm/model.safetensors
E
py="uv run --no-project --with numpy --with tokenizers<1 python"
$py "$asr_repo/tools/convert.py" --weights "$work/weights/asr" --ctc-only --out "$work/models/asr_f32.bin"
$py "$here/pack_asr_raw.py" "$work/models/asr_f32.bin" "$work/models/asr_raw.bin"
$py "$here/quantize_chibi_llm.py" "$work/weights/llm" "$work/models/chibi_llm.npz"      # 十数分かかる
$py "$here/pack_chibi_llm.py" "$work/weights/llm" "$work/models/chibi_llm.npz" "$work/models/chibi_llm.bin"
