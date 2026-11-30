# DirectX 12 学習サンプル集

DirectX 12 を素の C++ で学ぶために書いた、段階ごとのサンプルプログラム集です。
最小限の初期化から始めて、描画・回転・立体・テクスチャ・ライティング・入力・カメラまでを、
1 ステップにつき新しい要素を 1 つだけ足す形で積み上げています。

ゲームエンジンやフレームワークは使わず、各ステップとも単一の `main.cpp` で完結しています。
学習用のサンプルであり、製品レベルのコードではありません。

## ステップ一覧

| フォルダ | 内容 | このステップで足したもの |
|---|---|---|
| `01_minimal` | デバイス初期化のみ（ウィンドウなし） | Factory / Adapter / Device / Command Queue / Fence |
| `02_triangle` | ウィンドウに三角形を表示 | Swap Chain / RTV / Resource Barrier / PSO / 頂点バッファ |
| `03_rotate` | 三角形が回る | 定数バッファ / Root Signature（Root CBV） |
| `04_quad` | 四角形が回る | インデックスバッファ / DrawIndexedInstanced |
| `05_cube` | 立方体が回る | 深度バッファ（DSV）/ 透視投影 |
| `06_texture` | 立方体に市松模様を貼る | SRV / サンプラ / UV / テクスチャのアップロード |
| `07_light` | 立方体に光を当てる | 法線 / ランバート拡散反射 |
| `08_two_cubes` | 立方体を 2 つ描く | 定数バッファ 2 個分 / Draw の繰り返し |
| `09_keyboard` | 矢印キーで立方体を動かす | GetAsyncKeyState / dt（フレーム間時間） |
| `10_camera` | 矢印キーでカメラを動かす | ビュー行列（XMMatrixLookAtLH） |
| `11_sphere` | 球体を表示 | 頂点の数式生成（緯度・経度の格子）/ 滑らかな法線 |
| `12_specular` | 球にツヤを出す | 鏡面反射（Blinn-Phong）/ カメラ位置の定数 |
| `13_bmp_texture` | BMP ファイルの画像を貼る | BMP 読み込み（24bit / 32bit、BGR→RGBA 変換） |

## ビルド方法

Windows の x64 Native Tools Command Prompt（Visual Studio 付属）で、各フォルダに入って実行します。

```
cl /std:c++17 /EHsc /utf-8 main.cpp /link d3d12.lib dxgi.lib d3dcompiler.lib user32.lib
main.exe
```

- `01_minimal` はウィンドウを使わないため、`user32.lib` と `d3dcompiler.lib` は不要です
  （付けても問題ありません）。
- `13_bmp_texture` は実行時に `texture.bmp` を同じフォルダから読みます。
  24bit / 32bit の BMP であれば、どんな画像でも差し替えられます。

## 動作環境

- Windows 10 / 11（DirectX 12 対応 GPU）
- Visual Studio 2022 の MSVC（動作確認は MSVC 19.51、x64）
- シェーダは実行時に `D3DCompile` でコンパイルしています（vs_5_0 / ps_5_0）

## 実装上の方針

- 同期は簡単のため、毎フレーム Fence で GPU の完了を待つ構成にしています
  （実務ではフレームを重ねる構成にします）。
- リソース管理は `Microsoft::WRL::ComPtr` を使用しています。
- 行列は DirectXMath を使用し、HLSL の列優先に合わせて CPU 側で転置して渡しています。
