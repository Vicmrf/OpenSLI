#pragma once
#include <vulkan/vulkan.h>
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
        info.pApplicationName="OpenSLI"; info.apiVersion=VK_API_VERSION_1_0;
        VkInstanceCreateInfo ci{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
        ci.pApplicationInfo=&info;
        VK(vkCreateInstance(&ci,nullptr,&i));
    }
    ~Instance(){vkDestroyInstance(i,nullptr);}
};
struct Adapter {
    VkPhysicalDevice handle;
    VkPhysicalDeviceProperties prop{};
    VkPhysicalDeviceMemoryProperties mem{};
    U family=~0u;
    uint64_t local=0;
    Adapter(VkPhysicalDevice h):handle(h){
        vkGetPhysicalDeviceProperties(h,&prop);
        vkGetPhysicalDeviceMemoryProperties(h,&mem);
        for(U j=0;j<mem.memoryHeapCount;j++)
            if(mem.memoryHeaps[j].flags&VK_MEMORY_HEAP_DEVICE_LOCAL_BIT)
                local+=mem.memoryHeaps[j].size;
        U n=0;
        vkGetPhysicalDeviceQueueFamilyProperties(h,&n,nullptr);
        vector<VkQueueFamilyProperties> q(n);
        vkGetPhysicalDeviceQueueFamilyProperties(h,&n,q.data());
        for(U j=0;j<n;j++)if(q[j].queueFlags&VK_QUEUE_COMPUTE_BIT){family=j;break;}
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
struct Params{ U w,h,k,guest,tick,spp; };
struct Device {
    Adapter a;
    U w,h,spp;
    VkDeviceSize bytes;
    VkDevice d{};
    VkQueue q{};
    VkCommandPool pool{};
    VkCommandBuffer cmd{};
    VkFence done{};
    VkPipeline pipe{};
    VkPipelineLayout layout{};
    VkDescriptorPool dp{};
    VkDescriptorSetLayout sl{};
    VkDescriptorSet set{};
    VkShaderModule shader{};
    Buffer local,stage;
    Device(Adapter x,U width,U height,U samples):a(x),w(width),h(height),spp(samples),bytes(4ull*w*h){}
    Device(const Device&)=delete;
    void alloc(Buffer& buf,bool cpu){
        VkBufferCreateInfo ci{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
        ci.size=bytes;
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
        if(cpu)VK(vkMapMemory(d,buf.m,0,bytes,0,&buf.ptr));
    }
    void init(const Pixels& code){
        float priority=1;
        VkDeviceQueueCreateInfo qc{VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO};
        qc.queueFamilyIndex=a.family; qc.queueCount=1; qc.pQueuePriorities=&priority;
        VkDeviceCreateInfo dc{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO};
        dc.queueCreateInfoCount=1; dc.pQueueCreateInfos=&qc;
        VK(vkCreateDevice(a.handle,&dc,nullptr,&d));
        vkGetDeviceQueue(d,a.family,0,&q);
        alloc(local,false);alloc(stage,true);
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
        VkDescriptorBufferInfo bi{local.b,0,bytes};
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
    ~Device(){
        if(!d)return;
        vkDeviceWaitIdle(d);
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
    void download(VkDeviceSize size){
        barrier(VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_ACCESS_MEMORY_WRITE_BIT,VK_ACCESS_TRANSFER_READ_BIT);
        VkBufferCopy region{0,0,size};
        vkCmdCopyBuffer(cmd,local.b,stage.b,1,&region);
        barrier(VK_PIPELINE_STAGE_TRANSFER_BIT,VK_PIPELINE_STAGE_HOST_BIT,VK_ACCESS_TRANSFER_WRITE_BIT,VK_ACCESS_HOST_READ_BIT);
    }
    void render(U k,bool guest,U tick){
        begin();
        Params p{w,h,k,U(guest),tick,spp};
        vkCmdBindPipeline(cmd,VK_PIPELINE_BIND_POINT_COMPUTE,pipe);
        vkCmdBindDescriptorSets(cmd,VK_PIPELINE_BIND_POINT_COMPUTE,layout,0,1,&set,0,nullptr);
        vkCmdPushConstants(cmd,layout,VK_SHADER_STAGE_COMPUTE_BIT,0,sizeof(p),&p);
        vkCmdDispatch(cmd,(w+7)/8,(h/20*(guest?k:20-k)+7)/8,1);
        if(guest)download(bytes*k/20);
        submit();
    }
    Pixels snapshot(){
        begin();download(bytes);submit();wait();
        const U* p=static_cast<const U*>(stage.ptr);return Pixels(p,p+w*h);
    }
    void upload(const vector<VkBufferCopy>& parts){
        begin();vkCmdCopyBuffer(cmd,stage.b,local.b,U(parts.size()),parts.data());submit();wait();
    }
    void clear(U v){
        begin();vkCmdFillBuffer(cmd,local.b,0,bytes,v);submit();wait();
    }
};
