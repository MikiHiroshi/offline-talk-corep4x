# offline-talk-corep4x

**「覚えて」と声で教えると、電源を切っても忘れないスタックちゃん。** M5Stack CoreP4X（ESP32-P4）の中だけで動く、日本語の音声 AI です。Wi-Fi もクラウドも使いません。

*A fully offline Japanese voice assistant for the M5Stack CoreP4X. It understands and speaks Japanese only.*

<img src="https://qiita-image-store.s3.ap-northeast-1.amazonaws.com/0/269534/d9d239aa-4f4d-4a88-9b7d-9d93c6151fb0.png" alt="スタックちゃん画面">

<a href="https://x.com/miki_hiroshi_77/status/2138279523640852849">
  <img src="[docs/face.png](https://qiita-image-store.s3.ap-northeast-1.amazonaws.com/0/269534/d9d239aa-4f4d-4a88-9b7d-9d93c6151fb0.png)" alt="スタックちゃんのデモ動画" width="500">
</a>
<br>
<sub>▲ 画像をクリックするとXでデモ動画が再生されます</sub>


```
あなた　　「覚えて。私の犬の名前はポチ」
スタック　「覚えたよ。あなたの犬の名前は、ポチだね」
　　　　　（電源を入れ直しても）
あなた　　「私の犬の名前は何？」
スタック　「あなたの犬の名前は、ポチだよ」
```

| 話しかけると | 答えるのは |
|---|---|
| 「覚えて。〜」「〜は何？」「〜を忘れて」 | 声で教わった記憶（microSD の `memory.txt`） |
| 「日本の首都はどこ？」「12かける8は？」 | 手書きの知識 1,205 件（microSD の `knowledge*.txt`）と四則計算 |
| 「ワンピースの作者は誰？」「カピバラってどんな動物？」 | 図書館。Wikidata から作った約 37,500 件の事実（microSD の `library.idx`） |
| 「今日は疲れました」などの雑談 | 6,670 万パラメータの対話モデル |

## 必要なもの

- **M5Stack CoreP4X**（ほかの機種では動きません）
- **microSD カード**：FAT32 で、空きが 100 MB 以上。32 GB のもので確認しています。64 GB 以上のカードは exFAT になっていることが多く、そのままでは読めません
- Python の入ったパソコンと USB ケーブル

## インストール（ビルド不要）

1. [Releases](https://github.com/MikiHiroshi/offline-talk-corep4x/releases) から zip をダウンロードして、展開します。
2. 中の `microSD` フォルダーにある **`CoreP4X` フォルダーごと**、microSD の一番上へコピーします。カードを CoreP4X に入れます。
3. 書き込みツールを入れます。
   ```
   pip install esptool
   ```
4. **今のファームウェアをバックアップします。** 書き込むと、今入っているものは消えます。
   ```
   python -m esptool --chip esp32p4 -p PORT read_flash 0 0x1000000 backup.bin
   ```
5. 書き込みます。
   ```
   python -m esptool --chip esp32p4 -p PORT -b 921600 write_flash 0x0 offline-talk-corep4x-v1.1.0.bin
   ```

`PORT` は `COM3` や `/dev/ttyACM0` など、CoreP4X のポート名に置きかえてください。
元に戻すときは `write_flash 0x0 backup.bin` です。バックアップには Wi-Fi の設定などが入っていることがあるので、人に渡さないでください。

### v1.0.0 から更新するとき

`knowledge.txt` は v1.0.0 と同じです。自分で書き足した方は**上書きせず**、ほかのファイルをカードの `CoreP4X` フォルダーに足してください。声で教えたこと（`memory.txt`）は zip に入っていないので、そのまま残ります。そのあと、手順 5 の書き込みをします。音量は初期値に戻ります。

## 使い方

1. 電源を入れると、約 17 秒でモデルを読み込んで、あいさつします。
2. **画面をタッチすると会話モード**になります。「どうぞ、話しかけてください」と出たら話します。あとはタッチしなくても会話が続きます。
3. 話している途中でタッチすると、発話を止めます。それ以外のときにタッチすると、会話モードを終えてマイクを切ります。
4. 画面の下の「音 −」「音 ＋」で音量を変えます。

### 声で覚えさせる

| したいこと | 話しかけ方の例 |
|---|---|
| 覚えさせる | 「覚えて。私の犬の名前はポチ」「私の趣味は釣り、覚えておいて」 |
| 聞く | 「私の犬の名前は何？」「何を覚えてる？」 |
| 言い直す | もう一度「覚えて。私の犬の名前は〜」と言うと、置きかわります |
| 取り消す | 覚えた直後に「違う」「今のは忘れて」 |
| 忘れさせる | 「犬の名前を忘れて」「全部忘れて」（確認あり）。間違えたら「元に戻して」 |

「なになには、なになに」の形の文を、300 件まで覚えます。**「覚えたよ」と復唱されたときだけ、覚えています。**

教えたことは、カードの `CoreP4X/memory.txt` に 1 行ずつ入ります。漢字の間違いは、パソコンのメモ帳で直せます（UTF-8 で保存）。

> **個人的なことが入ります。** カードを人に渡すときは、`memory.txt` と `memory_old.txt` を消してください。

### 知識を足す

カードの `CoreP4X/knowledge.txt` に 1 行足して UTF-8 で保存し、電源を入れ直すと反映されます。

```text
うちの猫 名前 / 飼い猫 名前 = うちの猫の名前は、タマだよ。
```

空白で並べた言葉が、全部入っている質問に答えます。`/` は「または」です。`knowledge_family.txt` のように、名前が `knowledge` で始まる `.txt` を別に作ってもかまいません。足したあとの最初の起動だけ、目次を作り直すので長くかかります。

答えは「声で教わったこと → 手書きの知識 → 図書館 → 雑談」の順に探します。自分で書いた答えは、図書館より優先されます。

## 知っておいてほしいこと

- **図書館の内容は、間違いや古い情報を含みます。** 2027 年 1 月 2 日時点の Wikidata から機械で文を作り、種類ごとに抜き取って確かめたもので、全件を人が読んではいません。人口や肩書きは変わっていきます。有名でも入っていない名前があります。
- **何でも知っているわけではありません。** カードの知識にないことを聞くと、もっともらしい間違いや、かみ合わない返事をすることがあります。**医療・安全・お金の判断には使わないでください。**
- 聞き間違いがあります。名前を聞き違えると、図書館にあっても見つかりません。静かな場所で、本体の近くで話してください。会話モードの間は、テレビや周りの話し声にも反応します。
- 1 回に話せるのは 12 秒までです。返事の途中に割り込んで話しかけることはできません。
- だれの声かは区別しません。
- **動作中に microSD を抜かないでください。** 返事のたびに読んでいます。
- 声の録音は保存も送信もしません。

困ったときは、次を確かめてください。

| 症状 | 確かめること |
|---|---|
| 「microSDカードが見つかりません」と出る | カードを奥まで入れ直す |
| 「microSDの形式を読めません」と出る | カードが FAT32 か |
| モデルが見つからない、読めないと出る | カードの `CoreP4X/chibi_llm.bin` が 42,422,272 バイトか。`CoreP4X` フォルダーがカードの一番上にあるか |
| 書き込みに失敗する | `-b 921600` を外して、ゆっくり書き込む |

## 自分でビルドする

[ESP-IDF v5.5.7](https://docs.espressif.com/projects/esp-idf/en/v5.5.7/esp32p4/get-started/index.html) で確認しています。Arduino IDE ではビルドできません。

```sh
git clone https://github.com/MikiHiroshi/offline-talk-corep4x
cd offline-talk-corep4x
idf.py build
idf.py -p PORT flash
```

モデルは Release の zip に入っています。元の重みから作り直すときは、[uv](https://docs.astral.sh/uv/) を入れて次を実行します（十数分かかります）。

```sh
git clone https://github.com/nnn112358/Chibi-ASR_for_M5CoreP4X ../Chibi-ASR_for_M5CoreP4X
git -C ../Chibi-ASR_for_M5CoreP4X checkout 303e41d
sh tools/prepare_models.sh work ../Chibi-ASR_for_M5CoreP4X
```

| ファイル | 入れる場所 | 作り方 |
|---|---|---|
| `asr_raw.bin` | Flash `0x2D0000` | `prepare_models.sh` |
| `dict.bin` | Flash `0xD80000` | [Kana-C Mini](https://github.com/kyoro/kana-c-mini) v1.0.1 の `dictionaries/kana-135k.krd` の名前を変える |
| `chibi_llm.bin` | microSD `/CoreP4X/` | `prepare_models.sh` |
| `knowledge*.txt` | microSD `/CoreP4X/` | `sdcard/CoreP4X/` の 10 ファイル |
| `library.idx` | microSD `/CoreP4X/` | Release の zip に入っているものを使う。なくても、手書きの知識だけで動く |

```sh
python -m esptool --chip esp32p4 -p PORT -b 921600 write_flash 0x2D0000 asr_raw.bin 0xD80000 dict.bin
```

しくみと工夫は [docs/design.md](docs/design.md) にまとめました。

| 場所 | 内容 |
|---|---|
| `main/memory.cpp` | 声で覚える・思い出す・忘れる |
| `main/knowledge.cpp` | 手書きの知識と計算 |
| `main/library.cpp` | 図書館の検索 |
| `main/speech_fix.h` | 読み間違いを直す表 |
| `main/brain.cpp` | どれで答えるかの判断、対話モデルの呼び出し、メモリの貸し借り |
| `main/listener.cpp` | 発話の検出と音声認識 |
| `components/chibi_llm/` | 3 bit / 4 bit の推論エンジン（ESP32-P4 の SIMD 命令） |
| `tools/quantize_chibi_llm.py` | GPTQ による量子化 |

## 謝辞

次の皆さまの素晴らしい技術の上に成り立っています。心より感謝します。

| 役割 | 使わせていただいたもの | 作者 |
|---|---|---|
| 聞く | [chibi-ASR](https://huggingface.co/simulacra-inc/chibi-asr) | @gyakuse |
| 聞く | [CoreP4X 移植版](https://github.com/nnn112358/Chibi-ASR_for_M5CoreP4X) | @nnn112358 |
| 雑談 | [chibi-llm](https://huggingface.co/simulacra-inc/chibi-llm)（元のモデルは [LLM-jp](https://huggingface.co/llm-jp/llm-jp-3-150m-instruct3)） | @gyakuse |
| 読み | [Kana-C Mini](https://github.com/kyoro/kana-c-mini) | @kyoro353 |
| 話す | [Koyori-TTS Nano](https://github.com/yossy79/Koyori-TTS-Nano) | @yossy0107 |
| 顔 | [m5stack-avatar](https://github.com/stack-chan/m5stack-avatar) | Shinya Ishikawa（ししかわ） |

図書館の事実は [Wikidata](https://www.wikidata.org/)、名前の読みの一部は[ウィキペディア日本語版](https://ja.wikipedia.org/)から使わせていただきました。編集者の皆さまに感謝します。

音声合成：Koyori-TTS Nano（Koyori）

## ライセンス

このリポジトリのために書いたコード（`main/`、`components/chibi_llm/`、`tools/`、`host/`）は [MIT License](LICENSE) です。

**同梱しているほかの部品とモデルには、それぞれの条件があります。** 再配布するときは [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md) を確認してください。特に、合成音声を素材集として配ることは、[Koyori の利用条件](components/koyori/speakers/koyori/NOTICE.md)で禁止されています。

このプログラムは、Claude（AI）と一緒に作りました。
