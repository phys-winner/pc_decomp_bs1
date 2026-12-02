#ifndef R10_PANVK_OPTIONS_H
#define R10_PANVK_OPTIONS_H

#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum panvk_option {
    PANVK_STATIC_INDICES = 0x002,
    PANVK_QUERY_BATCHES = 0x004,
    PANVK_ATTACHMENT_LOADS = 0x010,
    PANVK_QUERY_AVAILABILITY = 0x400
};

/* The launcher sends hexadecimal. QA profiles also accept decimal. */
static inline int r10_panvk_parse_options(const char *text, uint32_t *options)
{
    if (!text || *text < '0' || *text > '9') return 0;
    char *end;
    errno = 0;
    int base = text[0] == '0' && (text[1] == 'x' || text[1] == 'X') ? 16 : 10;
    unsigned long value = strtoul(text, &end, base);
    if (errno || *end || value > UINT32_MAX) return 0;
    *options = (uint32_t)value & (PANVK_STATIC_INDICES | PANVK_QUERY_BATCHES |
                                 PANVK_ATTACHMENT_LOADS | PANVK_QUERY_AVAILABILITY);
    return 1;
}

/* Mali-G76 MC4 (JM). This is the only GPU the 0x416 defaults were measured on. */
static inline int r10_panvk_measured_g76(uint32_t device_id, const char *device_name)
{
    return (device_id >> 16) == 0x7211 && device_name && strstr(device_name, "G76 MC4") != NULL;
}

/* qa_override is BIOSHOCK_PANVK_OPTS. Otherwise launcher bits apply only on the measured GPU,
 * so a stored 0x416 does not follow the player onto another PanVK device. Static indices stay
 * off unless the Vulkan device id's arch nibble is 7, including under the QA override. */
static inline uint32_t r10_panvk_effective_options(uint32_t requested, int qa_override,
                                                   uint32_t device_id, const char *device_name)
{
    const uint32_t allowed = PANVK_STATIC_INDICES | PANVK_QUERY_BATCHES |
                             PANVK_ATTACHMENT_LOADS | PANVK_QUERY_AVAILABILITY;
    requested &= allowed;
    uint32_t effective = (qa_override || r10_panvk_measured_g76(device_id, device_name)) ? requested : 0;
    if ((device_id >> 28) != 7)
        effective &= ~(uint32_t)PANVK_STATIC_INDICES;
    return effective;
}

/* System Vulkan and Turnip keep the mask the loader gave them (zero unless this is PanVK). */
static inline uint32_t r10_panvk_options_for_driver(const char *driver, uint32_t requested, int qa_override,
                                                    uint32_t device_id, const char *device_name)
{
    if (!driver || strcmp(driver, "panvk") != 0) return requested;
    return r10_panvk_effective_options(requested, qa_override, device_id, device_name);
}

/* JM occlusion patch reads this in debug_get_bool_option at query end. Set it from the effective mask
 * before vkCreateDevice, not from the launcher mask while the ICD is opening. */
static inline const char *r10_panvk_defer_occlusion_value(uint32_t effective)
{
    return (effective & PANVK_QUERY_BATCHES) ? "1" : "0";
}

/* VkPipelineCacheHeaderVersionOne is 32 bytes: headerSize, headerVersion, vendorID, deviceID, UUID[16]. */
static inline int r10_pipeline_cache_header_matches(const void *data, size_t size, uint32_t vendor_id,
                                                    uint32_t device_id, const uint8_t uuid[16])
{
    if (!data || !uuid || size < 32) return 0;
    uint32_t header_size = 0, header_version = 0, vendor = 0, device = 0;
    memcpy(&header_size, (const unsigned char *)data + 0, 4);
    memcpy(&header_version, (const unsigned char *)data + 4, 4);
    memcpy(&vendor, (const unsigned char *)data + 8, 4);
    memcpy(&device, (const unsigned char *)data + 12, 4);
    if (header_size != 32 || header_size > size || header_version != 1) return 0;
    if (vendor != vendor_id || device != device_id) return 0;
    return memcmp((const unsigned char *)data + 16, uuid, 16) == 0;
}

/* Mode, vendor, device, driverVersion, and pipelineCacheUUID. driverVersion separates Mesa builds that share a UUID.
 * The Vulkan cache header has no driverVersion field. A foreign path is not opened. Old files stay on disk. */
static inline int r10_pipeline_cache_path(char *out, size_t cap, const char *dir, const char *driver,
                                          uint32_t vendor_id, uint32_t device_id, uint32_t driver_version,
                                          const uint8_t uuid[16])
{
    if (!out || !uuid || cap < 64) return 0;
    char hex[33];
    static const char *digits = "0123456789abcdef";
    for (int i = 0; i < 16; ++i) {
        hex[i * 2] = digits[uuid[i] >> 4];
        hex[i * 2 + 1] = digits[uuid[i] & 0xf];
    }
    hex[32] = 0;
    const char *name = (driver && driver[0]) ? driver : "system";
    int n = snprintf(out, cap, "%s/r10-pipeline-cache-%s-%08x-%08x-%08x-%s.bin",
                     (dir && dir[0]) ? dir : ".", name, vendor_id, device_id, driver_version, hex);
    return n > 0 && (size_t)n < cap;
}

/* PanVK Mali-G615 MC2, including the renamed "PanVK-G615 MC2" device string. Other GPUs keep the saved choice. */
static inline int r10_panvk_force_linear(const char *driver, const char *device_name, const char *current)
{
    if (!driver || strcmp(driver, "panvk") != 0 || !device_name) return 0;
    if (!strstr(device_name, "Mali-G615 MC2") && !strstr(device_name, "PanVK-G615 MC2")) return 0;
    return !current || strcmp(current, "1") != 0;
}

/* Fits vk_present_refused's "%s: %d" into 160 bytes, including VK_ERROR_INVALID_EXTERNAL_HANDLE. */
static inline int r10_panvk_external_handle_reason(char *out, size_t cap, const char *linear)
{
    int linear_on = linear && strcmp(linear, "1") == 0;
    const char *text = linear_on
        ? "vkCreateSwapchainKHR cannot import this window even with linear buffers; use another PanVK driver or GLES"
        : "vkCreateSwapchainKHR refused the window; enable PanVK linear window buffers and restart";
    if (!out || cap < 8) return 0;
    int n = snprintf(out, cap, "%s", text);
    return n > 0 && (size_t)n < cap;
}

#endif
