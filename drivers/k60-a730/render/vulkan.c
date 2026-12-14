// SPDX-License-Identifier: GPL-2.0-only
// Offscreen graphics submission for the local K60 Turnip ICD. The Linux
// reference build uses the same Vulkan commands against lavapipe only.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "pattern.h"
#define VK_NO_PROTOTYPES
#include <vulkan/vulkan.h>
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <vulkan/vk_icd.h>
#else
#include <dlfcn.h>
#endif
#include "vertex.h"
#include "fragment.h"

#define GLOBAL(F) F(CreateInstance)
#define INSTANCE(F) F(DestroyInstance) F(EnumeratePhysicalDevices) \
    F(GetPhysicalDeviceQueueFamilyProperties) F(GetPhysicalDeviceProperties2) \
    F(GetPhysicalDeviceFormatProperties) F(GetPhysicalDeviceMemoryProperties) \
    F(CreateDevice) F(GetDeviceProcAddr)
#define DEVICE(F) F(DestroyDevice) F(GetDeviceQueue) F(CreateImage) F(DestroyImage) \
    F(GetImageMemoryRequirements) F(AllocateMemory) F(FreeMemory) F(BindImageMemory) \
    F(CreateImageView) F(DestroyImageView) F(CreateRenderPass) F(DestroyRenderPass) \
    F(CreateFramebuffer) F(DestroyFramebuffer) F(CreateBuffer) F(DestroyBuffer) \
    F(GetBufferMemoryRequirements) F(BindBufferMemory) F(MapMemory) F(UnmapMemory) \
    F(InvalidateMappedMemoryRanges) F(CreateShaderModule) F(DestroyShaderModule) \
    F(CreatePipelineLayout) F(DestroyPipelineLayout) F(CreateGraphicsPipelines) \
    F(DestroyPipeline) F(CreateCommandPool) F(DestroyCommandPool) F(AllocateCommandBuffers) \
    F(BeginCommandBuffer) F(CmdBeginRenderPass) F(CmdBindPipeline) F(CmdSetScissor) \
    F(CmdPushConstants) F(CmdDraw) F(CmdEndRenderPass) F(CmdPipelineBarrier) \
    F(CmdCopyImageToBuffer) F(EndCommandBuffer) F(CreateFence) F(DestroyFence) \
    F(QueueSubmit) F(WaitForFences)
#define DECLARE(n) static PFN_vk##n n;
GLOBAL(DECLARE)
INSTANCE(DECLARE)
DEVICE(DECLARE)
#define REQUIRE(test) do { if (!(test)) { fprintf(stderr,"Failed %s\n",#test); goto fail; } } while (0)
#define VK(call) do { VkResult result=(call); if (result!=VK_SUCCESS) { \
    fprintf(stderr,"%s returned %d\n",#call,(int)result); goto fail; } } while (0)
#define LOAD_GLOBAL(n) n=(PFN_vk##n)get(NULL,"vk"#n); REQUIRE(n);
#define LOAD_INSTANCE(n) n=(PFN_vk##n)get(instance,"vk"#n); REQUIRE(n);
#define LOAD_DEVICE(n) n=(PFN_vk##n)GetDeviceProcAddr(device,"vk"#n); REQUIRE(n);

#ifdef K60_CAPTURE_IR3
#include "ir3.inc"
#endif

static PFN_vkGetInstanceProcAddr open_icd(void)
{
#ifdef _WIN32
    WCHAR path[MAX_PATH];
    const WCHAR leaf[]=L"vulkan_freedreno.dll";
    DWORD count=GetModuleFileNameW(NULL,path,MAX_PATH);
    if (!count || count>=MAX_PATH) return NULL;
    WCHAR *last=wcsrchr(path,L'\\');
    if (!last || (size_t)(last+1-path)>MAX_PATH-sizeof(leaf)/sizeof(WCHAR)) return NULL;
    memcpy(last+1,leaf,sizeof(leaf));
    HMODULE lib=LoadLibraryExW(path,NULL,LOAD_LIBRARY_SEARCH_SYSTEM32|LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR);
    if (!lib) return NULL;
    PFN_vk_icdNegotiateLoaderICDInterfaceVersion negotiate =
        (PFN_vk_icdNegotiateLoaderICDInterfaceVersion)GetProcAddress(lib,"vk_icdNegotiateLoaderICDInterfaceVersion");
    uint32_t level=7;
    if (!negotiate || negotiate(&level)!=VK_SUCCESS || level<2 || level>7) return NULL;
    return (PFN_vkGetInstanceProcAddr)GetProcAddress(lib,"vk_icdGetInstanceProcAddr");
#else
    void *lib=dlopen("libvulkan.so.1",RTLD_LOCAL|RTLD_NOW);
    return lib ? (PFN_vkGetInstanceProcAddr)dlsym(lib,"vkGetInstanceProcAddr") : NULL;
#endif
}

static int matches(const VkPhysicalDeviceProperties *p,VkDriverId id,int hardware)
{
    if (p->apiVersion<VK_API_VERSION_1_2) return 0;
    if (hardware)
        return p->vendorID==0x5143 && p->deviceID==0x07030002 &&
               p->deviceType==VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU &&
               id==VK_DRIVER_ID_MESA_TURNIP;
    return p->deviceType==VK_PHYSICAL_DEVICE_TYPE_CPU && id==VK_DRIVER_ID_MESA_LLVMPIPE;
}

static uint32_t memtype(const VkPhysicalDeviceMemoryProperties *info,
                        uint32_t bits,VkMemoryPropertyFlags flags)
{
    for (unsigned i=0;i<info->memoryTypeCount;i++) {
        VkMemoryPropertyFlags f=info->memoryTypes[i].propertyFlags;
        if ((bits&(1u<<i)) && (f&flags)==flags &&
            !(f&(VK_MEMORY_PROPERTY_LAZILY_ALLOCATED_BIT|VK_MEMORY_PROPERTY_PROTECTED_BIT)))
            return i;
    }
    return UINT32_MAX;
}

int main(int argc,char **argv)
{
#if defined(K60_CAPTURE_IR3)
    (void)argv;
    const int hardware=1;
    if (argc!=1) return 2;
    puts("Offline Turnip compiler with Mesa no-op DRM. No queue submission.");
#elif defined(_WIN32)
    const int hardware=1;
#else
    // Negative test only. Never select a different accelerator or CPU as K60.
    const int hardware=argc==2 && !strcmp(argv[1],"--require-a730");
#endif
    if (argc>2) return 2;
    int rc=1;
    VkInstance instance=NULL;
    VkDevice device=NULL;
    VkImage image=VK_NULL_HANDLE;
    VkBuffer buffer=VK_NULL_HANDLE;
    VkDeviceMemory imem=VK_NULL_HANDLE,bmem=VK_NULL_HANDLE;
    VkImageView view=VK_NULL_HANDLE;
    VkFramebuffer fb=VK_NULL_HANDLE;
    VkRenderPass pass=VK_NULL_HANDLE;
    VkPipelineLayout layout=VK_NULL_HANDLE;
    VkPipeline pipeline=VK_NULL_HANDLE;
    VkShaderModule vert=VK_NULL_HANDLE,frag=VK_NULL_HANDLE;
    VkCommandPool pool=VK_NULL_HANDLE;
    VkFence fence=VK_NULL_HANDLE;
    void *mapped=NULL;
    PFN_vkGetInstanceProcAddr get=open_icd();
    REQUIRE(get);
    GLOBAL(LOAD_GLOBAL)
    VkApplicationInfo app={.sType=VK_STRUCTURE_TYPE_APPLICATION_INFO,
        .pApplicationName="K60 offscreen test",.apiVersion=VK_API_VERSION_1_2};
    VkInstanceCreateInfo ci={.sType=VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO,.pApplicationInfo=&app};
    VK(CreateInstance(&ci,NULL,&instance));
    INSTANCE(LOAD_INSTANCE)
    uint32_t count=0;
    VkPhysicalDevice list[16],gpu=VK_NULL_HANDLE;
    VK(EnumeratePhysicalDevices(instance,&count,NULL));
    REQUIRE(count && count<=16);
    VK(EnumeratePhysicalDevices(instance,&count,list));
    for (unsigned i=0;i<count;i++) {
        VkPhysicalDeviceDriverProperties driver={.sType=VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DRIVER_PROPERTIES};
        VkPhysicalDeviceProperties2 props={.sType=VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2,.pNext=&driver};
        GetPhysicalDeviceProperties2(list[i],&props);
        const VkPhysicalDeviceProperties *p=&props.properties;
        printf("Device %.*s (%04x/%08x) driver %u\n",VK_MAX_PHYSICAL_DEVICE_NAME_SIZE,
               p->deviceName,p->vendorID,p->deviceID,(unsigned)driver.driverID);
        if (!matches(p,driver.driverID,hardware)) continue;
        REQUIRE(!gpu);
        gpu=list[i];
    }
    if (!gpu) {
        fprintf(stderr,"Required %s device unavailable. No submission.\n",
                hardware ? "A730v3 Turnip" : "lavapipe reference");
        rc=3;
        goto fail;
    }
    VkQueueFamilyProperties families[64];
    uint32_t family=UINT32_MAX;
    GetPhysicalDeviceQueueFamilyProperties(gpu,&count,NULL);
    REQUIRE(count && count<=64);
    GetPhysicalDeviceQueueFamilyProperties(gpu,&count,families);
    for (unsigned i=0;i<count;i++)
        if (families[i].queueCount && (families[i].queueFlags&VK_QUEUE_GRAPHICS_BIT)) {
            family=i;
            break;
        }
    REQUIRE(family!=UINT32_MAX);
    const VkFormat format=VK_FORMAT_R8G8B8A8_UNORM;
    VkFormatProperties fp;
    GetPhysicalDeviceFormatProperties(gpu,format,&fp);
    const VkFormatFeatureFlags needed=VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT|VK_FORMAT_FEATURE_TRANSFER_SRC_BIT;
    REQUIRE((fp.optimalTilingFeatures&needed)==needed);
    float priority=0.5f;
    VkDeviceQueueCreateInfo qci={.sType=VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO,
        .queueFamilyIndex=family,.queueCount=1,.pQueuePriorities=&priority};
    VkDeviceCreateInfo dc={.sType=VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO,
        .queueCreateInfoCount=1,.pQueueCreateInfos=&qci};
#ifdef K60_CAPTURE_IR3
    const char *extension=VK_KHR_PIPELINE_EXECUTABLE_PROPERTIES_EXTENSION_NAME;
    VkPhysicalDevicePipelineExecutablePropertiesFeaturesKHR capture={
        .sType=VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PIPELINE_EXECUTABLE_PROPERTIES_FEATURES_KHR,
        .pipelineExecutableInfo=VK_TRUE};
    dc.pNext=&capture;
    dc.enabledExtensionCount=1;
    dc.ppEnabledExtensionNames=&extension;
#endif
    VK(CreateDevice(gpu,&dc,NULL,&device));
    DEVICE(LOAD_DEVICE)
    VkQueue queue=VK_NULL_HANDLE;
    GetDeviceQueue(device,family,0,&queue);
    REQUIRE(queue);
    VkPhysicalDeviceMemoryProperties memory;
    GetPhysicalDeviceMemoryProperties(gpu,&memory);
    VkImageCreateInfo im={.sType=VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,.imageType=VK_IMAGE_TYPE_2D,
        .format=format,.extent={K60_WIDTH,K60_HEIGHT,1},.mipLevels=1,.arrayLayers=1,
        .samples=VK_SAMPLE_COUNT_1_BIT,.tiling=VK_IMAGE_TILING_OPTIMAL,
        .usage=VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT|VK_IMAGE_USAGE_TRANSFER_SRC_BIT};
    VK(CreateImage(device,&im,NULL,&image));
    VkMemoryRequirements req;
    GetImageMemoryRequirements(device,image,&req);
    VkMemoryAllocateInfo ma={.sType=VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,.allocationSize=req.size,
        .memoryTypeIndex=memtype(&memory,req.memoryTypeBits,VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT)};
    REQUIRE(ma.memoryTypeIndex!=UINT32_MAX);
    VK(AllocateMemory(device,&ma,NULL,&imem));
    VK(BindImageMemory(device,image,imem,0));
    VkImageViewCreateInfo vi={.sType=VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,.image=image,
        .viewType=VK_IMAGE_VIEW_TYPE_2D,.format=format,
        .subresourceRange={VK_IMAGE_ASPECT_COLOR_BIT,0,1,0,1}};
    VK(CreateImageView(device,&vi,NULL,&view));
    VkBufferCreateInfo bi={.sType=VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
        .size=K60_PIXELS*4,.usage=VK_BUFFER_USAGE_TRANSFER_DST_BIT};
    VK(CreateBuffer(device,&bi,NULL,&buffer));
    GetBufferMemoryRequirements(device,buffer,&req);
    ma.allocationSize=req.size;
    ma.memoryTypeIndex=memtype(&memory,req.memoryTypeBits,VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT);
    REQUIRE(ma.memoryTypeIndex!=UINT32_MAX);
    VK(AllocateMemory(device,&ma,NULL,&bmem));
    VK(BindBufferMemory(device,buffer,bmem,0));

    VkAttachmentDescription color={.format=format,.samples=VK_SAMPLE_COUNT_1_BIT,
        .loadOp=VK_ATTACHMENT_LOAD_OP_DONT_CARE,.storeOp=VK_ATTACHMENT_STORE_OP_STORE,
        .stencilLoadOp=VK_ATTACHMENT_LOAD_OP_DONT_CARE,.stencilStoreOp=VK_ATTACHMENT_STORE_OP_DONT_CARE,
        .initialLayout=VK_IMAGE_LAYOUT_UNDEFINED,.finalLayout=VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
    VkAttachmentReference ref={0,VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
    VkSubpassDescription sub={.pipelineBindPoint=VK_PIPELINE_BIND_POINT_GRAPHICS,
        .colorAttachmentCount=1,.pColorAttachments=&ref};
    VkRenderPassCreateInfo pi={.sType=VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO,
        .attachmentCount=1,.pAttachments=&color,.subpassCount=1,.pSubpasses=&sub};
    VK(CreateRenderPass(device,&pi,NULL,&pass));
    VkFramebufferCreateInfo fi={.sType=VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO,
        .renderPass=pass,.attachmentCount=1,.pAttachments=&view,.width=K60_WIDTH,.height=K60_HEIGHT,.layers=1};
    VK(CreateFramebuffer(device,&fi,NULL,&fb));
    VkShaderModuleCreateInfo sm={.sType=VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,
        .codeSize=sizeof(vertex),.pCode=vertex};
    VK(CreateShaderModule(device,&sm,NULL,&vert));
    sm.codeSize=sizeof(fragment);
    sm.pCode=fragment;
    VK(CreateShaderModule(device,&sm,NULL,&frag));
    VkPipelineShaderStageCreateInfo stages[2]={
        {.sType=VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,.stage=VK_SHADER_STAGE_VERTEX_BIT,
         .module=vert,.pName="main"},
        {.sType=VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,.stage=VK_SHADER_STAGE_FRAGMENT_BIT,
         .module=frag,.pName="main"}};
    VkPushConstantRange push={VK_SHADER_STAGE_FRAGMENT_BIT,0,16};
    VkPipelineLayoutCreateInfo li={.sType=VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
        .pushConstantRangeCount=1,.pPushConstantRanges=&push};
    VK(CreatePipelineLayout(device,&li,NULL,&layout));
    VkPipelineVertexInputStateCreateInfo input={.sType=VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
    VkPipelineInputAssemblyStateCreateInfo topology={.sType=VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO,
        .topology=VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST};
    VkViewport viewport={0,0,K60_WIDTH,K60_HEIGHT,0,1};
    VkPipelineViewportStateCreateInfo views={.sType=VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO,
        .viewportCount=1,.pViewports=&viewport,.scissorCount=1};
    VkPipelineRasterizationStateCreateInfo raster={.sType=VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO,
        .polygonMode=VK_POLYGON_MODE_FILL,.lineWidth=1.0f};
    VkPipelineMultisampleStateCreateInfo ms={.sType=VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO,
        .rasterizationSamples=VK_SAMPLE_COUNT_1_BIT};
    VkPipelineColorBlendAttachmentState blend={.colorWriteMask=15};
    VkPipelineColorBlendStateCreateInfo colors={.sType=VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO,
        .attachmentCount=1,.pAttachments=&blend};
    VkDynamicState dynamic=VK_DYNAMIC_STATE_SCISSOR;
    VkPipelineDynamicStateCreateInfo dyn={.sType=VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO,
        .dynamicStateCount=1,.pDynamicStates=&dynamic};
    VkGraphicsPipelineCreateInfo gi={.sType=VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO,
        .stageCount=2,.pStages=stages,.pVertexInputState=&input,.pInputAssemblyState=&topology,
        .pViewportState=&views,.pRasterizationState=&raster,.pMultisampleState=&ms,
        .pColorBlendState=&colors,.pDynamicState=&dyn,.layout=layout,.renderPass=pass};
#ifdef K60_CAPTURE_IR3
    gi.flags=VK_PIPELINE_CREATE_CAPTURE_INTERNAL_REPRESENTATIONS_BIT_KHR;
#endif
    VK(CreateGraphicsPipelines(device,VK_NULL_HANDLE,1,&gi,NULL,&pipeline));

    VkCommandPoolCreateInfo pc={.sType=VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO,.queueFamilyIndex=family};
    VK(CreateCommandPool(device,&pc,NULL,&pool));
    VkCommandBufferAllocateInfo ca={.sType=VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,
        .commandPool=pool,.level=VK_COMMAND_BUFFER_LEVEL_PRIMARY,.commandBufferCount=1};
    VkCommandBuffer cmd;
    VK(AllocateCommandBuffers(device,&ca,&cmd));
    VkCommandBufferBeginInfo begin={.sType=VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
        .flags=VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT};
    VK(BeginCommandBuffer(cmd,&begin));
    VkRenderPassBeginInfo rp={.sType=VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO,.renderPass=pass,
        .framebuffer=fb,.renderArea={{0,0},{K60_WIDTH,K60_HEIGHT}}};
    CmdBeginRenderPass(cmd,&rp,VK_SUBPASS_CONTENTS_INLINE);
    CmdBindPipeline(cmd,VK_PIPELINE_BIND_POINT_GRAPHICS,pipeline);
    for (unsigned i=0;i<K60_RECTS;i++) {
        const struct k60_rect *r=&k60_scene[i];
        VkRect2D rect={{r->x,r->y},{r->width,r->height}};
        float rgba[]={r->r/255.0f,r->g/255.0f,r->b/255.0f,1.0f};
        CmdSetScissor(cmd,0,1,&rect);
        CmdPushConstants(cmd,layout,VK_SHADER_STAGE_FRAGMENT_BIT,0,sizeof(rgba),rgba);
        CmdDraw(cmd,3,1,0,0);
    }
    CmdEndRenderPass(cmd);
    VkImageMemoryBarrier barrier={.sType=VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
        .srcAccessMask=VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,.dstAccessMask=VK_ACCESS_TRANSFER_READ_BIT,
        .oldLayout=VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,.newLayout=VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
        .srcQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED,.dstQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED,
        .image=image,.subresourceRange={VK_IMAGE_ASPECT_COLOR_BIT,0,1,0,1}};
    CmdPipelineBarrier(cmd,VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,VK_PIPELINE_STAGE_TRANSFER_BIT,
                       0,0,NULL,0,NULL,1,&barrier);
    VkBufferImageCopy copy={.imageSubresource={VK_IMAGE_ASPECT_COLOR_BIT,0,0,1},
                            .imageExtent={K60_WIDTH,K60_HEIGHT,1}};
    CmdCopyImageToBuffer(cmd,image,VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,buffer,1,&copy);
    VkMemoryBarrier host={.sType=VK_STRUCTURE_TYPE_MEMORY_BARRIER,
        .srcAccessMask=VK_ACCESS_TRANSFER_WRITE_BIT,.dstAccessMask=VK_ACCESS_HOST_READ_BIT};
    CmdPipelineBarrier(cmd,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_PIPELINE_STAGE_HOST_BIT,
                       0,1,&host,0,NULL,0,NULL);
    VK(EndCommandBuffer(cmd));
#ifdef K60_CAPTURE_IR3
    REQUIRE(print_ir3(device,pipeline));
    printf("Recorded %u draws and the image copy. No queue submission or pixel result.\n",K60_RECTS);
#else
    VkFenceCreateInfo fc={.sType=VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
    VK(CreateFence(device,&fc,NULL,&fence));
    VkSubmitInfo submit={.sType=VK_STRUCTURE_TYPE_SUBMIT_INFO,.commandBufferCount=1,.pCommandBuffers=&cmd};
    VK(QueueSubmit(queue,1,&submit,fence));
    VkResult done=WaitForFences(device,1,&fence,VK_TRUE,UINT64_C(5000000000));
    if (done!=VK_SUCCESS) {
        // This standalone probe exits instead of freeing in-flight objects.
        fprintf(stderr,"GPU completion unconfirmed (%d). No readback.\n",(int)done);
        return 4;
    }
    VK(MapMemory(device,bmem,0,VK_WHOLE_SIZE,0,&mapped));
    VkMappedMemoryRange range={.sType=VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE,
        .memory=bmem,.offset=0,.size=VK_WHOLE_SIZE};
    VK(InvalidateMappedMemoryRanges(device,1,&range));
    const uint32_t *pixels=mapped;
    for (unsigned i=0;i<K60_PIXELS;i++) {
        if (pixels[i]!=k60_expected(i%K60_WIDTH,i/K60_WIDTH)) {
            fprintf(stderr,"Pixel mismatch at (%u,%u)\n",i%K60_WIDTH,i/K60_WIDTH);
            goto fail;
        }
    }
    if (argc==2 && strcmp(argv[1],"--require-a730")) {
        FILE *f=fopen(argv[1],"wbx");
        REQUIRE(f);
        size_t bytes=fwrite(pixels,1,K60_PIXELS*4,f);
        REQUIRE(fclose(f)==0 && bytes==K60_PIXELS*4);
    }
    printf("%s offscreen verified. %u draws, %u pixels, FNV-1a %08x\n",
           hardware ? "Turnip A730" : "CPU Vulkan reference",K60_RECTS,K60_PIXELS,k60_frame_hash(pixels));
#endif
    rc=0;
fail:
    if (mapped) UnmapMemory(device,bmem);
    if (fence) DestroyFence(device,fence,NULL);
    if (pool) DestroyCommandPool(device,pool,NULL);
    if (pipeline) DestroyPipeline(device,pipeline,NULL);
    if (layout) DestroyPipelineLayout(device,layout,NULL);
    if (frag) DestroyShaderModule(device,frag,NULL);
    if (vert) DestroyShaderModule(device,vert,NULL);
    if (fb) DestroyFramebuffer(device,fb,NULL);
    if (pass) DestroyRenderPass(device,pass,NULL);
    if (view) DestroyImageView(device,view,NULL);
    if (buffer) DestroyBuffer(device,buffer,NULL);
    if (image) DestroyImage(device,image,NULL);
    if (bmem) FreeMemory(device,bmem,NULL);
    if (imem) FreeMemory(device,imem,NULL);
    if (device && DestroyDevice) DestroyDevice(device,NULL);
    if (instance && DestroyInstance) DestroyInstance(instance,NULL);
    return rc;
}
