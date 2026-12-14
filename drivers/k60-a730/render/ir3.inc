// SPDX-License-Identifier: GPL-2.0-only
// Host only. See tu_pipeline.cc:5238-5247,5299-5368 (3b45ed48).
// Capture the final Adreno disassembly for both shader stages. Driver
// intermediate text is diagnostic data, never an executable command buffer.
#if defined(_WIN32)
#error The no-op DRM shader compiler is a Linux-only test
#endif
static int print_ir3(VkDevice device,VkPipeline pipeline)
{
    PFN_vkGetPipelineExecutablePropertiesKHR properties =
        (PFN_vkGetPipelineExecutablePropertiesKHR)GetDeviceProcAddr(device,"vkGetPipelineExecutablePropertiesKHR");
    PFN_vkGetPipelineExecutableInternalRepresentationsKHR representations =
        (PFN_vkGetPipelineExecutableInternalRepresentationsKHR)GetDeviceProcAddr(
            device,"vkGetPipelineExecutableInternalRepresentationsKHR");
    if (!properties || !representations) return 0;
    VkPipelineInfoKHR info={.sType=VK_STRUCTURE_TYPE_PIPELINE_INFO_KHR,.pipeline=pipeline};
    VkPipelineExecutablePropertiesKHR exe[8]={0};
    uint32_t count=8;
    for (unsigned i=0;i<8;i++) exe[i].sType=VK_STRUCTURE_TYPE_PIPELINE_EXECUTABLE_PROPERTIES_KHR;
    if (properties(device,&info,&count,exe)!=VK_SUCCESS || !count || count>8) return 0;
    VkShaderStageFlags captured=0;
    for (unsigned i=0;i<count;i++) {
        VkPipelineExecutableInfoKHR ei={.sType=VK_STRUCTURE_TYPE_PIPELINE_EXECUTABLE_INFO_KHR,
            .pipeline=pipeline,.executableIndex=i};
        VkPipelineExecutableInternalRepresentationKHR ir[8]={0};
        uint32_t n=8;
        for (unsigned j=0;j<8;j++)
            ir[j].sType=VK_STRUCTURE_TYPE_PIPELINE_EXECUTABLE_INTERNAL_REPRESENTATION_KHR;
        if (representations(device,&ei,&n,ir)!=VK_SUCCESS || !n || n>8) return 0;
        for (unsigned j=0;j<n;j++) {
            if (!ir[j].isText || strcmp(ir[j].name,"IR3 Assembly")) continue;
            size_t bytes=ir[j].dataSize;
            if (bytes<2 || bytes>1048576) return 0;
            char *text=malloc(bytes);
            if (!text) return 0;
            ir[j].pData=text;
            uint32_t actual=n;
            int valid=representations(device,&ei,&actual,ir)==VK_SUCCESS && actual==n &&
                ir[j].dataSize==bytes && text[bytes-1]==0 && strlen(text)+1==bytes;
            if (valid) {
                printf("IR3 stage=%u executable=%.*s\n%s\n",exe[i].stages,
                       VK_MAX_DESCRIPTION_SIZE,exe[i].name,text);
                captured|=exe[i].stages;
            }
            ir[j].pData=NULL;
            free(text);
            if (!valid) return 0;
        }
    }
    return captured==(VK_SHADER_STAGE_VERTEX_BIT|VK_SHADER_STAGE_FRAGMENT_BIT);
}
