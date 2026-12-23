/* Vulkan Compute Tile Hasher Implementation (`shaders/cu_tile_hash.comp`). */
#include "cu/retina_vk.h"
#include "core/rosie_os_services.h"

#ifdef ROSIE_HAS_VULKAN
#include <vulkan/vulkan.h>
#include "cu_tile_hash_spv.h"
#endif

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef ROSIE_HAS_VULKAN

RosieCuVk *rosie_cu_vk_create(void) { return NULL; }
void rosie_cu_vk_destroy(RosieCuVk *vk) { (void)vk; }
bool rosie_cu_vk_hash_frame(RosieCuVk *vk,
                            const uint8_t *pixels, int32_t width, int32_t height,
                            int32_t stride, bool is_bgra,
                            RosieCuTileHash *tiles_out, size_t max_tiles,
                            double *elapsed_us) {
    (void)vk; (void)pixels; (void)width; (void)height; (void)stride;
    (void)is_bgra; (void)tiles_out; (void)max_tiles; (void)elapsed_us;
    return false;
}

#else

struct RosieCuVk {
    VkInstance            instance;
    VkPhysicalDevice      phys;
    VkDevice              device;
    uint32_t              queue_family;
    VkQueue               queue;
    VkCommandPool         cmd_pool;
    VkCommandBuffer       cmd;
    VkFence               fence;
    VkDescriptorSetLayout dsl;
    VkPipelineLayout      pipe_layout;
    VkPipeline            pipeline;
    VkDescriptorPool      desc_pool;
    VkDescriptorSet       desc_set;
    VkSampler             sampler;

    /* Lazily resized per-resolution resources */
    int32_t        img_w;
    int32_t        img_h;
    VkFormat       img_fmt;
    VkImage        image;
    VkDeviceMemory img_mem;
    VkImageView    img_view;

    VkBuffer       stage_buf;
    VkDeviceMemory stage_mem;
    void          *stage_mapped;
    VkDeviceSize   stage_size;

    VkBuffer       out_buf;
    VkDeviceMemory out_mem;
    void          *out_mapped;
    VkDeviceSize   out_size;
};

typedef struct {
    int32_t img_w;
    int32_t img_h;
    int32_t grid_cols;
    int32_t grid_rows;
} TilePushConsts;

static uint32_t find_mem_type(VkPhysicalDevice phys, uint32_t type_bits,
                              VkMemoryPropertyFlags req) {
    VkPhysicalDeviceMemoryProperties props;
    vkGetPhysicalDeviceMemoryProperties(phys, &props);
    for (uint32_t i = 0; i < props.memoryTypeCount; i++) {
        if ((type_bits & (1u << i)) && ((props.memoryTypes[i].propertyFlags & req) == req)) {
            return i;
        }
    }
    return UINT32_MAX;
}

static void destroy_frame_resources(RosieCuVk *vk) {
    if (!vk || !vk->device) return;
    if (vk->img_view)  { vkDestroyImageView(vk->device, vk->img_view, NULL); vk->img_view = VK_NULL_HANDLE; }
    if (vk->image)     { vkDestroyImage(vk->device, vk->image, NULL); vk->image = VK_NULL_HANDLE; }
    if (vk->img_mem)   { vkFreeMemory(vk->device, vk->img_mem, NULL); vk->img_mem = VK_NULL_HANDLE; }
    if (vk->stage_mapped) { vkUnmapMemory(vk->device, vk->stage_mem); vk->stage_mapped = NULL; }
    if (vk->stage_buf) { vkDestroyBuffer(vk->device, vk->stage_buf, NULL); vk->stage_buf = VK_NULL_HANDLE; }
    if (vk->stage_mem) { vkFreeMemory(vk->device, vk->stage_mem, NULL); vk->stage_mem = VK_NULL_HANDLE; }
    if (vk->out_mapped) { vkUnmapMemory(vk->device, vk->out_mem); vk->out_mapped = NULL; }
    if (vk->out_buf)   { vkDestroyBuffer(vk->device, vk->out_buf, NULL); vk->out_buf = VK_NULL_HANDLE; }
    if (vk->out_mem)   { vkFreeMemory(vk->device, vk->out_mem, NULL); vk->out_mem = VK_NULL_HANDLE; }
    vk->img_w = 0;
    vk->img_h = 0;
}

static bool ensure_frame_resources(RosieCuVk *vk, int32_t w, int32_t h, VkFormat fmt) {
    if (vk->img_w == w && vk->img_h == h && vk->img_fmt == fmt && vk->image) return true;
    vkDeviceWaitIdle(vk->device);
    destroy_frame_resources(vk);

    int32_t cols = (w + ROSIE_CU_TILE_SIZE - 1) / ROSIE_CU_TILE_SIZE;
    int32_t rows = (h + ROSIE_CU_TILE_SIZE - 1) / ROSIE_CU_TILE_SIZE;
    VkDeviceSize s_size = (VkDeviceSize)w * (VkDeviceSize)h * 4u;
    VkDeviceSize o_size = (VkDeviceSize)cols * (VkDeviceSize)rows * sizeof(RosieCuTileHash);

    /* 1. Device-local sampled image */
    VkImageCreateInfo ici = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,
        .imageType = VK_IMAGE_TYPE_2D,
        .format = fmt,
        .extent = { (uint32_t)w, (uint32_t)h, 1u },
        .mipLevels = 1u,
        .arrayLayers = 1u,
        .samples = VK_SAMPLE_COUNT_1_BIT,
        .tiling = VK_IMAGE_TILING_OPTIMAL,
        .usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
        .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
        .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED
    };
    if (vkCreateImage(vk->device, &ici, NULL, &vk->image) != VK_SUCCESS) goto fail;

    VkMemoryRequirements req;
    vkGetImageMemoryRequirements(vk->device, vk->image, &req);
    uint32_t mtype = find_mem_type(vk->phys, req.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    if (mtype == UINT32_MAX) goto fail;
    VkMemoryAllocateInfo mai = {
        .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
        .allocationSize = req.size,
        .memoryTypeIndex = mtype
    };
    if (vkAllocateMemory(vk->device, &mai, NULL, &vk->img_mem) != VK_SUCCESS) goto fail;
    if (vkBindImageMemory(vk->device, vk->image, vk->img_mem, 0) != VK_SUCCESS) goto fail;

    VkImageViewCreateInfo ivci = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,
        .image = vk->image,
        .viewType = VK_IMAGE_VIEW_TYPE_2D,
        .format = fmt,
        .subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 }
    };
    if (vkCreateImageView(vk->device, &ivci, NULL, &vk->img_view) != VK_SUCCESS) goto fail;

    /* 2. Host-visible upload staging buffer */
    VkBufferCreateInfo bci = {
        .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
        .size = s_size,
        .usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
        .sharingMode = VK_SHARING_MODE_EXCLUSIVE
    };
    if (vkCreateBuffer(vk->device, &bci, NULL, &vk->stage_buf) != VK_SUCCESS) goto fail;
    vkGetBufferMemoryRequirements(vk->device, vk->stage_buf, &req);
    mtype = find_mem_type(vk->phys, req.memoryTypeBits,
                          VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
    if (mtype == UINT32_MAX) goto fail;
    mai.allocationSize = req.size;
    mai.memoryTypeIndex = mtype;
    if (vkAllocateMemory(vk->device, &mai, NULL, &vk->stage_mem) != VK_SUCCESS) goto fail;
    if (vkBindBufferMemory(vk->device, vk->stage_buf, vk->stage_mem, 0) != VK_SUCCESS) goto fail;
    if (vkMapMemory(vk->device, vk->stage_mem, 0, s_size, 0, &vk->stage_mapped) != VK_SUCCESS) goto fail;
    vk->stage_size = s_size;

    /* 3. Host-visible coherent SSBO for tile hashes (~115 KB at 1440p) */
    bci.size = o_size;
    bci.usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT;
    if (vkCreateBuffer(vk->device, &bci, NULL, &vk->out_buf) != VK_SUCCESS) goto fail;
    vkGetBufferMemoryRequirements(vk->device, vk->out_buf, &req);
    mtype = find_mem_type(vk->phys, req.memoryTypeBits,
                          VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
    if (mtype == UINT32_MAX) goto fail;
    mai.allocationSize = req.size;
    mai.memoryTypeIndex = mtype;
    if (vkAllocateMemory(vk->device, &mai, NULL, &vk->out_mem) != VK_SUCCESS) goto fail;
    if (vkBindBufferMemory(vk->device, vk->out_buf, vk->out_mem, 0) != VK_SUCCESS) goto fail;
    if (vkMapMemory(vk->device, vk->out_mem, 0, o_size, 0, &vk->out_mapped) != VK_SUCCESS) goto fail;
    vk->out_size = o_size;

    /* 4. Update descriptor set */
    VkDescriptorImageInfo dii = {
        .sampler = vk->sampler,
        .imageView = vk->img_view,
        .imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL
    };
    VkDescriptorBufferInfo dbi = {
        .buffer = vk->out_buf,
        .offset = 0,
        .range = o_size
    };
    VkWriteDescriptorSet writes[2] = {
        {
            .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
            .dstSet = vk->desc_set,
            .dstBinding = 0u,
            .descriptorCount = 1u,
            .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
            .pImageInfo = &dii
        },
        {
            .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
            .dstSet = vk->desc_set,
            .dstBinding = 1u,
            .descriptorCount = 1u,
            .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
            .pBufferInfo = &dbi
        }
    };
    vkUpdateDescriptorSets(vk->device, 2u, writes, 0u, NULL);

    vk->img_w = w;
    vk->img_h = h;
    vk->img_fmt = fmt;
    return true;

fail:
    destroy_frame_resources(vk);
    return false;
}

RosieCuVk *rosie_cu_vk_create(void) {
    RosieCuVk *vk = (RosieCuVk *)calloc(1u, sizeof(*vk));
    if (!vk) return NULL;

    VkApplicationInfo app = {
        .sType = VK_STRUCTURE_TYPE_APPLICATION_INFO,
        .pApplicationName = "rosie-cu-retina",
        .apiVersion = VK_API_VERSION_1_2
    };
    VkInstanceCreateInfo ici = {
        .sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO,
        .pApplicationInfo = &app
    };
    if (vkCreateInstance(&ici, NULL, &vk->instance) != VK_SUCCESS) goto fail;

    uint32_t n_dev = 0;
    vkEnumeratePhysicalDevices(vk->instance, &n_dev, NULL);
    if (n_dev == 0u) goto fail;
    VkPhysicalDevice devs[8];
    if (n_dev > 8u) n_dev = 8u;
    vkEnumeratePhysicalDevices(vk->instance, &n_dev, devs);

    vk->queue_family = UINT32_MAX;
    for (uint32_t d = 0; d < n_dev; d++) {
        uint32_t nq = 0;
        vkGetPhysicalDeviceQueueFamilyProperties(devs[d], &nq, NULL);
        VkQueueFamilyProperties qprops[16];
        if (nq > 16u) nq = 16u;
        vkGetPhysicalDeviceQueueFamilyProperties(devs[d], &nq, qprops);
        for (uint32_t q = 0; q < nq; q++) {
            if (qprops[q].queueFlags & VK_QUEUE_COMPUTE_BIT) {
                vk->phys = devs[d];
                vk->queue_family = q;
                break;
            }
        }
        if (vk->phys) break;
    }
    if (!vk->phys) goto fail;

    float prio = 1.0f;
    VkDeviceQueueCreateInfo qci = {
        .sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO,
        .queueFamilyIndex = vk->queue_family,
        .queueCount = 1u,
        .pQueuePriorities = &prio
    };
    VkDeviceCreateInfo dci = {
        .sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO,
        .queueCreateInfoCount = 1u,
        .pQueueCreateInfos = &qci
    };
    if (vkCreateDevice(vk->phys, &dci, NULL, &vk->device) != VK_SUCCESS) goto fail;
    vkGetDeviceQueue(vk->device, vk->queue_family, 0u, &vk->queue);

    VkCommandPoolCreateInfo cpci = {
        .sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO,
        .flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT,
        .queueFamilyIndex = vk->queue_family
    };
    if (vkCreateCommandPool(vk->device, &cpci, NULL, &vk->cmd_pool) != VK_SUCCESS) goto fail;

    VkCommandBufferAllocateInfo cbai = {
        .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,
        .commandPool = vk->cmd_pool,
        .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY,
        .commandBufferCount = 1u
    };
    if (vkAllocateCommandBuffers(vk->device, &cbai, &vk->cmd) != VK_SUCCESS) goto fail;

    VkFenceCreateInfo fci = { .sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO };
    if (vkCreateFence(vk->device, &fci, NULL, &vk->fence) != VK_SUCCESS) goto fail;

    VkSamplerCreateInfo sci = {
        .sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO,
        .magFilter = VK_FILTER_NEAREST,
        .minFilter = VK_FILTER_NEAREST,
        .addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
        .addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
        .addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE
    };
    if (vkCreateSampler(vk->device, &sci, NULL, &vk->sampler) != VK_SUCCESS) goto fail;

    VkDescriptorSetLayoutBinding bindings[2] = {
        { .binding = 0u, .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
          .descriptorCount = 1u, .stageFlags = VK_SHADER_STAGE_COMPUTE_BIT },
        { .binding = 1u, .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
          .descriptorCount = 1u, .stageFlags = VK_SHADER_STAGE_COMPUTE_BIT }
    };
    VkDescriptorSetLayoutCreateInfo dslci = {
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
        .bindingCount = 2u,
        .pBindings = bindings
    };
    if (vkCreateDescriptorSetLayout(vk->device, &dslci, NULL, &vk->dsl) != VK_SUCCESS) goto fail;

    VkPushConstantRange pcr = {
        .stageFlags = VK_SHADER_STAGE_COMPUTE_BIT,
        .offset = 0u,
        .size = sizeof(TilePushConsts)
    };
    VkPipelineLayoutCreateInfo plci = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
        .setLayoutCount = 1u,
        .pSetLayouts = &vk->dsl,
        .pushConstantRangeCount = 1u,
        .pPushConstantRanges = &pcr
    };
    if (vkCreatePipelineLayout(vk->device, &plci, NULL, &vk->pipe_layout) != VK_SUCCESS) goto fail;

    VkShaderModuleCreateInfo smci = {
        .sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,
        .codeSize = sizeof(rosie_cu_tile_hash_spv),
        .pCode = rosie_cu_tile_hash_spv
    };
    VkShaderModule sm = VK_NULL_HANDLE;
    if (vkCreateShaderModule(vk->device, &smci, NULL, &sm) != VK_SUCCESS) goto fail;

    VkComputePipelineCreateInfo pci = {
        .sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO,
        .stage = {
            .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
            .stage = VK_SHADER_STAGE_COMPUTE_BIT,
            .module = sm,
            .pName = "main"
        },
        .layout = vk->pipe_layout
    };
    VkResult pr = vkCreateComputePipelines(vk->device, VK_NULL_HANDLE, 1u, &pci, NULL, &vk->pipeline);
    vkDestroyShaderModule(vk->device, sm, NULL);
    if (pr != VK_SUCCESS) goto fail;

    VkDescriptorPoolSize psizes[2] = {
        { VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1u },
        { VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1u }
    };
    VkDescriptorPoolCreateInfo dpci = {
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO,
        .maxSets = 1u,
        .poolSizeCount = 2u,
        .pPoolSizes = psizes
    };
    if (vkCreateDescriptorPool(vk->device, &dpci, NULL, &vk->desc_pool) != VK_SUCCESS) goto fail;

    VkDescriptorSetAllocateInfo dsai = {
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO,
        .descriptorPool = vk->desc_pool,
        .descriptorSetCount = 1u,
        .pSetLayouts = &vk->dsl
    };
    if (vkAllocateDescriptorSets(vk->device, &dsai, &vk->desc_set) != VK_SUCCESS) goto fail;

    return vk;

fail:
    rosie_cu_vk_destroy(vk);
    return NULL;
}

void rosie_cu_vk_destroy(RosieCuVk *vk) {
    if (!vk) return;
    if (vk->device) {
        vkDeviceWaitIdle(vk->device);
        destroy_frame_resources(vk);
        if (vk->desc_pool)   vkDestroyDescriptorPool(vk->device, vk->desc_pool, NULL);
        if (vk->pipeline)    vkDestroyPipeline(vk->device, vk->pipeline, NULL);
        if (vk->pipe_layout) vkDestroyPipelineLayout(vk->device, vk->pipe_layout, NULL);
        if (vk->dsl)         vkDestroyDescriptorSetLayout(vk->device, vk->dsl, NULL);
        if (vk->sampler)     vkDestroySampler(vk->device, vk->sampler, NULL);
        if (vk->fence)       vkDestroyFence(vk->device, vk->fence, NULL);
        if (vk->cmd_pool)    vkDestroyCommandPool(vk->device, vk->cmd_pool, NULL);
        vkDestroyDevice(vk->device, NULL);
    }
    if (vk->instance) vkDestroyInstance(vk->instance, NULL);
    free(vk);
}

bool rosie_cu_vk_hash_frame(RosieCuVk *vk,
                            const uint8_t *pixels, int32_t width, int32_t height,
                            int32_t stride, bool is_bgra,
                            RosieCuTileHash *tiles_out, size_t max_tiles,
                            double *elapsed_us) {
    if (!vk || !pixels || !tiles_out || width <= 0 || height <= 0) return false;
    int32_t cols = (width + ROSIE_CU_TILE_SIZE - 1) / ROSIE_CU_TILE_SIZE;
    int32_t rows = (height + ROSIE_CU_TILE_SIZE - 1) / ROSIE_CU_TILE_SIZE;
    size_t n_tiles = (size_t)cols * (size_t)rows;
    if (n_tiles > max_tiles) return false;

    VkFormat fmt = is_bgra ? VK_FORMAT_B8G8R8A8_UNORM : VK_FORMAT_R8G8B8A8_UNORM;
    if (!ensure_frame_resources(vk, width, height, fmt)) return false;

    uint64_t t0 = rosie_cu_monotonic_us();

    /* Copy rows into host-visible staging buffer */
    size_t row_bytes = (size_t)width * 4u;
    if ((size_t)stride == row_bytes) {
        memcpy(vk->stage_mapped, pixels, row_bytes * (size_t)height);
    } else {
        uint8_t *dst = (uint8_t *)vk->stage_mapped;
        for (int32_t y = 0; y < height; y++) {
            memcpy(dst + (size_t)y * row_bytes, pixels + (size_t)y * (size_t)stride, row_bytes);
        }
    }

    vkResetFences(vk->device, 1u, &vk->fence);
    vkResetCommandBuffer(vk->cmd, 0u);

    VkCommandBufferBeginInfo bi = {
        .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
        .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT
    };
    if (vkBeginCommandBuffer(vk->cmd, &bi) != VK_SUCCESS) return false;

    /* Transition UNDEFINED -> TRANSFER_DST_OPTIMAL */
    VkImageMemoryBarrier b1 = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
        .srcAccessMask = 0u,
        .dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
        .oldLayout = VK_IMAGE_LAYOUT_UNDEFINED,
        .newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
        .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .image = vk->image,
        .subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 }
    };
    vkCmdPipelineBarrier(vk->cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                         VK_PIPELINE_STAGE_TRANSFER_BIT, 0u, 0, NULL, 0, NULL, 1u, &b1);

    VkBufferImageCopy region = {
        .imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 },
        .imageExtent = { (uint32_t)width, (uint32_t)height, 1u }
    };
    vkCmdCopyBufferToImage(vk->cmd, vk->stage_buf, vk->image,
                           VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1u, &region);

    /* Transition TRANSFER_DST -> SHADER_READ_ONLY */
    VkImageMemoryBarrier b2 = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
        .srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
        .dstAccessMask = VK_ACCESS_SHADER_READ_BIT,
        .oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
        .newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
        .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .image = vk->image,
        .subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 }
    };
    vkCmdPipelineBarrier(vk->cmd, VK_PIPELINE_STAGE_TRANSFER_BIT,
                         VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0u, 0, NULL, 0, NULL, 1u, &b2);

    vkCmdBindPipeline(vk->cmd, VK_PIPELINE_BIND_POINT_COMPUTE, vk->pipeline);
    vkCmdBindDescriptorSets(vk->cmd, VK_PIPELINE_BIND_POINT_COMPUTE,
                            vk->pipe_layout, 0u, 1u, &vk->desc_set, 0u, NULL);

    TilePushConsts pc = { width, height, cols, rows };
    vkCmdPushConstants(vk->cmd, vk->pipe_layout, VK_SHADER_STAGE_COMPUTE_BIT,
                       0u, sizeof(pc), &pc);
    vkCmdDispatch(vk->cmd, (uint32_t)cols, (uint32_t)rows, 1u);

    VkMemoryBarrier mb = {
        .sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER,
        .srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT,
        .dstAccessMask = VK_ACCESS_HOST_READ_BIT
    };
    vkCmdPipelineBarrier(vk->cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                         VK_PIPELINE_STAGE_HOST_BIT, 0u, 1u, &mb, 0, NULL, 0, NULL);

    if (vkEndCommandBuffer(vk->cmd) != VK_SUCCESS) return false;

    VkSubmitInfo si = {
        .sType = VK_STRUCTURE_TYPE_SUBMIT_INFO,
        .commandBufferCount = 1u,
        .pCommandBuffers = &vk->cmd
    };
    if (vkQueueSubmit(vk->queue, 1u, &si, vk->fence) != VK_SUCCESS) return false;
    if (vkWaitForFences(vk->device, 1u, &vk->fence, VK_TRUE, 250000000ULL) != VK_SUCCESS) return false;

    memcpy(tiles_out, vk->out_mapped, n_tiles * sizeof(RosieCuTileHash));
    if (elapsed_us) *elapsed_us = (double)(rosie_cu_monotonic_us() - t0);
    return true;
}

#endif /* ROSIE_HAS_VULKAN */
