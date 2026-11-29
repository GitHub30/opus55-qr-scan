# qrscan — 高速・高精度・極小対応の QR コード / Micro QR コードリーダー

qrscan は C++17 で一から実装した QR コード（Model 2, バージョン 1〜40）と
Micro QR コード（M1〜M4）の読み取りライブラリです。外部依存はありません。
カメラ画像で起きる**極小モジュール・ぼけ・汚れ・射影歪み・曲面・低コントラスト**に強く、
動画向けの fast モードは ZXing（zxing-cpp）と同等の速さで動きます。

<!-- BENCH-SUMMARY:START -->
（ベンチマーク結果は `bench/results/report.md` を参照してください）
<!-- BENCH-SUMMARY:END -->

## 特長

- **極小コード**: 1 モジュールあたり 1.25 ピクセル程度まで読み取り可能。
  グレースケールのサブピクセル・サンプリングと、小さなファインダ候補の周辺だけを
  2 倍に拡大（双線形補間）して再検出する ROI 処理により、Nyquist 限界（約 1 px/モジュール）に迫ります。
- **汚れ・欠損に強い**: 3 つのファインダパターンのうち 1 つが潰れていても、残り 2 つから
  3 つ目の位置を仮説検証で復元します（2 ファインダ復元）。
  Reed-Solomon はソフト判定の信頼度を使った**消失訂正**付きです。
- **ぼけ・低コントラスト**: 機能パターン（タイミングパターン等）を教師にした
  シンボル間干渉の等化と、平面しきい値によるソフト判定で、ぼけたモジュールを分離します。
- **射影歪み・曲面**: ファインダの外形（四辺形）12 点からホモグラフィを直接推定し、
  アライメントパターンを段階的に探索、高バージョンでは残差場で局所的な歪みを吸収します。
- **大きな写真・接写**: 画像ピラミッドで、1200 万画素の写真は約 2.6 MP 以下の段から処理を始め、
  見つからなければ粗い段（巨大なモジュール・画面撮影）、細かい段（小さなコード）の順に探します。
  読めたコードがその段で小さい場合は 1 段細かい段も調べ、1 枚に多数のコードが写る写真で
  読み残したコードを補います（読めたコードのファインダは再試行しません）。
- **Micro QR (M1〜M4)**、**漢字モード / Shift_JIS**、**ECI**（UTF-8, ISO-8859-x, Windows-125x 等）、
  **構造的連接**、**FNC1 (GS1)**、反転（白黒逆）・鏡像コードに対応。
- **API**: C / C++ / Python（GIL 解放、numpy・PIL 対応）。単一スレッドで動作し、
  複数スレッドから同時に呼び出せます。

## ビルドとインストール

```bash
# C / C++ ライブラリ、CLI、テスト
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build
(cd build && ctest)

# Python 拡張（numpy / Pillow は任意）
pip install .
# あるいは開発用にその場でビルド
python3 setup.py build_ext --inplace   # python/qrscan に .so が生成されます
```

`-DQRSCAN_NATIVE=ON` を付けると `-march=native` で最適化します（既定は汎用 x86-64 / SSE2）。

## 使い方

### Python

```python
import qrscan
from PIL import Image

for r in qrscan.decode(Image.open("photo.jpg")):          # numpy 配列（グレー/RGB）も可
    print(r.text, r.format, r.version, r.ec_level, r.corners)

qrscan.decode(img, effort="fast")       # 動画向け: 最速
qrscan.decode(img, effort="thorough")   # 静止画向け: すべてのフォールバックを試行
qrscan.decode(img, formats=qrscan.MICRO_QR)
```

`Result` には `text`（UTF-8）, `bytes`（生データ）, `format`, `version`, `ec_level`, `mask`,
`mirrored`, `inverted`, `corners`（左上・右上・右下・左下）, `eci`, 構造的連接情報,
`errors_corrected`, `module_size` が入ります。

### C++

```cpp
#include "qrscan/qrscan.hpp"

std::vector<qrscan::Result> res = qrscan::decode(gray, width, height, stride);
for (const auto& r : res) std::cout << r.text << "\n";
```

### C

```c
#include "qrscan/qrscan.h"

qrscan_options opt;
qrscan_default_options(&opt);
qrscan_results* res = qrscan_decode_gray(gray, width, height, stride, &opt);
for (int i = 0; i < qrscan_results_count(res); ++i)
    puts(qrscan_results_get(res, i)->text);
qrscan_results_free(res);
```

動画（カメラ）での連続スキャン例は `examples/webcam.py` を参照してください
（通常は `fast`、読めないフレームが続いたら時々 `normal` で再試行）。

### コマンドライン

```bash
./build/qrscan photo.pgm                 # PGM / PPM (P5 / P6)
./build/qrscan --fast --repeat 100 --min frame.pgm   # 速度計測
QRSCAN_DEBUG=1 ./build/qrscan photo.pgm  # 検出過程のトレース
```

### 読み取りモード

| モード | 用途 | 内容 |
|---|---|---|
| `fast` | 動画・連続スキャン | 1 行おきの走査。追加の試行は反転、2 ファインダ復元（最大 4 組）、大きな画像でのピラミッドの隣の段（何も読めないときは 1 段粗い段、読めたコードが小さいときは 1 段細かい段）のみで、空フレームが最も速い |
| `normal`（既定） | 一般用途 | 失敗時のみ 2 ファインダ復元・極小コード用の ROI 拡大・ピラミッドの他の段・幾何の精密化を実行 |
| `thorough` | 静止画・難条件 | さらに局所平均二値化、別パラメータの二値化、反転画像での ROI 拡大と粗い段の探索、探索上限の拡大 |

## 仕組み

```mermaid
flowchart LR
    A[グレー画像] --> B[ノイズ推定<br/>必要なら平滑化]
    B --> P[画像ピラミッド<br/>開始段を選択]
    P --> C[適応窓 中域値二値化<br/>エッジ根拠・一様ブロック判定]
    C --> D[SIMD ランレングス走査<br/>1:1:3:1:1 + 縦横斜め照合]
    D --> E[3 点組の評価]
    E --> F[ファインダ外形 12 点から<br/>ホモグラフィ推定]
    F --> G[タイミングで次元決定<br/>アライメント段階探索]
    G --> H[サブピクセル・サンプリング]
    H --> I[等化 + 平面しきい値<br/>ソフト判定]
    I --> J[形式/型番 最尤復号<br/>RS 消失訂正]
    J --> K[ビットストリーム解析<br/>漢字/ECI/UTF-8]
    E -. 失敗 .-> L[2 ファインダ復元]
    D -. 小さい候補 .-> M[ROI 2 倍拡大]
    L --> F
    M --> C
```

主な工夫:

1. **二値化** — 8×8 ブロックの最小/最大から近傍 5×5 の中域値をしきい値とし、
   低コントラストのシンボルが明るい背景に引っ張られないよう、3×3 近傍に十分な
   コントラストがあればそちらを優先します。窓内に実際のエッジ（自身の明暗差が大きいブロック）が
   無い場合や平坦な場合は、ブロック全体を明/暗のどちらかに分類するため、
   照明ムラやノイズが偽のファインダパターンを生みません。
2. **ファインダ検出** — SSE2 で 16 画素単位に次の変化点を探すランレングス抽出と
   縦・横・斜めのクロスチェック。1:1:3:1:1 の判定は隣り合うランの和（エッジ間距離）で行うため、
   ぼけた写真でしきい値が偏り暗いリングが細って見えても検出できます。
   密なデータ領域が生む偽候補が多い場合も、走査線数で裏付けられた候補と
   回転不変なリング判定で本物の 3 点組を先に試します。
3. **幾何推定** — 中心から 40 本のレイを放ってファインダ外周のサブピクセル境界点を集め、
   4 辺に直線当てはめして四辺形を得ます。3 個のファインダの角 12 点で射影変換を最小二乗推定。
   外形が取れない場合はテンプレート相関で中心を精密化します（台地状の相関面は重心で補正）。
4. **型番（次元）** — 推定射影でタイミングパターンを数えて決定し、v7 以上は型番情報を
   直接読んで矛盾があれば即座に切り替えます。
5. **サンプリングと判定** — モジュール中心を双線形補間で読み、既知の機能パターンの
   フィッシャー比が最大になるよう近傍差分による等化係数を選び、平面しきい値で
   ソフト値（信頼度付き）を得ます。形式情報・型番情報は 2 コピーを合わせた最尤復号です。
6. **誤り訂正** — 誤りのみの復号に失敗したブロックは、信頼度の低い符号語から順に消失として
   扱い再復号します（誤訂正を防ぐため余裕パリティを確保）。
7. **偽候補の早期棄却** — 機能パターンのフィッシャー比で偽の 3 点組を高価な処理の前に捨てます。

## ベンチマーク

<!-- BENCH-DETAIL:START -->
`bench/` の手順で再現できます（下記「再現方法」）。
<!-- BENCH-DETAIL:END -->

### 比較対象

| デコーダ | バージョン | 備考 |
|---|---|---|
| **qrscan** (normal / fast) | 0.1.0 | 本ライブラリ |
| zxing-cpp | 3.2.0 | ZXing の C++ 版。既定設定（try_rotate / try_invert / try_downscale 有効） |
| ZBar | 0.23.93 | pyzbar 経由 |
| OpenCV QRCodeDetector | 5.1.0 | `detectAndDecodeMulti` |
| OpenCV QRCodeDetectorAruco | 5.1.0 | 同上 |
| WeChat QR (OpenCV contrib) | 5.1.0 | CNN モデルファイル（検出・超解像）なしで使用。モデルを使う場合の性能はこの結果と異なる可能性があります |

### データセット

`bench/datasets.py` が乱数シード固定で合成します。シンボルは segno で生成し、
`bench/synth.py` が射影変換と 4×4 スーパーサンプリング（画素面積の積分）で描画した後、
光学ぼけ（ガウシアン PSF, σ=0.4 px）、センサノイズ（σ=2）、量子化を加えます。
背景には文字・図形・線のクラッタがあります。

| カテゴリ | 条件 |
|---|---|
| モジュールサイズ | 1.0〜3.0 px/モジュール（8 水準 × 60 枚） |
| ぼけ | ガウシアン σ = 0.6〜1.8 px（3 px/モジュール） |
| ノイズ | σ = 5〜30 |
| 低コントラスト | 明暗差 84〜21 階調 |
| 射影歪み | 四隅を最大 5〜20% 変位 |
| 照明ムラ | 明るさ勾配 ±40% / ±80% |
| JPEG | 品質 40 / 20 / 10 |
| 汚れ・欠損 | シンボル面積の 3 / 6 / 10% を明暗の汚れで遮蔽（誤り訂正 H） |
| 曲面 | 円筒状のふくらみ 1〜3% |
| 高バージョン | v10〜40（1280×960） |
| Micro QR | M1〜M4、1.5〜4 px/モジュール |
| 反転・鏡像 | 白黒反転 / 鏡像 |
| 複数コード | 1 画像に 4〜9 個（1280×960） |
| HD フレーム | 1920×1080 に 2〜3 px/モジュールのコード 1 個 |
| コードなし | クラッタのみ（640×480, 1920×1080）：誤検出と空振り時間 |

### 実写データセット

合成データに加えて、BoofCV が公開している実写の QR コード画像
（qrcodes_v3 の detection、16 カテゴリ・536 枚・1,232 シンボル、0.01〜12 メガピクセル、中央値 2.3 メガピクセル）
でも比較しています。データセットはリポジトリに含めていません。

- 正解は各シンボルの四隅だけで、内容は含まれません。そのため、デコーダが返した四隅の中心が
  正解の四辺形（10% 拡大）の内側にあれば読み取り成功とみなします。
- どの正解とも一致しない結果は「正解と一致しない結果」として数えます。
- 正解座標は保存されている画素の向きで付けられているため、画像は EXIF の回転情報を適用せずに読み込みます。

### 再現方法

```bash
pip install zxing-cpp pyzbar opencv-contrib-python-headless segno matplotlib
sudo apt-get install libzbar0     # ZBar
python3 setup.py build_ext --inplace
python3 bench/run_bench.py                       # 結果: bench/results/results.json
python3 bench/report.py                          # 表とグラフ: bench/results/report.md
python3 bench/run_bench.py --save-images bench/data   # データセットを PNG + ラベルで書き出し

# 実写（BoofCV qrcodes_v3, 約 200 MB）
curl -O https://boofcv.org/notwiki/regression/fiducial/qrcodes_v3.zip && unzip qrcodes_v3.zip
python3 bench/boofcv_bench.py qrcodes/detection   # 結果: bench/results/results_boofcv.json
python3 bench/report.py --results bench/results/results.json --results bench/results/results_boofcv.json
```

時間は Python から各ライブラリを呼んだ 1 回の呼び出し時間（単一スレッド）です。
合成画像は画像ごとにデコーダの順番を入れ替えながら 3 回計測した最小値、実写は 1 回の計測値です。

## DENSO WAVE との比較について

QR コードの開発元である DENSO WAVE の読み取りエンジンは、同社のスキャナやハンディターミナルなどに
組み込まれた商用のもので、この環境では入手も実行もできません。
そのため**直接の性能比較は行っていません**（推測値も載せていません）。
同社製品の読み取り性能は最小分解能（mm）と読み取り距離で示されており
（例: [SC1-QB](https://www.denso-wave.com/en/adcd/product/handy_scanner/sc1qb.html)、
[AT20](https://www.denso-wave.com/en/adcd/product/handy_scanner/at20.html) の製品ページ）、
カメラの光学系に依存するため、本ベンチマークの「px/モジュール」とは直接対応しません。

公平に比較できるよう、次を用意しています。

- `python3 bench/run_bench.py --save-images bench/data` でデータセット全体を PNG と正解ラベル（JSON）で出力
- `name`・`supports_micro` 属性と `decode(gray) -> list[str]` メソッドを持つアダプタクラスを書けば、
  任意のエンジンを同じ条件で計測可能（`python3 bench/run_bench.py --plugin mymodule:MyDecoder`。
  書き方は `bench/decoders.py` を参照）

DENSO WAVE のエンジンを呼び出せる環境（SDK など）があれば、同じデータで比較できます。

## テスト

```bash
(cd build && ctest)                    # Reed-Solomon、全バージョン×全誤り訂正レベルの格子復号
python3 -m pytest tests/               # Python 経由のエンドツーエンド
```

格子復号テストは segno が生成した QR v1〜40（L/M/Q/H）・Micro QR M1〜M4・各モード
（数字・英数字・バイト・漢字・UTF-8）を、通常・鏡像・ノイズ付きで検証します。
AddressSanitizer / UBSan でベンチマーク画像と敵対的な入力（ノイズ、市松模様、
画像端で切れたコード、極端なアスペクト比）を検査済みです。

## 制限事項

- QR コード Model 1、rMQR（長方形 Micro QR）、Hanzi モードの文字変換は未対応です
  （Hanzi はバイト列のみ返します）。
- ECI の Big5 / GB18030 / EUC-KR は Latin-1 として扱います（`bytes` で生データを取得できます）。
- 1.1 px/モジュール以下（合成データで 1.1 px: 53%、1.0 px: 8%）や、ぼけ σ が 0.5 モジュールを超える条件
  （3 px/モジュールで σ=1.5 px: 90%、σ=1.8 px: 70%）では認識率が下がります。

## ディレクトリ構成

```
include/qrscan/   公開ヘッダ（C / C++）
src/              ライブラリ本体
python/qrscan/    Python バインディング
tools/            CLI、テーブル生成スクリプト
tests/            C++ / Python テスト
bench/            ベンチマーク（データ生成・実行・レポート）
examples/         C API の使用例、カメラからの連続スキャン（Python + OpenCV）
```
