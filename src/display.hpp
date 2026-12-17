#pragma once
#include "gpu.hpp"
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <wrl/client.h>
#include <dxgi1_4.h>
#include <d3d12.h>
using Microsoft::WRL::ComPtr;
inline void dxCheck(HRESULT hr){
    if(FAILED(hr))throw runtime_error("D3D12 error "+to_string(uint32_t(hr)));
}
class Display {
    HWND window{};
    ComPtr<ID3D12Device> device;
    ComPtr<ID3D12CommandQueue> queue;
    ComPtr<IDXGISwapChain3> swap;
    ComPtr<ID3D12CommandAllocator> allocator;
    ComPtr<ID3D12GraphicsCommandList> cmd;
    ComPtr<ID3D12Resource> upload;
    ComPtr<ID3D12Fence> fence;
    UINT64 sequence=0;
    U w=0,h=0,pitch=0;
    static LRESULT CALLBACK events(HWND hwnd,UINT msg,WPARAM a,LPARAM b){
        if(msg==WM_CLOSE||(msg==WM_KEYDOWN&&a==VK_ESCAPE)){PostQuitMessage(0);return 0;}
        return DefWindowProcW(hwnd,msg,a,b);
    }
public:
    void open(U width,U height,const Adapter& primary){
        w=width;h=height;pitch=(4*w+255)&~255u;
        WNDCLASSW wc{};wc.hInstance=GetModuleHandleW(nullptr);wc.lpszClassName=L"OpenSLI_Orbit";
        wc.lpfnWndProc=events;wc.hCursor=LoadCursorW(nullptr,MAKEINTRESOURCEW(32512));
        if(!RegisterClassW(&wc))throw runtime_error("Window class failed");
        int displayW=min(1280,GetSystemMetrics(SM_CXSCREEN)*4/5);
        window=CreateWindowW(wc.lpszClassName,L"OpenSLI   /   Orbit     ·     Esc to close",
            WS_OVERLAPPEDWINDOW,CW_USEDEFAULT,CW_USEDEFAULT,displayW,displayW*9/16,
            nullptr,nullptr,wc.hInstance,nullptr);
        if(!window)throw runtime_error("Window creation failed");
        ComPtr<IDXGIFactory4> fac;dxCheck(CreateDXGIFactory1(IID_PPV_ARGS(&fac)));
        ComPtr<IDXGIAdapter1> chosen;
        if(!primary.id.deviceLUIDValid)throw runtime_error("Cannot match Vulkan and DXGI adapter LUIDs");
        LUID luid{};memcpy(&luid,primary.id.deviceLUID,sizeof(luid));
        dxCheck(fac->EnumAdapterByLuid(luid,IID_PPV_ARGS(&chosen)));
        dxCheck(D3D12CreateDevice(chosen.Get(),D3D_FEATURE_LEVEL_11_0,IID_PPV_ARGS(&device)));
        D3D12_COMMAND_QUEUE_DESC desc{};desc.Type=D3D12_COMMAND_LIST_TYPE_DIRECT;
        dxCheck(device->CreateCommandQueue(&desc,IID_PPV_ARGS(&queue)));
        DXGI_SWAP_CHAIN_DESC1 sc{};sc.Width=w;sc.Height=h;
        sc.Format=DXGI_FORMAT_R8G8B8A8_UNORM;sc.BufferCount=2;
        sc.SampleDesc.Count=1;sc.BufferUsage=DXGI_USAGE_RENDER_TARGET_OUTPUT;
        sc.SwapEffect=DXGI_SWAP_EFFECT_FLIP_DISCARD;
        ComPtr<IDXGISwapChain1> s;
        dxCheck(fac->CreateSwapChainForHwnd(queue.Get(),window,&sc,nullptr,nullptr,&s));
        dxCheck(s.As(&swap));
        dxCheck(device->CreateCommandAllocator(desc.Type,IID_PPV_ARGS(&allocator)));
        dxCheck(device->CreateCommandList(0,desc.Type,allocator.Get(),nullptr,IID_PPV_ARGS(&cmd)));
        dxCheck(cmd->Close());
        D3D12_HEAP_PROPERTIES props{};props.Type=D3D12_HEAP_TYPE_UPLOAD;
        props.CreationNodeMask=props.VisibleNodeMask=1;
        D3D12_RESOURCE_DESC buf{};buf.Dimension=D3D12_RESOURCE_DIMENSION_BUFFER;
        buf.Width=UINT64(pitch)*h;buf.Height=1;buf.DepthOrArraySize=1;buf.MipLevels=1;
        buf.SampleDesc.Count=1;buf.Layout=D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
        dxCheck(device->CreateCommittedResource(&props,D3D12_HEAP_FLAG_NONE,&buf,
            D3D12_RESOURCE_STATE_GENERIC_READ,nullptr,IID_PPV_ARGS(&upload)));
        dxCheck(device->CreateFence(0,D3D12_FENCE_FLAG_NONE,IID_PPV_ARGS(&fence)));
        ShowWindow(window,SW_SHOW);
    }
    bool show(const Pixels& frame){
        MSG m{};
        while(PeekMessageW(&m,nullptr,0,0,PM_REMOVE)){
            if(m.message==WM_QUIT)return false;
            TranslateMessage(&m);DispatchMessageW(&m);
        }
        if(frame.size()!=size_t(w)*h)throw runtime_error("Presentation size mismatch");
        void* data=nullptr;D3D12_RANGE noRead{0,0};dxCheck(upload->Map(0,&noRead,&data));
        for(U j=0;j<h;j++)memcpy((char*)data+j*pitch,frame.data()+j*w,4*w);
        upload->Unmap(0,nullptr);
        ComPtr<ID3D12Resource> back;
        dxCheck(swap->GetBuffer(swap->GetCurrentBackBufferIndex(),IID_PPV_ARGS(&back)));
        dxCheck(allocator->Reset());dxCheck(cmd->Reset(allocator.Get(),nullptr));
        D3D12_RESOURCE_BARRIER b{};b.Type=D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        b.Transition.pResource=back.Get();b.Transition.StateBefore=D3D12_RESOURCE_STATE_PRESENT;
        b.Transition.StateAfter=D3D12_RESOURCE_STATE_COPY_DEST;
        cmd->ResourceBarrier(1,&b);
        D3D12_TEXTURE_COPY_LOCATION src{},dst{};src.pResource=upload.Get();
        src.Type=D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
        src.PlacedFootprint.Footprint={DXGI_FORMAT_R8G8B8A8_UNORM,w,h,1,pitch};
        dst.pResource=back.Get();dst.Type=D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        cmd->CopyTextureRegion(&dst,0,0,0,&src,nullptr);
        std::swap(b.Transition.StateBefore,b.Transition.StateAfter);
        cmd->ResourceBarrier(1,&b);dxCheck(cmd->Close());
        ID3D12CommandList* list[]={cmd.Get()};queue->ExecuteCommandLists(1,list);
        dxCheck(queue->Signal(fence.Get(),++sequence));
        dxCheck(fence->SetEventOnCompletion(sequence,nullptr));
        dxCheck(swap->Present(1,0));
        return true;
    }
    ~Display(){if(window)DestroyWindow(window);}
};
#else
struct Display{
    void open(U,U,const Adapter&){throw runtime_error("D3D12 window requires Windows. Use --pipe with ffplay on Linux.");}
    bool show(const Pixels&){return false;}
};
#endif
