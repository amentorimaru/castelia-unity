# castelia-unity

[Castelia Geometry 5c43f51](https://github.com/amentorimaru/castelia-geometry/tree/5c43f51bbcab5675f5b18d5eec93dc0ba55d8187) の曲面を Unity の Scene View と Game View に描く技術デモ。制御点をつかむ、重みを変える、カメラを寄せる、再生する、という操作と、曲面・分割の変化の関係を見せる。

制御データは CPU（C#）または GPU（Compute Shader）で作る。分割数の決定、共有辺の調整、曲面評価、間接描画は GPU が行い、描画のための読み戻しはしない。

> **検証状況**：Windows 版 Unity 6000.0.62f1、D3D12、RTX 4070 Ti SUPER で描画、操作、保存を確認済み。詳細は[検証範囲](#検証範囲)。

## 必要な環境

Windows x64、Unity 6000.0.62f1、URP 17（同版 Editor の同梱は 17.0.4）、D3D12、WaveOps 対応 GPU。ビルドには Visual Studio 2022（C++23）、CMake 3.21 以降、Windows SDK の DXC を使う。

## ビルドと起動

Unity を閉じ、リポジトリ直下の PowerShell で実行する。SDK、プラグイン、試験、DLL の配置までを行う。

```powershell
git submodule update --init --recursive
$editor = "C:/Program Files/Unity/Hub/Editor/6000.0.62f1/Editor"
cmake "-DUNITY_EDITOR_DIR=$editor" -P build.cmake
& "$editor/Unity.exe" -force-d3d12 -projectPath "$PWD/UnityProject"
```

レンダーパイプラインが未設定で、次のアセットが 1 つもなければ、初回起動時に自動で作る。メニューの `Castelia > Set Up Demo` で作り直せる。

- `Assets/Settings`：URP Asset と、`Castelia Surfaces` を追加した Renderer。Graphics と全 Quality に割り当て、色空間を Linear、Windows の API を D3D12 にする
- `Assets/Samples/*/*.prefab` と `Assets/Samples/CasteliaDemo.unity`

以前のデモを編集して使っている場合は、`Castelia > Add Missing Samples` で 3×3 の NURBS と球だけを足せる。ほかの形、配置、設定は変えない。

Unity がない環境では、描画部分だけをビルドして試験できる（SDK のビルドが済んでいる場合）。

```powershell
cmake -S NativePlugin -B build/surface -A x64 -DCASTELIA_UNITY_PLUGIN=OFF "-DCMAKE_PREFIX_PATH=$PWD/external/castelia-geometry/build/install-sdk"
cmake --build build/surface --config Release
ctest --test-dir build/surface -C Release --output-on-failure
```

## 操作

`Castelia > Open Demo Scene` を開いて再生する。Game View のパネル右上で **JA / EN** を選ぶ。初回は英語で、選んだ言語は次回も使われる。切り替えても編集内容、視点、再生状態、分割設定は変わらない。Inspector は従来の表示を使う。

Open `Castelia > Open Demo Scene` and press Play. Choose **EN** or **JA** at the top right of the panel. Use **Edit** to drag points and **Inspect** to compare shading and subdivision. Drag the background to orbit and scroll to zoom.

| 場所 | 操作 |
|---|---|
| Game View「編集 / Edit」 | 制御点をつかんでドラッグ（押した瞬間の形で止まる）、重みの変更、取消、初期化、選んだ点の影響範囲の表示 |
| Game View「解析 / Inspect」 | 法線の切り替え、表示（ゼブラなど）、分割の設定（適応／固定、許容差）、三角形数と片ごとの分割数、円筒の内外の比較、計測値のコピー |
| Game View 共通 | サンプルの選択、再生・停止、制御点・制御網・線画・立方体の表示。背景のドラッグで回転、ホイールで距離 |
| Scene View | 形状を選択して制御点をドラッグ。共有点は両側のパッチに反映される。球の点は選択だけで、動かない |
| Inspector | 点の選択（U・V）、位置と重みの数値編集、位置と重みの個別リセット、表示の切り替え、プレビュー。球の位置と重みは表示だけで、色と表示の設定は変えられる |

表示は通常、線画、塗り＋線画、分割数、法線（色）、パッチ ID、影響範囲、ゼブラ。制御網と線画は独立して重ねられる。分割数の色は Bézier 1 片あたりの格子数 nu × nv（1〜4,096）を表す。影響範囲の色は、選んだ点を動かしたときに面がついてくる割合（正規化した基底関数の値。共有点は寄与の合計）で、重みを変えたときの動きではない。

Game View で点を直接編集できるのは Bézier、NURBS、円筒。球は重みだけを変える。Play 中の変更は Scene と Prefab に残らない。残したい形は、球を除いて Scene View か Inspector で編集する。

### NURBS の制御網を選ぶ

NURBS は「制御網 / Net」で 2 つの設定を切り替える。一方を変換して他方を作るのではなく、独立した 2 つの形で、編集内容、選択点、取消の履歴も別に持つ。切り替えると、それまでの動きは止まる。

| 設定 | 次数 U / V | 制御点 | 両軸のノット列 | Bézier 片 |
|---|---|---|---|---|
| Bézier（比較用） | 3 / 3 | 4 × 4 | なし | 1 |
| NURBS 3×3（初期表示） | 2 / 2 | 3 × 3 | 0, 0, 0, 1, 1, 1 | 1 |
| NURBS 4×4 | 2 / 2 | 4 × 4 | 0, 0, 0, 0.5, 1, 1, 1 | 4 |

3×3 は内部ノットを持たず、双二次の有理 Bézier と等価。中央の点の重み w を変えると、パラメータ中央の高さは w / (w + 3) になり、外周は動かない。4×4 は途中のノットで区間が分かれ、角の点の影響はノットの向こうへ届かない。

### 立方体の点から球を作る

球は双二次の有理 Bézier 8 枚。制御点は立方体の頂点、辺の中点、面の中心の 26 か所にあり、動かない。重みの係数 q が √2/2 のとき真球になり、6 面の中心に接する。q = 1（等重み）では各片の中央が半径の約 9.3% 外へ膨らむ。

共有配列は 40 要素で、南北の極は 8 要素ずつが同じ位置にある。重みは 1 と q に分かれるため、位置が同じでも統合しない。画面では極の印と、制御網の重なる線を 1 つにまとめている。極そのものでは U 方向の辺が 1 点に縮み、法線が定まらない。

### 光沢を見比べる

「解析 / Inspect」で動きを止め、法線を「頂点補間 / Vertex」と「ピクセル / Pixel」で切り替える。頂点の位置、分割、三角形数、深度はどちらでも同じで、陰影に使う法線だけが変わる。

- **頂点で計算して補間**（比較用、`CasteliaNormals.Interpolated`）：頂点で曲面を微分した法線を三角形の中で補間する
- **ピクセルごとに曲面から計算**（既定、`CasteliaNormals.PerPixel`）：ピクセルの局所 (u, v) で Bézier 片の偏微分を評価する。NURBS は分解後の片を使う

粗い固定分割（2 × 2 など）では光沢の形、既定の適応分割ではゼブラの縞の折れで差が分かる。ゼブラは空間に固定した明暗の帯の映り込みで、流れを見比べるためのもの。縞だけで G1・G2 の合否は決められない。法線（色）の表示では、法線がない所が黒、ピクセルで計算できず補間値で代用した所がマゼンタになる。

ピクセルごとの計算でも、輪郭、深度、(u, v) は三角形のままなので、分割の影響は残る。粗い分割では、曲面の裏側に当たる法線が輪郭の内側に細く出ることがある。折れ目は両側の法線を保つ。分割の判定に使う「法線の角度差」はこの選択と無関係で、表示の誤差の保証値でもない。

### 波面と描画時間

Waves の CPU / GPU は制御点の更新場所を示す。CPU 版は C# で 361 点を計算し、6×6 片へ渡す。GPU 版は C# から Compute Shader を起動し、16×16 片の制御点を GPU 上で更新する。分割と曲面の描画は両方とも GPU が行う。波形と片数が異なるため、両者の描画時間から制御点を更新する速さは比較できない。

「解析 / Inspect」で「計測 / Stats」を有効にすると、パネル下に直近 10 秒の三角形数と GPU 描画時間を表示する。縦軸は左右それぞれゼロから区間最大値まで。横軸は左が過去、右が最新。「詳細 / Details」の JSON は最新の計測結果、CSV は履歴をクリップボードにコピーする。サンプル切り替え・計測終了で履歴を消去する。

GPU 時間は対象の Game カメラで、その形状だけを描いたラスターパスを Unity の GPU マーカーで計測した値。格子の重ね描きは含む。波の生成、LOD 計算、制御網、UI、他のカメラは対象外。フレーム全体の時間や入力遅延とは異なる。GPU 時間を取得できない標本は画面で「—」、JSON で null、CSV で空欄にする。

In **Inspect**, turn on **Stats** to see the last 10 seconds of triangle counts and surface draw times. Each graph scales independently. **Details** lets you copy one sample as **JSON** or the history as **CSV**. The GPU timer covers the surface raster pass, including the wire overlay. It excludes control point updates and LOD computation.

### 分割の設定と計測

`CasteliaRendering.Lod` が SDK の `SurfaceFrameOptions` に対応し、Scene View、Game View、Inspector のプレビューすべてに効く。既定は適応（画面 1 px、法線 10°）。

遠景でも法線の角度差と共有辺の分割調整で三角形が残る。法線角の判定は描画時の Vertex / Pixel の選択から独立している。全片を描く場合、1×1 分割でも各片 2 三角形が必要で、CPU 波の下限は 72 枚、GPU 波は 512 枚。比較するには波を停止して「遠景 / Far」で「角度 / Angle」の許容値を変える。

`CasteliaStatistics.SetTarget(shape, camera)` で 1 形状・1 カメラを毎秒約 6 回計測し、`Latest` で受け取る。GPU が集計した値だけを数フレーム後に読むため、描画は待たない。対象を指定しなければ、集計もコピーもしない。三角形数は対象の全片の 2 × nu × nv の和で、クリップと遮蔽の前の値。線画を重ねても増えない。結果は、そのフレームの制御点・重み・行列・表示の設定を複製して持つ（64 点以下の形状。それ以外は省いた理由を記す）。視点を瞬時に移したときは `CasteliaStatistics.Invalidate()` で古い結果を捨てる。

| サンプル | 内容 | 更新 |
|---|---|---|
| [BezierPatch](UnityProject/Assets/Samples/BezierPatch/BezierPatchSample.cs) | 手で編集できる双三次 Bézier | C# |
| [NurbsWeight](UnityProject/Assets/Samples/NurbsWeight/NurbsWeightSample.cs) | 制御点を動かさず、重みだけで変形する双二次 NURBS。3 × 3 と 4 × 4 | C# |
| [Cylinder](UnityProject/Assets/Samples/Cylinder/CylinderSample.cs) | 四分円の有理 Bézier 4 枚。中央の重み √2/2 で真円 | C# |
| [Sphere](UnityProject/Assets/Samples/Sphere/SphereSample.cs) | 立方体に並ぶ点と重みで作る球。有理 Bézier 8 枚 | C# |
| [CpuWave](UnityProject/Assets/Samples/CpuWave/CpuWaveSample.cs) | 滑らかにつながる 6 × 6 枚の波面 | C# |
| [GpuWave](UnityProject/Assets/Samples/GpuWave/GpuWave.compute) | 16 × 16 枚の波面。制御点は GPU 上だけにある | Compute Shader |

## コードの読み方

```text
Samples/*Sample.cs         形を作る：制御点と重みを書き、MarkChanged() を呼ぶ
  → CasteliaShape          形状の共通部分。CasteliaPatch（4 × 4 が 1 枚）、CasteliaPatchNet（共有点を持つ複数枚）、
                           CasteliaGpuPatches（GPU バッファ）
  → CasteliaRendererFeature URP のカメラごとに、見える形状と行列をまとめて渡す
  → plugin.cpp             入力を複製してトークンを返し、描画イベントで Unity のコマンドリストに記録する
  → surface.cpp / .hlsl    NURBS の分解、接続表、LOD、間接描画
  → measure.cpp / .hlsl    任意の計測（描画とは独立）
```

Game View の操作はデモ側の [CasteliaDemo](UnityProject/Assets/Samples/Common/CasteliaDemo.cs) と [CasteliaPointEditor](UnityProject/Assets/Samples/Common/CasteliaPointEditor.cs) にある。

C# から形を作る最小の例：

```csharp
var patch = gameObject.AddComponent<CasteliaPatch>();
patch.Points[5] += Vector3.up;   // 添字は 4 * u + v
patch.MarkChanged();
```

自分のプロジェクトの Renderer で使う場合は、Renderer に `Castelia Surfaces` を追加する。

## 仕様と制約

- 1 GameObject に 1 形状、1 形状が 1 バッチ。上限は NURBS の分解後で 4,096 片。
- 複数パッチの接続は継ぎ目（`CasteliaSeam`）で明示する。境界の制御点・重み・次数・ノット（多重度を含む）が一致しなければ描画せず、理由を Inspector に表示する。近接による自動溶接はしない。GPU 上の制御点は読み戻さないため、一致を検査しない。
- `CasteliaGpuPatches.Buffer` は Compute Shader からだけ書く。ネイティブポインタを保持するため、`SetData` は使わない。サイズの変更やデバイスの再初期化の後は、空の新しいバッファが返る。
- 対応する入力は、双三次の非有理 Bézier / B-Spline と、各軸 1〜2 次の有理 Bézier / NURBS。三次の有理曲面は SDK が未対応。
- 描画は `AfterRenderingOpaques`（スカイボックスと深度コピーの前）。URP の中間テクスチャに、不透明物と同じ深度で描く。逆 Z と MSAA に対応し、使用中の色・深度形式は Inspector の `Camera target` に出る。
- 分割は SDK の既定（画面誤差 1 px、法線 10°）。Transform と投影は画面誤差に反映する。法線の判定は SDK の仕様でローカル空間の角度なので、非一様スケールでは画面上の角度と異なる。
- 制御網がカメラの近面にかかる片は、各方向の分割数が上限の 64 になる。ただし SDK が直線と判定した方向（円筒の押し出し方向など）の要求は 1 のままで、64 × 1 になる。形を編集して直線でなくなった方向や、継ぎ目で隣の片に合わせる方向は増える。固定分割は指定どおり。
- 照明はメインライト 1 灯の拡散反射と光沢、環境光。影、追加ライト、XR、Render Graph を無効にした Compatibility Mode には対応しない。
- 描画イベントの後には必ず `CasteliaNative.Restore` のイベントを発行する。Unity 6000.0.62f1 はイベント後もルートシグネチャを設定済みとみなすことがあり、省くと Editor がクラッシュする。このイベントはコマンドリストをいったん提出するため、カメラごとに提出が 1 回増える（時間への影響は未計測）。
- D3D12 以外の API や DLL がない場合は描画せず、理由を Console と Inspector に出す。

## 検証範囲

| 項目 | 方法 | 状態 |
|---|---|---|
| 曲面の描画、LOD、深度、継ぎ目、GPU 更新、資源の解放 | [surface_test](NativePlugin/test.cpp)：RTX 4070 Ti SUPER、D3D12 デバッグ層あり | 合格 |
| ピクセルごとの法線：非有理・有理の各曲面を、独立した倍精度の評価と浮動小数点で比較。変換、投影、折れ目、退化、MSAA | [normal_test](NativePlugin/normal_test.cpp)：同上。`--csv` で誤差の表、`--perf` で GPU 時間 | 合格 |
| プラグインの入出力とイベント | [plugin_test](NativePlugin/plugin_test.cpp)：Unity のインターフェースを模したホスト | 合格 |
| Unity Editor 内の表示、Game View の操作、Scene View のハンドルと Undo/Redo、保存と再読込、計測値 | Windows 版 6000.0.62f1、URP 17.0.4。Editor へマウスイベントを送る自動試験 | 合格 |
| Play の停止と形状選択の反復、Inspector のプレビュー | 同上。10 周、選択 60 回 | 合格 |
| 実行中のデバイス再初期化、スタンドアロンビルド、表示倍率 100% 以外の画面 | | **未検証** |

[MIT License](LICENSE)
