# castelia-unity

[Castelia Geometry v0.1.0](https://github.com/amentorimaru/castelia-geometry/tree/v0.1.0) の D3D12 ネイティブプラグイン。双三次 Bézier パッチ 1 枚の制御点を Scene View で編集し、Inspector に曲面を描画する試作。

方式 C（共有格子）を使用する。分割数の決定と間接描画は GPU 上で行う。CPU は制御点を渡し、描画数を読み戻さない。

## ビルド

Windows x64、Visual Studio 2022（C++23）、CMake 3.21 以降、Windows SDK の DXC、WaveOps 対応 GPU が必要。Unity Editor を閉じて実行する。

```powershell
git clone --recurse-submodules https://github.com/amentorimaru/castelia-unity.git
cd castelia-unity
$editor = "C:/Program Files/Unity/Hub/Editor/6000.0.62f1/Editor"
cmake "-DUNITY_EDITOR_DIR=$editor" -P build.cmake
```

`$editor` は Unity.exe のあるディレクトリに合わせる。SDK は `external/castelia-geometry` のコミットに固定している。既に clone した場合は `git submodule update --init --recursive` で取得する。

[ビルドスクリプト](build.cmake) は SDK をインストールしてからプラグインをビルドし、D3D12 の描画試験に合格した DLL を `UnityProject/Assets/Plugins/x86_64` に配置する。

## 操作

1. `& "$editor/Unity.exe" -force-d3d12 -projectPath "$PWD/UnityProject"` で起動する。
2. 空の GameObject に `CasteliaPatch` を追加し、選択する。
3. Scene View で 16 個の制御点をドラッグする。Inspector で塗りと `Wireframe` を切り替える。`Reset control points` で初期形状に戻す。

プレビューはローカル座標、固定の正射影、512 × 512、簡易照明で描画する。Scene View に表示するのは制御網と操作ハンドル。URP のカメラ、深度、影への統合は今後の作業。

## 検証範囲

- プロジェクトの対象は Unity 6。Unity Editor 上での動作は未検証。
- Unity 2022.3.22f1 の PluginAPI と参照アセンブリを使って C++ と C# をコンパイルした。
- [単体試験](NativePlugin/test.cpp) は Unity を経由せずに同じ描画処理を D3D12 で実行する。平面、制御点を変えた曲面、ワイヤーフレーム、初期形状への復帰を画像で照合する。読み戻しはこの試験でのみ行う。

[MIT License](LICENSE)
