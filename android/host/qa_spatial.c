/* QA-only Actor.SetLocation through the original ProcessEvent.
 * Invoked from bioshock_console_command only for a line read from
 * BIOSHOCK_QA_CONSOLE_FILE. No actor location field is written.
 */
#ifdef QA_SPATIAL_TEST
#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
extern int qa_readable(uint32_t addr, uint32_t size);
extern uint32_t qa_load32(uint32_t addr);
extern uint16_t qa_load16(uint32_t addr);
extern uint32_t qa_galloc(uint32_t size);
extern void qa_gfree(uint32_t addr);
extern void *qa_ptr(uint32_t addr);
extern uint32_t qa_call_native(uint32_t ecx, uint32_t native, uint32_t frame, uint32_t result);
extern const char *qa_data_dir(void);
extern uint32_t qa_find_function(uint32_t object, const char *name);
extern int qa_is_a(uint32_t object, const char *name);
extern char *qa_object_name(uint32_t object);
extern char *qa_class_name(uint32_t object);
extern uint32_t qa_property_offset(uint32_t object, const char *name, const char *type);
extern void qa_log(const char *fmt, ...);
#else
#include "host.h"
#include "qa_spatial.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
extern uint32_t void_bioshock_find_function(uint32_t object, const char *name);
extern int void_bioshock_is_a(uint32_t object, const char *name);
extern char *void_bioshock_touch_object_name(uint32_t object);
extern char *void_bioshock_touch_class_name(uint32_t object);
extern uint32_t void_bioshock_touch_property_offset(uint32_t object, const char *name, const char *type);
static int qa_readable(uint32_t addr, uint32_t size) { return void_vm_readable(addr, size); }
static uint32_t qa_load32(uint32_t addr) { return MEM32(addr); }
static uint16_t qa_load16(uint32_t addr) { return MEM16(addr); }
static uint32_t qa_galloc(uint32_t size) { return void_galloc(size); }
static void qa_gfree(uint32_t addr) { void_gfree(addr); }
static void *qa_ptr(uint32_t addr) { return GPTR(addr); }
static uint32_t qa_call_native(uint32_t ecx, uint32_t native, uint32_t frame, uint32_t result)
{
    uint32_t args[2] = { frame, result };
    return void_call_guest_this(native, ecx, 2, args);
}
static const char *qa_data_dir(void) { return void_data_dir(); }
static uint32_t qa_find_function(uint32_t object, const char *name)
{
    return void_bioshock_find_function(object, name);
}
static int qa_is_a(uint32_t object, const char *name) { return void_bioshock_is_a(object, name); }
static char *qa_object_name(uint32_t object) { return void_bioshock_touch_object_name(object); }
static char *qa_class_name(uint32_t object) { return void_bioshock_touch_class_name(object); }
static uint32_t qa_property_offset(uint32_t object, const char *name, const char *type)
{
    return void_bioshock_touch_property_offset(object, name, type);
}
#define qa_log void_log
#endif

/* ProcessEvent returns before the body when iNative != 0. Indexed natives are
 * thiscall (object + this-adjust, FFrame*, Result*) and retn 8. */
#define QA_FRAME_VTABLE 0x10FDE788u
#define QA_OP_VECTOR_CONST 0x23u
#define QA_OP_INT_ZERO 0x28u
#define QA_OP_SKIP 0x0Eu
#define QA_FRAME_BYTES 0x20u
#define QA_CODE_BYTES 16u
#define QA_CALL_BYTES (QA_FRAME_BYTES + QA_CODE_BYTES + 4u)
#define QA_PAWN_OFFSET 1044u
#define QA_SETLOCATION_NATIVE 0x10Bu
#define QA_FUNC_NATIVE 0x400u
#define QA_CPF_PARM 0x80u
#define QA_CPF_RETURN 0x400u

enum { QA_NONE = 0, QA_INFO = 1, QA_LOCATION = 2, QA_BAD = 3 };

static int qa_word(const char *command, const char *word)
{
    size_t n = strlen(word);
    if (strncmp(command, word, n) != 0) return 0;
    char next = command[n];
    return next == 0 || next == ' ' || next == '\t';
}

static const char *qa_profile_name(const char *path)
{
    const char *base = path ? path : "";
    for (const char *p = base; *p; ++p)
        if (*p == '/' || *p == '\\') base = p + 1;
    return base;
}

/* Same rule as tools/perf_session.py: only userdata-perf-* profiles. */
static int qa_profile_ok(const char *data_dir)
{
    const char *name = qa_profile_name(data_dir);
    static const char prefix[] = "userdata-perf-";
    size_t n = sizeof prefix - 1;
    if (strncmp(name, prefix, n) != 0 || name[n] == 0) return 0;
    for (const char *p = name + n; *p; ++p) {
        char c = *p;
        int ok = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
            (c >= '0' && c <= '9') || c == '.' || c == '_' || c == '-';
        if (!ok) return 0;
    }
    return 1;
}

static int qa_finite(float value)
{
    uint32_t bits;
    memcpy(&bits, &value, 4);
    return (bits & 0x7f800000u) != 0x7f800000u;
}

static int qa_in_range(float value)
{
    uint32_t bits, abs_bits;
    float magnitude;
    memcpy(&bits, &value, 4);
    abs_bits = bits & 0x7fffffffu;
    memcpy(&magnitude, &abs_bits, 4);
    return magnitude <= 1000000.f;
}

static int qa_one_float(const char **cursor, float *out)
{
    const char *text = *cursor;
    char *end = NULL;
    float value;
    while (*text == ' ' || *text == '\t') ++text;
    if (!*text) return 0;
    value = strtof(text, &end);
    if (end == text) return 0;
    for (const char *p = text; p < end; ++p)
        if (*p == 'x' || *p == 'X' || *p == 'p' || *p == 'P') return 0;
    if (!qa_finite(value) || !qa_in_range(value)) return 0;
    *out = value;
    *cursor = end;
    return 1;
}

static int qa_classify(const char *command, float xyz[3])
{
    const char *cursor;
    if (!command) return QA_NONE;
    if (qa_word(command, "qa.spatial-info")) {
        cursor = command + strlen("qa.spatial-info");
        while (*cursor == ' ' || *cursor == '\t') ++cursor;
        return *cursor ? QA_BAD : QA_INFO;
    }
    if (!qa_word(command, "qa.location")) return QA_NONE;
    cursor = command + strlen("qa.location");
    if (!*cursor) return QA_BAD;
    if (!qa_one_float(&cursor, &xyz[0]) || !qa_one_float(&cursor, &xyz[1]) || !qa_one_float(&cursor, &xyz[2]))
        return QA_BAD;
    while (*cursor == ' ' || *cursor == '\t') ++cursor;
    return *cursor ? QA_BAD : QA_LOCATION;
}

int qa_spatial_should_intercept(int cheat_request, int from_qa_file, const char *command)
{
    float ignored[3];
    if (cheat_request || !from_qa_file) return 0;
    int kind = qa_classify(command, ignored);
    return kind == QA_INFO || kind == QA_LOCATION || kind == QA_BAD;
}

static int qa_single_bit(uint32_t mask)
{
    return mask && (mask & (mask - 1u)) == 0;
}

typedef struct qa_bool {
    int present;
    uint32_t offset, mask, flags;
    uint16_t array_dim, element_size;
} qa_bool;

typedef struct qa_shape {
    int vector;
    uint32_t vector_offset, vector_flags;
    uint16_t vector_dim, vector_size;
    qa_bool no_test, result;
    int parms;
    uint32_t function_flags, native;
    uint16_t i_native, parms_size, return_offset;
    uint8_t num_parms;
    int extra_parm;
} qa_shape;

static int qa_bool_storage(const qa_bool *slot, uint16_t parms_size)
{
    if (!slot->present || slot->array_dim != 1) return 0;
    if (!qa_single_bit(slot->mask)) return 0;
    if (slot->element_size != 4 && slot->element_size != 0) return 0;
    if (slot->offset & 3u) return 0;
    if ((uint32_t)slot->offset + 4u > parms_size) return 0;
    return 1;
}

static const char *qa_shape_error(const qa_shape *shape)
{
    if (shape->extra_parm || shape->parms != 3 || !shape->vector || !shape->no_test.present || !shape->result.present)
        return "parm set";
    if (shape->num_parms != 3 || shape->parms_size == 0 || shape->parms_size > 64) return "parms size";
    if (shape->i_native != QA_SETLOCATION_NATIVE || (shape->function_flags & QA_FUNC_NATIVE) == 0 || !shape->native)
        return "native";
    if (shape->vector_dim != 1 || shape->vector_size != 12 || (shape->vector_flags & QA_CPF_PARM) == 0 ||
        (shape->vector_flags & QA_CPF_RETURN) != 0 || (shape->vector_offset & 3u) ||
        shape->vector_offset + 12u > shape->parms_size)
        return "NewLocation";
    if ((shape->no_test.flags & QA_CPF_PARM) == 0 || (shape->no_test.flags & QA_CPF_RETURN) != 0) return "bNoTest flags";
    if ((shape->result.flags & QA_CPF_PARM) == 0 || (shape->result.flags & QA_CPF_RETURN) == 0) return "return flags";
    if (shape->result.offset != shape->return_offset) return "return offset";
    if (!qa_bool_storage(&shape->no_test, shape->parms_size) || !qa_bool_storage(&shape->result, shape->parms_size))
        return "bool mask";
    if (shape->no_test.offset == shape->result.offset) {
        if (shape->no_test.mask & shape->result.mask) return "bool mask overlap";
    } else if (shape->no_test.offset < shape->result.offset + 4u && shape->result.offset < shape->no_test.offset + 4u) {
        return "bool dword overlap";
    }
    if (shape->vector_offset < shape->no_test.offset + 4u && shape->no_test.offset < shape->vector_offset + 12u)
        return "vector overlap";
    if (shape->vector_offset < shape->result.offset + 4u && shape->result.offset < shape->vector_offset + 12u)
        return "vector overlap";
    return NULL;
}

static void qa_take_name(char *dest, size_t cap, char *owned)
{
    if (!owned) {
        dest[0] = 0;
        return;
    }
    snprintf(dest, cap, "%s", owned);
    free(owned);
}

static void qa_log_shape(uint32_t function, const qa_shape *shape, const char *why)
{
    qa_log("[qa-spatial] reject %s function=%08X flags=%08X iNative=%u num=%u parms=%u return=%u native=%08X "
           "vector=%u/%u/%u bNoTest=%u mask=%08X returnOff=%u mask=%08X",
        why ? why : "shape", function, shape->function_flags, shape->i_native, shape->num_parms, shape->parms_size,
        shape->return_offset, shape->native, shape->vector_offset, shape->vector_dim, shape->vector_size,
        shape->no_test.offset, shape->no_test.mask, shape->result.offset, shape->result.mask);
}

static int qa_read_shape(uint32_t function, qa_shape *shape)
{
    uint32_t prop, seen;
    memset(shape, 0, sizeof *shape);
    if (!qa_readable(function, 0xC0)) return 0;
    shape->function_flags = qa_load32(function + 0xA8);
    shape->i_native = qa_load16(function + 0xAC);
    shape->num_parms = (uint8_t)((qa_load32(function + 0xB0) >> 8) & 0xFFu);
    shape->parms_size = qa_load16(function + 0xB2);
    shape->return_offset = qa_load16(function + 0xB4);
    shape->native = qa_load32(function + 0xB8);
    prop = qa_load32(function + 0x54);
    for (seen = 0; prop && seen < 32; ++seen) {
        char name[64], kind[64];
        uint32_t next, flags, offset, mask;
        uint16_t dim, element;
        int parm;
        if (!qa_readable(prop, 0x98) || prop < 0x10000u) return 0;
        qa_take_name(name, sizeof name, qa_object_name(prop));
        qa_take_name(kind, sizeof kind, qa_class_name(prop));
        flags = qa_load32(prop + 0x4C);
        dim = qa_load16(prop + 0x44);
        element = qa_load16(prop + 0x48);
        offset = qa_load32(prop + 0x6C);
        mask = qa_load32(prop + 0x94); /* UBoolProperty mask, touch_read_bool's field+148 */
        parm = (flags & QA_CPF_PARM) != 0;
        if (!strcmp(name, "NewLocation")) {
            if (shape->vector || strcmp(kind, "StructProperty")) return 0;
            shape->vector = 1;
            shape->vector_offset = offset;
            shape->vector_flags = flags;
            shape->vector_dim = dim;
            shape->vector_size = element;
            if (parm) ++shape->parms;
        } else if (!strcmp(name, "bNoTest")) {
            if (shape->no_test.present || strcmp(kind, "BoolProperty")) return 0;
            shape->no_test.present = 1;
            shape->no_test.offset = offset;
            shape->no_test.mask = mask;
            shape->no_test.flags = flags;
            shape->no_test.array_dim = dim;
            shape->no_test.element_size = element;
            if (parm) ++shape->parms;
        } else if (!strcmp(name, "ReturnValue")) {
            if (shape->result.present || strcmp(kind, "BoolProperty")) return 0;
            shape->result.present = 1;
            shape->result.offset = offset;
            shape->result.mask = mask;
            shape->result.flags = flags;
            shape->result.array_dim = dim;
            shape->result.element_size = element;
            if (parm) ++shape->parms;
        } else if (parm) {
            shape->extra_parm = 1;
            ++shape->parms;
        }
        next = qa_load32(prop + 0x3C);
        if (next == prop) return 0;
        prop = next;
    }
    return prop == 0;
}

static uint32_t qa_controller(void)
{
    uint32_t engine = qa_readable(0x111BE314u, 4) ? qa_load32(0x111BE314u) : 0;
    uint32_t client = engine && qa_readable(engine + 68, 4) ? qa_load32(engine + 68) : 0;
    uint32_t viewport = client && qa_readable(client + 196, 4) ? qa_load32(client + 196) : 0;
    return viewport && qa_readable(viewport + 64, 4) ? qa_load32(viewport + 64) : 0;
}

static uint32_t qa_pawn(uint32_t controller)
{
    uint32_t pawn_offset, controller_offset, pawn;
    if (!controller || controller < 0x10000u || !qa_is_a(controller, "PlayerController")) return 0;
    pawn_offset = qa_property_offset(controller, "Pawn", "ObjectProperty");
    if (pawn_offset != QA_PAWN_OFFSET) {
        qa_log("[qa-spatial] reject Pawn offset %u (required %u)", pawn_offset, QA_PAWN_OFFSET);
        return 0;
    }
    if (!qa_readable(controller + QA_PAWN_OFFSET, 4)) return 0;
    pawn = qa_load32(controller + QA_PAWN_OFFSET);
    if (!pawn || pawn < 0x10000u || !qa_is_a(pawn, "Pawn")) return 0;
    controller_offset = qa_property_offset(pawn, "Controller", "ObjectProperty");
    if (!controller_offset || !qa_readable(pawn + controller_offset, 4) ||
        qa_load32(pawn + controller_offset) != controller)
        return 0;
    return pawn;
}

static void qa_write32(uint32_t addr, uint32_t value)
{
    memcpy(qa_ptr(addr), &value, 4);
}

/* Bytecode consumed by execSetLocation: vector const, int 0 (bNoTest clear),
 * then one skipped end byte. Result is a separate dword, not the parm slot. */
static int qa_invoke(uint32_t pawn, uint32_t function, const qa_shape *shape,
    float x, float y, float z, int *returned, uint32_t *eax_out)
{
    uint32_t block, code, result, adjust;
    uint8_t *bytes;
    block = qa_galloc(QA_CALL_BYTES);
    if (!block || !qa_ptr(block)) {
        if (block) qa_gfree(block);
        return 0;
    }
    memset(qa_ptr(block), 0, QA_CALL_BYTES);
    code = block + QA_FRAME_BYTES;
    result = code + QA_CODE_BYTES;
    qa_write32(block + 0, QA_FRAME_VTABLE);
    qa_write32(block + 4, function);
    qa_write32(block + 8, pawn);
    qa_write32(block + 12, code);
    bytes = (uint8_t *)qa_ptr(code);
    bytes[0] = QA_OP_VECTOR_CONST;
    memcpy(bytes + 1, (float[]){ x, y, z }, 12);
    bytes[13] = QA_OP_INT_ZERO;
    bytes[14] = QA_OP_SKIP;
    adjust = qa_load32(function + 0xBC);
    *eax_out = qa_call_native(pawn + adjust, shape->native, block, result);
    *returned = qa_load32(result) != 0;
    qa_gfree(block);
    return 1;
}

void qa_spatial_run(const char *command)
{
    float xyz[3] = {0, 0, 0};
    int kind = qa_classify(command, xyz);
    uint32_t controller, pawn, function, eax;
    int returned;
    qa_shape shape;
    const char *why;
    char *pawn_name;
    if (kind == QA_NONE) return;
    if (!qa_profile_ok(qa_data_dir())) {
        qa_log("[qa-spatial] reject profile");
        return;
    }
    if (kind == QA_BAD) {
        qa_log("[qa-spatial] reject syntax");
        return;
    }
    controller = qa_controller();
    pawn = qa_pawn(controller);
    if (!pawn) {
        qa_log("[qa-spatial] reject pawn controller=%08X", controller);
        return;
    }
    function = qa_find_function(pawn, "SetLocation");
    why = NULL;
    if (!function || !qa_read_shape(function, &shape)) {
        if (!function) memset(&shape, 0, sizeof shape);
        qa_log_shape(function, &shape, function ? "unreadable" : "no SetLocation");
        return;
    }
    why = qa_shape_error(&shape);
    if (why) {
        qa_log_shape(function, &shape, why);
        return;
    }
    if (kind == QA_INFO) {
        pawn_name = qa_class_name(pawn);
        qa_log("[qa-spatial] info pawn=%08X class=%s function=%08X iNative=%u parms=%u vector=%u bNoTest=%u/%08X return=%u/%08X native=%08X",
            pawn, pawn_name ? pawn_name : "?", function, shape.i_native, shape.parms_size, shape.vector_offset,
            shape.no_test.offset, shape.no_test.mask, shape.result.offset, shape.result.mask, shape.native);
        free(pawn_name);
        return;
    }
    if (!qa_invoke(pawn, function, &shape, xyz[0], xyz[1], xyz[2], &returned, &eax)) {
        qa_log("[qa-spatial] reject allocation");
        return;
    }
    qa_log("[qa-spatial] SetLocation pawn=%08X function=%08X native=%08X ecx=%08X requested=%g %g %g return=%d eax=%08X "
           "(original SetLocation result; confirm Location on a later tick)",
        pawn, function, shape.native, pawn + qa_load32(function + 0xBC), xyz[0], xyz[1], xyz[2], returned, eax);
}
