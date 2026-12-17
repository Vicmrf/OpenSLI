#pragma once
#include <vulkan/vulkan.h>
#include "scheduler.hpp"
#include <vector>
#include <cstdint>
#include <fstream>
#include <iostream>
#include <cstring>
#include <stdexcept>
#include <string>
#include <algorithm>
using namespace std;
using U=uint32_t;
using Pixels=vector<U>;
#define VK(x) do { VkResult status_=(x); if(status_!=VK_SUCCESS) throw runtime_error(string(#x)+" returned VkResult "+to_string(status_)); } while(false)
struct Instance {
    VkInstance i{};
    Instance(){
        VkApplicationInfo info{VK_STRUCTURE_TYPE_APPLICATION_INFO};
        info.pApplicationName="OpenSLI"; info.apiVersion=VK_API_VERSION_1_1;
        VkInstanceCreateInfo ci{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
        ci.pApplicationInfo=&info;
        VK(vkCreateInstance(&ci,nullptr,&i));
    }
    ~Instance(){vkDestroyInstance(i,nullptr);}
};
struct Adapter {
    VkPhysicalDevice handle;
    VkDeviceSize hostAlignment=0;
    int group=-1;
    string pci="unknown";
    VkPhysicalDeviceIDProperties id{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ID_PROPERTIES};
    bool has(const char* ext)const{
        U n=0; VK(vkEnumerateDeviceExtensionProperties(handle,nullptr,&n,nullptr));
        vector<VkExtensionProperties> v(n);
        VK(vkEnumerateDeviceExtensionProperties(handle,nullptr,&n,v.data()));
        return any_of(v.begin(),v.end(),[&](auto& e){return strcmp(e.extensionName,ext)==0;});
    }
    VkPhysicalDeviceProperties prop{};
    VkPhysicalDeviceMemoryProperties mem{};
    U family=~0u, timestampBits=0;
    uint64_t local=0;
    Adapter(VkPhysicalDevice h):handle(h){
        vkGetPhysicalDeviceProperties(h,&prop);
        vkGetPhysicalDeviceMemoryProperties(h,&mem);
        if(prop.apiVersion>=VK_API_VERSION_1_1){
            VkPhysicalDeviceProperties2 info{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2};
            VkPhysicalDeviceExternalMemoryHostPropertiesEXT host{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_EXTERNAL_MEMORY_HOST_PROPERTIES_EXT};
            VkPhysicalDevicePCIBusInfoPropertiesEXT bus{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PCI_BUS_INFO_PROPERTIES_EXT};
            info.pNext=&id;
            if(has(VK_EXT_PCI_BUS_INFO_EXTENSION_NAME)){bus.pNext=info.pNext;info.pNext=&bus;}
            if(has(VK_EXT_EXTERNAL_MEMORY_HOST_EXTENSION_NAME)){host.pNext=info.pNext;info.pNext=&host;}
            vkGetPhysicalDeviceProperties2(h,&info);
            hostAlignment=host.minImportedHostPointerAlignment;
            if(bus.pNext){
                char path[48];
                snprintf(path,sizeof(path),"%04x:%02x:%02x.%u",bus.pciDomain,bus.pciBus,bus.pciDevice,bus.pciFunction);
                pci=path;
            }
        }
        for(U j=0;j<mem.memoryHeapCount;j++)
            if(mem.memoryHeaps[j].flags&VK_MEMORY_HEAP_DEVICE_LOCAL_BIT)
                local+=mem.memoryHeaps[j].size;
        U n=0;
        vkGetPhysicalDeviceQueueFamilyProperties(h,&n,nullptr);
        vector<VkQueueFamilyProperties> q(n);
        vkGetPhysicalDeviceQueueFamilyProperties(h,&n,q.data());
        for(U j=0;j<n;j++)if(q[j].queueFlags&VK_QUEUE_COMPUTE_BIT){family=j;timestampBits=q[j].timestampValidBits;break;}
    }
    bool gpu()const{return prop.deviceType==VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU ||
                            prop.deviceType==VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU;}
    string name()const{return prop.deviceName;}
    uint64_t score()const{
        return (uint64_t(prop.deviceType==VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU)<<60)+local;
    }
};
vector<Adapter> enumerate(VkInstance i){
    U n=0; VK(vkEnumeratePhysicalDevices(i,&n,nullptr));
    vector<VkPhysicalDevice> v(n);
    if(n)VK(vkEnumeratePhysicalDevices(i,&n,v.data()));
    vector<Adapter> a;
    for(auto h:v){ Adapter x(h);if(x.family!=~0u)a.push_back(x); }
    VK(vkEnumeratePhysicalDeviceGroups(i,&n,nullptr));
    vector<VkPhysicalDeviceGroupProperties> groups(n,{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_GROUP_PROPERTIES});
    VK(vkEnumeratePhysicalDeviceGroups(i,&n,groups.data()));
    for(U g=0;g<n;g++)for(U j=0;j<groups[g].physicalDeviceCount;j++)
        for(auto& device:a)if(device.handle==groups[g].physicalDevices[j])device.group=int(g);
    return a;
}
struct Buffer{
    VkBuffer b{};
    VkDeviceMemory m{};
    void* ptr=nullptr;
    void release(VkDevice d){
        if(ptr)vkUnmapMemory(d,m);
        vkDestroyBuffer(d,b,nullptr);
        vkFreeMemory(d,m,nullptr);
    }
};
struct Params{ U w,h,k,guest,tick,spp,linear; };
struct Device {
    Adapter a;
    U w,h,spp;
    VkDeviceSize bytes,historyBytes=0;
    VkDevice d{};
    VkQueue q{};
    VkCommandPool pool{};
    VkCommandBuffer cmd{};
    VkFence done{};
    VkQueryPool timer{};
    VkPipeline pipe{};
    VkPipelineLayout layout{};
    VkDescriptorPool dp{};
    VkDescriptorSetLayout sl{};
    VkDescriptorSet set{};
    VkShaderModule shader{};
    Buffer local,stage;
    VkBuffer exchange{};
    VkDeviceSize extraStage=0;
    bool imported=false;
    Device(Adapter x,U width,U height,U samples):a(x),w(width),h(height),spp(samples),bytes(4ull*w*h){}
    Device(const Device&)=delete;
    void alloc(Buffer& buf,bool cpu){
        VkBufferCreateInfo ci{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
        ci.size=bytes+(cpu?extraStage:historyBytes);
        ci.usage=VK_BUFFER_USAGE_TRANSFER_DST_BIT|VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
        if(!cpu)ci.usage|=VK_BUFFER_USAGE_STORAGE_BUFFER_BIT;
        VK(vkCreateBuffer(d,&ci,nullptr,&buf.b));
        VkMemoryRequirements req; vkGetBufferMemoryRequirements(d,buf.b,&req);
        VkMemoryAllocateInfo ai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
        ai.allocationSize=req.size; int best=-1;
        for(U j=0;j<a.mem.memoryTypeCount;j++){
            U f=a.mem.memoryTypes[j].propertyFlags;
            U need=cpu?(VK_MEMORY_PROPERTY_HOST_COHERENT_BIT|VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT):VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT;
            if(!(req.memoryTypeBits&(1u<<j))||(f&need)!=need)continue;
            int score=cpu?((f&VK_MEMORY_PROPERTY_HOST_CACHED_BIT)?2:1):((f&VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT)?1:2);
            if(score>best){best=score;ai.memoryTypeIndex=j;}
        }
        if(best<0)throw runtime_error("No suitable Vulkan memory type for "+a.name());
        VK(vkAllocateMemory(d,&ai,nullptr,&buf.m));
        VK(vkBindBufferMemory(d,buf.b,buf.m,0));
        if(cpu)VK(vkMapMemory(d,buf.m,0,bytes+extraStage,0,&buf.ptr));
    }
    void init(const Pixels& code, const char* extra_extension=nullptr){
        if(bytes+historyBytes>a.prop.limits.maxStorageBufferRange)throw runtime_error("Output exceeds storage buffer limits");
        float priority=1;
        VkDeviceQueueCreateInfo qc{VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO};
        qc.queueFamilyIndex=a.family; qc.queueCount=1; qc.pQueuePriorities=&priority;
        VkDeviceCreateInfo dc{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO};
        dc.queueCreateInfoCount=1; dc.pQueueCreateInfos=&qc;
        const char* names[2]={};
        uint32_t ext_count=0;
        if(a.hostAlignment) names[ext_count++]=VK_EXT_EXTERNAL_MEMORY_HOST_EXTENSION_NAME;
        if(extra_extension&&extra_extension[0]) names[ext_count++]=extra_extension;
        if(ext_count){dc.enabledExtensionCount=ext_count;dc.ppEnabledExtensionNames=names;}
        VK(vkCreateDevice(a.handle,&dc,nullptr,&d));
        vkGetDeviceQueue(d,a.family,0,&q);
        alloc(local,false);alloc(stage,true);exchange=stage.b;
        VkCommandPoolCreateInfo pc{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
        pc.queueFamilyIndex=a.family;pc.flags=VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
        VK(vkCreateCommandPool(d,&pc,nullptr,&pool));
        VkCommandBufferAllocateInfo cb{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
        cb.commandPool=pool; cb.commandBufferCount=1;cb.level=VK_COMMAND_BUFFER_LEVEL_PRIMARY;
        VK(vkAllocateCommandBuffers(d,&cb,&cmd));
        VkFenceCreateInfo fc{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};VK(vkCreateFence(d,&fc,nullptr,&done));
        VkDescriptorSetLayoutBinding bind{0,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,1,VK_SHADER_STAGE_COMPUTE_BIT,nullptr};
        VkDescriptorSetLayoutCreateInfo sc{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
        sc.bindingCount=1;sc.pBindings=&bind;
        VK(vkCreateDescriptorSetLayout(d,&sc,nullptr,&sl));
        VkDescriptorPoolSize ps{VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,1};
        VkDescriptorPoolCreateInfo pd{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
        pd.maxSets=1;pd.poolSizeCount=1;pd.pPoolSizes=&ps;
        VK(vkCreateDescriptorPool(d,&pd,nullptr,&dp));
        VkDescriptorSetAllocateInfo sa{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
        sa.descriptorPool=dp;sa.descriptorSetCount=1;sa.pSetLayouts=&sl;
        VK(vkAllocateDescriptorSets(d,&sa,&set));
        VkDescriptorBufferInfo bi{local.b,0,bytes+historyBytes};
        VkWriteDescriptorSet wr{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
        wr.dstSet=set; wr.descriptorCount=1; wr.descriptorType=VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;wr.pBufferInfo=&bi;
        vkUpdateDescriptorSets(d,1,&wr,0,nullptr);
        VkPushConstantRange range{VK_SHADER_STAGE_COMPUTE_BIT,0,sizeof(Params)};
        VkPipelineLayoutCreateInfo lc{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
        lc.setLayoutCount=1;lc.pSetLayouts=&sl; lc.pushConstantRangeCount=1;lc.pPushConstantRanges=&range;
        VK(vkCreatePipelineLayout(d,&lc,nullptr,&layout));
        VkShaderModuleCreateInfo mc{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
        mc.codeSize=code.size()*4;mc.pCode=code.data();
        VK(vkCreateShaderModule(d,&mc,nullptr,&shader));
        VkComputePipelineCreateInfo cc{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
        cc.layout=layout;cc.stage.sType=VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
        cc.stage.stage=VK_SHADER_STAGE_COMPUTE_BIT;cc.stage.module=shader;cc.stage.pName="main";
        VK(vkCreateComputePipelines(d,VK_NULL_HANDLE,1,&cc,nullptr,&pipe));
    }
    void enableTiming(){
        if(!a.timestampBits||!(a.prop.limits.timestampPeriod>0))
            throw runtime_error("Queue lacks timestamps. Try --strips.");
        VkQueryPoolCreateInfo ci{VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO};
        ci.queryType=VK_QUERY_TYPE_TIMESTAMP;ci.queryCount=3;
        VK(vkCreateQueryPool(d,&ci,nullptr,&timer));
    }
    // Call only after the corresponding fence. Each delta uses one device.
    double timings(double* downloadMs=nullptr){
        uint64_t t[3]{};
        VK(vkGetQueryPoolResults(d,timer,0,downloadMs?3:2,sizeof(t),t,sizeof(uint64_t),VK_QUERY_RESULT_64_BIT));
        auto ms=[&](int i){return tickDelta(t[i],t[i+1],a.timestampBits)*double(a.prop.limits.timestampPeriod)*1e-6;};
        if(downloadMs)*downloadMs=ms(1);
        return ms(0);
    }
    ~Device(){
        if(!d)return;
        vkDeviceWaitIdle(d);
        vkDestroyQueryPool(d,timer,nullptr);
        vkDestroyCommandPool(d,pool,nullptr);vkDestroyFence(d,done,nullptr);
        vkDestroyPipeline(d,pipe,nullptr);vkDestroyShaderModule(d,shader,nullptr);
        vkDestroyPipelineLayout(d,layout,nullptr);vkDestroyDescriptorPool(d,dp,nullptr);
        vkDestroyDescriptorSetLayout(d,sl,nullptr);
        local.release(d);stage.release(d);vkDestroyDevice(d,nullptr);
    }
    void begin(){
        VK(vkResetFences(d,1,&done));VK(vkResetCommandBuffer(cmd,0));
        VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
        begin.flags=VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        VK(vkBeginCommandBuffer(cmd,&begin));
    }
    void submit(){
        VK(vkEndCommandBuffer(cmd));
        VkSubmitInfo si{VK_STRUCTURE_TYPE_SUBMIT_INFO};
        si.commandBufferCount=1;si.pCommandBuffers=&cmd;
        VK(vkQueueSubmit(q,1,&si,done));
    }
    void wait(){VK(vkWaitForFences(d,1,&done,VK_TRUE,30000000000ull));}
    void barrier(U src,U dst,U access,U target){
        VkMemoryBarrier b{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
        b.srcAccessMask=access;b.dstAccessMask=target;
        vkCmdPipelineBarrier(cmd,src,dst,0,1,&b,0,nullptr,0,nullptr);
    }
    void download(VkDeviceSize size,bool sending=false){
        barrier(VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_ACCESS_MEMORY_WRITE_BIT,VK_ACCESS_TRANSFER_READ_BIT);
        VkBufferCopy region{0,0,size};
        vkCmdCopyBuffer(cmd,local.b,sending?exchange:stage.b,1,&region);
        barrier(VK_PIPELINE_STAGE_TRANSFER_BIT,VK_PIPELINE_STAGE_HOST_BIT,VK_ACCESS_TRANSFER_WRITE_BIT,VK_ACCESS_HOST_READ_BIT);
    }
    void render(U k,bool guest,U tick,Layout mode=Strips){
        begin();
        Params p{w,h,k,U(guest),tick,spp,U(mode)};
        if(timer){
            vkCmdResetQueryPool(cmd,timer,0,3);
            vkCmdWriteTimestamp(cmd,VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,timer,0);
        }
        vkCmdBindPipeline(cmd,VK_PIPELINE_BIND_POINT_COMPUTE,pipe);
        vkCmdBindDescriptorSets(cmd,VK_PIPELINE_BIND_POINT_COMPUTE,layout,0,1,&set,0,nullptr);
        vkCmdPushConstants(cmd,layout,VK_SHADER_STAGE_COMPUTE_BIT,0,sizeof(p),&p);
        U count=mode!=Strips?(guest?k:w*h-k):w*(h/20)*(guest?k:20-k);
        U stride=mode==Columns?count/h:w;
        vkCmdDispatch(cmd,(stride+7)/8,((count+stride-1)/stride+7)/8,1);
        if(timer)vkCmdWriteTimestamp(cmd,VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT,timer,1);
        if(guest){
            download(4ull*count,true);
            if(timer)vkCmdWriteTimestamp(cmd,VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT,timer,2);
        }
        submit();
    }
    // Post-processing keeps two input frames on the selected adapter.
    // A midpoint never replaces the previous native frame.
    void post(const Pixels& input,U scale,U flags,U tick,bool first,const Pixels& vectors){
        auto size=input.size()*4ull;
        if(vectors.size()*4ull!=extraStage||size*2+extraStage!=historyBytes||size*scale*scale!=bytes)throw runtime_error("Post size mismatch");
        memcpy(stage.ptr,input.data(),size);
        if(extraStage)memcpy(static_cast<unsigned char*>(stage.ptr)+size,vectors.data(),extraStage);
        begin();
        barrier(VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_ACCESS_MEMORY_WRITE_BIT,VK_ACCESS_TRANSFER_WRITE_BIT);
        VkBufferCopy in[]={{0,bytes,size},{size,bytes+2*size,extraStage}};
        vkCmdCopyBuffer(cmd,stage.b,local.b,extraStage?2:1,in);
        barrier(VK_PIPELINE_STAGE_TRANSFER_BIT,VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,VK_ACCESS_TRANSFER_WRITE_BIT,VK_ACCESS_SHADER_READ_BIT|VK_ACCESS_SHADER_WRITE_BIT);
        Params opt{w/scale,h/scale,scale,flags,U(first),tick,0};
        vkCmdBindPipeline(cmd,VK_PIPELINE_BIND_POINT_COMPUTE,pipe);
        vkCmdBindDescriptorSets(cmd,VK_PIPELINE_BIND_POINT_COMPUTE,layout,0,1,&set,0,nullptr);
        vkCmdPushConstants(cmd,layout,VK_SHADER_STAGE_COMPUTE_BIT,0,sizeof(opt),&opt);
        vkCmdDispatch(cmd,(w+7)/8,(h+7)/8,1);
        if(!(flags&8)){
            barrier(VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_ACCESS_SHADER_READ_BIT,VK_ACCESS_TRANSFER_WRITE_BIT|VK_ACCESS_TRANSFER_READ_BIT);
            VkBufferCopy save{bytes,bytes+size,size};
            vkCmdCopyBuffer(cmd,local.b,local.b,1,&save);
        }
        download(bytes);
        submit();
    }
    Pixels collect(){
        wait();
        const U* p=static_cast<const U*>(stage.ptr);return Pixels(p,p+w*h);
    }
    Pixels snapshot(){
        begin();download(bytes);submit();wait();
        const U* p=static_cast<const U*>(stage.ptr);return Pixels(p,p+w*h);
    }
    void upload(const vector<VkBufferCopy>& parts){
        begin();
        barrier(VK_PIPELINE_STAGE_HOST_BIT,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_ACCESS_HOST_WRITE_BIT,VK_ACCESS_TRANSFER_READ_BIT);
        vkCmdCopyBuffer(cmd,exchange,local.b,U(parts.size()),parts.data());
        submit();wait();
    }
    void clear(U v){
        begin();vkCmdFillBuffer(cmd,local.b,0,bytes,v);submit();wait();
    }
};
