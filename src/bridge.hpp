#pragma once
#include "bench.hpp"
#include <cstdlib>
#ifdef _WIN32
#include <malloc.h>
#endif

// The peer-facing stage is separate from both adapters' snapshot stages.
// Both imports remain alive until after the last fence and device idle.
class SharedTransfer {
    Device &main, &guest;
    Buffer dst{},src{};
    void* memory=nullptr;
    static constexpr auto type=VK_EXTERNAL_MEMORY_HANDLE_TYPE_HOST_ALLOCATION_BIT_EXT;
    static VkMemoryRequirements prepare(Device& device,Buffer& buf){
        VkPhysicalDeviceExternalBufferInfo info{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_EXTERNAL_BUFFER_INFO};
        info.handleType=type;
        info.usage=VK_BUFFER_USAGE_TRANSFER_SRC_BIT|VK_BUFFER_USAGE_TRANSFER_DST_BIT;
        VkExternalBufferProperties prop{VK_STRUCTURE_TYPE_EXTERNAL_BUFFER_PROPERTIES};
        vkGetPhysicalDeviceExternalBufferProperties(device.a.handle,&info,&prop);
        auto flags=prop.externalMemoryProperties.externalMemoryFeatures;
        if(!(flags&VK_EXTERNAL_MEMORY_FEATURE_IMPORTABLE_BIT)||(flags&VK_EXTERNAL_MEMORY_FEATURE_DEDICATED_ONLY_BIT))
            throw runtime_error("Host import unsupported for transfer buffers");
        VkExternalMemoryBufferCreateInfo ext{VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_BUFFER_CREATE_INFO};
        ext.handleTypes=type;
        VkBufferCreateInfo out{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
        out.pNext=&ext;out.size=device.bytes;out.usage=info.usage;
        VK(vkCreateBuffer(device.d,&out,nullptr,&buf.b));
        VkMemoryRequirements req;
        vkGetBufferMemoryRequirements(device.d,buf.b,&req);
        return req;
    }
    void bind(Device& device,Buffer& buf,U mask,size_t size){
        auto query=reinterpret_cast<PFN_vkGetMemoryHostPointerPropertiesEXT>(
            vkGetDeviceProcAddr(device.d,"vkGetMemoryHostPointerPropertiesEXT"));
        if(!query)throw runtime_error("Host pointer query unavailable");
        VkMemoryHostPointerPropertiesEXT props{VK_STRUCTURE_TYPE_MEMORY_HOST_POINTER_PROPERTIES_EXT};
        VK(query(device.d,type,memory,&props));
        mask&=props.memoryTypeBits;
        VkImportMemoryHostPointerInfoEXT importInfo{VK_STRUCTURE_TYPE_IMPORT_MEMORY_HOST_POINTER_INFO_EXT};
        importInfo.handleType=type;importInfo.pHostPointer=memory;
        VkMemoryAllocateInfo alloc{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
        alloc.pNext=&importInfo;alloc.allocationSize=size;
        constexpr U need=VK_MEMORY_PROPERTY_HOST_COHERENT_BIT|VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT;
        for(U i=0;i<device.a.mem.memoryTypeCount;i++){
            if((mask&(1u<<i))&&(device.a.mem.memoryTypes[i].propertyFlags&need)==need){
                alloc.memoryTypeIndex=i;
                VK(vkAllocateMemory(device.d,&alloc,nullptr,&buf.m));
                VK(vkBindBufferMemory(device.d,buf.b,buf.m,0));
                return;
            }
        }
        throw runtime_error("No compatible coherent host type");
    }
public:
    SharedTransfer(Device& a,Device& b):main(a),guest(b){}
    SharedTransfer(const SharedTransfer&)=delete;
    VkBuffer destination()const{return dst.b;}
    VkBuffer source()const{return src.b;}
    void open(){
        if(!main.a.hostAlignment||!guest.a.hostAlignment)
            throw runtime_error("VK_EXT_external_memory_host missing on one or both adapters");
        auto x=prepare(main,dst),y=prepare(guest,src);
        size_t alignment=max({main.a.hostAlignment,guest.a.hostAlignment,x.alignment,y.alignment,VkDeviceSize(4096)});
        size_t bytes=(max(x.size,y.size)+alignment-1)&~(alignment-1);
#ifdef _WIN32
        memory=_aligned_malloc(bytes,alignment);
#else
        if(posix_memalign(&memory,alignment,bytes))memory=nullptr;
#endif
        if(!memory)throw bad_alloc();
        memset(memory,0,bytes);
        bind(main,dst,x.memoryTypeBits,bytes);
        bind(guest,src,y.memoryTypeBits,bytes);
    }
    // The owner drains both queues before releasing the imported buffers.
    ~SharedTransfer(){
        dst.release(main.d);src.release(guest.d);
#ifdef _WIN32
        _aligned_free(memory);
#else
        free(memory);
#endif
    }
};

class Bridge {
    Device &main, &guest;
    SharedTransfer sharedBuffers;
    void enable(bool yes){
        main.exchange=yes?sharedBuffers.destination():main.stage.b;guest.exchange=yes?sharedBuffers.source():guest.stage.b;
        main.imported=guest.imported=yes;
    }
public:
    Bridge(Device& a,Device& b):main(a),guest(b),sharedBuffers(a,b){}
    Bridge(const Bridge&)=delete;
    string select(const string& requested){
        if(requested=="staged")return "Explicit staged copy";
        try{sharedBuffers.open();}
        catch(const exception& e){
            if(requested=="shared")throw;
            return string("Staged fallback. ")+e.what();
        }
        const auto size=main.bytes/4;
        const auto staged=transfer(main,guest,size,7).t.med();
        enable(true);
        auto shared=transfer(main,guest,size,7).t.med();
        if(requested=="auto"&&shared>=staged)enable(false);
        return "Verified quarter-frame medians in ms. Staged "+to_string(staged)+", shared "+to_string(shared);
    }
    ~Bridge(){
        enable(false);
        vkDeviceWaitIdle(main.d);vkDeviceWaitIdle(guest.d);
    }
};
