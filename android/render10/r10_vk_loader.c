/* The game and the launcher probe load each Vulkan ICD through the same entry point. */
#define _GNU_SOURCE
#define VK_NO_PROTOTYPES
#include <vulkan/vulkan.h>
#include "r10.h"
#include "panvk_identity.h"
#include "r10_panvk_options.h"
#include "replacements/vulkan_driver.h"
#include <errno.h>
#include <limits.h>
#include <stdlib.h>

#define TURNIP_DRIVER "libut3_turnip.so"
#define PANVK_JM_DRIVER "libvulkan_panfrost_jm.so"

static char driver_path[PATH_MAX];
static char turnip_auto_file[PATH_MAX];
static int panvk;
int void_files_cache_directory(const char *profile, const char *name, char *path, size_t cap);

static int write_turnip_mode(const char *mode)
{
    FILE *file = fopen(turnip_auto_file, "w");
    if (!file) return 0;
    int written = fputs(mode, file) >= 0;
    return fclose(file) == 0 && written;
}

static void watch_turnip_mode(void)
{
    const char *profile_debug = getenv("TU_DEBUG_FILE");
    if (!profile_debug || access(profile_debug, F_OK) == 0 || errno != ENOENT) return;
    const char *profile = void_data_dir();
    char cache[PATH_MAX];
    if (!profile || !void_files_cache_directory(profile, "ShaderCache", cache, sizeof cache)) return;
    int n = snprintf(turnip_auto_file, sizeof turnip_auto_file, "%s/turnip-auto.txt", cache);
    /* This driver captures the path once. Its file watcher accepts changes after we identify the GPU. */
    if (n < 0 || n >= (int)sizeof turnip_auto_file || !write_turnip_mode("") || setenv("TU_DEBUG_FILE", turnip_auto_file, 1))
        turnip_auto_file[0] = 0;
}

PFN_vkGetInstanceProcAddr r10_vk_loader(char *error, size_t size, uint32_t *panvk_options)
{
    const char *mode = getenv("BIOSHOCK_VULKAN_DRIVER");
    driver_path[0] = 0;
    turnip_auto_file[0] = 0;
    *panvk_options = 0;
    if (!mode || !*mode || !strcmp(mode, "system")) {
        PFN_vkGetInstanceProcAddr get = port_open_system_vulkan();
        if (!get) {
            const char *detail = dlerror();
            snprintf(error, size, "system Vulkan loader: %s", detail ? detail : "unavailable");
        }
        return get;
    }

    panvk = !strcmp(mode, "panvk");
    if (!panvk && strcmp(mode, "turnip")) {
        snprintf(error, size, "unknown Vulkan driver mode %s", mode);
        return NULL;
    }

    Dl_info info;
    const char *slash = dladdr((void *)&r10_vk_loader, &info) && info.dli_fname ? strrchr(info.dli_fname, '/') : NULL;
    char directory[PATH_MAX];
    if (!slash || snprintf(directory, sizeof directory, "%.*s", (int)(slash - info.dli_fname), info.dli_fname) >= (int)sizeof directory) {
        snprintf(error, size, "native library directory unknown");
        return NULL;
    }

    const char *custom = getenv(panvk ? "PORT_PANVK_DRIVER" : "PORT_TURNIP_DRIVER");
    if (custom && !*custom) custom = NULL;
    if (custom && custom[0] != '/') {
        snprintf(error, size, "the external Vulkan driver path must be absolute");
        return NULL;
    }
    const char *name = custom ? custom : panvk ? PORT_PANVK_DRIVER : TURNIP_DRIVER;
    if (panvk) {
        const char *page_error = port_panvk_page_size_error(!custom);
        if (page_error || access("/dev/mali0", R_OK | W_OK)) {
            snprintf(error, size, "%s", page_error ? page_error : "PanVK requires an accessible Mali GPU (/dev/mali0)");
            return NULL;
        }
        const char *jm = getenv("PORT_PANVK_JM");
        int use_jm = !custom && jm && !strcmp(jm, "1");
        if (use_jm) name = PANVK_JM_DRIVER;
        const char *source = "default";
        if (r10_panvk_parse_options(getenv("BIOSHOCK_PANVK_OPTS"), panvk_options))
            source = "QA override";
        else if (r10_panvk_parse_options(getenv("PORT_PANVK_OPTS"), panvk_options))
            source = "launcher";
        const char *linear = getenv("MESA_GRALLOC_LINEAR");
        linear = linear && !strcmp(linear, "0") ? "0" : "1";
        /* R10_PANVK_DEFER_OCCLUSION follows the effective mask once the GPU id is known, before vkCreateDevice. */
        if (setenv("MESA_GRALLOC_LINEAR", linear, 1)) {
            snprintf(error, size, "cannot configure PanVK: %s", strerror(errno));
            return NULL;
        }
        static int reported;
        if (!reported) {
            reported = 1;
            const char *variant = custom ? "imported" : use_jm ? "jm-patched" : "legacy";
            const char *basename = custom ? strrchr(custom, '/') + 1 : name;
            R10_LOG("Vulkan: PanVK ICD %s (%s) requested opts 0x%x (source %s), linear window buffers %s",
                    variant, basename, *panvk_options, source, linear);
        }
    }
    if (snprintf(driver_path, sizeof driver_path, "%s%s%s", custom ? "" : directory, custom ? "" : "/", name) >= (int)sizeof driver_path) {
        snprintf(error, size, "Vulkan driver path too long");
        return NULL;
    }
    if (!panvk && !custom) watch_turnip_mode();
    return port_open_vulkan_driver(directory, name, error, size);
}

int r10_vk_driver_active(PFN_vkGetInstanceProcAddr get, VkInstance instance, VkPhysicalDevice gpu,
                         const VkPhysicalDeviceProperties *properties, uint32_t instance_api)
{
    VkPhysicalDeviceDriverProperties driver = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DRIVER_PROPERTIES };
    if (instance_api >= VK_API_VERSION_1_1 && properties->apiVersion >= VK_API_VERSION_1_2) {
        PFN_vkGetPhysicalDeviceProperties2 get_properties =
            (PFN_vkGetPhysicalDeviceProperties2)get(instance, "vkGetPhysicalDeviceProperties2");
        if (get_properties) {
            VkPhysicalDeviceProperties2 p = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2, &driver };
            get_properties(gpu, &p);
        }
    }
    if (!driver_path[0]) {
        R10_LOG("VULKAN_DRIVER system");
        return 1;
    }
    const char *mode = panvk ? "panvk" : "turnip";
    int correct = panvk ? properties->vendorID == 0x13B5 && driver.driverID == VK_DRIVER_ID_MESA_PANVK
                       : port_vulkan_is_turnip(properties, driver.driverID);
    if (!correct || !port_vulkan_driver_mapped(driver_path)) {
        R10_LOG("Vulkan: %s driver not active (device %s, vendor %04X, driver %u)",
                mode, properties->deviceName, properties->vendorID, driver.driverID);
        return 0;
    }
    R10_LOG("VULKAN_DRIVER %s %s (%s) Vulkan %u.%u", mode, properties->deviceName, driver_path,
            VK_API_VERSION_MAJOR(properties->apiVersion), VK_API_VERSION_MINOR(properties->apiVersion));
    /* The bundled Turnip can lose the GPU in high-detail bloom passes on Adreno 618. Its sysmem path runs them. */
    if (turnip_auto_file[0] && !strcmp(properties->deviceName, "Turnip Adreno (TM) 618") && write_turnip_mode("sysmem"))
        R10_LOG("Vulkan: bundled Turnip on Adreno 618 uses sysmem for render passes");
    /* On Adreno 650, automatic binning can hang in the high-detail bloom passes.
     * Force binning to avoid the failing mode changes without losing binning performance. */
    if (turnip_auto_file[0] && properties->apiVersion == VK_MAKE_API_VERSION(0, 1, 3, 335) &&
        !strcmp(properties->deviceName, "Turnip Adreno (TM) 650") && write_turnip_mode("forcebin"))
        R10_LOG("Vulkan: bundled Turnip on Adreno 650 forces hardware binning to avoid bloom device loss");
    return 1;
}
