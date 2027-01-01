# 第三者の部品とモデル

このリポジトリと、Release で配布するファイルに含まれるものの一覧です。再配布するときは、この文書と `licenses/`、`components/koyori/` の規約を一緒に渡してください。

## モデルとデータ

| 対象 | 入っている場所 | 条件 | 変更した点 |
|---|---|---|---|
| [chibi-ASR](https://huggingface.co/simulacra-inc/chibi-asr)（simulacra-inc） | Release のファームウェア | Apache-2.0（[本文](licenses/chibi-asr-corep4x-LICENSE.txt)） | デコーダーを除いて CTC だけにし、4 bit に量子化して、Flash から直接読める形にした |
| [chibi-llm](https://huggingface.co/simulacra-inc/chibi-llm)（simulacra-inc）。[llm-jp-3-150m-instruct3](https://huggingface.co/llm-jp/llm-jp-3-150m-instruct3)（LLM-jp）を改変したモデル | Release の `chibi_llm.bin` | Apache-2.0（[本文](licenses/chibi-llm-LICENSE.txt)） | GPTQ で 3 bit / 4 bit に量子化し、独自の形式にした。埋め込み表は 16 bit 浮動小数点 |
| Koyori の音響モデル（yossy） | `components/koyori/speakers/koyori/model/`、Release のファームウェア | [Koyori Model License 2.0](components/koyori/LICENSE-model.md) と [Koyori Voice Terms 1.0](components/koyori/speakers/koyori/NOTICE.md) | なし |
| Kana-C Mini の辞書 `kana-135k.krd` | Release のファームウェア | [辞書の権利表示](licenses/kana-c-mini-dictionary-NOTICE.txt)（NAIST、UniDic Consortium ほか） | なし（名前だけ `dict.bin` に変更） |
| 図書館の事実：[Wikidata](https://www.wikidata.org/) | Release の `library.idx` | [CC0 1.0](https://creativecommons.org/publicdomain/zero/1.0/deed.ja) | 2027-01-02 時点の事実を選び、短い話し言葉の文にした |
| 図書館の名前の読みの一部：[ウィキペディア日本語版](https://ja.wikipedia.org/)の各記事の書き出し（ウィキペディアの執筆者） | Release の `library.idx` | [CC BY-SA 4.0](https://creativecommons.org/licenses/by-sa/4.0/deed.ja) | 読みがなだけを取り出し、カタカナにして検索用の目次に入れた。元の記事は、項目の名前で検索すると見つかる |

`library.idx` は、上の読みを含むため CC BY-SA 4.0 で配布します。プログラムの MIT License には含まれません。

**Koyori のモデルを含む製品を受け取った方、さらに配る方にも、同じ条件が適用されます。** 生成した声は動画などの作品に使えますが、再利用のための音声素材として配ること、声質を第三者が再利用できるようにすること、なりすましに使うことは禁止されています。学習データの出典は [components/koyori/THIRD_PARTY_NOTICES.md](components/koyori/THIRD_PARTY_NOTICES.md) にあります。

chibi-ASR の学習データのクレジットは、[配布元](https://huggingface.co/simulacra-inc/chibi-asr)の `config.json` の `data` にあります。

## コード

| 対象 | 条件 | 変更した点 |
|---|---|---|
| `components/chibi_asr/`：[Chibi-ASR_for_M5CoreP4X](https://github.com/nnn112358/Chibi-ASR_for_M5CoreP4X)（nnn112358、303e41d） | Apache-2.0（[本文](licenses/chibi-asr-corep4x-LICENSE.txt)） | `model_loader.cpp`、`chibi_asr.h`：重みを Flash に置いたまま使う処理を追加。`runtime.cpp`、`kernels.h`：作業メモリを一時的に借りる処理を追加 |
| `components/koyori/`：[Koyori-TTS Nano](https://github.com/yossy79/Koyori-TTS-Nano)（yossy、v2.0.3）の一部 | コードは Apache-2.0（[本文](components/koyori/LICENSE)、[NOTICE](components/koyori/NOTICE)） | `a34.h`：作業領域の一部を PSRAM に移動。`koyori.cpp`：そのための include を追加。`fft.h`：Arduino の関数を ESP-IDF 用に置きかえ。`CMakeLists.txt` と `idf_component.yml` を追加 |
| `components/kana_c/`：[Kana-C Mini](https://github.com/kyoro/kana-c-mini)（kyoro、v1.0.1）。[sanoTTS-jp](https://github.com/ayutaz/sanoTTS-jp)（ayutaz）の改変を含む | MIT（[本文](licenses/kana-c-mini-LICENSE.txt)、[由来](licenses/kana-c-mini-THIRD_PARTY_NOTICES.md)） | `CMakeLists.txt` だけ追加 |
| `components/fvad/`：[libfvad](https://github.com/dpirch/libfvad)（WebRTC の VAD をもとにしたもの） | BSD-3-Clause（[本文](components/fvad/LICENSE)、[特許の許諾](components/fvad/PATENTS)） | `CMakeLists.txt` だけ追加 |
| `main/face_ui.cpp` の顔：[m5stack-avatar](https://github.com/stack-chan/m5stack-avatar)（Shinya Ishikawa）の寸法と動き | MIT（[本文](licenses/m5stack-avatar-LICENSE.txt)） | CoreP4X の画面に合わせて描き直した |
| `main/talk_font.u8g2`：efont | BSD 系（[本文](licenses/efont-COPYRIGHT.txt)） | 使う文字だけを取り出した |

## ビルドのときに取り込まれるもの（Release のファームウェアに含まれる）

| 対象 | 条件 |
|---|---|
| [M5Unified](https://github.com/m5stack/M5Unified) 0.3.2 | MIT（[本文](licenses/M5Unified-LICENSE.txt)） |
| [M5GFX](https://github.com/m5stack/M5GFX) 0.3.2 | MIT と FreeBSD（[本文](licenses/M5GFX-LICENSE.txt)）。同梱フォントは [GFXFF](licenses/M5GFX-GFXFF-license.txt)、[IPA フォント](licenses/IPA_Font_License_Agreement_v1.0.txt) |
| [ESP-DSP](https://github.com/espressif/esp-dsp) 1.8.2 | Apache-2.0（[本文](licenses/esp-dsp-LICENSE.txt)） |
| [ESP-IDF](https://github.com/espressif/esp-idf) 5.5.7 | Apache-2.0（[本文](licenses/esp-dsp-LICENSE.txt)と同じ）。FreeRTOS、Newlib、FatFs などの表示は [ESP-IDF の一覧](https://docs.espressif.com/projects/esp-idf/en/v5.5.7/esp32p4/COPYRIGHT.html) |
