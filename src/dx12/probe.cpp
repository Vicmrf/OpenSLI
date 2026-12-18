#include "probe.hpp"
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#define NOMINMAX
#include <windows.h>
#include <d3d12.h>
#include <dxgi1_6.h>
#include <cstring>
#include <vector>

namespace opensli {
namespace {
void release(IUnknown* object) {
    if (object) object->Release();
}

std::string utf8_from_wide(const wchar_t* text) {
    if (!text) return {};
    const int bytes = WideCharToMultiByte(CP_UTF8, 0, text, -1, nullptr, 0, nullptr, nullptr);
    if (bytes <= 1) return {};
    std::string out(static_cast<size_t>(bytes - 1), '\0');
    WideCharToMultiByte(CP_UTF8, 0, text, -1, out.data(), bytes, nullptr, nullptr);
    return out;
}
}  // namespace

Dx12Probe probe_d3d12() {
    Dx12Probe result;
    IDXGIFactory1* factory = nullptr;
    if (FAILED(CreateDXGIFactory1(IID_PPV_ARGS(&factory)))) {
        result.error = "CreateDXGIFactory1 failed";
        return result;
    }
    IDXGIAdapter1* chosen = nullptr;
    ID3D12Device* device = nullptr;
    for (UINT index = 0;; ++index) {
        IDXGIAdapter1* adapter = nullptr;
        if (factory->EnumAdapters1(index, &adapter) == DXGI_ERROR_NOT_FOUND) break;
        DXGI_ADAPTER_DESC1 desc{};
        adapter->GetDesc1(&desc);
        const bool software = (desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) != 0;
        ID3D12Device* created = nullptr;
        const HRESULT hr = D3D12CreateDevice(adapter, D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&created));
        if (SUCCEEDED(hr) && !software) {
            release(device);
            release(chosen);
            chosen = adapter;
            device = created;
            result.hardware = true;
            result.name = utf8_from_wide(desc.Description);
            break;
        }
        if (SUCCEEDED(hr) && software && !device) {
            chosen = adapter;
            device = created;
            result.hardware = false;
            result.name = utf8_from_wide(desc.Description);
            continue;
        }
        release(created);
        release(adapter);
    }
    if (!device) {
        result.error = "no D3D12 device";
        release(factory);
        return result;
    }
    result.device_ok = true;
    ID3D12CommandQueue* queue = nullptr;
    ID3D12CommandAllocator* allocator = nullptr;
    ID3D12GraphicsCommandList* list = nullptr;
    ID3D12Resource* upload = nullptr;
    ID3D12Resource* gpu = nullptr;
    ID3D12Resource* readback = nullptr;
    ID3D12Fence* fence = nullptr;
    HANDLE event = nullptr;
    auto fail = [&](const char* message) {
        result.error = message;
        result.copy_ok = false;
    };
    D3D12_COMMAND_QUEUE_DESC queue_desc{};
    queue_desc.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
    if (FAILED(device->CreateCommandQueue(&queue_desc, IID_PPV_ARGS(&queue))) ||
        FAILED(device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&allocator))) ||
        FAILED(device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, allocator, nullptr, IID_PPV_ARGS(&list)))) {
        fail("D3D12 command objects failed");
    } else {
        constexpr UINT64 bytes = 256;
        auto buffer = [&](ID3D12Resource** resource, D3D12_HEAP_TYPE heap, D3D12_RESOURCE_STATES state) {
            D3D12_HEAP_PROPERTIES props{};
            props.Type = heap;
            D3D12_RESOURCE_DESC desc{};
            desc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
            desc.Width = bytes;
            desc.Height = 1;
            desc.DepthOrArraySize = 1;
            desc.MipLevels = 1;
            desc.SampleDesc.Count = 1;
            desc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
            return device->CreateCommittedResource(&props, D3D12_HEAP_FLAG_NONE, &desc, state, nullptr, IID_PPV_ARGS(resource));
        };
        if (FAILED(buffer(&upload, D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_STATE_GENERIC_READ)) ||
            FAILED(buffer(&gpu, D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_STATE_COMMON)) ||
            FAILED(buffer(&readback, D3D12_HEAP_TYPE_READBACK, D3D12_RESOURCE_STATE_COPY_DEST))) {
            fail("D3D12 buffer allocation failed");
        } else {
            uint32_t* mapped = nullptr;
            if (FAILED(upload->Map(0, nullptr, reinterpret_cast<void**>(&mapped)))) {
                fail("D3D12 map failed");
            } else {
                for (UINT i = 0; i < bytes / 4; ++i) mapped[i] = 0xD3120000u + i;
                upload->Unmap(0, nullptr);
                D3D12_RESOURCE_BARRIER to_copy{};
                to_copy.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
                to_copy.Transition.pResource = gpu;
                to_copy.Transition.StateBefore = D3D12_RESOURCE_STATE_COMMON;
                to_copy.Transition.StateAfter = D3D12_RESOURCE_STATE_COPY_DEST;
                to_copy.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
                list->ResourceBarrier(1, &to_copy);
                list->CopyBufferRegion(gpu, 0, upload, 0, bytes);
                D3D12_RESOURCE_BARRIER to_src = to_copy;
                to_src.Transition.StateBefore = D3D12_RESOURCE_STATE_COPY_DEST;
                to_src.Transition.StateAfter = D3D12_RESOURCE_STATE_COPY_SOURCE;
                list->ResourceBarrier(1, &to_src);
                list->CopyBufferRegion(readback, 0, gpu, 0, bytes);
                list->Close();
                ID3D12CommandList* lists[] = {list};
                queue->ExecuteCommandLists(1, lists);
                if (FAILED(device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence)))) {
                    fail("D3D12 fence failed");
                } else {
                    event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
                    queue->Signal(fence, 1);
                    if (fence->GetCompletedValue() < 1) {
                        fence->SetEventOnCompletion(1, event);
                        WaitForSingleObject(event, 10000);
                    }
                    void* mapped_back = nullptr;
                    if (FAILED(readback->Map(0, nullptr, &mapped_back))) {
                        fail("D3D12 readback map failed");
                    } else {
                        const auto* back = static_cast<const uint32_t*>(mapped_back);
                        result.copy_ok = true;
                        for (UINT i = 0; i < bytes / 4; ++i) result.copy_ok = result.copy_ok && back[i] == 0xD3120000u + i;
                        readback->Unmap(0, nullptr);
                        if (!result.copy_ok) result.error = "D3D12 copy mismatch";
                    }
                }
            }
        }
    }
    if (event) CloseHandle(event);
    release(fence);
    release(readback);
    release(gpu);
    release(upload);
    release(list);
    release(allocator);
    release(queue);
    release(device);
    release(chosen);
    release(factory);
    return result;
}

}  // namespace opensli
