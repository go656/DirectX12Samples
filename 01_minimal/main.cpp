// DirectX 12 最小プログラム
// 目的: Factory -> Adapter(GPU) -> Device -> Command Queue / Allocator / List / Fence
//       までを作って、GPU名を表示して終わる。
//       ウィンドウも Swap Chain も描画もしない「初期化の骨格」です。
//
// ビルド (Windows, Visual Studio の x64 Native Tools Command Prompt):
//   cl /std:c++17 /EHsc /utf-8 main.cpp /link d3d12.lib dxgi.lib
//
// 実行できれば成功:
//   GPU: <あなたのGPU名>
//   DirectX 12 Device OK

#include <d3d12.h>
#include <dxgi1_6.h>
#include <wrl.h>
#include <iostream>
#include <stdexcept>

#pragma comment(lib, "d3d12.lib")
#pragma comment(lib, "dxgi.lib")

using Microsoft::WRL::ComPtr;

static void ThrowIfFailed(HRESULT hr, const char* what) {
    if (FAILED(hr)) {
        throw std::runtime_error(what);
    }
}

int main() {
    try {
        // デバッグビルドでは検証レイヤーを有効化 (間違いを早期に教えてくれる)
#ifdef _DEBUG
        ComPtr<ID3D12Debug> debug;
        if (SUCCEEDED(D3D12GetDebugInterface(IID_PPV_ARGS(&debug)))) {
            debug->EnableDebugLayer();
        }
#endif

        UINT factoryFlags = 0;
#ifdef _DEBUG
        factoryFlags = DXGI_CREATE_FACTORY_DEBUG;
#endif

        // 1. Factory 作成 (GPUや Swap Chain を作る入り口)
        ComPtr<IDXGIFactory6> factory;
        ThrowIfFailed(CreateDXGIFactory2(factoryFlags, IID_PPV_ARGS(&factory)),
                      "CreateDXGIFactory2 failed");

        // 2. Adapter 列挙 (GPUそのもの。Vulkanの PhysicalDevice に近い)
        ComPtr<IDXGIAdapter1> adapter;
        for (UINT i = 0;
             factory->EnumAdapters1(i, &adapter) != DXGI_ERROR_NOT_FOUND;
             ++i) {
            DXGI_ADAPTER_DESC1 desc{};
            adapter->GetDesc1(&desc);
            // ソフトウェア描画 (WARP) は飛ばして、実GPUを選ぶ
            if (desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) continue;
            // このGPUで Device が作れるか試してから確定する
            if (SUCCEEDED(D3D12CreateDevice(adapter.Get(), D3D_FEATURE_LEVEL_11_0,
                                            _uuidof(ID3D12Device), nullptr))) {
                std::wcout << L"GPU: " << desc.Description << L"\n";
                break;
            }
            adapter.Reset();
        }
        if (!adapter) throw std::runtime_error("No hardware adapter found");

        // 3. Device 作成 (DX12の中心。あらゆるオブジェクトを作る工場)
        ComPtr<ID3D12Device> device;
        ThrowIfFailed(D3D12CreateDevice(adapter.Get(), D3D_FEATURE_LEVEL_11_0,
                                        IID_PPV_ARGS(&device)),
                      "D3D12CreateDevice failed");

        // 4. Command Queue 作成 (GPUへの提出窓口)
        D3D12_COMMAND_QUEUE_DESC queueDesc{};
        queueDesc.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
        queueDesc.Flags = D3D12_COMMAND_QUEUE_FLAG_NONE;
        ComPtr<ID3D12CommandQueue> queue;
        ThrowIfFailed(device->CreateCommandQueue(&queueDesc, IID_PPV_ARGS(&queue)),
                      "CreateCommandQueue failed");

        // 5. Command Allocator + Command List 作成 (命令を記録する側)
        ComPtr<ID3D12CommandAllocator> allocator;
        ThrowIfFailed(device->CreateCommandAllocator(
                          D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&allocator)),
                      "CreateCommandAllocator failed");

        ComPtr<ID3D12GraphicsCommandList> commandList;
        ThrowIfFailed(device->CreateCommandList(
                          0, D3D12_COMMAND_LIST_TYPE_DIRECT,
                          allocator.Get(), nullptr, IID_PPV_ARGS(&commandList)),
                      "CreateCommandList failed");
        ThrowIfFailed(commandList->Close(), "CommandList Close failed");

        // 6. Fence 作成 (GPUの完了をCPUが知るための同期)
        ComPtr<ID3D12Fence> fence;
        ThrowIfFailed(device->CreateFence(0, D3D12_FENCE_FLAG_NONE,
                                          IID_PPV_ARGS(&fence)),
                      "CreateFence failed");

        std::cout << "DirectX 12 Device OK\n";
        // ComPtr がスコープを抜けるときに自動で解放される (RAII)
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "Error: " << e.what() << "\n";
        return 1;
    }
}
