#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum {
    FILE_MANAGER = 0x100, WRITER = 0x200, THUMBNAIL = 0x300, HEAP = 0x400,
    FILE_VTABLE = 0x500, ARCHIVE_VTABLE = 0x600, HEAP_VTABLE = 0x700,
    THUMBNAIL_BUFFER = 0x800, HEADER = 0x1000, HEADER_SIZE = 0x2028,
    STACK = 0xf000, OPEN = 1, SIZE, SERIALIZE, CLOSE, ALLOC, FREE, TELL, SEEK,
    FK_NONE = 0, FK_ADD, FK_CMP, FK_TEST,
};
static uint32_t memory[0x10000 / 4], file_manager, error_device, heap;
static uint32_t esp, ebp, eax, ebx, ecx, edx, esi, edi;
static unsigned thumbnail_available, opens, closes, allocations, frees, archive_size, seek;
static unsigned char output[HEADER_SIZE + 8];
static const unsigned char thumbnail[] = {0x89, 'P', 'N', 'G', 13, 10, 26, 10};

static uint32_t *guest_word(uint32_t address)
{
    switch (address) {
    case 0x11129748: return &error_device;
    case 0x11129750: return &file_manager;
    case 0x111BE304: return &heap;
    }
    if (!address) exit(42);
    assert(address < sizeof memory && !(address % 4));
    return &memory[address / 4];
}

#define MEM32(address) (*guest_word(address))
#define PUSH32(sp, value) do { (sp) -= 4; MEM32(sp) = (value); } while (0)
#define POP32_VAL(sp) ((sp) += 4, MEM32((sp) - 4))
#define CMP_B(a, b) ((a) < (b))
#define CMP_EQ(a, b) ((a) == (b))
#define TEST_Z(a, b) (((a) & (b)) == 0)
#define TEST_NZ(a, b) (!TEST_Z(a, b))
#define RECOMP_REGS_LOCALS
#define RECOMP_REGS_OUT() ((void)0)
#define RECOMP_ENTER(address) ((void)(address))
#define RECOMP_FLAGS_IN() ((void)0)
#define RECOMP_FLAGS_OUT() ((void)_cf, (void)_flag_k, (void)_itail_tgt, (void)_df)
#define RECOMP_CALL(function) function()
#define RECOMP_ICALL(target) archive_call(target)

static void archive_call(uint32_t method)
{
    uint32_t address = MEM32(esp);
    switch (method) {
    case OPEN:
        assert(ecx == FILE_MANAGER && address == 0x10FD75A0);
        ++opens;
        eax = thumbnail_available ? THUMBNAIL : 0;
        esp += 12;
        break;
    case SIZE:
        assert(ecx == THUMBNAIL);
        eax = sizeof thumbnail;
        break;
    case SERIALIZE: {
        uint32_t size = MEM32(esp + 4);
        assert(size && address);
        if (ecx == THUMBNAIL) {
            assert(address == THUMBNAIL_BUFFER && size == sizeof thumbnail);
            memcpy(guest_word(address), thumbnail, size);
        } else {
            assert(ecx == WRITER && archive_size + size <= sizeof output);
            if (MEM32(WRITER + 0x10)) memset(guest_word(address), 0, size);
            else memcpy(output + archive_size, guest_word(address), size);
            archive_size += size;
        }
        esp += 8;
        break;
    }
    case CLOSE:
        assert(ecx == THUMBNAIL && address == 1);
        ++closes;
        esp += 4;
        break;
    case ALLOC:
        assert(ecx == HEAP && address == sizeof thumbnail && MEM32(esp + 4) == 8);
        ++allocations;
        eax = THUMBNAIL_BUFFER;
        esp += 8;
        break;
    case FREE:
        assert(ecx == HEAP && address == THUMBNAIL_BUFFER);
        ++frees;
        esp += 4;
        break;
    case TELL:
        eax = archive_size;
        break;
    case SEEK:
        seek = address;
        esp += 4;
        break;
    default:
        assert(0);
    }
}

static void sub_10901480(void) { archive_call(SERIALIZE); }
static void sub_10914DB0(void) { assert(0); }
static unsigned missing_reports;
void void_bioshock_thumbnail_missing(void) { ++missing_reports; }

#include "save-thumbnail-production.inc"

static void check_save(unsigned available, unsigned loading)
{
    memset(memory, 0, sizeof memory);
    memset(output, 0, sizeof output);
    opens = closes = allocations = frees = archive_size = seek = missing_reports = 0;
    thumbnail_available = available;
    file_manager = FILE_MANAGER;
    heap = HEAP;
    MEM32(FILE_MANAGER) = FILE_VTABLE;
    MEM32(FILE_VTABLE + 4) = OPEN;
    MEM32(THUMBNAIL) = MEM32(WRITER) = ARCHIVE_VTABLE;
    MEM32(ARCHIVE_VTABLE) = CLOSE;
    MEM32(ARCHIVE_VTABLE + 0x14) = SERIALIZE;
    MEM32(ARCHIVE_VTABLE + 0x38) = TELL;
    MEM32(ARCHIVE_VTABLE + 0x3c) = SIZE;
    MEM32(ARCHIVE_VTABLE + 0x4c) = SEEK;
    MEM32(WRITER + 0x10) = loading;
    MEM32(WRITER + 0x14) = !loading;
    MEM32(HEAP) = HEAP_VTABLE;
    MEM32(HEAP_VTABLE + 4) = ALLOC;
    MEM32(HEAP_VTABLE + 0xc) = FREE;
    MEM32(HEADER) = 0x484d4752;
    MEM32(HEADER + 0x14) = 0xdeadbeef;

    esp = STACK;
    MEM32(esp + 4) = WRITER;
    MEM32(esp + 8) = HEADER;
    sub_1091E3E0();

    assert(esp == STACK + 4 && eax == WRITER);
    assert(opens == !loading);
    assert(missing_reports == (!loading && !available));
    assert(closes == available && allocations == available && frees == available);
    assert(archive_size == HEADER_SIZE + available * sizeof thumbnail);
    assert(seek == loading * HEADER_SIZE);
    if (!loading) {
        assert(!memcmp(output, "RGMH", 4));
        assert(MEM32(HEADER + 0x14) == available * sizeof thumbnail);
        assert(output[0x14] == available * sizeof thumbnail);
        if (available) assert(!memcmp(output + HEADER_SIZE, thumbnail, sizeof thumbnail));
    }
}

int main(void)
{
    check_save(0, 0);
    check_save(1, 0);
    check_save(0, 1);
    puts("PASS missing thumbnail, present thumbnail, and header load");
    return 0;
}
