/* Host fixture for the production qa_spatial.c guards. Mock guest only. */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>

#define QA_SPATIAL_TEST
#include "../android/host/qa_spatial.c"

#define BASE 0x20000u
enum {
    VA_ENGINE = 0x20000u,
    VA_CLIENT = 0x20100u,
    VA_VIEW = 0x20200u,
    VA_CONTROLLER = 0x20400u,
    VA_PAWN = 0x21000u,
    VA_FUNCTION = 0x22000u,
    VA_LOC = 0x22100u,
    VA_SKIP = 0x22200u,
    VA_RET = 0x22300u,
    BLOB = 0x4000u,
    PARAM = 0x30000u
};

static uint8_t blob[BLOB];
static uint8_t blob_before[BLOB];
static uint8_t params_mem[128];
static uint32_t alloc_size;
static int allocated;
static const char *profile = "userdata-perf-sweep";
static int allow_function = 1;
static int pawn_is_pawn = 1;
static uint32_t pawn_offset = 1044u;
static uint32_t controller_field = 0x80u;
static int event_calls;
static uint32_t event_ecx, event_native, event_frame, event_result, event_eax = 0xA11u;
static uint8_t event_before[128];
static uint32_t event_size;
static int event_set_return = 1;
static char log_text[4096];

static uint8_t *slot(uint32_t addr, uint32_t size)
{
    if (addr >= PARAM && addr + size <= PARAM + sizeof params_mem) return params_mem + (addr - PARAM);
    if (addr >= BASE && addr + size <= BASE + BLOB) return blob + (addr - BASE);
    return NULL;
}

int qa_readable(uint32_t addr, uint32_t size)
{
    if (!size || addr + size < addr) return 0;
    if (addr == 0x111BE314u && size <= 4) return 1;
    return slot(addr, size) != NULL;
}

uint32_t qa_load32(uint32_t addr)
{
    uint32_t value = 0;
    uint8_t *p = addr == 0x111BE314u ? NULL : slot(addr, 4);
    if (addr == 0x111BE314u) return VA_ENGINE;
    if (!p) return 0;
    memcpy(&value, p, 4);
    return value;
}

uint16_t qa_load16(uint32_t addr)
{
    uint16_t value = 0;
    uint8_t *p = slot(addr, 2);
    if (!p) return 0;
    memcpy(&value, p, 2);
    return value;
}

uint32_t qa_galloc(uint32_t size)
{
    if (allocated || !size || size > sizeof params_mem) return 0;
    allocated = 1;
    alloc_size = size;
    memset(params_mem, 0xAB, sizeof params_mem);
    return PARAM;
}

void qa_gfree(uint32_t addr)
{
    if (addr == PARAM) allocated = 0;
}

void *qa_ptr(uint32_t addr)
{
    return slot(addr, 1);
}

uint32_t qa_call_native(uint32_t ecx, uint32_t native, uint32_t frame, uint32_t result)
{
    uint32_t bit = event_set_return ? 1u : 0u;
    ++event_calls;
    event_ecx = ecx;
    event_native = native;
    event_frame = frame;
    event_result = result;
    event_size = alloc_size;
    memcpy(event_before, params_mem, alloc_size);
    if (result >= PARAM && result + 4 <= PARAM + sizeof params_mem)
        memcpy(params_mem + (result - PARAM), &bit, 4);
    return event_eax;
}

const char *qa_data_dir(void) { return profile; }

uint32_t qa_find_function(uint32_t object, const char *name)
{
    (void)object;
    if (!allow_function || strcmp(name, "SetLocation")) return 0;
    return VA_FUNCTION;
}

int qa_is_a(uint32_t object, const char *name)
{
    if (object == VA_CONTROLLER && !strcmp(name, "PlayerController")) return 1;
    if (object == VA_PAWN && pawn_is_pawn && (!strcmp(name, "Pawn") || !strcmp(name, "ShockPawn"))) return 1;
    return 0;
}

static char *dup_name(uint32_t object, int class_name)
{
    const char *text = NULL;
    if (object == VA_LOC) text = class_name ? "StructProperty" : "NewLocation";
    else if (object == VA_SKIP) text = class_name ? "BoolProperty" : "bNoTest";
    else if (object == VA_RET) text = class_name ? "BoolProperty" : "ReturnValue";
    else if (object == VA_PAWN) text = class_name ? "ShockPawn" : "PlayerPawn";
    else if (object == VA_FUNCTION) text = class_name ? "Function" : "SetLocation";
    if (!text) return NULL;
    size_t n = strlen(text) + 1;
    char *copy = malloc(n);
    if (copy) memcpy(copy, text, n);
    return copy;
}

char *qa_object_name(uint32_t object) { return dup_name(object, 0); }
char *qa_class_name(uint32_t object) { return dup_name(object, 1); }

uint32_t qa_property_offset(uint32_t object, const char *name, const char *type)
{
    if (object == VA_CONTROLLER && !strcmp(name, "Pawn") && !strcmp(type, "ObjectProperty")) return pawn_offset;
    if (object == VA_PAWN && !strcmp(name, "Controller") && !strcmp(type, "ObjectProperty")) return controller_field;
    return 0;
}

void qa_log(const char *fmt, ...)
{
    va_list args;
    size_t used = strlen(log_text);
    va_start(args, fmt);
    vsnprintf(log_text + used, sizeof log_text - used, fmt, args);
    va_end(args);
    used = strlen(log_text);
    if (used + 2 < sizeof log_text) {
        log_text[used] = '\n';
        log_text[used + 1] = 0;
    }
}

static void put32(uint32_t addr, uint32_t value) { memcpy(slot(addr, 4), &value, 4); }
static void put16(uint32_t addr, uint16_t value) { memcpy(slot(addr, 2), &value, 2); }

static void write_bool(uint32_t prop, uint32_t next, uint32_t offset, uint32_t mask, uint32_t flags, uint16_t element)
{
    put32(prop + 0x3C, next);
    put32(prop + 0x4C, flags);
    put16(prop + 0x44, 1);
    put16(prop + 0x48, element);
    put32(prop + 0x6C, offset);
    put32(prop + 0x94, mask);
}

static void build_guest(int shared)
{
    memset(blob, 0, sizeof blob);
    put32(VA_ENGINE + 68, VA_CLIENT);
    put32(VA_CLIENT + 196, VA_VIEW);
    put32(VA_VIEW + 64, VA_CONTROLLER);
    put32(VA_CONTROLLER + 1044, VA_PAWN);
    put32(VA_PAWN + controller_field, VA_CONTROLLER);
    put32(VA_FUNCTION + 0x54, VA_LOC);
    put32(VA_FUNCTION + 0xA8, 0x00020401u);
    put16(VA_FUNCTION + 0xAC, 0x10B);
    put32(VA_FUNCTION + 0xB0, 3u << 8);
    put16(VA_FUNCTION + 0xB2, shared ? 16 : 20);
    put16(VA_FUNCTION + 0xB4, shared ? 12 : 16);
    put32(VA_FUNCTION + 0xB8, 0x10B000u);
    put32(VA_FUNCTION + 0xBC, 16);
    put32(VA_LOC + 0x3C, VA_SKIP);
    put32(VA_LOC + 0x4C, 0x80u);
    put16(VA_LOC + 0x44, 1);
    put16(VA_LOC + 0x48, 12);
    put32(VA_LOC + 0x6C, 0);
    if (shared) {
        write_bool(VA_SKIP, VA_RET, 12, 0x1u, 0x80u, 0);
        write_bool(VA_RET, 0, 12, 0x2u, 0x80u | 0x400u, 0);
    } else {
        write_bool(VA_SKIP, VA_RET, 12, 0x1u, 0x80u, 4);
        write_bool(VA_RET, 0, 16, 0x1u, 0x80u | 0x400u, 4);
    }
    memcpy(blob_before, blob, sizeof blob);
    allocated = 0;
    event_calls = 0;
    event_set_return = 1;
    log_text[0] = 0;
    (void)shared;
}

static int fail(const char *what)
{
    fprintf(stderr, "FAIL %s\n%s\n", what, log_text);
    return 1;
}

static int run_location(const char *command)
{
    int calls = event_calls;
    qa_spatial_run(command);
    return event_calls - calls;
}

static int expect_call(float x, float y, float z)
{
    uint8_t code[16];
    uint32_t word;
    if (event_native != 0x10B000u) return fail("native");
    if (event_frame != PARAM || event_result != PARAM + 0x30u) return fail("frame");
    if (event_size != 0x34u) return fail("block size");
    memcpy(&word, event_before + 0, 4);
    if (word != 0x10FDE788u) return fail("vtable");
    memcpy(&word, event_before + 4, 4);
    if (word != VA_FUNCTION) return fail("node");
    memcpy(&word, event_before + 8, 4);
    if (word != VA_PAWN) return fail("object");
    memcpy(&word, event_before + 12, 4);
    if (word != PARAM + 0x20u) return fail("code ptr");
    memset(code, 0, sizeof code);
    code[0] = 0x23;
    memcpy(code + 1, (float[]){ x, y, z }, 12);
    code[13] = 0x28;
    code[14] = 0x0E;
    if (memcmp(event_before + 0x20, code, 16)) return fail("bytecode");
    if (memcmp(blob, blob_before, sizeof blob)) return fail("actor written");
    return 0;
}

int main(void)
{
    build_guest(0);
    if (qa_spatial_should_intercept(0, 1, "open 1-Welcome")) return fail("open owns");
    if (qa_spatial_should_intercept(0, 1, "Ghost")) return fail("ghost owns");
    if (qa_spatial_should_intercept(0, 1, "qa.rotation 0 90 0")) return fail("rotation owns");
    if (qa_spatial_should_intercept(0, 0, "qa.location 1 2 3")) return fail("env file gate");
    if (qa_spatial_should_intercept(1, 1, "qa.location 1 2 3")) return fail("cheat gate");
    if (!qa_spatial_should_intercept(0, 1, "qa.location 1 2 3")) return fail("location owns");
    if (!qa_spatial_should_intercept(0, 1, "qa.location 1 2 3 trailing")) return fail("garbage owns");
    if (run_location("qa.location 1 2 3 trailing")) return fail("garbage called");
    if (!strstr(log_text, "reject syntax")) return fail("garbage log");
    log_text[0] = 0;
    if (run_location("qa.location 1e40 0 0")) return fail("range called");
    if (run_location("qa.location inf 0 0")) return fail("inf called");
    if (run_location("qa.location 1 2")) return fail("short called");
    profile = "/sdcard/BioShock/game/userdata";
    if (run_location("qa.location 1 2 3")) return fail("player profile called");
    if (!strstr(log_text, "reject profile")) return fail("profile log");
    profile = "userdata-perf-sweep";
    log_text[0] = 0;
    pawn_offset = 1000;
    if (run_location("qa.location 1 2 3")) return fail("pawn offset called");
    pawn_offset = 1044;
    allow_function = 0;
    if (run_location("qa.location 1 2 3")) return fail("missing function called");
    allow_function = 1;
    put16(VA_FUNCTION + 0xAC, 1);
    if (run_location("qa.location 1 2 3")) return fail("bad native called");
    put16(VA_FUNCTION + 0xAC, 0x10B);
    put32(VA_FUNCTION + 0xB0, (2u << 8) | (20u << 16));
    if (run_location("qa.location 1 2 3")) return fail("bad numparms called");
    put32(VA_FUNCTION + 0xB0, 3u << 8);
    put16(VA_FUNCTION + 0xB2, 20);
    put16(VA_FUNCTION + 0xB4, 4);
    if (run_location("qa.location 1 2 3")) return fail("bad return offset called");
    put16(VA_FUNCTION + 0xB4, 16);
    put32(VA_RET + 0x94, 0);
    if (run_location("qa.location 1 2 3")) return fail("zero mask called");
    build_guest(0);
    pawn_is_pawn = 0;
    if (run_location("qa.location 10 -20 30")) return fail("not pawn called");
    if (memcmp(blob, blob_before, sizeof blob)) return fail("actor bytes changed");
    pawn_is_pawn = 1;
    if (run_location("qa.location 10 -20 30") != 1) return fail("valid call count");
    if (event_ecx != VA_PAWN + 16u) return fail("this adjust");
    if (expect_call(10.f, -20.f, 30.f)) return 1;
    if (!strstr(log_text, "return=1") || !strstr(log_text, "native=0010B000")) return fail("return bit");
    event_set_return = 0;
    log_text[0] = 0;
    if (run_location("qa.location 1 2 3") != 1 || !strstr(log_text, "return=0")) return fail("false return");
    if (expect_call(1.f, 2.f, 3.f)) return 1;
    build_guest(1);
    if (run_location("qa.location 4 5 6") != 1) return fail("shared call");
    if (expect_call(4.f, 5.f, 6.f)) return 1;
    if (!strstr(log_text, "return=1")) return fail("shared return");
    log_text[0] = 0;
    event_calls = 0;
    qa_spatial_run("qa.spatial-info");
    if (event_calls || !strstr(log_text, "info pawn=")) return fail("info");
    puts("test_qa_spatial: ok");
    return 0;
}
