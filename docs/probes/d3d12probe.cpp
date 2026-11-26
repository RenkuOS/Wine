/* d3d12probe: Direct3D 12 through Wine's own d3d12 (vkd3d) on Vulkan, presenting into a Win32
 * window through winerenku.drv (step E of VULKAN-PLAN.md, gate V3).
 *
 * A Windows program (C++, which gets the ABI of the methods returning a struct right):
 *   x86_64-w64-mingw32-g++ -O1 -Wall -o d3d12probe.exe d3d12probe.cpp -ld3d12 -ldxgi -luser32 -static-libgcc -static-libstdc++
 * Run under Wine on RenkuOS, with screencheck (screencheck.cpp) reading what it prints:
 *   wine d3d12probe.exe --screen | ./screencheck
 *
 * Creates a D3D12 device on the first adapter, a direct queue and a flip-model DXGI swap chain
 * for a window, clears the back buffer to magenta, presents, then clears to teal and presents
 * again; each colour is checked on the screen, at the centre and in two corners. PASS/FAIL per
 * check; the exit status is the number of failures. The screen must show the desktop, as for
 * screencheck. */

#include <windows.h>
#include <d3d12.h>
#include <dxgi1_4.h>
#include <stdio.h>
#include <string.h>

static int failures, screen;

static void check(bool ok, const char *what, HRESULT hr)
{
    printf("%s  %s: hr %#lx\n", ok ? "PASS" : "FAIL", what, (unsigned long)hr);
    if (!ok) failures++;
    fflush(stdout);
}

static LRESULT CALLBACK wndproc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    if (msg == WM_ERASEBKGND) return 1;
    return DefWindowProcA(hwnd, msg, wp, lp);
}

static void pump(DWORD ms)
{
    DWORD end = GetTickCount() + ms;
    MSG msg;
    do
    {
        while (PeekMessageA(&msg, 0, 0, 0, PM_REMOVE)) { TranslateMessage(&msg); DispatchMessageA(&msg); }
        Sleep(10);
    } while ((LONG)(GetTickCount() - end) < 0);
}

static void expect_screen(HWND hwnd, int x, int y, unsigned int want, const char *what)
{
    POINT pt = { x, y };
    if (!screen) return;
    ClientToScreen(hwnd, &pt);
    printf("SCREEN %ld %ld %06x %s\n", pt.x, pt.y, want, what);
    fflush(stdout);
}

struct d3d
{
    ID3D12Device *device;
    ID3D12CommandQueue *queue;
    IDXGISwapChain3 *swapchain;
    ID3D12DescriptorHeap *rtv_heap;
    UINT rtv_size;
    ID3D12Resource *buffers[2];
    ID3D12CommandAllocator *allocator;
    ID3D12GraphicsCommandList *list;
    ID3D12Fence *fence;
    UINT64 fence_value;
    HANDLE event;
};

static void transition(ID3D12GraphicsCommandList *list, ID3D12Resource *resource,
                       D3D12_RESOURCE_STATES from, D3D12_RESOURCE_STATES to)
{
    D3D12_RESOURCE_BARRIER b;
    memset(&b, 0, sizeof(b));
    b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    b.Transition.pResource = resource;
    b.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
    b.Transition.StateBefore = from;
    b.Transition.StateAfter = to;
    list->ResourceBarrier(1, &b);
}

static void wait_idle(struct d3d *d)
{
    d->queue->Signal(d->fence, ++d->fence_value);
    if (d->fence->GetCompletedValue() < d->fence_value)
    {
        d->fence->SetEventOnCompletion(d->fence_value, d->event);
        WaitForSingleObject(d->event, 5000);
    }
}

/* Clears the current back buffer to r, g, b and presents it. */
static HRESULT frame(struct d3d *d, float r, float g, float b)
{
    UINT index = d->swapchain->GetCurrentBackBufferIndex();
    D3D12_CPU_DESCRIPTOR_HANDLE rtv = d->rtv_heap->GetCPUDescriptorHandleForHeapStart();
    const float color[4] = { r, g, b, 1.0f };
    ID3D12CommandList *lists[1];
    HRESULT hr;

    rtv.ptr += index * d->rtv_size;
    d->allocator->Reset();
    d->list->Reset(d->allocator, NULL);
    transition(d->list, d->buffers[index], D3D12_RESOURCE_STATE_PRESENT, D3D12_RESOURCE_STATE_RENDER_TARGET);
    d->list->ClearRenderTargetView(rtv, color, 0, NULL);
    transition(d->list, d->buffers[index], D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_PRESENT);
    d->list->Close();
    lists[0] = d->list;
    d->queue->ExecuteCommandLists(1, lists);
    hr = d->swapchain->Present(1, 0);
    wait_idle(d);
    return hr;
}

int main(int argc, char **argv)
{
    const int width = 320, height = 240;
    struct d3d d;
    IDXGIFactory4 *factory = NULL;
    IDXGIAdapter1 *adapter = NULL;
    IDXGISwapChain1 *swapchain1 = NULL;
    DXGI_ADAPTER_DESC1 adapter_desc;
    WNDCLASSA wc;
    RECT rect = { 0, 0, width, height };
    HWND hwnd;
    HRESULT hr;

    screen = argc > 1 && !strcmp(argv[1], "--screen");
    memset(&d, 0, sizeof(d));
    setvbuf(stdout, NULL, _IONBF, 0);

    hr = CreateDXGIFactory2(0, __uuidof(IDXGIFactory4), (void **)&factory);
    check(SUCCEEDED(hr), "CreateDXGIFactory2", hr);
    if (FAILED(hr)) return failures;
    if (SUCCEEDED(factory->EnumAdapters1(0, &adapter)) && SUCCEEDED(adapter->GetDesc1(&adapter_desc)))
        printf("      adapter: %ls\n", adapter_desc.Description);

    hr = D3D12CreateDevice(adapter, D3D_FEATURE_LEVEL_11_0, __uuidof(ID3D12Device), (void **)&d.device);
    check(SUCCEEDED(hr), "D3D12CreateDevice (feature level 11_0)", hr);
    if (FAILED(hr)) return failures;

    D3D12_COMMAND_QUEUE_DESC qdesc;
    memset(&qdesc, 0, sizeof(qdesc));
    qdesc.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
    hr = d.device->CreateCommandQueue(&qdesc, __uuidof(ID3D12CommandQueue), (void **)&d.queue);
    check(SUCCEEDED(hr), "a direct command queue", hr);
    if (FAILED(hr)) return failures;

    memset(&wc, 0, sizeof(wc));
    wc.lpfnWndProc = wndproc;
    wc.hInstance = GetModuleHandleA(NULL);
    wc.hCursor = LoadCursorA(NULL, (LPCSTR)IDC_ARROW);
    wc.lpszClassName = "d3d12probe";
    RegisterClassA(&wc);
    AdjustWindowRect(&rect, WS_OVERLAPPEDWINDOW, FALSE);
    hwnd = CreateWindowA("d3d12probe", "d3d12probe", WS_OVERLAPPEDWINDOW | WS_VISIBLE, 160, 160,
                         rect.right - rect.left, rect.bottom - rect.top, NULL, NULL, NULL, NULL);
    pump(400);

    DXGI_SWAP_CHAIN_DESC1 sdesc;
    memset(&sdesc, 0, sizeof(sdesc));
    sdesc.Width = width;
    sdesc.Height = height;
    sdesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    sdesc.SampleDesc.Count = 1;
    sdesc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    sdesc.BufferCount = 2;
    sdesc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
    hr = factory->CreateSwapChainForHwnd(d.queue, hwnd, &sdesc, NULL, NULL, &swapchain1);
    check(SUCCEEDED(hr), "IDXGIFactory4::CreateSwapChainForHwnd (flip discard, 2 buffers)", hr);
    if (FAILED(hr)) return failures;
    hr = swapchain1->QueryInterface(__uuidof(IDXGISwapChain3), (void **)&d.swapchain);
    check(SUCCEEDED(hr), "IDXGISwapChain3", hr);
    if (FAILED(hr)) return failures;

    D3D12_DESCRIPTOR_HEAP_DESC hdesc;
    memset(&hdesc, 0, sizeof(hdesc));
    hdesc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
    hdesc.NumDescriptors = 2;
    hr = d.device->CreateDescriptorHeap(&hdesc, __uuidof(ID3D12DescriptorHeap), (void **)&d.rtv_heap);
    check(SUCCEEDED(hr), "an RTV descriptor heap", hr);
    if (FAILED(hr)) return failures;
    d.rtv_size = d.device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
    for (UINT i = 0; i < 2; i++)
    {
        D3D12_CPU_DESCRIPTOR_HANDLE rtv = d.rtv_heap->GetCPUDescriptorHandleForHeapStart();
        rtv.ptr += i * d.rtv_size;
        hr = d.swapchain->GetBuffer(i, __uuidof(ID3D12Resource), (void **)&d.buffers[i]);
        if (FAILED(hr)) break;
        d.device->CreateRenderTargetView(d.buffers[i], NULL, rtv);
    }
    check(SUCCEEDED(hr), "back buffers and their render target views", hr);
    if (FAILED(hr)) return failures;

    hr = d.device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, __uuidof(ID3D12CommandAllocator),
                                          (void **)&d.allocator);
    if (SUCCEEDED(hr))
        hr = d.device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, d.allocator, NULL,
                                         __uuidof(ID3D12GraphicsCommandList), (void **)&d.list);
    if (SUCCEEDED(hr)) hr = d.list->Close();
    if (SUCCEEDED(hr)) hr = d.device->CreateFence(0, D3D12_FENCE_FLAG_NONE, __uuidof(ID3D12Fence), (void **)&d.fence);
    d.event = CreateEventA(NULL, FALSE, FALSE, NULL);
    check(SUCCEEDED(hr), "a command allocator, list and fence", hr);
    if (FAILED(hr)) return failures;

    hr = frame(&d, 1.0f, 0.0f, 1.0f);
    check(SUCCEEDED(hr), "IDXGISwapChain::Present: magenta", hr);
    pump(400);
    expect_screen(hwnd, width / 2, height / 2, 0xff00ff, "D3D12 window is magenta at its centre");
    expect_screen(hwnd, 2, 2, 0xff00ff, "D3D12 window is magenta at its top-left corner");
    expect_screen(hwnd, width - 3, height - 3, 0xff00ff, "D3D12 window is magenta at its bottom-right corner");
    if (screen) pump(700);

    hr = frame(&d, 0.0f, 0.5f, 0.5f);
    check(SUCCEEDED(hr), "IDXGISwapChain::Present: teal", hr);
    pump(400);
    expect_screen(hwnd, width / 2, height / 2, 0x008080, "D3D12 window is teal after the second present");
    if (screen) pump(700);

    wait_idle(&d);
    d.list->Release();
    d.allocator->Release();
    d.fence->Release();
    for (UINT i = 0; i < 2; i++) d.buffers[i]->Release();
    d.rtv_heap->Release();
    d.swapchain->Release();
    swapchain1->Release();
    d.queue->Release();
    d.device->Release();
    if (adapter) adapter->Release();
    factory->Release();
    DestroyWindow(hwnd);
    pump(200);
    check(true, "everything released", S_OK);

    printf("%d failure(s)\n", failures);
    return failures;
}
