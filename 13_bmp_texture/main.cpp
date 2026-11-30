// DirectX 12 球体 + BMPファイルのテクスチャ + ライティング + 鏡面反射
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
#include <fstream>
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
        0, wc.lpszClassName, L"DirectX 12 BMP Texture",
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
    float4x4 world;
    float3 lightDir;  // 光源のある方向 (面から光へ向かう向き)
    float3 cameraPos; // カメラの位置 (ワールド座標)
};
Texture2D tex : register(t0);
SamplerState samp : register(s0);
struct PSInput {
    float4 position : SV_POSITION;
    float3 normal : NORMAL;
    float3 worldPos : TEXCOORD1;
    float2 uv : TEXCOORD;
};
PSInput VSMain(float3 position : POSITION, float3 normal : NORMAL,
               float2 uv : TEXCOORD) {
    PSInput result;
    result.position = mul(float4(position, 1.0f), mvp);
    result.normal = mul(normal, (float3x3)world); // 法線も回転に合わせる
    result.worldPos = mul(float4(position, 1.0f), world).xyz;
    result.uv = uv;
    return result;
}
float4 PSMain(PSInput input) : SV_TARGET {
    float3 n = normalize(input.normal);
    float diffuse = saturate(dot(n, lightDir)); // ランバート: 正面ほど明るい
    float brightness = 0.25f + 0.75f * diffuse; // 真っ暗にしない下限つき
    // 鏡面反射 (Blinn-Phong): 光と視線の中間ベクトルを使う
    float3 viewDir = normalize(cameraPos - input.worldPos);
    float3 halfVec = normalize(lightDir + viewDir);
    float spec = pow(saturate(dot(n, halfVec)), 32.0f) * 0.6f;
    return tex.Sample(samp, input.uv) * brightness + spec;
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
        // 球体 = 緯度・経度の格子で頂点を数式から作る
        // 法線は「中心から頂点への向き」そのもの (球ならでは)
        const int Slices = 32;  // 経度方向の分割
        const int Stacks = 16;  // 緯度方向の分割
        const float Radius = 0.8f;
        std::vector<Vertex> vertices;
        for (int s = 0; s <= Stacks; ++s) {
            float v = (float)s / Stacks;         // 0=北極, 1=南極
            float phi = v * XM_PI;               // 緯度の角度
            float y = std::cos(phi) * Radius;
            float r = std::sin(phi) * Radius;    // その緯度での円の半径
            for (int i = 0; i <= Slices; ++i) {
                float u = (float)i / Slices;
                float theta = u * XM_2PI;        // 経度の角度
                float x = r * std::cos(theta);
                float z = r * std::sin(theta);
                Vertex vert{};
                vert.position[0] = x;
                vert.position[1] = y;
                vert.position[2] = z;
                vert.normal[0] = x / Radius;     // 位置を半径で割る = 単位ベクトル
                vert.normal[1] = y / Radius;
                vert.normal[2] = z / Radius;
                vert.uv[0] = u;
                vert.uv[1] = v;
                vertices.push_back(vert);
            }
        }
        const UINT vbSize = (UINT)(vertices.size() * sizeof(Vertex));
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
            std::memcpy(data, vertices.data(), vbSize);
            vertexBuffer->Unmap(0, nullptr);
        }
        D3D12_VERTEX_BUFFER_VIEW vbView{};
        vbView.BufferLocation = vertexBuffer->GetGPUVirtualAddress();
        vbView.StrideInBytes = sizeof(Vertex);
        vbView.SizeInBytes = vbSize;

        // --- インデックスバッファ: 格子のマス目を三角形2枚ずつに ---
        std::vector<std::uint16_t> indices;
        for (int s = 0; s < Stacks; ++s) {
            for (int i = 0; i < Slices; ++i) {
                std::uint16_t a = (std::uint16_t)(s * (Slices + 1) + i);
                std::uint16_t b = (std::uint16_t)(a + Slices + 1);
                indices.push_back(a);
                indices.push_back(b);
                indices.push_back(b + 1);
                indices.push_back(a);
                indices.push_back(b + 1);
                indices.push_back(a + 1);
            }
        }
        const UINT indexCount = (UINT)indices.size();
        const UINT ibSize = (UINT)(indices.size() * sizeof(std::uint16_t));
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
            std::memcpy(data, indices.data(), ibSize);
            indexBuffer->Unmap(0, nullptr);
        }
        D3D12_INDEX_BUFFER_VIEW ibView{};
        ibView.BufferLocation = indexBuffer->GetGPUVirtualAddress();
        ibView.Format = DXGI_FORMAT_R16_UINT; // インデックスは uint16_t
        ibView.SizeInBytes = ibSize;

        // --- 定数バッファ: 回転行列1つ分 (256バイトに揃える決まり) ---
        struct ConstantBufferData {
            XMFLOAT4X4 mvp;
            XMFLOAT4X4 world;
            XMFLOAT3 lightDir;
            float pad = 0.0f;
            XMFLOAT3 cameraPos;
            float pad2 = 0.0f;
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
            resDesc.Width = cbSize;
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

        // --- テクスチャ: BMPファイル texture.bmp を読んでGPUへ送る ---
        UINT TexW = 0, TexH = 0;
        ComPtr<ID3D12Resource> texture;
        ComPtr<ID3D12DescriptorHeap> srvHeap;
        {
            // BMP読み込み: ヘッダを見て画素を取り出し、RGBAに並べ替える
            std::vector<std::uint32_t> pixels;
            {
                std::ifstream file("texture.bmp", std::ios::binary);
                if (!file) throw std::runtime_error(
                    "texture.bmp が開けません (main.cpp と同じフォルダに置いてください)");
                std::vector<std::uint8_t> bmp((std::istreambuf_iterator<char>(file)),
                                              std::istreambuf_iterator<char>());
                if (bmp.size() < 54 || bmp[0] != 'B' || bmp[1] != 'M')
                    throw std::runtime_error("texture.bmp: BMP形式ではありません");
                auto u32 = [&](size_t o) {
                    return (std::uint32_t)bmp[o] | ((std::uint32_t)bmp[o + 1] << 8) |
                           ((std::uint32_t)bmp[o + 2] << 16) | ((std::uint32_t)bmp[o + 3] << 24);
                };
                auto i32 = [&](size_t o) { return (std::int32_t)u32(o); };
                std::uint32_t dataOffset = u32(10);
                std::int32_t w = i32(18);
                std::int32_t h = i32(22);
                std::uint16_t bpp = (std::uint16_t)(bmp[28] | (bmp[29] << 8));
                if ((bpp != 24 && bpp != 32) || w <= 0 || h == 0)
                    throw std::runtime_error("texture.bmp: 24bit/32bit のBMPにしてください");
                bool bottomUp = h > 0; // 高さがマイナスなら上から並んでいる
                TexW = (UINT)w;
                TexH = (UINT)(bottomUp ? h : -h);
                std::uint32_t rowSize = ((TexW * bpp + 31) / 32) * 4; // 4バイト境界
                std::uint32_t bytesPerPixel = bpp / 8;
                pixels.resize((size_t)TexW * TexH);
                for (UINT y = 0; y < TexH; ++y) {
                    UINT srcY = bottomUp ? (TexH - 1 - y) : y; // 上の行から詰める
                    const std::uint8_t* row = bmp.data() + dataOffset + (size_t)srcY * rowSize;
                    for (UINT x = 0; x < TexW; ++x) {
                        const std::uint8_t* px = row + (size_t)x * bytesPerPixel;
                        std::uint32_t b = px[0], g = px[1], r = px[2]; // BMPはBGR順
                        std::uint32_t a = (bpp == 32) ? px[3] : 255;
                        pixels[(size_t)y * TexW + x] = r | (g << 8) | (b << 16) | (a << 24);
                    }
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
                float angle = elapsed * 1.5f; // 1.5 rad/s
                float aspect = (float)Width / (float)Height;
                // 左から順に適用される: 回転 -> 奥へ移動 -> 透視投影
                XMMATRIX model = XMMatrixRotationX(angle * 0.7f) *
                                 XMMatrixRotationY(angle);
                XMMATRIX world = model *
                                 XMMatrixTranslation(0.0f, 0.0f, 2.5f);
                XMMATRIX m = world *
                             XMMatrixPerspectiveFovLH(XM_PIDIV4, aspect, 0.1f, 10.0f);
                ConstantBufferData cb{};
                XMStoreFloat4x4(&cb.mvp, XMMatrixTranspose(m)); // HLSLは列優先なので転置して渡す
                XMStoreFloat4x4(&cb.world, XMMatrixTranspose(world));
                XMStoreFloat3(&cb.lightDir,
                              XMVector3Normalize(XMVectorSet(0.5f, 1.0f, 0.3f, 0.0f)));
                cb.cameraPos = {0.0f, 0.0f, 0.0f}; // カメラはワールド原点に固定
                std::memcpy(cbMapped, &cb, sizeof(cb));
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
            commandList->SetGraphicsRootConstantBufferView(
                0, constantBuffer->GetGPUVirtualAddress()); // スロット0 = b0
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
            commandList->DrawIndexedInstanced(indexCount, 1, 0, 0, 0); // 三角形 (indexCount/3) 枚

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
