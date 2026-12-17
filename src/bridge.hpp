#pragma once
#include "bench.hpp"
#include <cstdlib>
#ifdef _WIN32
#include <malloc.h>
#endif

// The peer-facing stage is separate from both adapters' snapshot stages.
// Both imports remain alive until after the last fence and device idle.
class Bridge {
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
    void enable(bool yes){
        main.exchange=yes?dst.b:main.stage.b;guest.exchange=yes?src.b:guest.stage.b;
        main.imported=guest.imported=yes;
    }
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
public:
    Bridge(Device& a,Device& b):main(a),guest(b){}
    Bridge(const Bridge&)=delete;
    string select(const string& requested){
        if(requested=="staged")return "Explicit staged copy";
        try{open();}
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
    // Empty on success. The route stays staged when import cannot be used.
    string prepare_shared(){
        try{open();}
        catch(const exception& e){enable(false);return e.what();}
        enable(true);
        return {};
    }
    struct CopyTiming{
        bool ok=false;
        int samples=0;
        double median_ms=0,p95_ms=0,p99_ms=0;
        string error;
    };
    // to_primary copies the guest buffer onto the primary. The other direction swaps those roles.
    // transfer() drops two warmup submits, then waits on each fence before checking the pattern.
    CopyTiming measure_copy(uint64_t bytes,bool to_primary,U samples){
        CopyTiming out;
        try{
            if(!bytes||bytes>main.bytes||bytes%4)throw runtime_error("unsupported transfer size");
            Link link=to_primary?transfer(main,guest,bytes,samples):transfer(guest,main,bytes,samples);
            out.ok=true;
            out.samples=int(link.t.ms.size());
            if(out.samples>0){
                out.median_ms=link.t.med();
                out.p95_ms=link.t.tail();
                out.p99_ms=link.t.percentile(.99);
            }
        }catch(const exception& e){out.error=e.what();}
        return out;
    }
    ~Bridge(){
        enable(false);
        vkDeviceWaitIdle(main.d);vkDeviceWaitIdle(guest.d);
        dst.release(main.d);src.release(guest.d);
#ifdef _WIN32
        _aligned_free(memory);
#else
        free(memory);
#endif
    }
};
