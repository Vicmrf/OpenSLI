// Explicit, opt-in Vulkan loader layer. Only records metadata, never shader data.
#include <vulkan/vk_layer.h>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <unordered_map>

namespace {
using U=uint32_t;
using Fn=PFN_vkVoidFunction;
struct Instance {
    VkInstance handle;
    PFN_vkGetInstanceProcAddr lookup;
    PFN_GetPhysicalDeviceProcAddr physical;
    PFN_vkDestroyInstance destroy;
};
struct Device {
    PFN_vkGetDeviceProcAddr lookup;
    PFN_vkDestroyDevice destroy;
    PFN_vkCmdDispatch dispatch;
    PFN_vkCmdDraw draw;
    PFN_vkCmdDrawIndexed indexed;
    PFN_vkCmdCopyBuffer copy;
    PFN_vkCmdPipelineBarrier barrier;
    PFN_vkQueueSubmit submit;
    PFN_vkQueuePresentKHR present;
    unsigned long long dispatches=0,draws=0,bytes=0,barriers=0,submits=0,presents=0,waits=0;
};
std::mutex guard;
std::unordered_map<void*,Instance> instances;
std::unordered_map<void*,Device> devices;
template<class H> void* key(H h){
    void* p=nullptr;
    if(h)std::memcpy(&p,h,sizeof(p)); // Loader dispatch key shared by children.
    return p;
}
template<class T> T* link(const void* next,VkStructureType type){
    while(next){
        auto* entry=(T*)next;
        if(entry->sType==type&&entry->function==VK_LAYER_LINK_INFO)return entry;
        next=entry->pNext;
    }
    return nullptr;
}
VKAPI_ATTR VkResult VKAPI_CALL createInstance(const VkInstanceCreateInfo* ci,
        const VkAllocationCallbacks* allocator,VkInstance* output){
    auto* l=link<VkLayerInstanceCreateInfo>(ci->pNext,VK_STRUCTURE_TYPE_LOADER_INSTANCE_CREATE_INFO);
    if(!l||!l->u.pLayerInfo)return VK_ERROR_INITIALIZATION_FAILED;
    auto info=*l->u.pLayerInfo;
    l->u.pLayerInfo=info.pNext;
    auto lookup=info.pfnNextGetInstanceProcAddr;
    auto fn=(PFN_vkCreateInstance)lookup(nullptr,"vkCreateInstance");
    if(!fn)return VK_ERROR_INITIALIZATION_FAILED;
    auto status=fn(ci,allocator,output);
    if(status==VK_SUCCESS){
        auto destroy=(PFN_vkDestroyInstance)lookup(*output,"vkDestroyInstance");
        try{
            std::lock_guard<std::mutex> lock(guard);
            instances.emplace(key(*output),Instance{*output,lookup,info.pfnNextGetPhysicalDeviceProcAddr,destroy});
        }catch(...){destroy(*output,allocator);return VK_ERROR_OUT_OF_HOST_MEMORY;}
    }
    return status;
}
VKAPI_ATTR void VKAPI_CALL destroyInstance(VkInstance i,const VkAllocationCallbacks* a){
    if(!i)return;
    PFN_vkDestroyInstance next;
    {std::lock_guard<std::mutex> lock(guard);next=instances.at(key(i)).destroy;instances.erase(key(i));}
    next(i,a);
}
VKAPI_ATTR VkResult VKAPI_CALL createDevice(VkPhysicalDevice gpu,const VkDeviceCreateInfo* ci,
        const VkAllocationCallbacks* allocator,VkDevice* output){
    auto* l=link<VkLayerDeviceCreateInfo>(ci->pNext,VK_STRUCTURE_TYPE_LOADER_DEVICE_CREATE_INFO);
    if(!l||!l->u.pLayerInfo)return VK_ERROR_INITIALIZATION_FAILED;
    auto info=*l->u.pLayerInfo;
    l->u.pLayerInfo=info.pNext;
    VkInstance parent;
    {std::lock_guard<std::mutex> lock(guard);parent=instances.at(key(gpu)).handle;}
    auto fn=(PFN_vkCreateDevice)info.pfnNextGetInstanceProcAddr(parent,"vkCreateDevice");
    if(!fn)return VK_ERROR_INITIALIZATION_FAILED;
    auto status=fn(gpu,ci,allocator,output);
    if(status==VK_SUCCESS){
        auto lookup=info.pfnNextGetDeviceProcAddr;
#define PROC(name) (PFN_##name)lookup(*output,#name)
        Device d{lookup,PROC(vkDestroyDevice),PROC(vkCmdDispatch),PROC(vkCmdDraw),
                 PROC(vkCmdDrawIndexed),PROC(vkCmdCopyBuffer),PROC(vkCmdPipelineBarrier),
                 PROC(vkQueueSubmit),PROC(vkQueuePresentKHR)};
#undef PROC
        try{
            std::lock_guard<std::mutex> lock(guard);
            devices.emplace(key(*output),d);
        }catch(...){d.destroy(*output,allocator);return VK_ERROR_OUT_OF_HOST_MEMORY;}
    }
    return status;
}
VKAPI_ATTR void VKAPI_CALL destroyDevice(VkDevice d,const VkAllocationCallbacks* a){
    if(!d)return;
    Device rec;
    {std::lock_guard<std::mutex> lock(guard);rec=devices.at(key(d));devices.erase(key(d));}
    std::fprintf(stderr,"OpenSLI observe dispatch=%llu draw=%llu copy_bytes=%llu barriers=%llu submit=%llu waits=%llu present=%llu\n",
        rec.dispatches,rec.draws,rec.bytes,rec.barriers,rec.submits,rec.waits,rec.presents);
    rec.destroy(d,a);
}
// Do not hold a layer mutex while calling down the stack.
#define RECORD(H,member,op) decltype(Device::member) fn; {std::lock_guard<std::mutex> lock(guard);auto& r=devices.at(key(H));op;fn=r.member;}
VKAPI_ATTR void VKAPI_CALL dispatch(VkCommandBuffer c,U x,U y,U z){
    RECORD(c,dispatch,r.dispatches++)
    fn(c,x,y,z);
}
VKAPI_ATTR void VKAPI_CALL draw(VkCommandBuffer c,U a,U b,U d,U e){
    RECORD(c,draw,r.draws++)
    fn(c,a,b,d,e);
}
VKAPI_ATTR void VKAPI_CALL indexed(VkCommandBuffer c,U a,U b,U d,int32_t offset,U e){
    RECORD(c,indexed,r.draws++)
    fn(c,a,b,d,offset,e);
}
VKAPI_ATTR void VKAPI_CALL copy(VkCommandBuffer c,VkBuffer src,VkBuffer dst,U n,const VkBufferCopy* parts){
    RECORD(c,copy,for(U j=0;j<n;j++)r.bytes+=parts[j].size)
    fn(c,src,dst,n,parts);
}
VKAPI_ATTR void VKAPI_CALL barrier(VkCommandBuffer c,VkPipelineStageFlags a,VkPipelineStageFlags b,
        VkDependencyFlags f,U n,const VkMemoryBarrier* p,U m,const VkBufferMemoryBarrier* q,
        U l,const VkImageMemoryBarrier* t){
    RECORD(c,barrier,r.barriers++)
    fn(c,a,b,f,n,p,m,q,l,t);
}
VKAPI_ATTR VkResult VKAPI_CALL submit(VkQueue q,U n,const VkSubmitInfo* p,VkFence f){
    RECORD(q,submit,r.submits++;for(U j=0;j<n;j++)r.waits+=p[j].waitSemaphoreCount)
    return fn(q,n,p,f);
}
VKAPI_ATTR VkResult VKAPI_CALL present(VkQueue q,const VkPresentInfoKHR* p){
    RECORD(q,present,r.presents++)
    return fn(q,p);
}
#undef RECORD
#define MATCH(name,handler) if(!std::strcmp(s,#name))return (Fn)handler
Fn intercept(const char* s,Fn next){
    if(!next)return nullptr;
    MATCH(vkDestroyDevice,destroyDevice);
    MATCH(vkCmdDispatch,dispatch); MATCH(vkCmdDraw,draw); MATCH(vkCmdDrawIndexed,indexed);
    MATCH(vkCmdCopyBuffer,copy); MATCH(vkCmdPipelineBarrier,barrier);
    MATCH(vkQueueSubmit,submit); MATCH(vkQueuePresentKHR,present);
    return next;
}
VKAPI_ATTR Fn VKAPI_CALL deviceProc(VkDevice d,const char* s){
    MATCH(vkGetDeviceProcAddr,deviceProc);
    if(!d)return nullptr;
    PFN_vkGetDeviceProcAddr fn;
    {std::lock_guard<std::mutex> lock(guard);fn=devices.at(key(d)).lookup;}
    return intercept(s,fn(d,s));
}
VKAPI_ATTR Fn VKAPI_CALL instanceProc(VkInstance i,const char* s){
    MATCH(vkGetInstanceProcAddr,instanceProc);MATCH(vkGetDeviceProcAddr,deviceProc);
    MATCH(vkCreateInstance,createInstance);MATCH(vkCreateDevice,createDevice);
    MATCH(vkDestroyInstance,destroyInstance);
    if(!i)return nullptr;
    PFN_vkGetInstanceProcAddr fn;
    {std::lock_guard<std::mutex> lock(guard);fn=instances.at(key(i)).lookup;}
    return intercept(s,fn(i,s));
}
VKAPI_ATTR Fn VKAPI_CALL physicalProc(VkInstance i,const char* s){
    if(!i)return nullptr;
    PFN_GetPhysicalDeviceProcAddr fn;
    {std::lock_guard<std::mutex> lock(guard);fn=instances.at(key(i)).physical;}
    return fn?fn(i,s):nullptr;
}
}
#ifdef _WIN32
#define LAYER_EXPORT __declspec(dllexport)
#else
#define LAYER_EXPORT __attribute__((visibility("default")))
#endif
extern "C" LAYER_EXPORT VKAPI_ATTR VkResult VKAPI_CALL
vkNegotiateLoaderLayerInterfaceVersion(VkNegotiateLayerInterface* p){
    if(!p||p->loaderLayerInterfaceVersion<2)return VK_ERROR_INITIALIZATION_FAILED;
    p->loaderLayerInterfaceVersion=2;
    p->pfnGetInstanceProcAddr=instanceProc;
    p->pfnGetDeviceProcAddr=deviceProc;
    p->pfnGetPhysicalDeviceProcAddr=physicalProc;
    return VK_SUCCESS;
}
