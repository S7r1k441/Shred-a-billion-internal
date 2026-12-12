// Overlay for D3D11 *and* D3D12 (the game picks D3D12 on newer GPUs and falls back to D3D11 on older ones).
// MinHook on IDXGISwapChain::Present / Present1 / ResizeBuffers, plus ID3D12CommandQueue::ExecuteCommandLists
// to learn the game's direct queue. Vtables come from dummy devices.
#include "dx11_hook.h"
#include "game.h"
#include "log.h"
#include "menu.h"
#include <Windows.h>
#include <d3d11.h>
#include <d3d12.h>
#include <dxgi1_4.h>
#include <MinHook.h>
#include <atomic>
#include <vector>
#include "imgui.h"
#include "imgui_impl_dx11.h"
#include "imgui_impl_dx12.h"
#include "imgui_impl_win32.h"

extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam);

namespace
{
    using Present_t = HRESULT(__stdcall*)(IDXGISwapChain*, UINT, UINT);
    using Present1_t = HRESULT(__stdcall*)(IDXGISwapChain1*, UINT, UINT, const DXGI_PRESENT_PARAMETERS*);
    using Resize_t = HRESULT(__stdcall*)(IDXGISwapChain*, UINT, UINT, UINT, DXGI_FORMAT, UINT);
    using Execute_t = void(__stdcall*)(ID3D12CommandQueue*, UINT, ID3D12CommandList* const*);
    Present_t oPresent = nullptr;
    Present1_t oPresent1 = nullptr;
    Resize_t oResize = nullptr;
    Execute_t oExecute = nullptr;

    enum class Api { None, D3D11, D3D12, Failed };
    Api g_api = Api::None;
    HWND g_hwnd = nullptr;
    WNDPROC g_origWndProc = nullptr;
    std::atomic<bool> g_menuOpen{ false };
    std::atomic<bool> g_inPresent{ false };

    // ---- D3D11
    ID3D11Device* g_dev11 = nullptr;
    ID3D11DeviceContext* g_ctx11 = nullptr;
    ID3D11RenderTargetView* g_rtv11 = nullptr;

    // ---- D3D12
    ID3D12Device* g_dev12 = nullptr;
    std::atomic<ID3D12CommandQueue*> g_queue{ nullptr };
    ID3D12DescriptorHeap* g_rtvHeap = nullptr;
    ID3D12DescriptorHeap* g_srvHeap = nullptr;
    ID3D12GraphicsCommandList* g_list = nullptr;
    ID3D12Fence* g_fence = nullptr;
    HANDLE g_fenceEvent = nullptr;
    UINT64 g_fenceValue = 0;
    struct Frame { ID3D12CommandAllocator* alloc = nullptr; ID3D12Resource* back = nullptr; D3D12_CPU_DESCRIPTOR_HANDLE rtv{}; UINT64 fence = 0; };
    std::vector<Frame> g_frames;
    DXGI_FORMAT g_fmt12 = DXGI_FORMAT_R8G8B8A8_UNORM;
    bool g_imgui12Ready = false;
    bool g_loggedNoQueue = false;

    template <typename T> void SafeRelease(T*& p) { if (p) { p->Release(); p = nullptr; } }

    bool IsInputMsg(UINT msg)
    {
        return (msg >= WM_MOUSEFIRST && msg <= WM_MOUSELAST) || (msg >= WM_KEYFIRST && msg <= WM_KEYLAST) || msg == WM_INPUT || msg == WM_CHAR;
    }

    LRESULT CALLBACK HookedWndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
    {
        if (g_menuOpen && ImGui::GetCurrentContext())
        {
            ImGui_ImplWin32_WndProcHandler(hwnd, msg, wp, lp);
            if (IsInputMsg(msg))
                return msg == WM_INPUT ? DefWindowProcW(hwnd, msg, wp, lp) : 0;   // keep it from the game
        }
        return CallWindowProcW(g_origWndProc, hwnd, msg, wp, lp);
    }

    // Insert or F8 (laptops often have no Insert key). Polled so it works whatever the game does with messages.
    void PollHotkey()
    {
        static bool prev = false;
        bool down = ((GetAsyncKeyState(VK_INSERT) | GetAsyncKeyState(VK_F8)) & 0x8000) != 0;
        if (down && !prev && GetForegroundWindow() == g_hwnd)
        {
            g_menuOpen = !g_menuOpen;
            game::Cfg().menuOpen = g_menuOpen;
        }
        prev = down;
    }

    void CommonImGuiInit(IDXGISwapChain* sc)
    {
        DXGI_SWAP_CHAIN_DESC desc{};
        sc->GetDesc(&desc);
        g_hwnd = desc.OutputWindow;
        IMGUI_CHECKVERSION();
        ImGui::CreateContext();
        ImGuiIO& io = ImGui::GetIO();
        io.IniFilename = nullptr;
        io.ConfigFlags |= ImGuiConfigFlags_NoMouseCursorChange;
        menu::Style();
        ImGui_ImplWin32_Init(g_hwnd);
        g_origWndProc = reinterpret_cast<WNDPROC>(SetWindowLongPtrW(g_hwnd, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(HookedWndProc)));
    }

    void DrawUi()
    {
        ImGui::GetIO().MouseDrawCursor = g_menuOpen;
        menu::DrawEsp();
        if (g_menuOpen) menu::Render();
        menu::RenderAlways(g_menuOpen);
    }

    // ------------------------------------------------------------------ D3D11
    void CreateRTV11(IDXGISwapChain* sc)
    {
        ID3D11Texture2D* back = nullptr;
        if (SUCCEEDED(sc->GetBuffer(0, __uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&back))) && back)
        {
            g_dev11->CreateRenderTargetView(back, nullptr, &g_rtv11);
            back->Release();
        }
    }

    void Render11(IDXGISwapChain* sc)
    {
        if (!g_rtv11) CreateRTV11(sc);
        ImGui_ImplDX11_NewFrame();
        ImGui_ImplWin32_NewFrame();
        ImGui::NewFrame();
        DrawUi();
        ImGui::Render();
        if (g_rtv11)
        {
            g_ctx11->OMSetRenderTargets(1, &g_rtv11, nullptr);
            ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());
        }
    }

    // ------------------------------------------------------------------ D3D12
    void WaitGpu()
    {
        if (!g_fence || !g_queue) return;
        if (g_fence->GetCompletedValue() < g_fenceValue)
        {
            g_fence->SetEventOnCompletion(g_fenceValue, g_fenceEvent);
            WaitForSingleObject(g_fenceEvent, 2000);
        }
    }

    void ReleaseFrames12()
    {
        WaitGpu();
        for (auto& f : g_frames) { SafeRelease(f.back); SafeRelease(f.alloc); }
        g_frames.clear();
        SafeRelease(g_list);
        SafeRelease(g_rtvHeap);
    }

    bool CreateFrames12(IDXGISwapChain* sc)
    {
        DXGI_SWAP_CHAIN_DESC desc{};
        sc->GetDesc(&desc);
        UINT n = desc.BufferCount;
        if (n == 0 || n > 16) return false;
        g_fmt12 = desc.BufferDesc.Format;

        D3D12_DESCRIPTOR_HEAP_DESC hd{};
        hd.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
        hd.NumDescriptors = n;
        if (FAILED(g_dev12->CreateDescriptorHeap(&hd, IID_PPV_ARGS(&g_rtvHeap)))) return false;
        UINT inc = g_dev12->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
        D3D12_CPU_DESCRIPTOR_HANDLE h = g_rtvHeap->GetCPUDescriptorHandleForHeapStart();

        g_frames.resize(n);
        for (UINT i = 0; i < n; ++i)
        {
            Frame& f = g_frames[i];
            if (FAILED(g_dev12->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&f.alloc)))) return false;
            if (FAILED(sc->GetBuffer(i, IID_PPV_ARGS(&f.back)))) return false;
            f.rtv = h;
            g_dev12->CreateRenderTargetView(f.back, nullptr, f.rtv);
            h.ptr += inc;
        }
        if (FAILED(g_dev12->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, g_frames[0].alloc, nullptr, IID_PPV_ARGS(&g_list)))) return false;
        g_list->Close();
        return true;
    }

    bool InitImGui12(IDXGISwapChain* sc)
    {
        D3D12_DESCRIPTOR_HEAP_DESC sd{};
        sd.Type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;
        sd.NumDescriptors = 1;
        sd.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
        if (FAILED(g_dev12->CreateDescriptorHeap(&sd, IID_PPV_ARGS(&g_srvHeap)))) return false;
        if (FAILED(g_dev12->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&g_fence)))) return false;
        g_fenceEvent = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        if (!CreateFrames12(sc)) return false;
        ImGui_ImplDX12_Init(g_dev12, (int)g_frames.size(), g_fmt12, g_srvHeap,
                            g_srvHeap->GetCPUDescriptorHandleForHeapStart(), g_srvHeap->GetGPUDescriptorHandleForHeapStart());
        return true;
    }

    void Render12(IDXGISwapChain* sc)
    {
        ID3D12CommandQueue* queue = g_queue.load();
        if (!queue)
        {
            if (!g_loggedNoQueue) { g_loggedNoQueue = true; logs::Write("overlay: D3D12 waiting for the game's command queue..."); }
            return;
        }
        if (!g_imgui12Ready)
        {
            g_imgui12Ready = InitImGui12(sc);
            logs::Write("overlay: D3D12 renderer %s (%zu back buffers, format %d)", g_imgui12Ready ? "ready" : "FAILED", g_frames.size(), (int)g_fmt12);
            if (!g_imgui12Ready) { g_api = Api::Failed; return; }
        }
        if (g_frames.empty() && !CreateFrames12(sc)) return;

        IDXGISwapChain3* sc3 = nullptr;
        if (FAILED(sc->QueryInterface(IID_PPV_ARGS(&sc3)))) return;
        UINT idx = sc3->GetCurrentBackBufferIndex();
        sc3->Release();
        if (idx >= g_frames.size()) return;
        Frame& f = g_frames[idx];

        if (g_fence->GetCompletedValue() < f.fence)
        {
            g_fence->SetEventOnCompletion(f.fence, g_fenceEvent);
            WaitForSingleObject(g_fenceEvent, 1000);
        }

        ImGui_ImplDX12_NewFrame();
        ImGui_ImplWin32_NewFrame();
        ImGui::NewFrame();
        DrawUi();
        ImGui::Render();

        f.alloc->Reset();
        g_list->Reset(f.alloc, nullptr);
        D3D12_RESOURCE_BARRIER b{};
        b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        b.Transition.pResource = f.back;
        b.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
        b.Transition.StateBefore = D3D12_RESOURCE_STATE_PRESENT;
        b.Transition.StateAfter = D3D12_RESOURCE_STATE_RENDER_TARGET;
        g_list->ResourceBarrier(1, &b);
        g_list->OMSetRenderTargets(1, &f.rtv, FALSE, nullptr);
        g_list->SetDescriptorHeaps(1, &g_srvHeap);
        ImGui_ImplDX12_RenderDrawData(ImGui::GetDrawData(), g_list);
        b.Transition.StateBefore = D3D12_RESOURCE_STATE_RENDER_TARGET;
        b.Transition.StateAfter = D3D12_RESOURCE_STATE_PRESENT;
        g_list->ResourceBarrier(1, &b);
        g_list->Close();
        ID3D12CommandList* lists[] = { g_list };
        oExecute(queue, 1, lists);
        queue->Signal(g_fence, ++g_fenceValue);
        f.fence = g_fenceValue;
    }

    // ------------------------------------------------------------------ shared Present path
    void OnPresent(IDXGISwapChain* sc)
    {
        if (g_api == Api::Failed) return;
        if (g_api == Api::None)
        {
            if (SUCCEEDED(sc->GetDevice(__uuidof(ID3D11Device), reinterpret_cast<void**>(&g_dev11))) && g_dev11)
            {
                g_dev11->GetImmediateContext(&g_ctx11);
                CommonImGuiInit(sc);
                ImGui_ImplDX11_Init(g_dev11, g_ctx11);
                CreateRTV11(sc);
                g_api = Api::D3D11;
                logs::Write("overlay: D3D11 ready, window %p. Press Insert or F8 for the menu.", g_hwnd);
            }
            else if (SUCCEEDED(sc->GetDevice(__uuidof(ID3D12Device), reinterpret_cast<void**>(&g_dev12))) && g_dev12)
            {
                CommonImGuiInit(sc);
                g_api = Api::D3D12;
                logs::Write("overlay: D3D12 swap chain, window %p. Press Insert or F8 for the menu.", g_hwnd);
            }
            else
            {
                g_api = Api::Failed;
                logs::Write("overlay: swap chain is neither D3D11 nor D3D12; no menu possible");
                return;
            }
        }
        PollHotkey();
        if (g_api == Api::D3D11) Render11(sc);
        else if (g_api == Api::D3D12) Render12(sc);
    }

    HRESULT __stdcall hkPresent(IDXGISwapChain* sc, UINT sync, UINT flags)
    {
        if (!g_inPresent.exchange(true))   // Present1 may call Present internally: draw once
        {
            if (!(flags & DXGI_PRESENT_TEST)) OnPresent(sc);
            HRESULT hr = oPresent(sc, sync, flags);
            g_inPresent = false;
            return hr;
        }
        return oPresent(sc, sync, flags);
    }

    HRESULT __stdcall hkPresent1(IDXGISwapChain1* sc, UINT sync, UINT flags, const DXGI_PRESENT_PARAMETERS* params)
    {
        if (!g_inPresent.exchange(true))
        {
            if (!(flags & DXGI_PRESENT_TEST)) OnPresent(sc);
            HRESULT hr = oPresent1(sc, sync, flags, params);
            g_inPresent = false;
            return hr;
        }
        return oPresent1(sc, sync, flags, params);
    }

    // Second set, used only if DXGI hands D3D12 swap chains a different vtable.
    Present_t oPresentB = nullptr;
    Present1_t oPresent1B = nullptr;
    HRESULT __stdcall hkPresentB(IDXGISwapChain* sc, UINT sync, UINT flags)
    {
        if (!g_inPresent.exchange(true))
        {
            if (!(flags & DXGI_PRESENT_TEST)) OnPresent(sc);
            HRESULT hr = oPresentB(sc, sync, flags);
            g_inPresent = false;
            return hr;
        }
        return oPresentB(sc, sync, flags);
    }
    HRESULT __stdcall hkPresent1B(IDXGISwapChain1* sc, UINT sync, UINT flags, const DXGI_PRESENT_PARAMETERS* params)
    {
        if (!g_inPresent.exchange(true))
        {
            if (!(flags & DXGI_PRESENT_TEST)) OnPresent(sc);
            HRESULT hr = oPresent1B(sc, sync, flags, params);
            g_inPresent = false;
            return hr;
        }
        return oPresent1B(sc, sync, flags, params);
    }

    HRESULT __stdcall hkResize(IDXGISwapChain* sc, UINT count, UINT w, UINT h, DXGI_FORMAT fmt, UINT flags)
    {
        if (g_api == Api::D3D11)
        {
            SafeRelease(g_rtv11);
            ImGui_ImplDX11_InvalidateDeviceObjects();
        }
        else if (g_api == Api::D3D12 && g_imgui12Ready)
            ReleaseFrames12();   // back buffer refs must be gone or ResizeBuffers fails
        HRESULT hr = oResize(sc, count, w, h, fmt, flags);
        if (g_api == Api::D3D11) { CreateRTV11(sc); ImGui_ImplDX11_CreateDeviceObjects(); }
        // D3D12 frames are recreated on the next Present
        return hr;
    }

    void __stdcall hkExecute(ID3D12CommandQueue* q, UINT n, ID3D12CommandList* const* lists)
    {
        if (!g_queue.load() && q->GetDesc().Type == D3D12_COMMAND_LIST_TYPE_DIRECT)
        {
            q->AddRef();
            g_queue = q;
        }
        oExecute(q, n, lists);
    }

    bool HookOne(void* target, void* detour, void** orig, const char* name)
    {
        MH_STATUS s = MH_CreateHook(target, detour, orig);
        if (s == MH_OK) s = MH_EnableHook(target);
        if (s != MH_OK) logs::Write("overlay: hook %s failed: %s", name, MH_StatusToString(s));
        return s == MH_OK;
    }
}

bool overlay::MenuOpen() { return g_menuOpen; }

bool overlay::Init()
{
    WNDCLASSEXW wc{ sizeof(wc) };
    wc.lpfnWndProc = DefWindowProcW;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = L"ShredTrainerDummy";
    RegisterClassExW(&wc);
    HWND hwnd = CreateWindowExW(0, wc.lpszClassName, L"", WS_OVERLAPPEDWINDOW, 0, 0, 100, 100, nullptr, nullptr, wc.hInstance, nullptr);

    void* present = nullptr; void* present1 = nullptr; void* resize = nullptr; void* execute = nullptr;

    // D3D11 dummy: swap chain vtable (shared by DXGI for both APIs)
    {
        DXGI_SWAP_CHAIN_DESC sd{};
        sd.BufferCount = 1;
        sd.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        sd.BufferDesc.Width = 100;
        sd.BufferDesc.Height = 100;
        sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
        sd.OutputWindow = hwnd;
        sd.SampleDesc.Count = 1;
        sd.Windowed = TRUE;
        sd.SwapEffect = DXGI_SWAP_EFFECT_DISCARD;
        IDXGISwapChain* sc = nullptr;
        ID3D11Device* dev = nullptr;
        ID3D11DeviceContext* ctx = nullptr;
        D3D_FEATURE_LEVEL fl;
        HRESULT hr = D3D11CreateDeviceAndSwapChain(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, &sd, &sc, &dev, &fl, &ctx);
        if (SUCCEEDED(hr))
        {
            void** vt = *reinterpret_cast<void***>(sc);
            present = vt[8];
            resize = vt[13];
            IDXGISwapChain1* sc1 = nullptr;
            if (SUCCEEDED(sc->QueryInterface(IID_PPV_ARGS(&sc1)))) { present1 = (*reinterpret_cast<void***>(sc1))[22]; sc1->Release(); }
            sc->Release(); dev->Release(); ctx->Release();
        }
        else logs::Write("overlay: dummy D3D11 device failed 0x%08lX", hr);
    }

    // D3D12 dummy: command queue vtable (+ its swap chain, in case DXGI uses a different one)
    void* present12 = nullptr; void* present1_12 = nullptr; void* resize12 = nullptr;
    {
        ID3D12Device* dev = nullptr;
        if (SUCCEEDED(D3D12CreateDevice(nullptr, D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&dev))))
        {
            D3D12_COMMAND_QUEUE_DESC qd{};
            qd.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
            ID3D12CommandQueue* q = nullptr;
            if (SUCCEEDED(dev->CreateCommandQueue(&qd, IID_PPV_ARGS(&q))))
            {
                execute = (*reinterpret_cast<void***>(q))[10];
                IDXGIFactory4* fac = nullptr;
                if (SUCCEEDED(CreateDXGIFactory1(IID_PPV_ARGS(&fac))))
                {
                    DXGI_SWAP_CHAIN_DESC1 d{};
                    d.Width = 100; d.Height = 100; d.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
                    d.BufferCount = 2; d.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
                    d.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD; d.SampleDesc.Count = 1;
                    IDXGISwapChain1* sc1 = nullptr;
                    if (SUCCEEDED(fac->CreateSwapChainForHwnd(q, hwnd, &d, nullptr, nullptr, &sc1)))
                    {
                        void** vt = *reinterpret_cast<void***>(sc1);
                        present12 = vt[8]; resize12 = vt[13]; present1_12 = vt[22];
                        sc1->Release();
                    }
                    fac->Release();
                }
                q->Release();
            }
            dev->Release();
        }
        else logs::Write("overlay: no D3D12 on this PC (fine if the game runs D3D11)");
    }

    DestroyWindow(hwnd);
    UnregisterClassW(wc.lpszClassName, wc.hInstance);

    MH_STATUS s = MH_Initialize();
    if (s != MH_OK && s != MH_ERROR_ALREADY_INITIALIZED) return false;

    if (!present) { present = present12; resize = resize12; present1 = present1_12; }
    bool ok = present && HookOne(present, reinterpret_cast<void*>(&hkPresent), reinterpret_cast<void**>(&oPresent), "Present");
    if (resize) HookOne(resize, reinterpret_cast<void*>(&hkResize), reinterpret_cast<void**>(&oResize), "ResizeBuffers");
    if (present1) HookOne(present1, reinterpret_cast<void*>(&hkPresent1), reinterpret_cast<void**>(&oPresent1), "Present1");
    if (execute) HookOne(execute, reinterpret_cast<void*>(&hkExecute), reinterpret_cast<void**>(&oExecute), "ExecuteCommandLists");
    if (present12 && present12 != present)
    {
        logs::Write("overlay: D3D12 swap chain Present differs (%p vs %p), hooking both", present12, present);
        HookOne(present12, reinterpret_cast<void*>(&hkPresentB), reinterpret_cast<void**>(&oPresentB), "Present (D3D12)");
    }
    if (present1_12 && present1_12 != present1)
        HookOne(present1_12, reinterpret_cast<void*>(&hkPresent1B), reinterpret_cast<void**>(&oPresent1B), "Present1 (D3D12)");
    logs::Write("overlay: hooks %s (Present %p, Present1 %p, Execute %p)", ok ? "on" : "FAILED", present, present1, execute);
    return ok;
}
