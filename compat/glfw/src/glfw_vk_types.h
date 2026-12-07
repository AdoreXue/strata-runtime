/* Vulkan types the GLFW header needs, without forcing a Vulkan dependency.
 *
 * glfw3.h declares its Vulkan functions with Vk* types that must already be
 * visible. Where the NDK's vulkan/vulkan.h exists it is used; otherwise the
 * types are opaque stand-ins, which is all this layer needs because it never
 * dereferences a Vulkan handle -- it only reports "not available yet".
 */
#ifndef STRATA_GLFW_VK_TYPES_H
#define STRATA_GLFW_VK_TYPES_H

#include <stdint.h>

#if defined(__has_include)
#if __has_include(<vulkan/vulkan.h>)
#include <vulkan/vulkan.h>
#define STRATA_HAS_VULKAN_HEADERS 1
#endif
#endif

#if !defined(STRATA_HAS_VULKAN_HEADERS)
typedef struct VkInstance_T* VkInstance;
typedef struct VkPhysicalDevice_T* VkPhysicalDevice;
typedef struct VkSurfaceKHR_T* VkSurfaceKHR;
typedef struct VkAllocationCallbacks VkAllocationCallbacks;
typedef int32_t VkResult;
#define VK_ERROR_INITIALIZATION_FAILED (-3)
#endif

#endif /* STRATA_GLFW_VK_TYPES_H */
