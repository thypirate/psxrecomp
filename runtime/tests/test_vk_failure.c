/* Real Vulkan renderer with controllable Vulkan-result failures. */
#include "psx_sdl.h"
#if defined(PSX_SDL3)
#include <SDL3/SDL_vulkan.h>
#else
#include <SDL_vulkan.h>
#endif
#define VK_NO_PROTOTYPES
#include <vulkan/vulkan.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static PFN_vkGetInstanceProcAddr real_gipa;
static PFN_vkGetDeviceProcAddr real_gdpa;

/* The renderer defines these too. They are only declared here, so that the
 * wrappers can look at them and a frozen renderer without them still builds. */
static int s_failed;
static const char *s_failure_op;
static VkResult s_failure_result;

/* One failure on demand: the n-th call, or the n-th call with one name. */
static unsigned call_count, fail_n, named_seen, named_n;
static const char *named_op, *fired_name;
static VkResult fail_result = VK_SUCCESS;
static int armed, fired, stop_after_failure;
static int fail_always;   /* a named call goes on failing */

/* What the renderer did. */
static unsigned forbidden_after_failure, commands_after_failure;
static unsigned swapchain_creates, presents_reached, messages;
static int live_instances, live_devices;
static char last_message[512];

static unsigned extent_zero_once;
static int long_lists;   /* list queries answer with more entries than the renderer asks for */
enum { LONG_LIST = 24 };

static int is_forbidden(const char *name) {
    return !strcmp(name, "vkBeginCommandBuffer") ||
           !strcmp(name, "vkQueueSubmit") ||
           !strcmp(name, "vkAcquireNextImageKHR") ||
           !strcmp(name, "vkQueuePresentKHR");
}

/* A lost device stays lost, whether the renderer noticed it or not. After any
 * other error Vulkan work must stop only when the renderer gave up. */
static int device_stopped(void) {
    return fired && stop_after_failure && (fail_result == VK_ERROR_DEVICE_LOST || s_failed);
}

/* Even a lost device must be drained before its objects are destroyed. */
static int must_drain(const char *name) {
    return device_stopped() && (!strcmp(name, "vkDeviceWaitIdle") || !strcmp(name, "vkQueueWaitIdle"));
}

static struct { const char *name; unsigned number; } first_calls[128];
static unsigned first_call_count;

static void note_first_call(const char *name) {
    for (unsigned i = 0; i < first_call_count; ++i)
        if (!strcmp(first_calls[i].name, name)) return;
    if (first_call_count == sizeof first_calls / sizeof *first_calls) return;
    first_calls[first_call_count].name = name;
    first_calls[first_call_count++].number = call_count;
}

static VkResult before_result_call(const char *name) {
    ++call_count;
    note_first_call(name);
    if (!strcmp(name, "vkCreateSwapchainKHR")) ++swapchain_creates;
    if (device_stopped()) {
        if (is_forbidden(name)) ++forbidden_after_failure;
        return VK_ERROR_DEVICE_LOST;
    }
    if (fired && fail_always && named_op && !strcmp(named_op, name)) return fail_result;
    if (!armed || fired) return VK_SUCCESS;
    if ((!named_op && call_count == fail_n) ||
        (named_op && !strcmp(named_op, name) && ++named_seen == named_n)) {
        fired = 1;
        fired_name = name;
        return fail_result;
    }
    return VK_SUCCESS;
}

static void note_success(const char *name) {
    if (!strcmp(name, "vkCreateInstance")) ++live_instances;
    if (!strcmp(name, "vkCreateDevice")) ++live_devices;
}

static void arm(const char *name, unsigned n, VkResult result, int stop) {
    call_count = named_seen = 0;
    fail_n = named_n = n;
    named_op = name;
    fired_name = NULL;
    fail_result = result;
    armed = 1;
    fired = 0;
    stop_after_failure = stop;
    forbidden_after_failure = commands_after_failure = messages = 0;
}
static void arm_nth(unsigned n, VkResult result, int stop) { arm(NULL, n, result, stop); }
static void arm_named(const char *name, unsigned n, VkResult result, int stop) { arm(name, n, result, stop); }

static void disarm(void) {
    armed = 0;
    named_op = NULL;
}

#define VKERR_RESULT_LIST(X) \
    X(vkCreateInstance, (const VkInstanceCreateInfo *a, const VkAllocationCallbacks *b, VkInstance *c), (a,b,c)) \
    X(vkEnumerateInstanceExtensionProperties, (const char *a, uint32_t *b, VkExtensionProperties *c), (a,b,c)) \
    X(vkEnumerateInstanceLayerProperties, (uint32_t *a, VkLayerProperties *b), (a,b)) \
    X(vkGetPhysicalDeviceSurfaceSupportKHR, (VkPhysicalDevice a, uint32_t b, VkSurfaceKHR c, VkBool32 *d), (a,b,c,d)) \
    X(vkCreateDevice, (VkPhysicalDevice a, const VkDeviceCreateInfo *b, const VkAllocationCallbacks *c, VkDevice *d), (a,b,c,d)) \
    X(vkDeviceWaitIdle, (VkDevice a), (a)) \
    X(vkQueueWaitIdle, (VkQueue a), (a)) \
    X(vkCreateSwapchainKHR, (VkDevice a, const VkSwapchainCreateInfoKHR *b, const VkAllocationCallbacks *c, VkSwapchainKHR *d), (a,b,c,d)) \
    X(vkGetSwapchainImagesKHR, (VkDevice a, VkSwapchainKHR b, uint32_t *c, VkImage *d), (a,b,c,d)) \
    X(vkCreateImageView, (VkDevice a, const VkImageViewCreateInfo *b, const VkAllocationCallbacks *c, VkImageView *d), (a,b,c,d)) \
    X(vkCreateImage, (VkDevice a, const VkImageCreateInfo *b, const VkAllocationCallbacks *c, VkImage *d), (a,b,c,d)) \
    X(vkBindImageMemory, (VkDevice a, VkImage b, VkDeviceMemory c, VkDeviceSize d), (a,b,c,d)) \
    X(vkCreateBuffer, (VkDevice a, const VkBufferCreateInfo *b, const VkAllocationCallbacks *c, VkBuffer *d), (a,b,c,d)) \
    X(vkBindBufferMemory, (VkDevice a, VkBuffer b, VkDeviceMemory c, VkDeviceSize d), (a,b,c,d)) \
    X(vkAllocateMemory, (VkDevice a, const VkMemoryAllocateInfo *b, const VkAllocationCallbacks *c, VkDeviceMemory *d), (a,b,c,d)) \
    X(vkMapMemory, (VkDevice a, VkDeviceMemory b, VkDeviceSize c, VkDeviceSize d, VkMemoryMapFlags e, void **f), (a,b,c,d,e,f)) \
    X(vkCreateCommandPool, (VkDevice a, const VkCommandPoolCreateInfo *b, const VkAllocationCallbacks *c, VkCommandPool *d), (a,b,c,d)) \
    X(vkResetCommandPool, (VkDevice a, VkCommandPool b, VkCommandPoolResetFlags c), (a,b,c)) \
    X(vkAllocateCommandBuffers, (VkDevice a, const VkCommandBufferAllocateInfo *b, VkCommandBuffer *c), (a,b,c)) \
    X(vkBeginCommandBuffer, (VkCommandBuffer a, const VkCommandBufferBeginInfo *b), (a,b)) \
    X(vkEndCommandBuffer, (VkCommandBuffer a), (a)) \
    X(vkResetCommandBuffer, (VkCommandBuffer a, VkCommandBufferResetFlags b), (a,b)) \
    X(vkQueueSubmit, (VkQueue a, uint32_t b, const VkSubmitInfo *c, VkFence d), (a,b,c,d)) \
    X(vkCreateSemaphore, (VkDevice a, const VkSemaphoreCreateInfo *b, const VkAllocationCallbacks *c, VkSemaphore *d), (a,b,c,d)) \
    X(vkCreateFence, (VkDevice a, const VkFenceCreateInfo *b, const VkAllocationCallbacks *c, VkFence *d), (a,b,c,d)) \
    X(vkWaitForFences, (VkDevice a, uint32_t b, const VkFence *c, VkBool32 d, uint64_t e), (a,b,c,d,e)) \
    X(vkGetFenceStatus, (VkDevice a, VkFence b), (a,b)) \
    X(vkResetFences, (VkDevice a, uint32_t b, const VkFence *c), (a,b,c)) \
    X(vkCreateRenderPass, (VkDevice a, const VkRenderPassCreateInfo *b, const VkAllocationCallbacks *c, VkRenderPass *d), (a,b,c,d)) \
    X(vkCreateFramebuffer, (VkDevice a, const VkFramebufferCreateInfo *b, const VkAllocationCallbacks *c, VkFramebuffer *d), (a,b,c,d)) \
    X(vkCreateShaderModule, (VkDevice a, const VkShaderModuleCreateInfo *b, const VkAllocationCallbacks *c, VkShaderModule *d), (a,b,c,d)) \
    X(vkCreatePipelineLayout, (VkDevice a, const VkPipelineLayoutCreateInfo *b, const VkAllocationCallbacks *c, VkPipelineLayout *d), (a,b,c,d)) \
    X(vkCreatePipelineCache, (VkDevice a, const VkPipelineCacheCreateInfo *b, const VkAllocationCallbacks *c, VkPipelineCache *d), (a,b,c,d)) \
    X(vkGetPipelineCacheData, (VkDevice a, VkPipelineCache b, size_t *c, void *d), (a,b,c,d)) \
    X(vkCreateGraphicsPipelines, (VkDevice a, VkPipelineCache b, uint32_t c, const VkGraphicsPipelineCreateInfo *d, const VkAllocationCallbacks *e, VkPipeline *f), (a,b,c,d,e,f)) \
    X(vkCreateComputePipelines, (VkDevice a, VkPipelineCache b, uint32_t c, const VkComputePipelineCreateInfo *d, const VkAllocationCallbacks *e, VkPipeline *f), (a,b,c,d,e,f)) \
    X(vkCreateDescriptorSetLayout, (VkDevice a, const VkDescriptorSetLayoutCreateInfo *b, const VkAllocationCallbacks *c, VkDescriptorSetLayout *d), (a,b,c,d)) \
    X(vkCreateDescriptorPool, (VkDevice a, const VkDescriptorPoolCreateInfo *b, const VkAllocationCallbacks *c, VkDescriptorPool *d), (a,b,c,d)) \
    X(vkAllocateDescriptorSets, (VkDevice a, const VkDescriptorSetAllocateInfo *b, VkDescriptorSet *c), (a,b,c)) \
    X(vkCreateSampler, (VkDevice a, const VkSamplerCreateInfo *b, const VkAllocationCallbacks *c, VkSampler *d), (a,b,c,d))

#define DECLARE_RESULT(name, params, args) static PFN_##name real_##name;
VKERR_RESULT_LIST(DECLARE_RESULT)
#undef DECLARE_RESULT

#define DEFINE_RESULT(name, params, args) \
    static VkResult VKAPI_CALL wrap_##name params { \
        const int drain = must_drain(#name); \
        const VkResult forced = before_result_call(#name); \
        if (forced != VK_SUCCESS) { \
            if (drain) (void)real_##name args; \
            return forced; \
        } \
        const VkResult result = real_##name args; \
        if (result == VK_SUCCESS) note_success(#name); \
        return result; \
    }
VKERR_RESULT_LIST(DEFINE_RESULT)
#undef DEFINE_RESULT

/* List queries. With long_lists the real entries come last but one, behind
 * others that the renderer does not want. The first call reports one entry
 * less, as if the list had grown, so the second gets VK_INCOMPLETE. */
static void pad_device(VkPhysicalDevice *out, const VkPhysicalDevice *real) { *out = *real; }
static void pad_format(VkSurfaceFormatKHR *out, const VkSurfaceFormatKHR *real) {
    *out = *real;
    out->format = VK_FORMAT_R5G6B5_UNORM_PACK16;
}
static void pad_mode(VkPresentModeKHR *out, const VkPresentModeKHR *real) {
    (void)real;
    *out = VK_PRESENT_MODE_FIFO_RELAXED_KHR;
}
#define VKERR_QUERY_LIST(X) \
    X(vkEnumeratePhysicalDevices, VkPhysicalDevice, pad_device, (VkInstance a, uint32_t *n, VkPhysicalDevice *out), (a, &real, all)) \
    X(vkGetPhysicalDeviceSurfaceFormatsKHR, VkSurfaceFormatKHR, pad_format, (VkPhysicalDevice a, VkSurfaceKHR b, uint32_t *n, VkSurfaceFormatKHR *out), (a, b, &real, all)) \
    X(vkGetPhysicalDeviceSurfacePresentModesKHR, VkPresentModeKHR, pad_mode, (VkPhysicalDevice a, VkSurfaceKHR b, uint32_t *n, VkPresentModeKHR *out), (a, b, &real, all))

#define DEFINE_QUERY(name, type, pad, params, args) \
    static PFN_##name real_##name; \
    static VkResult VKAPI_CALL wrap_##name params { \
        const VkResult forced = before_result_call(#name); \
        if (forced != VK_SUCCESS) return forced; \
        type all[LONG_LIST]; \
        uint32_t real = LONG_LIST - 1; \
        const VkResult result = real_##name args; \
        if (result != VK_SUCCESS || !real) { *n = 0; return result; } \
        const uint32_t total = long_lists ? LONG_LIST : real; \
        if (!out) { *n = long_lists ? total - 1 : total; return VK_SUCCESS; } \
        if (*n > total) *n = total; \
        for (uint32_t i = 0; i < *n; ++i) { \
            const uint32_t first = long_lists ? total - 1 - real : 0; \
            if (i >= first && i - first < real) out[i] = all[i - first]; \
            else pad(&out[i], &all[0]); \
        } \
        return *n < total ? VK_INCOMPLETE : VK_SUCCESS; \
    }
VKERR_QUERY_LIST(DEFINE_QUERY)
#undef DEFINE_QUERY

static PFN_vkDestroyInstance real_vkDestroyInstance;
static PFN_vkDestroyDevice real_vkDestroyDevice;
static void VKAPI_CALL wrap_vkDestroyInstance(VkInstance a, const VkAllocationCallbacks *b) {
    if (a) --live_instances;
    real_vkDestroyInstance(a, b);
}
static void VKAPI_CALL wrap_vkDestroyDevice(VkDevice a, const VkAllocationCallbacks *b) {
    if (a) --live_devices;
    real_vkDestroyDevice(a, b);
}

static PFN_vkGetPhysicalDeviceSurfaceCapabilitiesKHR real_vkGetPhysicalDeviceSurfaceCapabilitiesKHR;
static VkResult VKAPI_CALL wrap_vkGetPhysicalDeviceSurfaceCapabilitiesKHR(
    VkPhysicalDevice a, VkSurfaceKHR b, VkSurfaceCapabilitiesKHR *c) {
    VkResult forced = before_result_call("vkGetPhysicalDeviceSurfaceCapabilitiesKHR");
    if (forced != VK_SUCCESS) return forced;
    VkResult result = real_vkGetPhysicalDeviceSurfaceCapabilitiesKHR(a, b, c);
    if (result == VK_SUCCESS && extent_zero_once) {
        extent_zero_once = 0;
        c->currentExtent.width = 0;
        c->currentExtent.height = 0;
    }
    return result;
}

static PFN_vkAcquireNextImageKHR real_vkAcquireNextImageKHR;
static PFN_vkQueuePresentKHR real_vkQueuePresentKHR;
static VkResult VKAPI_CALL wrap_vkAcquireNextImageKHR(
    VkDevice a, VkSwapchainKHR b, uint64_t c, VkSemaphore d, VkFence e, uint32_t *f) {
    VkResult forced = before_result_call("vkAcquireNextImageKHR");
    if (forced == VK_SUBOPTIMAL_KHR) {
        VkResult result = real_vkAcquireNextImageKHR(a, b, c, d, e, f);
        return result == VK_SUCCESS ? forced : result;
    }
    return forced == VK_SUCCESS ? real_vkAcquireNextImageKHR(a, b, c, d, e, f) : forced;
}
static VkResult VKAPI_CALL wrap_vkQueuePresentKHR(VkQueue a, const VkPresentInfoKHR *b) {
    VkResult forced = before_result_call("vkQueuePresentKHR");
    if (forced != VK_SUCCESS && forced != VK_ERROR_OUT_OF_DATE_KHR && forced != VK_SUBOPTIMAL_KHR)
        return forced;
    const VkResult result = real_vkQueuePresentKHR(a, b);
    if (result != VK_SUCCESS && result != VK_SUBOPTIMAL_KHR) return result;
    ++presents_reached;
    return forced == VK_SUCCESS ? result : forced;
}

#define VKERR_COMMAND_LIST(X) \
    X(vkCmdPipelineBarrier, (VkCommandBuffer a, VkPipelineStageFlags b, VkPipelineStageFlags c, VkDependencyFlags d, uint32_t e, const VkMemoryBarrier *f, uint32_t g, const VkBufferMemoryBarrier *h, uint32_t i, const VkImageMemoryBarrier *j), (a,b,c,d,e,f,g,h,i,j)) \
    X(vkCmdClearColorImage, (VkCommandBuffer a, VkImage b, VkImageLayout c, const VkClearColorValue *d, uint32_t e, const VkImageSubresourceRange *f), (a,b,c,d,e,f)) \
    X(vkCmdClearDepthStencilImage, (VkCommandBuffer a, VkImage b, VkImageLayout c, const VkClearDepthStencilValue *d, uint32_t e, const VkImageSubresourceRange *f), (a,b,c,d,e,f)) \
    X(vkCmdCopyBufferToImage, (VkCommandBuffer a, VkBuffer b, VkImage c, VkImageLayout d, uint32_t e, const VkBufferImageCopy *f), (a,b,c,d,e,f)) \
    X(vkCmdCopyImageToBuffer, (VkCommandBuffer a, VkImage b, VkImageLayout c, VkBuffer d, uint32_t e, const VkBufferImageCopy *f), (a,b,c,d,e,f)) \
    X(vkCmdBlitImage, (VkCommandBuffer a, VkImage b, VkImageLayout c, VkImage d, VkImageLayout e, uint32_t f, const VkImageBlit *g, VkFilter h), (a,b,c,d,e,f,g,h)) \
    X(vkCmdCopyImage, (VkCommandBuffer a, VkImage b, VkImageLayout c, VkImage d, VkImageLayout e, uint32_t f, const VkImageCopy *g), (a,b,c,d,e,f,g)) \
    X(vkCmdBeginRenderPass, (VkCommandBuffer a, const VkRenderPassBeginInfo *b, VkSubpassContents c), (a,b,c)) \
    X(vkCmdEndRenderPass, (VkCommandBuffer a), (a)) \
    X(vkCmdBindPipeline, (VkCommandBuffer a, VkPipelineBindPoint b, VkPipeline c), (a,b,c)) \
    X(vkCmdBindVertexBuffers, (VkCommandBuffer a, uint32_t b, uint32_t c, const VkBuffer *d, const VkDeviceSize *e), (a,b,c,d,e)) \
    X(vkCmdBindDescriptorSets, (VkCommandBuffer a, VkPipelineBindPoint b, VkPipelineLayout c, uint32_t d, uint32_t e, const VkDescriptorSet *f, uint32_t g, const uint32_t *h), (a,b,c,d,e,f,g,h)) \
    X(vkCmdPushConstants, (VkCommandBuffer a, VkPipelineLayout b, VkShaderStageFlags c, uint32_t d, uint32_t e, const void *f), (a,b,c,d,e,f)) \
    X(vkCmdSetViewport, (VkCommandBuffer a, uint32_t b, uint32_t c, const VkViewport *d), (a,b,c,d)) \
    X(vkCmdSetScissor, (VkCommandBuffer a, uint32_t b, uint32_t c, const VkRect2D *d), (a,b,c,d)) \
    X(vkCmdSetStencilReference, (VkCommandBuffer a, VkStencilFaceFlags b, uint32_t c), (a,b,c)) \
    X(vkCmdDispatch, (VkCommandBuffer a, uint32_t b, uint32_t c, uint32_t d), (a,b,c,d)) \
    X(vkCmdDraw, (VkCommandBuffer a, uint32_t b, uint32_t c, uint32_t d, uint32_t e), (a,b,c,d,e)) \
    X(vkCmdClearAttachments, (VkCommandBuffer a, uint32_t b, const VkClearAttachment *c, uint32_t d, const VkClearRect *e), (a,b,c,d,e))

#define DECLARE_COMMAND(name, params, args) static PFN_##name real_##name;
VKERR_COMMAND_LIST(DECLARE_COMMAND)
#undef DECLARE_COMMAND

#define DEFINE_COMMAND(name, params, args) \
    static void VKAPI_CALL wrap_##name params { \
        if (device_stopped()) { ++commands_after_failure; return; } \
        real_##name args; \
    }
VKERR_COMMAND_LIST(DEFINE_COMMAND)
#undef DEFINE_COMMAND

#define MAP_INSTANCE(fn) \
    if (!strcmp(proc_name, #fn)) { \
        real_##fn = (PFN_##fn)real_gipa(instance, proc_name); \
        return (PFN_vkVoidFunction)wrap_##fn; \
    }
#define MAP_DEVICE(fn) \
    if (!strcmp(proc_name, #fn)) { \
        real_##fn = (PFN_##fn)real_gdpa(device, proc_name); \
        return (PFN_vkVoidFunction)wrap_##fn; \
    }
#define MAP_INSTANCE_ENTRY(fn, params, args) MAP_INSTANCE(fn)
#define MAP_INSTANCE_QUERY(fn, type, pad, params, args) MAP_INSTANCE(fn)
#define MAP_DEVICE_ENTRY(fn, params, args) MAP_DEVICE(fn)

static PFN_vkVoidFunction VKAPI_CALL vkerr_gdpa(VkDevice device, const char *proc_name) {
    if (!real_gdpa) return NULL;
    VKERR_RESULT_LIST(MAP_DEVICE_ENTRY)
    VKERR_COMMAND_LIST(MAP_DEVICE_ENTRY)
    MAP_DEVICE(vkAcquireNextImageKHR)
    MAP_DEVICE(vkQueuePresentKHR)
    MAP_DEVICE(vkDestroyDevice)
    return real_gdpa(device, proc_name);
}

static PFN_vkVoidFunction VKAPI_CALL vkerr_gipa(VkInstance instance, const char *proc_name) {
    if (!strcmp(proc_name, "vkGetDeviceProcAddr")) {
        real_gdpa = (PFN_vkGetDeviceProcAddr)real_gipa(instance, proc_name);
        return (PFN_vkVoidFunction)vkerr_gdpa;
    }
    VKERR_RESULT_LIST(MAP_INSTANCE_ENTRY)
    VKERR_QUERY_LIST(MAP_INSTANCE_QUERY)
    MAP_INSTANCE(vkGetPhysicalDeviceSurfaceCapabilitiesKHR)
    MAP_INSTANCE(vkDestroyInstance)
    return real_gipa(instance, proc_name);
}

static PFN_vkGetInstanceProcAddr vkerr_get_proc(void) {
    real_gipa = (PFN_vkGetInstanceProcAddr)SDL_Vulkan_GetVkGetInstanceProcAddr();
    return vkerr_gipa;
}

/* Counts what the renderer tells the player. The device name is no message. */
static int counted_fprintf(FILE *file, const char *format, ...) {
    char text[512];
    va_list args;
    va_start(args, format);
    const int length = vsnprintf(text, sizeof text, format, args);
    va_end(args);
    if (file == stdout && !strstr(text, "device = ")) {
        ++messages;
        memcpy(last_message, text, sizeof last_message);
    }
    fputs(text, file);
    return length;
}

#define SDL_Vulkan_GetVkGetInstanceProcAddr vkerr_get_proc
#define fprintf counted_fprintf
#define PSX_HAVE_VULKAN 1
#ifndef PSX_VK_RENDERER_SOURCE
#define PSX_VK_RENDERER_SOURCE "../src/gpu_vk_renderer.c"
#endif
#include PSX_VK_RENDERER_SOURCE
#undef fprintf
#undef SDL_Vulkan_GetVkGetInstanceProcAddr

static uint16_t vram[1024 * 512];
static uint32_t *osd_pixels;
static int osd_width = 2, osd_height = 2;
static int osd_enabled;
static int failures;

void gpu_depth24_upload_span_reset(void) {}
size_t vk_pipeline_file_read(const char *a, const char *b, void *c, size_t d) {
    (void)a; (void)b; (void)c; (void)d; return 0;
}
void vk_pipeline_file_write(const char *a, const char *b, const void *c, size_t d) {
    (void)a; (void)b; (void)c; (void)d;
}
uint32_t psx_mod_gpu_dma_memory_alloc(uint32_t n, uint32_t a) { (void)n; (void)a; return 0; }
int psx_mod_host_output_scope(void) { return 0; }
uint32_t psx_mod_read_word(uint32_t a) { (void)a; return 0; }
int g_psx_vram_dirty_tracking, g_psx_render_pass_active;
uint64_t s_frame_count;
void gpu_vram_dirty_mark_row_impl(uint32_t y) { (void)y; }
void gpu_vram_dirty_mark_rect(int x, int y, int w, int h) { (void)x; (void)y; (void)w; (void)h; }
void gpu_vram_dirty_mark_all(void) {}
int psx_netplay_active(void) { return 0; }
GrBackend gr_backend(void) { return GR_BACKEND_VULKAN; }
void gr_refresh_backend(void) {}
void psx_video_telemetry_compose(int a, int b, int c, int d, int e, int f, int g, int h) {
    (void)a; (void)b; (void)c; (void)d; (void)e; (void)f; (void)g; (void)h;
}
void psx_video_telemetry_present(int result) { (void)result; }
int psx_host_menu_overlay_image(const uint32_t **p, int *w, int *h) {
    *p = NULL; *w = *h = 0; return 0;
}
int host_osd_image(const uint32_t **p, int *w, int *h) {
    *p = osd_enabled ? osd_pixels : NULL;
    *w = osd_width; *h = osd_height;
    return osd_enabled;
}
int host_osd_volume_image(const uint32_t **p, int *w, int *h) { *p = NULL; *w = *h = 0; return 0; }
int psx_rewind_overlay_image(const uint32_t **p, int *w, int *h) { *p = NULL; *w = *h = 0; return 0; }
float psx_rewind_slide(void) { return 0.f; }
void host_osd_present_done(void) {}
int g_ws_bd_stretch_on, g_ws_bd_stretch_pct;
static int depth24_mode;
int gpu_display_is_depth24(void) { return depth24_mode; }
void gpu_get_display_info(GpuDisplayInfo *out) {
    memset(out, 0, sizeof *out); out->width = 320; out->height = 240;
    out->depth24 = depth24_mode;
}
int psx_ws_prim_in_backdrop(void) { return 0; }
int gpu_ws_nw_flat_backdrop_enabled(void) { return 0; }
int gpu_ws_background_requires_full_composite(void) { return 0; }
int gpu_ws_display_width(void) { return 320; }
int psx_present_host_late(void) { return 0; }
static void gpu_rgb555_to_rgb888(uint16_t c, uint8_t *r, uint8_t *g, uint8_t *b) {
    *r = (uint8_t)(((c & 31) << 3) | ((c & 31) >> 2));
    *g = (uint8_t)((((c >> 5) & 31) << 3) | (((c >> 5) & 31) >> 2));
    *b = (uint8_t)((((c >> 10) & 31) << 3) | (((c >> 10) & 31) >> 2));
}
#include "vk_depth24_scanout.inc"

static SDL_Window *window;
static uint16_t picture[320 * 240], baseline[320 * 240];
static uint16_t atlas[16 * 16];
static uint32_t cpu_picture[32 * 32];
static uint8_t geometry_pixels[16 * 16 * 4];
static unsigned provider_calls;

static void fail_check(int condition, const char *label) {
    if (condition) return;
    fprintf(stderr, "FAIL: %s (fired %s, reported %s)\n", label,
            fired && fired_name ? fired_name : "-", s_failure_op ? s_failure_op : "-");
    ++failures;
}

static int test_provider(void *user, int x, int y, int w, int h, int repeated, int crop[4]) {
    (void)user; (void)x; (void)y; (void)w; (void)h; (void)repeated; (void)crop;
    ++provider_calls;
    return 0;
}

static void reset_monitor(void) {
    arm(NULL, 0, VK_SUCCESS, 0);
    armed = 0;
}

static int start_renderer(void) {
    memset(vram, 0, sizeof vram);
    vkb_init(vram);
    vkb_set_scale(1);
    if (!vk_renderer_init_context(window)) return 0;
    vk_geometry_set_provider(test_provider, NULL);
    return 1;
}

static void end_renderer(void) {
    disarm();
    vk_renderer_shutdown();
}

static int nothing_left(void) {
    return !live_instances && !live_devices && !s_instance && !s_surface && !s_dev;
}

static int validation_layer_available(void) {
    PFN_vkEnumerateInstanceLayerProperties enumerate =
        (PFN_vkEnumerateInstanceLayerProperties)real_gipa(VK_NULL_HANDLE,
                                                            "vkEnumerateInstanceLayerProperties");
    if (!enumerate) return 0;
    uint32_t count = 0;
    if (enumerate(&count, NULL) != VK_SUCCESS || !count) return 0;
    VkLayerProperties *layers = (VkLayerProperties *)calloc(count, sizeof *layers);
    if (!layers) return 0;
    int found = 0;
    if (enumerate(&count, layers) == VK_SUCCESS) {
        for (uint32_t i = 0; i < count; ++i)
            if (!strcmp(layers[i].layerName, "VK_LAYER_KHRONOS_validation")) found = 1;
    }
    free(layers);
    return found;
}

static uint64_t render_in_between(void) {
    uint64_t snapshot = vk_geometry_snapshot();
    if (snapshot) {
        PsxPresentationTriangle tri = {0};
        PsxPresentationMaterial material = {0};
        tri.resource = 0;
        tri.vertices[0].x = 140; tri.vertices[0].y = 100;
        tri.vertices[1].x = 160; tri.vertices[1].y = 100;
        tri.vertices[2].x = 140; tri.vertices[2].y = 120;
        for (int v = 0; v < 3; ++v) {
            tri.vertices[v].reciprocal_z = 1.0;
            tri.vertices[v].color[0] = tri.vertices[v].color[1] =
                tri.vertices[v].color[2] = tri.vertices[v].color[3] = 1.0f;
        }
        material.semi = -1;
        material.clip[0] = material.clip[1] = 0;
        material.clip[2] = 1023; material.clip[3] = 511;
        material.uv_limits[2] = 1023; material.uv_limits[3] = 511;
        (void)vk_geometry_render(&tri, 1, &material, 1);
    }
    return snapshot;
}

static void test_scene_draw(void) {
    vkb_set_draw_area(0, 0, 1023, 511);
    vkb_set_draw_offset(0, 0);
    vkb_set_mask_bits(0, 0);
    vkb_set_semi_transparency(0, 0);
    vkb_draw_flat_rect(12, 14, 40, 30, 0x001f);
    vkb_set_semi_transparency(1, 0);
    vkb_draw_flat_rect(20, 20, 24, 18, 0x03e0);
    vkb_set_semi_transparency(0, 0);
    vkb_set_mask_bits(1, 0);
    vkb_draw_flat_rect(48, 20, 12, 12, 0x7c00);
    vkb_set_mask_bits(0, 1);
    vkb_draw_flat_rect(50, 22, 12, 12, 0x7fff);
    vkb_set_mask_bits(0, 0);
    for (int i = 0; i < 16 * 16; ++i) atlas[i] = (uint16_t)(0x801f + (i & 31));
    vkb_vram_transfer_in(512, 256, 16, 16, atlas);
    vkb_set_texture_filter(1);
    vkb_draw_textured_rect(72, 36, 16, 16, 0, 0, 0, 0, (uint16_t)(8 | 16 | (2 << 7)));
    vkb_copy_rect(72, 36, 92, 36, 16, 16);

    vkb_wide_configure(428, 54);
    vkb_wide_set_target(0);
    vkb_draw_flat_rect(112, 80, 20, 16, 0x03e0);
    vkb_wide_disable_target();
    flush_tex_batch();
    flush_geometry();

    const uint64_t snapshot = render_in_between();
    if (snapshot) {
        (void)vk_geometry_read_rgba(geometry_pixels, sizeof geometry_pixels, 0, 0, 16, 16);
        vk_geometry_release(snapshot);
    }
}

static int capture_picture(uint16_t *out) {
    if (s_failed || !s_ready) return 0;
    vkb_vram_transfer_out(0, 0, 320, 240, out);
    return !s_failed;
}

static int test_scene(uint16_t *out) {
    test_scene_draw();
    if (!s_failed) {
        (void)vk_renderer_present_vram(0, 0, 320, 240, 0, 0);
        (void)vk_renderer_present_wide(0, 0, 240, 0);
        vk_renderer_present_cpu(cpu_picture, 16, 16, 0, 0);
        vk_renderer_present_blank();
    }
    return capture_picture(out);
}

/* One rectangle and one present, both checked. */
static void check_still_draws(const char *label) {
    uint16_t pixel = 0xffff;
    vkb_set_draw_area(0, 0, 1023, 511);
    vkb_set_draw_offset(0, 0);
    vkb_set_mask_bits(0, 0);
    vkb_set_semi_transparency(0, 0);
    vkb_wide_disable_target();
    vkb_draw_flat_rect(10, 10, 4, 4, 0x001f);
    flush_geometry();   /* a readback does not look for an open batch */
    vkb_vram_transfer_out(10, 10, 1, 1, &pixel);
    const unsigned presents = presents_reached;
    (void)vk_renderer_present_vram(0, 0, 320, 240, 0, 0);
    fail_check(!s_failed && pixel == 0x001f && presents_reached == presents + 1, label);
}

static void check_whole_picture(const char *label) {
    fail_check(start_renderer(), "start after a failure");
    if (s_ready) fail_check(test_scene(picture) && !memcmp(baseline, picture, sizeof baseline), label);
    end_renderer();
}

static int read_pixel(VkImage image, VkImageLayout *layout, int x, int y, uint8_t out[4]) {
    VkBuffer buffer = VK_NULL_HANDLE;
    VkDeviceMemory memory = VK_NULL_HANDLE;
    void *mapped = NULL;
    if (!make_staging(4, &buffer, &memory, &mapped)) return 0;
    VkCommandBuffer cb = begin_oneshot();
    if (!cb) {
        free_staging(buffer, memory);
        return 0;
    }
    VkImageLayout prior = *layout;
    img_to(cb, image, layout, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
    VkBufferImageCopy copy = {0};
    copy.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    copy.imageSubresource.layerCount = 1;
    copy.imageOffset.x = x; copy.imageOffset.y = y;
    copy.imageExtent.width = copy.imageExtent.height = copy.imageExtent.depth = 1;
    p_vkCmdCopyImageToBuffer(cb, image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, buffer, 1, &copy);
    VkBufferMemoryBarrier barrier = {VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER};
    barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    barrier.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
    barrier.srcQueueFamilyIndex = barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.buffer = buffer; barrier.size = VK_WHOLE_SIZE;
    p_vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT,
                           0, 0, NULL, 1, &barrier, 0, NULL);
    img_to(cb, image, layout, prior);
    end_oneshot(cb);
    gpu_sync();
    if (s_failed) {
        free_staging(buffer, memory);
        return 0;
    }
    memcpy(out, mapped, 4);
    free_staging(buffer, memory);
    return 1;
}

static int case_wide(void) {
    reset_monitor();
    if (!start_renderer()) return 77;
    for (int i = 0; i < 16 * 16; ++i) atlas[i] = 0x7c1f;
    vkb_vram_transfer_in(512, 256, 16, 16, atlas);
    vkb_wide_configure(428, 54);
    vkb_wide_set_target(0);
    vkb_draw_flat_rect(30, 40, 12, 12, 0x001f);
    vkb_draw_textured_rect(50, 40, 16, 16, 0, 0, 0, 0, (uint16_t)(8 | 16 | (2 << 7)));
    vkb_wide_configure(500, 90);
    vkb_wide_set_target(0);
    vkb_draw_flat_rect(100, 100, 12, 12, 0x03e0);
    flush_tex_batch(); flush_geometry(); gpu_sync();
    int slot = s_wide_cur;
    uint8_t native[4], wide[4];
    int ok = slot >= 0 && read_pixel(s_vram_img, &s_vram_layout, 100, 100, native) &&
             read_pixel(s_wide_img[slot], &s_wide_layout[slot], 100 + wide_dx(), 100, wide);
    fail_check(ok && !memcmp(native, wide, sizeof native), "wide target matches native draw bytes");
    const unsigned presents = presents_reached;
    fail_check(vk_renderer_present_wide(0, 0, 240, 0) && presents_reached == presents + 1,
               "wide picture presents after resize");
    end_renderer();
    return 0;
}

static void prepare_shutdown(void) {
    vkb_wide_configure(428, 54);
    vkb_wide_set_target(0);
    vkb_draw_flat_rect(10, 10, 32, 24, 0x001f);
    fail_check(vk_geometry_snapshot() != 0, "snapshot recorded before shutdown");
    vkb_draw_flat_rect(64, 64, 16, 16, 0x03e0);
    flush_geometry();
    vkb_draw_flat_rect(96, 96, 8, 8, 0x7c00);
}

static int case_shutdown(void) {
    reset_monitor();
    if (!start_renderer()) return 77;
    prepare_shutdown();
    call_count = 0;
    end_renderer();
    const unsigned calls = call_count;
    fail_check(nothing_left(), "shutdown leaves nothing");
    for (unsigned n = 1; n <= calls; ++n) {
        reset_monitor();
        if (!start_renderer()) return 77;
        prepare_shutdown();
        arm_nth(n, VK_ERROR_DEVICE_LOST, 1);
        vk_renderer_shutdown();
        fail_check(fired && nothing_left() && !forbidden_after_failure && !commands_after_failure,
                   "shutdown on a lost device");
        disarm();
    }
    printf("shutdown calls lost=%u\n", calls);
    return 0;
}

static int case_restart(void) {
    reset_monitor();
    for (int cycle = 0; cycle < 3; ++cycle) {
        if (!start_renderer()) return 77;
        fail_check(test_scene(picture), "restart scene completes");
        if (!cycle) memcpy(baseline, picture, sizeof baseline);
        else fail_check(!memcmp(baseline, picture, sizeof baseline), "restart picture byte-identical");
        end_renderer();
    }
    printf("restart pictures compared=3 bytes=%u\n", (unsigned)sizeof baseline);
    return 0;
}

static int save_picture(const char *path, const uint16_t *pixels) {
    FILE *file = fopen(path, "wb");
    if (!file) return 0;
    int ok = fwrite(pixels, sizeof *pixels, 320 * 240, file) == 320 * 240;
    return fclose(file) == 0 && ok;
}

static int load_picture(const char *path, uint16_t *pixels) {
    FILE *file = fopen(path, "rb");
    if (!file) return 0;
    int ok = fread(pixels, sizeof *pixels, 320 * 240, file) == 320 * 240;
    return fclose(file) == 0 && ok;
}

/* The whole picture is compared once for each function: a full second scene
 * after every single injection would double the time. The counting run prints
 * the numbers of the calls that use a function for the first time. */
static void print_first_calls(const char *kind) {
    printf("FIRST_%s=", kind);
    for (unsigned i = 0; i < first_call_count; ++i) printf(",%u", first_calls[i].number);
    printf(",\n");
    first_call_count = 0;
}

static int picture_is_due(const char *numbers, unsigned n) {
    char key[16];
    snprintf(key, sizeof key, ",%u,", n);
    return strstr(numbers, key) != NULL;
}

static int write_call_counts(const char *path) {
    reset_monitor();
    first_call_count = 0;
    if (!start_renderer()) return 77;
    unsigned start_calls = call_count;
    print_first_calls("START");
    call_count = 0;
    fail_check(test_scene(baseline), "counting scene completed");
    unsigned scene_calls = call_count;
    print_first_calls("SCENE");
    fail_check(save_picture(path, baseline), "save reference picture");
    end_renderer();
    printf("START_CALLS=%u SCENE_CALLS=%u\n", start_calls, scene_calls);
    return failures ? 1 : 0;
}

static void check_reported(void) {
    fail_check(s_failure_op && fired_name && !strcmp(s_failure_op, fired_name) &&
               s_failure_result == fail_result, "the message names the call that failed");
    fail_check(messages == 1, "one message for a serious error");
}

static void start_one(unsigned n, VkResult result) {
    reset_monitor();
    arm_nth(n, result, 1);
    const int started = start_renderer();
    disarm();
    fail_check(fired, "start injection reached");
    fail_check(!forbidden_after_failure && !commands_after_failure, "no Vulkan work after a failed start");
    if (started) {
        fail_check(result != VK_ERROR_DEVICE_LOST, "a lost device ends the start");
        if (result != VK_ERROR_DEVICE_LOST) check_still_draws("start fallback draws");
        end_renderer();
    } else {
        fail_check(nothing_left(), "a failed start leaves nothing");
        fail_check(messages == 1, "one message for a failed start");
        if (result == VK_ERROR_DEVICE_LOST)
            fail_check(fired_name && strstr(last_message, fired_name) != NULL,
                       "the start message names the call that failed");
        vk_renderer_shutdown();
    }
}

static void scene_one(unsigned n, VkResult result) {
    reset_monitor();
    if (!start_renderer()) { fail_check(0, "start before a scene"); return; }
    messages = 0;
    arm_nth(n, result, 1);
    (void)test_scene(picture);
    disarm();
    fail_check(fired, "scene injection reached");
    fail_check(!forbidden_after_failure && !commands_after_failure, "no Vulkan work after a failure");
    if (result == VK_ERROR_DEVICE_LOST) fail_check(s_failed, "a lost device is noticed");
    if (s_failed) check_reported();
    else if (result != VK_ERROR_DEVICE_LOST) check_still_draws("scene goes on after a failure");
    end_renderer();
    fail_check(nothing_left(), "shutdown after a failure leaves nothing");
}

/* Injections FIRST, FIRST + STEP, ... in one process. The number is printed
 * before each one, so that a crash still names its injection. */
static int case_range(const char *kind, const char *result_name, unsigned first, unsigned step,
                      unsigned last, const char *path, const char *pictures) {
    const VkResult result = !strcmp(result_name, "lost") ? VK_ERROR_DEVICE_LOST
                                                         : VK_ERROR_OUT_OF_DEVICE_MEMORY;
    if (!step || !load_picture(path, baseline)) return 2;
    for (unsigned n = first; n <= last; n += step) {
        printf("INJECT %u\n", n);
        const int before = failures;
        if (!strcmp(kind, "start")) start_one(n, result); else scene_one(n, result);
        const char *name = fired_name ? fired_name : "-";
        if (picture_is_due(pictures, n)) {
            reset_monitor();
            check_whole_picture("whole picture after a failure");
        }
        if (failures != before) printf("INJECT_FAILED %s n=%u %s %s\n", kind, n, result_name, name);
    }
    return 0;
}

static VkDeviceSize largest_staging(void) {
    VkDeviceSize largest = 0;
    for (int i = 0; i < STAGING_CACHE_MAX; ++i)
        if (s_staging_cache[i].size > largest) largest = s_staging_cache[i].size;
    return largest;
}

static int case_staging(void) {
    reset_monitor();
    if (!start_renderer()) return 77;
    const int width = (int)(largest_staging() / 4) + 1;
    VkBuffer buffer = (VkBuffer)(uintptr_t)1;
    VkDeviceMemory memory = (VkDeviceMemory)(uintptr_t)1;
    void *mapped = (void *)(uintptr_t)1;
    arm_named("vkCreateBuffer", 1, VK_ERROR_OUT_OF_DEVICE_MEMORY, 0);
    const int staged = make_staging((VkDeviceSize)width * 4, &buffer, &memory, &mapped);
    fail_check(fired && !staged && !buffer && !memory && !mapped, "staging failure clears every output");
    disarm();

    osd_pixels = (uint32_t *)calloc((size_t)width, sizeof *osd_pixels);
    if (!osd_pixels) { end_renderer(); return 1; }
    osd_enabled = 1;
    const VkFormat format = s_sc_format;
    s_sc_format = VK_FORMAT_B8G8R8A8_UNORM;
    osd_width = width; osd_height = 1;
    unsigned presents = presents_reached;
    arm_named("vkCreateBuffer", 1, VK_ERROR_OUT_OF_DEVICE_MEMORY, 0);
    (void)vk_renderer_present_vram(0, 0, 320, 240, 0, 0);
    fail_check(fired && !s_failed && !s_osd_buf && !s_osd_mem && !s_osd_map,
               "OSD staging failure clears all outputs");
    disarm();
    osd_width = osd_height = 2;
    (void)vk_renderer_present_vram(0, 0, 320, 240, 0, 0);
    fail_check(!s_failed && s_osd_buf && presents_reached == presents + 2, "OSD staging recovers");
    s_sc_format = format;
    osd_enabled = 0;

    presents = presents_reached;
    arm_named("vkCreateBuffer", 1, VK_ERROR_OUT_OF_DEVICE_MEMORY, 0);
    vk_renderer_present_cpu(osd_pixels, width, 1, 0, 0);
    fail_check(fired && !s_failed && !s_cpres_buf && !s_cpres_mem && !s_cpres_map,
               "movie staging failure clears all outputs");
    disarm();
    vk_renderer_present_cpu(cpu_picture, 17, 17, 0, 0);
    fail_check(!s_failed && s_cpres_buf && presents_reached == presents + 2, "movie staging recovers");
    end_renderer();
    fail_check(nothing_left(), "staging failures leave nothing");
    free(osd_pixels);
    osd_pixels = NULL;
    return 0;
}

static int case_present(void) {
    static const struct { const char *op; VkResult result; unsigned presents, swapchains; } cases[] = {
        {"vkAcquireNextImageKHR", VK_ERROR_OUT_OF_DATE_KHR, 5, 1},   /* this picture is skipped */
        {"vkAcquireNextImageKHR", VK_SUBOPTIMAL_KHR, 6, 0},
        {"vkQueuePresentKHR", VK_ERROR_OUT_OF_DATE_KHR, 6, 1},
        {"vkQueuePresentKHR", VK_SUBOPTIMAL_KHR, 6, 0},
    };
    reset_monitor();
    if (!start_renderer()) return 77;
    for (unsigned i = 0; i < sizeof cases / sizeof *cases; ++i) {
        const unsigned presents = presents_reached, swapchains = swapchain_creates;
        arm_named(cases[i].op, 1, cases[i].result, 0);
        for (int k = 0; k < 6; ++k) (void)vk_renderer_present_vram(0, 0, 320, 240, 0, 0);
        fail_check(fired && !s_failed, "acquire/present result is no failure");
        fail_check(presents_reached - presents == cases[i].presents, "only the stale picture is skipped");
        fail_check(swapchain_creates - swapchains == cases[i].swapchains,
                   "a swapchain is made only when the old one is out of date");
        printf("%s %d: presents=%u swapchains=%u\n", cases[i].op, (int)cases[i].result,
               presents_reached - presents, swapchain_creates - swapchains);
        disarm();
    }
    /* A driver may answer "works, but not ideally" for every picture. */
    const unsigned swapchains = swapchain_creates;
    for (int k = 0; k < 10; ++k) {
        arm_named("vkQueuePresentKHR", 1, VK_SUBOPTIMAL_KHR, 0);
        (void)vk_renderer_present_vram(0, 0, 320, 240, 0, 0);
    }
    fail_check(swapchain_creates == swapchains, "SUBOPTIMAL pictures keep the swapchain");
    end_renderer();
    return 0;
}

/* Every call of the picture that replaces an out-of-date swapchain. */
static int case_recreate(void) {
    static const VkResult results[] = {VK_ERROR_OUT_OF_DEVICE_MEMORY, VK_ERROR_DEVICE_LOST};
    for (unsigned r = 0; r < 2; ++r) {
        unsigned calls = 1;
        for (unsigned n = 0; n <= calls; ++n) {
            reset_monitor();
            if (!s_ctx_ok) {
                if (!start_renderer()) return 77;
                (void)vk_renderer_present_vram(0, 0, 320, 240, 0, 0);
            }
            messages = 0;
            arm_named("vkAcquireNextImageKHR", 1, VK_ERROR_OUT_OF_DATE_KHR, 0);
            (void)vk_renderer_present_vram(0, 0, 320, 240, 0, 0);
            const unsigned presents = presents_reached;
            arm_nth(n, results[r], 1);
            (void)vk_renderer_present_vram(0, 0, 320, 240, 0, 0);
            disarm();
            if (!n) {
                calls = call_count;
                fail_check(presents_reached == presents + 1, "new swapchain presents");
                continue;
            }
            fail_check(fired && !forbidden_after_failure && !commands_after_failure,
                       "no Vulkan work after a failed new swapchain");
            fail_check(s_failed || results[r] != VK_ERROR_DEVICE_LOST, "a lost device is noticed");
            if (s_failed) {
                check_reported();
                end_renderer();
            } else {
                fail_check(!messages || s_pp_failed, "no message for a picture without a swapchain");
                check_still_draws("a failed new swapchain is made again");
            }
        }
        printf("recreate calls=%u\n", calls);
        end_renderer();
        fail_check(nothing_left(), "failed swapchains leave nothing");
    }
    return 0;
}

static int case_zero_extent(void) {
    reset_monitor();
    if (!start_renderer()) return 77;
    arm_named("vkAcquireNextImageKHR", 1, VK_ERROR_OUT_OF_DATE_KHR, 0);
    (void)vk_renderer_present_vram(0, 0, 320, 240, 0, 0);
    disarm();
    unsigned before = swapchain_creates;
    extent_zero_once = 1;
    messages = 0;
    (void)vk_renderer_present_vram(0, 0, 320, 240, 0, 0);
    fail_check(!extent_zero_once && swapchain_creates == before && !messages,
               "zero extent skips swapchain creation without a message");
    (void)vk_renderer_present_vram(0, 0, 320, 240, 0, 0);
    fail_check(!s_failed && swapchain_creates > before, "normal extent recreates swapchain");
    end_renderer();
    return 0;
}

/* Lists longer than the renderer's old arrays, which also grow between the two
 * calls. What the renderer wants comes near the end. */
static int case_long_lists(void) {
    reset_monitor();
    if (!start_renderer()) return 77;
    const VkFormat format = s_sc_format;
    const VkPresentModeKHR mode = choose_present_mode();
    end_renderer();
    long_lists = 1;
    const int started = start_renderer();
    fail_check(started, "start with long lists");
    if (started) {
        fail_check(s_sc_format == format, "the wanted format is found in a long list");
        fail_check(choose_present_mode() == mode, "the wanted present mode is found in a long list");
        check_still_draws("long lists draw");
        printf("long lists: format=%d mode=%d\n", (int)format, (int)mode);
    }
    end_renderer();
    long_lists = 0;
    return 0;
}

static int all_bytes(const void *data, size_t size, int value) {
    const unsigned char *bytes = (const unsigned char *)data;
    for (size_t i = 0; i < size; ++i)
        if (bytes[i] != value) return 0;
    return 1;
}

static int case_readback(void) {
    static uint32_t wide_pixels[428 * 16];
    static const char *const waits[] = {"vkQueueSubmit", "vkQueueWaitIdle"};
    for (unsigned w = 0; w < 2; ++w) {
        for (int kind = 0; kind < 3; ++kind) {
            reset_monitor();
            if (!start_renderer()) return 77;
            test_scene_draw();
            vkb_wide_set_target(0);
            vkb_draw_flat_rect(0, 0, 32, 32, 0x001f);
            flush_geometry();
            if (kind == 2) fail_check(render_in_between() != 0, "in-between picture");
            memset(picture, 0xa5, sizeof picture);
            memset(wide_pixels, 0xa5, sizeof wide_pixels);
            memset(geometry_pixels, 0xa5, sizeof geometry_pixels);
            arm_named(waits[w], 1, VK_ERROR_DEVICE_LOST, 1);
            int count = 0;
            if (kind == 0) vkb_vram_transfer_out(0, 0, 320, 240, picture);
            if (kind == 1) count = vkb_render_wide_display(wide_pixels, 428 * 4, 0, 0, 16);
            if (kind == 2) count = vk_geometry_read_rgba(geometry_pixels, sizeof geometry_pixels, 0, 0, 16, 16);
            fail_check(fired && !count, "failed readback says so");
            fail_check(all_bytes(picture, sizeof picture, 0xa5) &&
                       all_bytes(wide_pixels, sizeof wide_pixels, 0xa5) &&
                       all_bytes(geometry_pixels, sizeof geometry_pixels, 0xa5),
                       "failed readback leaves the caller's bytes unchanged");
            fail_check(!forbidden_after_failure && !commands_after_failure,
                       "readback failure stops later Vulkan work");
            end_renderer();
        }
    }
    return 0;
}

/* A failed wait does not recycle the vertex buffers. Real memory is replaced by
 * a copy with a guard area, and the buffers are full. */
static int case_full_buffers(void) {
    enum { GUARD = 16 };
    static Vert flat[VK_VBUF_VERTS + GUARD];
    static TexVert textured[VK_TBUF_VERTS + GUARD];
    for (int kind = 0; kind < 4; ++kind) {
        reset_monitor();
        if (!start_renderer()) return 77;
        gpu_sync();
        vkb_wide_configure(428, 54);
        vkb_wide_set_target(0);
        vkb_draw_flat_rect(4, 4, 8, 8, 0x001f);
        flush_geometry();
        memset(flat, 0x5a, sizeof flat);
        memset(textured, 0x5a, sizeof textured);
        Vert *const real_flat = s_vmap;
        TexVert *const real_textured = s_tmap;
        s_vmap = flat;
        s_tmap = textured;
        s_vbase = VK_VBUF_VERTS - 1;
        s_tbase = VK_TBUF_VERTS;
        arm_named("vkQueueSubmit", 1, VK_ERROR_DEVICE_LOST, 1);
        if (kind == 0) vkb_draw_flat_rect(4, 4, 8, 8, 0x001f);
        if (kind == 1) vkb_draw_textured_rect(50, 40, 16, 16, 0, 0, 0, 0, (uint16_t)(8 | 16 | (2 << 7)));
        if (kind == 2) vkb_draw_line(4, 4, 40, 40, 0x001f);
        if (kind == 3) wide_overlay_rect(0, 240, 0x001f, -1);
        fail_check(fired && s_failed, "full vertex buffer waits");
        fail_check(all_bytes(flat + VK_VBUF_VERTS, GUARD * sizeof *flat, 0x5a) &&
                   all_bytes(textured + VK_TBUF_VERTS, GUARD * sizeof *textured, 0x5a),
                   "nothing is written behind a full vertex buffer");
        s_vmap = real_flat;
        s_tmap = real_textured;
        end_renderer();
    }
    return 0;
}

/* Occupies the staging cache, so that the next staging buffer is a new one. */
static void fill_staging_cache(VkBuffer *buffers, VkDeviceMemory *memories) {
    void *mapped;
    for (int i = 0; i < STAGING_CACHE_MAX; ++i)
        fail_check(make_staging(16, &buffers[i], &memories[i], &mapped), "staging cache entry");
}

static int case_uploads(void) {
    VkBuffer buffers[STAGING_CACHE_MAX];
    VkDeviceMemory memories[STAGING_CACHE_MAX];
    uint16_t pixel = 0;
    reset_monitor();
    if (!start_renderer()) return 77;
    gpu_sync();
    fill_staging_cache(buffers, memories);
    for (int i = 0; i < 16 * 16; ++i) atlas[i] = 0x7c00;
    arm_named("vkCreateBuffer", 1, VK_ERROR_OUT_OF_DEVICE_MEMORY, 0);
    fail_always = 1;
    for (int i = 0; i < UP_RECTS_MAX + 8 && s_up_nrects <= UP_RECTS_MAX; ++i)
        vkb_vram_transfer_in(400 + i * 3, 100 + i * 3, 2, 2, atlas);
    fail_check(fired && !s_failed && s_up_nrects <= UP_RECTS_MAX, "the upload list stays inside its array");
    if (s_up_nrects > UP_RECTS_MAX) return 1;   /* memory is already damaged */
    vkb_vram_transfer_in(200, 200, 16, 16, atlas);
    vkb_draw_flat_rect(200, 200, 16, 16, 0x03e0);
    flush_geometry();
    fail_always = 0;
    disarm();
    vkb_draw_flat_rect(300, 200, 4, 4, 0x001f);
    vkb_vram_transfer_out(204, 204, 1, 1, &pixel);
    fail_check(pixel == 0x03e0, "a late upload does not cover a newer draw");
    for (int i = 0; i < STAGING_CACHE_MAX; ++i) free_staging(buffers[i], memories[i]);
    end_renderer();
    return 0;
}

/* Objects made on the way to a failure. The validation layer reports a leak
 * when the device is destroyed. */
static int case_leaks(void) {
    VkBuffer buffers[STAGING_CACHE_MAX], buffer;
    VkDeviceMemory memories[STAGING_CACHE_MAX], memory;
    void *mapped;
    reset_monitor();
    if (!start_renderer()) return 77;
    for (int i = 0; i < 4; ++i) {
        const unsigned presents = presents_reached;
        arm_named("vkCreateFramebuffer", 1, VK_ERROR_OUT_OF_DEVICE_MEMORY, 0);
        (void)vk_renderer_present_vram(0, 0, 320, 240, 0, 0);
        fail_check(presents_reached == presents + 1, "a failed framebuffer falls back to the copy");
        disarm();
    }
    for (int i = 0; i < 6; ++i) (void)vk_renderer_present_vram(0, 0, 320, 240, 0, 0);
    end_renderer();
    fail_check(nothing_left(), "failed framebuffers leave nothing");

    for (int second = 0; second < 2; ++second) {
        reset_monitor();
        if (!start_renderer()) return 77;
        gpu_sync();
        fill_staging_cache(buffers, memories);
        vkb_vram_transfer_in(0, 0, 16, 16, atlas);
        arm_named("vkCreateBuffer", 2, second ? VK_ERROR_DEVICE_LOST : VK_ERROR_OUT_OF_DEVICE_MEMORY, 1);
        flush_cpu_upload();
        fail_check(fired && s_failed == second, "second upload buffer fails");
        end_renderer();
    }

    /* The list of buffers to free later is full, and the wait fails. */
    reset_monitor();
    if (!start_renderer()) return 77;
    gpu_sync();
    fill_staging_cache(buffers, memories);
    vkb_draw_flat_rect(4, 4, 8, 8, 0x001f);
    flush_geometry();
    fail_check(make_staging(16, &buffer, &memory, &mapped), "uncached staging buffer");
    for (s_pending_n = 0; s_pending_n < PENDING_STAGING_MAX; ++s_pending_n) {
        s_pending_buf[s_pending_n] = buffers[0];
        s_pending_mem[s_pending_n] = memories[0];
    }
    arm_named("vkQueueSubmit", 1, VK_ERROR_DEVICE_LOST, 1);
    defer_staging(buffer, memory);
    fail_check(fired && s_failed, "full staging list waits");
    end_renderer();
    fail_check(nothing_left(), "failed staging leaves nothing");
    return 0;
}

static unsigned counter(const char *json, const char *name) {
    char key[32];
    snprintf(key, sizeof key, "\"%s\":", name);
    const char *at = strstr(json, key);
    fail_check(at != NULL, "wait counter exists");
    return at ? (unsigned)strtoul(at + strlen(key), NULL, 10) : 0;
}

static void check_waits(const char *name, unsigned present) {
    char json[1024];
    (void)vk_perf_json(json, sizeof json, 1);
    const unsigned sync = counter(json, "sync"), w_present = counter(json, "w_present");
    const unsigned others = counter(json, "w_ring") + counter(json, "w_read") + counter(json, "w_life");
    printf("WAIT_SAMPLE %s sync=%u w_present=%u others=%u\n", name, sync, w_present, others);
    fail_check(sync == 1 && w_present == present && !others, name);
}

/* Each full wait is counted once. The wait for a fence has its own time field. */
static int case_waits(void) {
    reset_monitor();
    if (!start_renderer()) return 77;
    vkb_wide_configure(428, 54);
    vkb_wide_set_target(0);
    for (int i = 0; i < 2; ++i) {
        vkb_draw_flat_rect(32, 32, 16, 16, 0x001f);
        (void)vk_renderer_present_vram(0, 0, 320, 240, 0, 0);
    }
    check_waits("plain", 1);
    vkb_draw_flat_rect(32, 32, 16, 16, 0x001f);
    fail_check(vk_renderer_present_wide(0, 0, 240, 0), "wide wait sample presents");
    check_waits("wide", 1);
    for (int i = 0; i < 2; ++i) vk_renderer_present_cpu(cpu_picture, 16, 16, 0, 0);
    check_waits("movie", 2);
    end_renderer();
    return 0;
}

static const struct { const char *name; int (*run)(void); } simple_cases[] = {
    {"wide", case_wide}, {"shutdown", case_shutdown}, {"restart", case_restart},
    {"staging", case_staging}, {"present", case_present}, {"recreate", case_recreate},
    {"extent", case_zero_extent}, {"lists", case_long_lists}, {"readback", case_readback},
    {"full", case_full_buffers}, {"uploads", case_uploads}, {"leaks", case_leaks},
    {"waits", case_waits},
};

int main(int argc, char **argv) {
    setvbuf(stdout, NULL, _IONBF, 0);   /* the last line must survive a crash */
    if (argc < 2) {
        fprintf(stderr, "usage: test_vk_failure CASE | --counts PICTURE | "
                        "range start|scene oom|lost FIRST STEP LAST PICTURE NUMBERS\n");
        return 2;
    }
    if (SDL_Init(SDL_INIT_VIDEO) != 0) return 77;
#if defined(PSX_SDL3)
    if (!SDL_Vulkan_LoadLibrary(NULL))
#else
    if (SDL_Vulkan_LoadLibrary(NULL) != 0)
#endif
        return 77;
    real_gipa = (PFN_vkGetInstanceProcAddr)SDL_Vulkan_GetVkGetInstanceProcAddr();
    if (!real_gipa || !validation_layer_available()) {
        fprintf(stderr, "SKIP: VK_LAYER_KHRONOS_validation is not installed\n");
        return 77;
    }
    window = SDL_CreateWindow("Vulkan failure test", 0, 0, 128, 128,
                              SDL_WINDOW_VULKAN | SDL_WINDOW_HIDDEN);
    if (!window) return 77;
    int result = 2;
    if (!strcmp(argv[1], "--counts") && argc == 3) result = write_call_counts(argv[2]);
    else if (!strcmp(argv[1], "range") && argc == 9)
        result = case_range(argv[2], argv[3], (unsigned)strtoul(argv[4], NULL, 10),
                            (unsigned)strtoul(argv[5], NULL, 10), (unsigned)strtoul(argv[6], NULL, 10),
                            argv[7], argv[8]);
    else for (size_t i = 0; i < sizeof simple_cases / sizeof *simple_cases; ++i)
        if (!strcmp(argv[1], simple_cases[i].name)) result = simple_cases[i].run();
    printf("Vulkan failure case %s failures=%d provider_calls=%u\n", argv[1], failures, provider_calls);
    SDL_DestroyWindow(window);
    SDL_Vulkan_UnloadLibrary();
    SDL_Quit();
    return failures || result == 2 ? 1 : result;
}
