// DirectX 12 立方体2つ + カメラ操作 (矢印キーで周回・前後) + ビュー行列
// 前回の最小プログラム (Factory -> Device -> Queue) に足したもの:
//   Win32ウィンドウ / Swap Chain / RTV Descriptor Heap /
//   Root Signature / PSO / 頂点バッファ / シェーダ (埋め込みHLSL) /
//   Resource Barrier / Fence同期 / 描画ループ
//
// ビルド (Windows, x64 Native Tools Command Prompt):
//   cl /std:c++17 /EHsc /utf-8 main.cpp /link d3d12.lib dxgi.lib d3dcompiler.lib user32.lib
//
// 成功すると: 紺色の背景に、赤・緑・青に補間された三角形が出る。
//               立方体が定数バッファの行列 (回転->移動->透視投影) で回り続ける。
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
#include <DirectXMath.h>
#include <chrono>
#include <wrl.h>
#include <stdexcept>
#include <string>
#include <algorithm>
#include <cmath>
#include <vector>
#include <cstdint>
#include <cstring>

#pragma comment(lib, "d3d12.lib")
#pragma comment(lib, "dxgi.lib")
#pragma comment(lib, "d3dcompiler.lib")
#pragma comment(lib, "user32.lib")

using Microsoft::WRL::ComPtr;
using namespace DirectX;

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
        0, wc.lpszClassName, L"DirectX 12 Camera",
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
cbuffer ConstantBuffer : register(b0) {
    float4x4 mvp;
    float4x4 model;
    float3 lightDir; // 光源のある方向 (面から光へ向かう向き)
};
Texture2D tex : register(t0);
SamplerState samp : register(s0);
struct PSInput {
    float4 position : SV_POSITION;
    float3 normal : NORMAL;
    float2 uv : TEXCOORD;
};
PSInput VSMain(float3 position : POSITION, float3 normal : NORMAL,
               float2 uv : TEXCOORD) {
    PSInput result;
    result.position = mul(float4(position, 1.0f), mvp);
    result.normal = mul(normal, (float3x3)model); // 法線も回転に合わせる
    result.uv = uv;
    return result;
}
float4 PSMain(PSInput input) : SV_TARGET {
    float3 n = normalize(input.normal);
    float diffuse = saturate(dot(n, lightDir)); // ランバート: 正面ほど明るい
    float brightness = 0.25f + 0.75f * diffuse; // 真っ暗にしない下限つき
    return tex.Sample(samp, input.uv) * brightness;
}
)";

struct Vertex {
    float position[3];
    float normal[3];
    float uv[2];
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

        // --- DSV Heap + 深度バッファ: 奥行きを記録する画用紙 ---
        D3D12_DESCRIPTOR_HEAP_DESC dsvHeapDesc{};
        dsvHeapDesc.NumDescriptors = 1;
        dsvHeapDesc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_DSV;
        ComPtr<ID3D12DescriptorHeap> dsvHeap;
        ThrowIfFailed(device->CreateDescriptorHeap(&dsvHeapDesc, IID_PPV_ARGS(&dsvHeap)),
                      "Create DSV heap failed");
        ComPtr<ID3D12Resource> depthBuffer;
        {
            D3D12_HEAP_PROPERTIES heapProps{};
            heapProps.Type = D3D12_HEAP_TYPE_DEFAULT;
            heapProps.CPUPageProperty = D3D12_CPU_PAGE_PROPERTY_UNKNOWN;
            heapProps.MemoryPoolPreference = D3D12_MEMORY_POOL_UNKNOWN;
            heapProps.CreationNodeMask = 1;
            heapProps.VisibleNodeMask = 1;
            D3D12_RESOURCE_DESC resDesc{};
            resDesc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
            resDesc.Width = Width;
            resDesc.Height = Height;
            resDesc.DepthOrArraySize = 1;
            resDesc.MipLevels = 1;
            resDesc.Format = DXGI_FORMAT_D32_FLOAT;
            resDesc.SampleDesc.Count = 1;
            resDesc.Layout = D3D12_TEXTURE_LAYOUT_UNKNOWN;
            resDesc.Flags = D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL;
            D3D12_CLEAR_VALUE clearValue{};
            clearValue.Format = DXGI_FORMAT_D32_FLOAT;
            clearValue.DepthStencil.Depth = 1.0f;
            clearValue.DepthStencil.Stencil = 0;
            ThrowIfFailed(device->CreateCommittedResource(
                              &heapProps, D3D12_HEAP_FLAG_NONE, &resDesc,
                              D3D12_RESOURCE_STATE_DEPTH_WRITE, &clearValue,
                              IID_PPV_ARGS(&depthBuffer)),
                          "Create depth buffer failed");
            device->CreateDepthStencilView(
                depthBuffer.Get(), nullptr,
                dsvHeap->GetCPUDescriptorHandleForHeapStart());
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

        // --- Root Signature: 0=定数バッファ(b0), 1=テクスチャ(t0) の表 ---
        ComPtr<ID3D12RootSignature> rootSignature;
        {
            D3D12_DESCRIPTOR_RANGE srvRange{};
            srvRange.RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
            srvRange.NumDescriptors = 1;
            srvRange.BaseShaderRegister = 0; // t0
            srvRange.RegisterSpace = 0;
            srvRange.OffsetInDescriptorsFromTableStart =
                D3D12_DESCRIPTOR_RANGE_OFFSET_APPEND;
            D3D12_ROOT_PARAMETER params[2]{};
            params[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_CBV;
            params[0].Descriptor.ShaderRegister = 0; // b0
            params[0].Descriptor.RegisterSpace = 0;
            params[0].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL; // VSとPSの両方がb0を読む
            params[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
            params[1].DescriptorTable.NumDescriptorRanges = 1;
            params[1].DescriptorTable.pDescriptorRanges = &srvRange;
            params[1].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
            D3D12_STATIC_SAMPLER_DESC sampler{};
            sampler.Filter = D3D12_FILTER_MIN_MAG_MIP_LINEAR;
            sampler.AddressU = D3D12_TEXTURE_ADDRESS_MODE_WRAP;
            sampler.AddressV = D3D12_TEXTURE_ADDRESS_MODE_WRAP;
            sampler.AddressW = D3D12_TEXTURE_ADDRESS_MODE_WRAP;
            sampler.ShaderRegister = 0; // s0
            sampler.ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
            D3D12_ROOT_SIGNATURE_DESC rsDesc{};
            rsDesc.NumParameters = 2;
            rsDesc.pParameters = params;
            rsDesc.NumStaticSamplers = 1;
            rsDesc.pStaticSamplers = &sampler;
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
        auto compileShader = [](const char* entry, const char* target,
                                ID3DBlob** out) {
            ComPtr<ID3DBlob> err;
            HRESULT hr = D3DCompile(kShader, std::strlen(kShader), nullptr,
                                    nullptr, nullptr, entry, target, 0, 0,
                                    out, &err);
            if (FAILED(hr)) {
                std::string msg = "Shader compile failed: ";
                if (err) msg += (const char*)err->GetBufferPointer();
                throw std::runtime_error(msg);
            }
        };
        compileShader("VSMain", "vs_5_0", &vs);
        compileShader("PSMain", "ps_5_0", &ps);

        // --- PSO: 描画設定ひとまとめ ---
        ComPtr<ID3D12PipelineState> pso;
        {
            D3D12_INPUT_ELEMENT_DESC inputLayout[] = {
                {"POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0,
                 D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0},
                {"NORMAL", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 12,
                 D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0},
                {"TEXCOORD", 0, DXGI_FORMAT_R32G32_FLOAT, 0, 24,
                 D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0},
            };
            D3D12_GRAPHICS_PIPELINE_STATE_DESC psoDesc{};
            psoDesc.InputLayout = {inputLayout, 3};
            psoDesc.pRootSignature = rootSignature.Get();
            psoDesc.VS = {vs->GetBufferPointer(), vs->GetBufferSize()};
            psoDesc.PS = {ps->GetBufferPointer(), ps->GetBufferSize()};
            psoDesc.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
            psoDesc.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
            psoDesc.RasterizerState.DepthClipEnable = TRUE;
            psoDesc.BlendState.RenderTarget[0].RenderTargetWriteMask =
                D3D12_COLOR_WRITE_ENABLE_ALL;
            psoDesc.DepthStencilState.DepthEnable = TRUE;
            psoDesc.DepthStencilState.DepthWriteMask = D3D12_DEPTH_WRITE_MASK_ALL;
            psoDesc.DepthStencilState.DepthFunc = D3D12_COMPARISON_FUNC_LESS;
            psoDesc.DepthStencilState.StencilEnable = FALSE;
            psoDesc.DSVFormat = DXGI_FORMAT_D32_FLOAT;
            psoDesc.SampleMask = UINT_MAX;
            psoDesc.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
            psoDesc.NumRenderTargets = 1;
            psoDesc.RTVFormats[0] = DXGI_FORMAT_R8G8B8A8_UNORM;
            psoDesc.SampleDesc.Count = 1;
            ThrowIfFailed(device->CreateGraphicsPipelineState(&psoDesc, IID_PPV_ARGS(&pso)),
                          "CreateGraphicsPipelineState failed");
        }

        // --- 頂点バッファ (UPLOADヒープ: 簡単のためCPUから直接書く) ---
        // 立方体 = 面ごとに4頂点 x 6面 = 24頂点 (位置・法線・UV)
        Vertex vertices[] = {
            // 手前の面 (z=-0.5): 法線 (0, 0, -1)
            {{-0.5f, 0.5f, -0.5f}, {0.0f, 0.0f, -1.0f}, {0.0f, 0.0f}},
            {{0.5f, 0.5f, -0.5f}, {0.0f, 0.0f, -1.0f}, {1.0f, 0.0f}},
            {{0.5f, -0.5f, -0.5f}, {0.0f, 0.0f, -1.0f}, {1.0f, 1.0f}},
            {{-0.5f, -0.5f, -0.5f}, {0.0f, 0.0f, -1.0f}, {0.0f, 1.0f}},
            // 奥の面 (z=+0.5): 法線 (0, 0, 1)
            {{0.5f, 0.5f, 0.5f}, {0.0f, 0.0f, 1.0f}, {0.0f, 0.0f}},
            {{-0.5f, 0.5f, 0.5f}, {0.0f, 0.0f, 1.0f}, {1.0f, 0.0f}},
            {{-0.5f, -0.5f, 0.5f}, {0.0f, 0.0f, 1.0f}, {1.0f, 1.0f}},
            {{0.5f, -0.5f, 0.5f}, {0.0f, 0.0f, 1.0f}, {0.0f, 1.0f}},
            // 左の面 (x=-0.5): 法線 (-1, 0, 0)
            {{-0.5f, 0.5f, 0.5f}, {-1.0f, 0.0f, 0.0f}, {0.0f, 0.0f}},
            {{-0.5f, 0.5f, -0.5f}, {-1.0f, 0.0f, 0.0f}, {1.0f, 0.0f}},
            {{-0.5f, -0.5f, -0.5f}, {-1.0f, 0.0f, 0.0f}, {1.0f, 1.0f}},
            {{-0.5f, -0.5f, 0.5f}, {-1.0f, 0.0f, 0.0f}, {0.0f, 1.0f}},
            // 右の面 (x=+0.5): 法線 (1, 0, 0)
            {{0.5f, 0.5f, -0.5f}, {1.0f, 0.0f, 0.0f}, {0.0f, 0.0f}},
            {{0.5f, 0.5f, 0.5f}, {1.0f, 0.0f, 0.0f}, {1.0f, 0.0f}},
            {{0.5f, -0.5f, 0.5f}, {1.0f, 0.0f, 0.0f}, {1.0f, 1.0f}},
            {{0.5f, -0.5f, -0.5f}, {1.0f, 0.0f, 0.0f}, {0.0f, 1.0f}},
            // 上の面 (y=+0.5): 法線 (0, 1, 0)
            {{-0.5f, 0.5f, 0.5f}, {0.0f, 1.0f, 0.0f}, {0.0f, 0.0f}},
            {{0.5f, 0.5f, 0.5f}, {0.0f, 1.0f, 0.0f}, {1.0f, 0.0f}},
            {{0.5f, 0.5f, -0.5f}, {0.0f, 1.0f, 0.0f}, {1.0f, 1.0f}},
            {{-0.5f, 0.5f, -0.5f}, {0.0f, 1.0f, 0.0f}, {0.0f, 1.0f}},
            // 下の面 (y=-0.5): 法線 (0, -1, 0)
            {{-0.5f, -0.5f, -0.5f}, {0.0f, -1.0f, 0.0f}, {0.0f, 0.0f}},
            {{0.5f, -0.5f, -0.5f}, {0.0f, -1.0f, 0.0f}, {1.0f, 0.0f}},
            {{0.5f, -0.5f, 0.5f}, {0.0f, -1.0f, 0.0f}, {1.0f, 1.0f}},
            {{-0.5f, -0.5f, 0.5f}, {0.0f, -1.0f, 0.0f}, {0.0f, 1.0f}},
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

        // --- インデックスバッファ: 面6つ x 三角形2枚 = 36個 ---
        // 面ごとに、その面の4つの角から三角形2枚を作る。
        const std::uint16_t indices[] = {
            0, 1, 2, 0, 2, 3,       // 手前の面
            4, 5, 6, 4, 6, 7,       // 奥の面
            8, 9, 10, 8, 10, 11,    // 左の面
            12, 13, 14, 12, 14, 15, // 右の面
            16, 17, 18, 16, 18, 19, // 上の面
            20, 21, 22, 20, 22, 23, // 下の面
        };
        const UINT ibSize = sizeof(indices);
        ComPtr<ID3D12Resource> indexBuffer;
        {
            D3D12_HEAP_PROPERTIES heapProps{};
            heapProps.Type = D3D12_HEAP_TYPE_UPLOAD;
            heapProps.CPUPageProperty = D3D12_CPU_PAGE_PROPERTY_UNKNOWN;
            heapProps.MemoryPoolPreference = D3D12_MEMORY_POOL_UNKNOWN;
            heapProps.CreationNodeMask = 1;
            heapProps.VisibleNodeMask = 1;
            D3D12_RESOURCE_DESC resDesc{};
            resDesc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
            resDesc.Width = ibSize;
            resDesc.Height = 1;
            resDesc.DepthOrArraySize = 1;
            resDesc.MipLevels = 1;
            resDesc.Format = DXGI_FORMAT_UNKNOWN;
            resDesc.SampleDesc.Count = 1;
            resDesc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
            ThrowIfFailed(device->CreateCommittedResource(
                              &heapProps, D3D12_HEAP_FLAG_NONE, &resDesc,
                              D3D12_RESOURCE_STATE_GENERIC_READ, nullptr,
                              IID_PPV_ARGS(&indexBuffer)),
                          "Create index buffer failed");
            void* data = nullptr;
            D3D12_RANGE range{0, 0};
            ThrowIfFailed(indexBuffer->Map(0, &range, &data), "IB Map failed");
            std::memcpy(data, indices, ibSize);
            indexBuffer->Unmap(0, nullptr);
        }
        D3D12_INDEX_BUFFER_VIEW ibView{};
        ibView.BufferLocation = indexBuffer->GetGPUVirtualAddress();
        ibView.Format = DXGI_FORMAT_R16_UINT; // インデックスは uint16_t
        ibView.SizeInBytes = ibSize;

        // --- 定数バッファ: 立方体2つ分 (1つ分は256バイトに揃える決まり) ---
        struct ConstantBufferData {
            XMFLOAT4X4 mvp;
            XMFLOAT4X4 model;
            XMFLOAT3 lightDir;
            float pad = 0.0f;
        };
        const UINT cbSize = (sizeof(ConstantBufferData) + 255) & ~255u;
        ComPtr<ID3D12Resource> constantBuffer;
        void* cbMapped = nullptr;
        {
            D3D12_HEAP_PROPERTIES heapProps{};
            heapProps.Type = D3D12_HEAP_TYPE_UPLOAD;
            heapProps.CPUPageProperty = D3D12_CPU_PAGE_PROPERTY_UNKNOWN;
            heapProps.MemoryPoolPreference = D3D12_MEMORY_POOL_UNKNOWN;
            heapProps.CreationNodeMask = 1;
            heapProps.VisibleNodeMask = 1;
            D3D12_RESOURCE_DESC resDesc{};
            resDesc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
            resDesc.Width = cbSize * 2; // 立方体2つ分を並べる
            resDesc.Height = 1;
            resDesc.DepthOrArraySize = 1;
            resDesc.MipLevels = 1;
            resDesc.Format = DXGI_FORMAT_UNKNOWN;
            resDesc.SampleDesc.Count = 1;
            resDesc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
            ThrowIfFailed(device->CreateCommittedResource(
                              &heapProps, D3D12_HEAP_FLAG_NONE, &resDesc,
                              D3D12_RESOURCE_STATE_GENERIC_READ, nullptr,
                              IID_PPV_ARGS(&constantBuffer)),
                          "Create constant buffer failed");
            D3D12_RANGE range{0, 0};
            ThrowIfFailed(constantBuffer->Map(0, &range, &cbMapped), "CB Map failed");
            // Unmapしない: 毎フレームここへ新しい行列を書く
        }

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

        // --- テクスチャ: チェッカ模様をCPUで作ってGPUへ送る ---
        const UINT TexW = 256, TexH = 256;
        ComPtr<ID3D12Resource> texture;
        ComPtr<ID3D12DescriptorHeap> srvHeap;
        {
            // 画素データ生成 (白と青の市松模様, 32ピクセルごと)
            std::vector<std::uint32_t> pixels(TexW * TexH);
            for (UINT y = 0; y < TexH; ++y) {
                for (UINT x = 0; x < TexW; ++x) {
                    bool check = ((x / 32) + (y / 32)) % 2 == 0;
                    pixels[y * TexW + x] = check ? 0xFFFFFFFFu : 0xFFC87800u;
                }
            }
            // テクスチャ本体 (DEFAULTヒープ = GPU専用メモリ)
            D3D12_HEAP_PROPERTIES heapProps{};
            heapProps.Type = D3D12_HEAP_TYPE_DEFAULT;
            heapProps.CPUPageProperty = D3D12_CPU_PAGE_PROPERTY_UNKNOWN;
            heapProps.MemoryPoolPreference = D3D12_MEMORY_POOL_UNKNOWN;
            heapProps.CreationNodeMask = 1;
            heapProps.VisibleNodeMask = 1;
            D3D12_RESOURCE_DESC texDesc{};
            texDesc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
            texDesc.Width = TexW;
            texDesc.Height = TexH;
            texDesc.DepthOrArraySize = 1;
            texDesc.MipLevels = 1;
            texDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
            texDesc.SampleDesc.Count = 1;
            texDesc.Layout = D3D12_TEXTURE_LAYOUT_UNKNOWN;
            ThrowIfFailed(device->CreateCommittedResource(
                              &heapProps, D3D12_HEAP_FLAG_NONE, &texDesc,
                              D3D12_RESOURCE_STATE_COPY_DEST, nullptr,
                              IID_PPV_ARGS(&texture)),
                          "Create texture failed");

            // SRV Heap (シェーダから見える箱) と SRV (読み取り用の目印)
            D3D12_DESCRIPTOR_HEAP_DESC srvHeapDesc{};
            srvHeapDesc.NumDescriptors = 1;
            srvHeapDesc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;
            srvHeapDesc.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
            ThrowIfFailed(device->CreateDescriptorHeap(
                              &srvHeapDesc, IID_PPV_ARGS(&srvHeap)),
                          "Create SRV heap failed");
            D3D12_SHADER_RESOURCE_VIEW_DESC srvDesc{};
            srvDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
            srvDesc.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
            srvDesc.Shader4ComponentMapping =
                D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
            srvDesc.Texture2D.MipLevels = 1;
            device->CreateShaderResourceView(
                texture.Get(), &srvDesc,
                srvHeap->GetCPUDescriptorHandleForHeapStart());

            // アップロード用バッファに画素を詰める (行ごとにピッチが違うため1行ずつ)
            D3D12_PLACED_SUBRESOURCE_FOOTPRINT footprint{};
            UINT numRows = 0;
            UINT64 rowSize = 0, totalBytes = 0;
            device->GetCopyableFootprints(&texDesc, 0, 1, 0, &footprint,
                                          &numRows, &rowSize, &totalBytes);
            ComPtr<ID3D12Resource> uploadBuffer;
            D3D12_HEAP_PROPERTIES upHeap{};
            upHeap.Type = D3D12_HEAP_TYPE_UPLOAD;
            upHeap.CPUPageProperty = D3D12_CPU_PAGE_PROPERTY_UNKNOWN;
            upHeap.MemoryPoolPreference = D3D12_MEMORY_POOL_UNKNOWN;
            upHeap.CreationNodeMask = 1;
            upHeap.VisibleNodeMask = 1;
            D3D12_RESOURCE_DESC bufDesc{};
            bufDesc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
            bufDesc.Width = totalBytes;
            bufDesc.Height = 1;
            bufDesc.DepthOrArraySize = 1;
            bufDesc.MipLevels = 1;
            bufDesc.Format = DXGI_FORMAT_UNKNOWN;
            bufDesc.SampleDesc.Count = 1;
            bufDesc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
            ThrowIfFailed(device->CreateCommittedResource(
                              &upHeap, D3D12_HEAP_FLAG_NONE, &bufDesc,
                              D3D12_RESOURCE_STATE_GENERIC_READ, nullptr,
                              IID_PPV_ARGS(&uploadBuffer)),
                          "Create texture upload buffer failed");
            std::uint8_t* mapped = nullptr;
            D3D12_RANGE range{0, 0};
            ThrowIfFailed(uploadBuffer->Map(0, &range, (void**)&mapped),
                          "Texture upload Map failed");
            for (UINT y = 0; y < TexH; ++y) {
                std::memcpy(mapped + y * footprint.Footprint.RowPitch,
                            pixels.data() + y * TexW, TexW * 4);
            }
            uploadBuffer->Unmap(0, nullptr);

            // コピー命令を記録して1回だけ実行し、終わるまで待つ
            ThrowIfFailed(allocators[frameIndex]->Reset(), "Upload Allocator Reset failed");
            ThrowIfFailed(commandList->Reset(allocators[frameIndex].Get(), nullptr),
                          "Upload List Reset failed");
            D3D12_TEXTURE_COPY_LOCATION dst{};
            dst.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
            dst.pResource = texture.Get();
            dst.SubresourceIndex = 0;
            D3D12_TEXTURE_COPY_LOCATION src{};
            src.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
            src.pResource = uploadBuffer.Get();
            src.PlacedFootprint = footprint;
            commandList->CopyTextureRegion(&dst, 0, 0, 0, &src, nullptr);
            D3D12_RESOURCE_BARRIER texBarrier{};
            texBarrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
            texBarrier.Transition.pResource = texture.Get();
            texBarrier.Transition.Subresource =
                D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
            texBarrier.Transition.StateBefore = D3D12_RESOURCE_STATE_COPY_DEST;
            texBarrier.Transition.StateAfter =
                D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
            commandList->ResourceBarrier(1, &texBarrier);
            ThrowIfFailed(commandList->Close(), "Upload List Close failed");
            ID3D12CommandList* uploadLists[] = {commandList.Get()};
            queue->ExecuteCommandLists(1, uploadLists);
            waitForGpu();
            // uploadBuffer はここでスコープを抜けるが、waitForGpu済みなので安全
        }

        // カメラの状態: 周回の角度 / 中心からの距離 / 前フレームの時刻
        float camYaw = 0.0f;
        float camDist = 3.5f;
        float prevElapsed = 0.0f;

        // --- 描画ループ ---
        auto startTime = std::chrono::steady_clock::now();
        bool running = true;
        MSG msg{};
        while (running) {
            while (PeekMessage(&msg, nullptr, 0, 0, PM_REMOVE)) {
                if (msg.message == WM_QUIT) { running = false; break; }
                TranslateMessage(&msg);
                DispatchMessage(&msg);
            }
            if (!running) break;

            // 定数バッファ更新: 経過時間から回転行列を作って書く
            {
                float elapsed = std::chrono::duration<float>(
                    std::chrono::steady_clock::now() - startTime).count();
                float dt = elapsed - prevElapsed;
                prevElapsed = elapsed;

                // カメラ操作: 左右 = 中心の周りを回る, 上下 = 近づく / 離れる
                if (GetAsyncKeyState(VK_LEFT) & 0x8000) camYaw -= 1.8f * dt;
                if (GetAsyncKeyState(VK_RIGHT) & 0x8000) camYaw += 1.8f * dt;
                if (GetAsyncKeyState(VK_UP) & 0x8000) camDist -= 2.0f * dt;
                if (GetAsyncKeyState(VK_DOWN) & 0x8000) camDist += 2.0f * dt;
                camDist = std::clamp(camDist, 2.0f, 6.0f);

                // ビュー行列: カメラ位置から中心 (0,0,0) を見る
                XMVECTOR eye = XMVectorSet(std::sin(camYaw) * camDist, 1.2f,
                                           -std::cos(camYaw) * camDist, 0.0f);
                XMMATRIX view = XMMatrixLookAtLH(
                    eye, XMVectorSet(0.0f, 0.0f, 0.0f, 0.0f),
                    XMVectorSet(0.0f, 1.0f, 0.0f, 0.0f));

                float aspect = (float)Width / (float)Height;
                // 立方体ごとの設定: 横位置 / 回転の速さ (マイナスは逆回転) / 大きさ
                const float offsetX[2] = {-0.95f, 0.95f};
                const float speed[2] = {1.5f, -1.0f};
                const float scale[2] = {1.0f, 0.7f};
                for (int i = 0; i < 2; ++i) {
                    float a = elapsed * speed[i];
                    // 左から順に適用される: 大きさ -> 回転 -> 移動 -> 透視投影
                    XMMATRIX model = XMMatrixScaling(scale[i], scale[i], scale[i]) *
                                     XMMatrixRotationX(a * 0.7f) *
                                     XMMatrixRotationY(a);
                    // モデル (位置込み) -> ビュー (カメラ) -> 透視投影
                    XMMATRIX m = model *
                                 XMMatrixTranslation(offsetX[i], 0.0f, 0.0f) *
                                 view *
                                 XMMatrixPerspectiveFovLH(XM_PIDIV4, aspect, 0.1f, 10.0f);
                    ConstantBufferData cb{};
                    XMStoreFloat4x4(&cb.mvp, XMMatrixTranspose(m)); // HLSLは列優先なので転置して渡す
                    XMStoreFloat4x4(&cb.model, XMMatrixTranspose(model));
                    XMStoreFloat3(&cb.lightDir,
                                  XMVector3Normalize(XMVectorSet(0.5f, 1.0f, 0.3f, 0.0f)));
                    // バッファの中の i 番目の部屋へ書く
                    std::memcpy((std::uint8_t*)cbMapped + (size_t)i * cbSize,
                                &cb, sizeof(cb));
                }
            }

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

            D3D12_CPU_DESCRIPTOR_HANDLE dsvHandle =
                dsvHeap->GetCPUDescriptorHandleForHeapStart();
            commandList->OMSetRenderTargets(1, &rtvHandle, FALSE, &dsvHandle);
            const float clearColor[] = {0.0f, 0.1f, 0.3f, 1.0f}; // 紺色
            commandList->ClearRenderTargetView(rtvHandle, clearColor, 0, nullptr);
            commandList->ClearDepthStencilView(
                dsvHandle, D3D12_CLEAR_FLAG_DEPTH, 1.0f, 0, 0, nullptr);

            commandList->SetGraphicsRootSignature(rootSignature.Get());
            ID3D12DescriptorHeap* heaps[] = {srvHeap.Get()};
            commandList->SetDescriptorHeaps(1, heaps);
            commandList->SetGraphicsRootDescriptorTable(
                1, srvHeap->GetGPUDescriptorHandleForHeapStart()); // スロット1 = t0
            commandList->SetPipelineState(pso.Get());
            commandList->RSSetViewports(1, &viewport);
            commandList->RSSetScissorRects(1, &scissor);
            commandList->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
            commandList->IASetVertexBuffers(0, 1, &vbView);
            commandList->IASetIndexBuffer(&ibView);
            for (int i = 0; i < 2; ++i) {
                // 定数バッファの i 番目の部屋を b0 にセットして描く
                commandList->SetGraphicsRootConstantBufferView(
                    0, constantBuffer->GetGPUVirtualAddress() + (size_t)i * cbSize);
                commandList->DrawIndexedInstanced(36, 1, 0, 0, 0); // 三角形12枚
            }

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
