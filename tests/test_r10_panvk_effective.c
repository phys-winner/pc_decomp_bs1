/* Host checks for the PanVK effective-option mask, pipeline-cache identity, and the linear-buffer limit. */
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "r10_panvk_options.h"

static void write_header(unsigned char *b, uint32_t vendor, uint32_t device, const uint8_t uuid[16], uint32_t version, uint32_t header_size)
{
    memset(b, 0, 64);
    memcpy(b + 0, &header_size, 4);
    memcpy(b + 4, &version, 4);
    memcpy(b + 8, &vendor, 4);
    memcpy(b + 12, &device, 4);
    memcpy(b + 16, uuid, 16);
}

int main(int argc, char **argv)
{
    const uint32_t g76 = 0x72110000u;
    const uint32_t g615 = 0xA8670000u;
    assert((g76 >> 28) == 7);
    assert((g615 >> 28) != 7);
    assert(r10_panvk_measured_g76(g76, "Mali-G76 MC4"));
    assert(!r10_panvk_measured_g76(g76, "Mali-G615 MC2"));
    assert(!r10_panvk_measured_g76(g76, "Mali-G76"));
    assert(!r10_panvk_measured_g76(0x72100000u, "Mali-G76 MC4"));
    assert(!r10_panvk_measured_g76(g76, NULL));

    assert(r10_panvk_effective_options(0x416, 0, g76, "Mali-G76 MC4") == 0x416);
    /* (deviceID >> 16) == 0x7211 already implies arch nibble 7, so the static-index guard does not strip G76. */
    assert(r10_panvk_effective_options(0x416, 0, 0x62110000u, "Mali-G76 MC4") == 0);
    assert(r10_panvk_effective_options(0x416, 1, 0x62110000u, "Mali-G76 MC4") == 0x414);
    assert(r10_panvk_effective_options(0x416, 0, g615, "Mali-G615 MC2") == 0);
    assert(r10_panvk_effective_options(0x416, 0, g615, "PanVK-G615 MC2") == 0);
    assert(r10_panvk_effective_options(0x416, 1, g615, "Mali-G615 MC2") == 0x414);
    assert(r10_panvk_effective_options(0x416, 1, g76, "Mali-G615 MC2") == 0x416);
    assert(r10_panvk_effective_options(0, 1, g76, "Mali-G76 MC4") == 0);
    assert(r10_panvk_effective_options(0x002, 1, g615, "Mali-G615 MC2") == 0);
    assert(r10_panvk_effective_options(0x400, 0, g76, "Mali-G76 MC4") == 0x400);

    assert(r10_panvk_options_for_driver("turnip", 0x416, 0, g615, "Turnip Adreno (TM) 650") == 0x416);
    assert(r10_panvk_options_for_driver("system", 0x416, 0, g615, "Adreno") == 0x416);
    assert(r10_panvk_options_for_driver(NULL, 0, 0, g615, "Mali-G615 MC2") == 0);
    assert(r10_panvk_options_for_driver("panvk", 0x416, 0, g615, "Mali-G615 MC2") == 0);
    assert(r10_panvk_options_for_driver("panvk", 0x416, 0, g76, "Mali-G76 MC4") == 0x416);

    assert(strcmp(r10_panvk_defer_occlusion_value(0x416), "1") == 0);
    assert(strcmp(r10_panvk_defer_occlusion_value(0x410), "0") == 0);
    assert(strcmp(r10_panvk_defer_occlusion_value(0), "0") == 0);
    assert(strcmp(r10_panvk_defer_occlusion_value(r10_panvk_effective_options(0x416, 0, g615, "Mali-G615 MC2")), "0") == 0);
    assert(strcmp(r10_panvk_defer_occlusion_value(r10_panvk_effective_options(0x416, 0, g76, "Mali-G76 MC4")), "1") == 0);

    uint8_t uuid[16], other[16];
    for (int i = 0; i < 16; ++i) { uuid[i] = (uint8_t)(0xA0 + i); other[i] = uuid[i]; }
    other[15] ^= 0xff;
    unsigned char blob[64];
    write_header(blob, 0x13B5, g615, uuid, 1, 32);
    blob[40] = 0x5a;
    assert(r10_pipeline_cache_header_matches(blob, 48, 0x13B5, g615, uuid));
    assert(r10_pipeline_cache_header_matches(blob, 32, 0x13B5, g615, uuid));
    assert(!r10_pipeline_cache_header_matches(blob, 31, 0x13B5, g615, uuid));
    assert(!r10_pipeline_cache_header_matches(blob, 16, 0x13B5, g615, uuid));
    assert(!r10_pipeline_cache_header_matches(NULL, 48, 0x13B5, g615, uuid));
    write_header(blob, 0x13B5, g615, uuid, 1, 16);
    assert(!r10_pipeline_cache_header_matches(blob, 48, 0x13B5, g615, uuid));
    write_header(blob, 0x13B5, g615, uuid, 2, 32);
    assert(!r10_pipeline_cache_header_matches(blob, 48, 0x13B5, g615, uuid));
    write_header(blob, 0x1002, g615, uuid, 1, 32);
    assert(!r10_pipeline_cache_header_matches(blob, 48, 0x13B5, g615, uuid));
    write_header(blob, 0x13B5, g76, uuid, 1, 32);
    assert(!r10_pipeline_cache_header_matches(blob, 48, 0x13B5, g615, uuid));
    write_header(blob, 0x13B5, g615, other, 1, 32);
    assert(!r10_pipeline_cache_header_matches(blob, 48, 0x13B5, g615, uuid));
    write_header(blob, 0x13B5, g615, uuid, 1, 64);
    assert(!r10_pipeline_cache_header_matches(blob, 48, 0x13B5, g615, uuid));

    char path_a[320], path_b[320], path_c[320], path_d[320];
    const uint32_t ver_27 = 0x06863063u, ver_26 = 0x06802063u;
    assert(r10_pipeline_cache_path(path_a, sizeof path_a, "/data/x", "panvk", 0x13B5, g615, ver_27, uuid));
    assert(r10_pipeline_cache_path(path_b, sizeof path_b, "/data/x", "panvk", 0x13B5, g615, ver_27, other));
    assert(r10_pipeline_cache_path(path_c, sizeof path_c, "/data/x", "turnip", 0x5143, 0x650u, ver_27, uuid));
    assert(r10_pipeline_cache_path(path_d, sizeof path_d, "/data/x", "panvk", 0x13B5, g615, ver_26, uuid));
    assert(strcmp(path_a, path_b) != 0);
    assert(strcmp(path_a, path_c) != 0);
    assert(strcmp(path_a, path_d) != 0);
    assert(strstr(path_a, "panvk") && strstr(path_a, "000013b5") && strstr(path_a, "a8670000") && strstr(path_a, "06863063"));
    assert(strstr(path_d, "06802063"));
    assert(strcmp(path_a, "/data/x/r10-pipeline-cache-panvk.bin") != 0);
    assert(!r10_pipeline_cache_path(path_a, 8, "/data/x", "panvk", 0x13B5, g615, ver_27, uuid));
    if (argc > 1) {
        char legacy[512];
        snprintf(legacy, sizeof legacy, "%s/r10-pipeline-cache-panvk.bin", argv[1]);
        FILE *kept = fopen(legacy, "wb");
        assert(kept && fputs("keep", kept) >= 0 && fclose(kept) == 0);
        char neu[512];
        assert(r10_pipeline_cache_path(neu, sizeof neu, argv[1], "panvk", 0x13B5, g615, ver_27, uuid));
        assert(strcmp(neu, legacy) != 0);
        kept = fopen(legacy, "rb");
        assert(kept);
        fclose(kept);
    }

    assert(r10_panvk_force_linear("panvk", "Mali-G615 MC2", "0") == 1);
    assert(r10_panvk_force_linear("panvk", "PanVK-G615 MC2", "0") == 1);
    assert(r10_panvk_force_linear("panvk", "Mali-G615 MC2", NULL) == 1);
    assert(r10_panvk_force_linear("panvk", "Mali-G615 MC2", "1") == 0);
    assert(r10_panvk_force_linear("panvk", "PanVK-G615 MC2", "1") == 0);
    assert(r10_panvk_force_linear("panvk", "Mali-G76 MC4", "0") == 0);
    assert(r10_panvk_force_linear("panvk", "Mali-G76 MC4", "1") == 0);
    assert(r10_panvk_force_linear("turnip", "Mali-G615 MC2", "0") == 0);
    assert(r10_panvk_force_linear("system", "PanVK-G615 MC2", "0") == 0);
    assert(r10_panvk_force_linear(NULL, "Mali-G615 MC2", "0") == 0);

    char what[160], reason[160];
    assert(r10_panvk_external_handle_reason(what, sizeof what, "0"));
    int n = snprintf(reason, sizeof reason, "%s: %d", what, -1000072003);
    assert(n > 0 && n < 160);
    assert(strstr(reason, "enable PanVK linear window buffers and restart"));
    assert(!strstr(reason, "another PanVK"));
    assert(r10_panvk_external_handle_reason(what, sizeof what, "1"));
    n = snprintf(reason, sizeof reason, "%s: %d", what, -1000072003);
    assert(n > 0 && n < 160);
    assert(strstr(reason, "use another PanVK driver or GLES"));
    assert(!strstr(reason, "enable PanVK"));
    assert(strstr(reason, "-1000072003"));
    return 0;
}
