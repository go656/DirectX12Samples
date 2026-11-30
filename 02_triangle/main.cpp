// DirectX 12 ウィンドウ + 三角形
// 前回の最小プログラム (Factory -> Device -> Queue) に足したもの:
//   Win32ウィンドウ / Swap Chain / RTV Descriptor Heap /
//   Root Signature / PSO / 頂点バッファ / シェーダ (埋め込みHLSL) /
//   Resource Barrier / Fence同期 / 描画ループ
//
// ビルド (Windows, x64 Native Tools Command Prompt):
//   cl /std:c++17 /EHsc /utf-8 main.cpp /link d3d12.lib dxgi.lib d3dcompiler.lib user32.lib
//
// 成功すると: 紺色の背景に、赤・緑・青に補間された三角形が出る。
//               ウィンドウを閉じるか Esc で終了。

#ifndef UNICODE
#define UNICODE
#endif
#ifndef _UNICODE
#define _UNICODE
#endif
#include <windows.h>
#include <d3d12.h>
#include <dxgi1_6.h>
#include <d3dcompiler.h>
#include <wrl.h>
#include <stdexcept>
#include <cstdint>
#include <cstring>

#pragma comment(lib, "d3d12.lib")
#pragma comment(lib, "dxgi.lib")
#pragma comment(lib, "d3dcompiler.lib")
#pragma comment(lib, "user32.lib")

using Microsoft::WRL::ComPtr;

static const UINT FrameCount = 2;
static const UINT Width = 960;
static const UINT Height = 540;

static void ThrowIfFailed(HRESULT hr, const char* what) {
    if (FAILED(hr)) throw std::runtime_error(what);
}

// ------------------------------------------------------------
// ウィンドウ
// ------------------------------------------------------------
static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_DESTROY) { PostQuitMessage(0); return 0; }
    if (msg == WM_KEYDOWN && wp == VK_ESCAPE) { DestroyWindow(hwnd); return 0; }
    return DefWindowProc(hwnd, msg, wp, lp);
}

static HWND CreateAppWindow(HINSTANCE hInst) {
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = WndProc;
    wc.hInstance = hInst;
    wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
    wc.lpszClassName = L"DX12Triangle";
    RegisterClassExW(&wc);

    RECT rect{0, 0, (LONG)Width, (LONG)Height};
    AdjustWindowRect(&rect, WS_OVERLAPPEDWINDOW, FALSE);
    HWND hwnd = CreateWindowExW(
        0, wc.lpszClassName, L"DirectX 12 Triangle",
        WS_OVERLAPPEDWINDOW, CW_USEDEFAULT, CW_USEDEFAULT,
        rect.right - rect.left, rect.bottom - rect.top,
        nullptr, nullptr, hInst, nullptr);
    if (!hwnd) throw std::runtime_error("CreateWindow failed");
    ShowWindow(hwnd, SW_SHOW);
    return hwnd;
}

// ------------------------------------------------------------
// シェーダ (HLSLを文字列で埋め込み、実行時にコンパイル)
// ------------------------------------------------------------
static const char* kShader = R"(
struct PSInput {
    float4 position : SV_POSITION;
    float4 color : COLOR;
};
PSInput VSMain(float3 position : POSITION, float4 color : COLOR) {
    PSInput result;
    result.position = float4(position, 1.0f);
    result.color = color;
    return result;
}
float4 PSMain(PSInput input) : SV_TARGET {
    return input.color;
}
)";

struct Vertex {
    float position[3];
    float color[4];
};

int main() {
    try {
        HINSTANCE hInst = GetModuleHandle(nullptr);
        HWND hwnd = CreateAppWindow(hInst);

#ifdef _DEBUG
        ComPtr<ID3D12Debug> debug;
        if (SUCCEEDED(D3D12GetDebugInterface(IID_PPV_ARGS(&debug))))
            debug->EnableDebugLayer();
#endif
        UINT factoryFlags = 0;
#ifdef _DEBUG
        factoryFlags = DXGI_CREATE_FACTORY_DEBUG;
#endif

        // --- 前回と同じ: Factory -> Adapter -> Device -> Queue ---
        ComPtr<IDXGIFactory6> factory;
        ThrowIfFailed(CreateDXGIFactory2(factoryFlags, IID_PPV_ARGS(&factory)),
                      "CreateDXGIFactory2 failed");

        ComPtr<IDXGIAdapter1> adapter;
        for (UINT i = 0; factory->EnumAdapters1(i, &adapter) != DXGI_ERROR_NOT_FOUND; ++i) {
            DXGI_ADAPTER_DESC1 desc{};
            adapter->GetDesc1(&desc);
            if (desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) continue;
            if (SUCCEEDED(D3D12CreateDevice(adapter.Get(), D3D_FEATURE_LEVEL_11_0,
                                            _uuidof(ID3D12Device), nullptr)))
                break;
            adapter.Reset();
        }
        if (!adapter) throw std::runtime_error("No hardware adapter found");

        ComPtr<ID3D12Device> device;
        ThrowIfFailed(D3D12CreateDevice(adapter.Get(), D3D_FEATURE_LEVEL_11_0,
                                        IID_PPV_ARGS(&device)),
                      "D3D12CreateDevice failed");

        D3D12_COMMAND_QUEUE_DESC queueDesc{};
        queueDesc.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
        ComPtr<ID3D12CommandQueue> queue;
        ThrowIfFailed(device->CreateCommandQueue(&queueDesc, IID_PPV_ARGS(&queue)),
                      "CreateCommandQueue failed");

        // --- Swap Chain: Back Buffer 2枚をウィンドウに出す ---
        DXGI_SWAP_CHAIN_DESC1 scDesc{};
        scDesc.BufferCount = FrameCount;
        scDesc.Width = Width;
        scDesc.Height = Height;
        scDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        scDesc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
        scDesc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
        scDesc.SampleDesc.Count = 1;
        ComPtr<IDXGISwapChain1> sc1;
        ThrowIfFailed(factory->CreateSwapChainForHwnd(
                          queue.Get(), hwnd, &scDesc, nullptr, nullptr, &sc1),
                      "CreateSwapChainForHwnd failed");
        ComPtr<IDXGISwapChain3> swapChain;
        ThrowIfFailed(sc1.As(&swapChain), "SwapChain3 failed");
        ThrowIfFailed(factory->MakeWindowAssociation(hwnd, DXGI_MWA_NO_ALT_ENTER),
                      "MakeWindowAssociation failed");
        UINT frameIndex = swapChain->GetCurrentBackBufferIndex();

        // --- RTV Descriptor Heap: Back Buffer の住所録 (2枚分) ---
        D3D12_DESCRIPTOR_HEAP_DESC heapDesc{};
        heapDesc.NumDescriptors = FrameCount;
        heapDesc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
        ComPtr<ID3D12DescriptorHeap> rtvHeap;
        ThrowIfFailed(device->CreateDescriptorHeap(&heapDesc, IID_PPV_ARGS(&rtvHeap)),
                      "CreateDescriptorHeap failed");
        UINT rtvSize = device->GetDescriptorHandleIncrementSize(
            D3D12_DESCRIPTOR_HEAP_TYPE_RTV);

        ComPtr<ID3D12Resource> renderTargets[FrameCount];
        {
            D3D12_CPU_DESCRIPTOR_HANDLE handle =
                rtvHeap->GetCPUDescriptorHandleForHeapStart();
            for (UINT i = 0; i < FrameCount; ++i) {
                ThrowIfFailed(swapChain->GetBuffer(i, IID_PPV_ARGS(&renderTargets[i])),
                              "GetBuffer failed");
                device->CreateRenderTargetView(renderTargets[i].Get(), nullptr, handle);
                handle.ptr += rtvSize; // 次のスロットへ
            }
        }

        // --- Command Allocator (フレームごとに1つ) と List ---
        ComPtr<ID3D12CommandAllocator> allocators[FrameCount];
        for (UINT i = 0; i < FrameCount; ++i) {
            ThrowIfFailed(device->CreateCommandAllocator(
                              D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&allocators[i])),
                          "CreateCommandAllocator failed");
        }
        ComPtr<ID3D12GraphicsCommandList> commandList;
        ThrowIfFailed(device->CreateCommandList(
                          0, D3D12_COMMAND_LIST_TYPE_DIRECT,
                          allocators[frameIndex].Get(), nullptr,
                          IID_PPV_ARGS(&commandList)),
                      "CreateCommandList failed");
        ThrowIfFailed(commandList->Close(), "CommandList Close failed");

        // --- Root Signature: 今回は何も渡さないので空 ---
        ComPtr<ID3D12RootSignature> rootSignature;
        {
            D3D12_ROOT_SIGNATURE_DESC rsDesc{};
            rsDesc.Flags = D3D12_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT;
            ComPtr<ID3DBlob> sig, err;
            ThrowIfFailed(D3D12SerializeRootSignature(
                              &rsDesc, D3D_ROOT_SIGNATURE_VERSION_1_0, &sig, &err),
                          "SerializeRootSignature failed");
            ThrowIfFailed(device->CreateRootSignature(
                              0, sig->GetBufferPointer(), sig->GetBufferSize(),
                              IID_PPV_ARGS(&rootSignature)),
                          "CreateRootSignature failed");
        }

        // --- シェーダをコンパイル ---
        ComPtr<ID3DBlob> vs, ps;
        ThrowIfFailed(D3DCompile(kShader, std::strlen(kShader), nullptr, nullptr,
                                 nullptr, "VSMain", "vs_5_1", 0, 0, &vs, nullptr),
                      "VS compile failed");
        ThrowIfFailed(D3DCompile(kShader, std::strlen(kShader), nullptr, nullptr,
                                 nullptr, "PSMain", "ps_5_1", 0, 0, &ps, nullptr),
                      "PS compile failed");

        // --- PSO: 描画設定ひとまとめ ---
        ComPtr<ID3D12PipelineState> pso;
        {
            D3D12_INPUT_ELEMENT_DESC inputLayout[] = {
                {"POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0,
                 D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0},
                {"COLOR", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 12,
                 D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0},
            };
            D3D12_GRAPHICS_PIPELINE_STATE_DESC psoDesc{};
            psoDesc.InputLayout = {inputLayout, 2};
            psoDesc.pRootSignature = rootSignature.Get();
            psoDesc.VS = {vs->GetBufferPointer(), vs->GetBufferSize()};
            psoDesc.PS = {ps->GetBufferPointer(), ps->GetBufferSize()};
            psoDesc.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
            psoDesc.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
            psoDesc.RasterizerState.DepthClipEnable = TRUE;
            psoDesc.BlendState.RenderTarget[0].RenderTargetWriteMask =
                D3D12_COLOR_WRITE_ENABLE_ALL;
            psoDesc.DepthStencilState.DepthEnable = FALSE;
            psoDesc.DepthStencilState.StencilEnable = FALSE;
            psoDesc.SampleMask = UINT_MAX;
            psoDesc.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
            psoDesc.NumRenderTargets = 1;
            psoDesc.RTVFormats[0] = DXGI_FORMAT_R8G8B8A8_UNORM;
            psoDesc.SampleDesc.Count = 1;
            ThrowIfFailed(device->CreateGraphicsPipelineState(&psoDesc, IID_PPV_ARGS(&pso)),
                          "CreateGraphicsPipelineState failed");
        }

        // --- 頂点バッファ (UPLOADヒープ: 簡単のためCPUから直接書く) ---
        Vertex vertices[] = {
            {{ 0.0f,  0.5f, 0.0f}, {1.0f, 0.0f, 0.0f, 1.0f}}, // 上: 赤
            {{ 0.5f, -0.5f, 0.0f}, {0.0f, 1.0f, 0.0f, 1.0f}}, // 右下: 緑
            {{-0.5f, -0.5f, 0.0f}, {0.0f, 0.0f, 1.0f, 1.0f}}, // 左下: 青
        };
        const UINT vbSize = sizeof(vertices);
        ComPtr<ID3D12Resource> vertexBuffer;
        {
            D3D12_HEAP_PROPERTIES heapProps{};
            heapProps.Type = D3D12_HEAP_TYPE_UPLOAD;
            heapProps.CPUPageProperty = D3D12_CPU_PAGE_PROPERTY_UNKNOWN;
            heapProps.MemoryPoolPreference = D3D12_MEMORY_POOL_UNKNOWN;
            heapProps.CreationNodeMask = 1;
            heapProps.VisibleNodeMask = 1;
            D3D12_RESOURCE_DESC resDesc{};
            resDesc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
            resDesc.Width = vbSize;
            resDesc.Height = 1;
            resDesc.DepthOrArraySize = 1;
            resDesc.MipLevels = 1;
            resDesc.Format = DXGI_FORMAT_UNKNOWN;
            resDesc.SampleDesc.Count = 1;
            resDesc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
            ThrowIfFailed(device->CreateCommittedResource(
                              &heapProps, D3D12_HEAP_FLAG_NONE, &resDesc,
                              D3D12_RESOURCE_STATE_GENERIC_READ, nullptr,
                              IID_PPV_ARGS(&vertexBuffer)),
                          "Create vertex buffer failed");
            void* data = nullptr;
            D3D12_RANGE range{0, 0}; // CPUは読み戻さない
            ThrowIfFailed(vertexBuffer->Map(0, &range, &data), "Map failed");
            std::memcpy(data, vertices, vbSize);
            vertexBuffer->Unmap(0, nullptr);
        }
        D3D12_VERTEX_BUFFER_VIEW vbView{};
        vbView.BufferLocation = vertexBuffer->GetGPUVirtualAddress();
        vbView.StrideInBytes = sizeof(Vertex);
        vbView.SizeInBytes = vbSize;

        D3D12_VIEWPORT viewport{0.0f, 0.0f, (float)Width, (float)Height, 0.0f, 1.0f};
        D3D12_RECT scissor{0, 0, (LONG)Width, (LONG)Height};

        // --- Fence と同期待ち ---
        ComPtr<ID3D12Fence> fence;
        ThrowIfFailed(device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence)),
                      "CreateFence failed");
        UINT64 fenceValue = 1;
        HANDLE fenceEvent = CreateEvent(nullptr, FALSE, FALSE, nullptr);
        if (!fenceEvent) throw std::runtime_error("CreateEvent failed");

        auto waitForGpu = [&]() {
            ThrowIfFailed(queue->Signal(fence.Get(), fenceValue), "Signal failed");
            if (fence->GetCompletedValue() < fenceValue) {
                ThrowIfFailed(fence->SetEventOnCompletion(fenceValue, fenceEvent),
                              "SetEventOnCompletion failed");
                WaitForSingleObject(fenceEvent, INFINITE);
            }
            ++fenceValue;
        };

        // --- 描画ループ ---
        bool running = true;
        MSG msg{};
        while (running) {
            while (PeekMessage(&msg, nullptr, 0, 0, PM_REMOVE)) {
                if (msg.message == WM_QUIT) { running = false; break; }
                TranslateMessage(&msg);
                DispatchMessage(&msg);
            }
            if (!running) break;

            // 記録開始
            ThrowIfFailed(allocators[frameIndex]->Reset(), "Allocator Reset failed");
            ThrowIfFailed(commandList->Reset(allocators[frameIndex].Get(), pso.Get()),
                          "CommandList Reset failed");

            // Barrier: PRESENT -> RENDER_TARGET
            D3D12_RESOURCE_BARRIER barrier{};
            barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
            barrier.Transition.pResource = renderTargets[frameIndex].Get();
            barrier.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
            barrier.Transition.StateBefore = D3D12_RESOURCE_STATE_PRESENT;
            barrier.Transition.StateAfter = D3D12_RESOURCE_STATE_RENDER_TARGET;
            commandList->ResourceBarrier(1, &barrier);

            D3D12_CPU_DESCRIPTOR_HANDLE rtvHandle =
                rtvHeap->GetCPUDescriptorHandleForHeapStart();
            rtvHandle.ptr += (SIZE_T)frameIndex * rtvSize;

            commandList->OMSetRenderTargets(1, &rtvHandle, FALSE, nullptr);
            const float clearColor[] = {0.0f, 0.1f, 0.3f, 1.0f}; // 紺色
            commandList->ClearRenderTargetView(rtvHandle, clearColor, 0, nullptr);

            commandList->SetGraphicsRootSignature(rootSignature.Get());
            commandList->SetPipelineState(pso.Get());
            commandList->RSSetViewports(1, &viewport);
            commandList->RSSetScissorRects(1, &scissor);
            commandList->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
            commandList->IASetVertexBuffers(0, 1, &vbView);
            commandList->DrawInstanced(3, 1, 0, 0); // 三角形1つ

            // Barrier: RENDER_TARGET -> PRESENT
            barrier.Transition.StateBefore = D3D12_RESOURCE_STATE_RENDER_TARGET;
            barrier.Transition.StateAfter = D3D12_RESOURCE_STATE_PRESENT;
            commandList->ResourceBarrier(1, &barrier);

            ThrowIfFailed(commandList->Close(), "CommandList Close failed");
            ID3D12CommandList* lists[] = {commandList.Get()};
            queue->ExecuteCommandLists(1, lists);
            ThrowIfFailed(swapChain->Present(1, 0), "Present failed");

            waitForGpu(); // 簡単のため毎フレームGPU完了を待つ
            frameIndex = swapChain->GetCurrentBackBufferIndex();
        }

        waitForGpu();
        CloseHandle(fenceEvent);
        return 0;
    } catch (const std::exception& e) {
        MessageBoxA(nullptr, e.what(), "Error", MB_OK | MB_ICONERROR);
        return 1;
    }
}
