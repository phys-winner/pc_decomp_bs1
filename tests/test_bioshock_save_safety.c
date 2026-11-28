/* Kill the production save code (files.c) at every phase of the engine's "overwrite a slot" sequence and
 * check that no existing save is lost, hidden or corrupted after the next start's recovery. The engine
 * requests deletion of the old .bsb, then writes NEW.bsh and NEW.bsb and deletes
 * NEW.bsh; BIOSHOCK_SAVE_STALL holds the child at a phase until the parent sends SIGKILL. */
#define _GNU_SOURCE
#define _FILE_OFFSET_BITS 64
#include <assert.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <signal.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#define WIN_INVALID_HANDLE UINT32_MAX
#define VOID_OBJ_FILE 1
#define ERROR_ACCESS_DENIED_ 5
#define ERROR_INVALID_HANDLE_ 6
#define ERROR_NOT_ENOUGH_MEMORY_ 8
#define ERROR_ALREADY_EXISTS_ 183
#define WINAPI_EXPORT(dll, name, count) static uint32_t name(void)
static char data_root[1024];
static char log_path[2048];
static pthread_mutex_t save_path_lock = PTHREAD_MUTEX_INITIALIZER;
typedef struct {
    int fd, save_error, is_dir, std_stream, packed, save_kind, save_exclusive;
    uint32_t granted_access;
    char *host_path, *pending_save;
} file_t;
typedef struct void_object {
    file_t *data;
    int (*finish)(struct void_object *);
} void_object;
static void_object object;
static int refs, last_error, open_failures;
static const char *open_failure_path;
static uint32_t arguments[5];
static unsigned char guest[65536];
#define ARG(i) arguments[i]
#define GPTR(a) (guest + (a))
#define MEM32(a) (*(uint32_t *)(guest + (a)))

static void void_log(const char *format, ...)
{
    if (!log_path[0]) return;
    FILE *log = fopen(log_path, "a");
    if (!log) return;
    va_list args;
    va_start(args, format);
    vfprintf(log, format, args);
    va_end(args);
    fputc('\n', log);
    fclose(log);
}
#define VLOG void_log
static int void_machine_is_owned(void) { return 0; }
static void void_blocking_begin(void) { }
static void void_blocking_end(void) { }
static int file_restore_kept_times(file_t *file) { (void)file; return 0; }
static uint32_t void_errno_to_win32(int error) { return (uint32_t)error; }
static void void_set_last_error(uint32_t error) { last_error = (int)error; }
static void console_write(file_t *file, const uint8_t *bytes, uint32_t count)
{ (void)file; (void)bytes; (void)count; assert(0); }
static uint32_t file_handle(int fd, const char *path, int standard)
{
    (void)standard;
    assert(!refs);
    object.data = calloc(1, sizeof(file_t));
    assert(object.data);
    object.data->fd = fd;
    object.data->host_path = strdup(path);
    object.finish = NULL;
    refs = 1;
    return 1;
}
static void_object *void_handle_get(uint32_t handle, int kind)
{ assert(refs && handle == 1 && kind == VOID_OBJ_FILE); return &object; }
static file_t *file_get(uint32_t handle) { return refs && handle == 1 ? object.data : NULL; }
static uint32_t void_handle_dup(uint32_t handle) { assert(handle == 1 && refs); ++refs; return 1; }
static int void_handle_close(uint32_t handle)
{
    assert(handle == 1 && refs);
    if (--refs) return 1;
    int error = object.finish ? object.finish(&object) : 0;
    if (object.data->fd >= 0) close(object.data->fd);
    free(object.data->pending_save);
    free(object.data->host_path);
    free(object.data);
    object.data = NULL;
    return error ? -error : 1;
}
/* Fault injection for the list-time validator: the first open_failures opens of open_failure_path fail. */
static int fixture_open(const char *path, int flags, ...)
{
    if (open_failure_path && !strcmp(path, open_failure_path) && open_failures > 0) {
        --open_failures;
        errno = EMFILE;
        return -1;
    }
    mode_t mode = 0;
    if (flags & O_CREAT) {
        va_list args;
        va_start(args, flags);
        mode = (mode_t)va_arg(args, int);
        va_end(args);
    }
    return open(path, flags, mode);
}
#define open fixture_open
#pragma GCC diagnostic ignored "-Wunused-function"
#include "save-io-production.inc"
#undef open

static void contents(const char *path, const void *bytes, size_t count)
{
    int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0600);
    assert(fd >= 0 && write(fd, bytes, count) == (ssize_t)count && !close(fd));
}
static size_t slurp(const char *path, unsigned char *buffer, size_t capacity)
{
    int fd = open(path, O_RDONLY);
    if (fd < 0) return (size_t)-1;
    ssize_t got = read(fd, buffer, capacity);
    close(fd);
    return got < 0 ? (size_t)-1 : (size_t)got;
}
static int same(const char *path, const void *bytes, size_t count)
{
    unsigned char buffer[65536];
    return slurp(path, buffer, sizeof buffer) == count && !memcmp(buffer, bytes, count);
}
static int exists(const char *path) { struct stat st; return !lstat(path, &st); }

static unsigned char valid[65536];
static size_t valid_size;
static unsigned char slot_bytes[3][65536];

static void slot_path(char *out, size_t capacity, const char *saves, const char *name)
{
    assert(snprintf(out, capacity, "%s/%s", saves, name) > 0);
}

static void guest_write(const void *bytes, uint32_t count)
{
    memcpy(guest + 128, bytes, count);
    arguments[0] = 1; arguments[1] = 128; arguments[2] = count; arguments[3] = 4; arguments[4] = 0;
    assert(WriteFile() == 1);
}

static void write_slot(const char *host, const char *parent, int kind, const void *bytes, uint32_t count)
{
    uint32_t error;
    assert(create_save_writer(host, parent, 0x40000000, kind, CREATE_ALWAYS_, &error) == 1);
    guest_write(bytes, count);
    assert(void_handle_close(1) == 1);
}

/* The engine's overwrite of OLD by NEW, exactly as logged on the device. */
static void engine_overwrite(const char *saves, const char *old_name, const char *new_stem, const void *bytes, size_t count)
{
    char old_path[2048], header[2048], slot[2048];
    slot_path(old_path, sizeof old_path, saves, old_name);
    assert(snprintf(header, sizeof header, "%s/%s.bsh", saves, new_stem) > 0);
    assert(snprintf(slot, sizeof slot, "%s/%s.bsb", saves, new_stem) > 0);
    void_bioshock_save_delete_intent(1);
    assert(!save_delete_slot(old_path));
    void_bioshock_save_delete_intent(0);
    unlink(header);                                   /* delete of the new name's marker: absent */
    char marker[37];
    memset(marker, 'h', sizeof marker);
    write_slot(header, saves, 2, marker, sizeof marker);
    write_slot(slot, saves, 1, bytes, (uint32_t)count);
    assert(!unlink(header));                          /* the engine removes the marker last */
    void_bioshock_save_overwrite_end();
}

static void fresh(const char *dir, char saves[2048])
{
    char documents[2048], bioshock[2048];
    assert(strlen(dir) < sizeof data_root);
    strcpy(data_root, dir);
    slot_path(documents, sizeof documents, dir, "Documents");
    slot_path(bioshock, sizeof bioshock, documents, "Bioshock");
    slot_path(saves, 2048, bioshock, "SaveGames");
    assert(!mkdir(dir, 0700) && !mkdir(documents, 0700) && !mkdir(bioshock, 0700) && !mkdir(saves, 0700));
    static const char *const names[3] = {"A.bsb", "B.bsb", "C.bsb"};
    for (int i = 0; i < 3; ++i) {
        memcpy(slot_bytes[i], valid, valid_size);
        slot_bytes[i][12] = (unsigned char)(i + 1);   /* distinct, still valid */
        char path[2048];
        slot_path(path, sizeof path, saves, names[i]);
        contents(path, slot_bytes[i], valid_size);
    }
}

static int count_tree(const char *folder, const char *needle, int recursive)
{
    int count = 0;
    DIR *directory = opendir(folder);
    if (!directory) return 0;
    struct dirent *entry;
    while ((entry = readdir(directory))) {
        count += strstr(entry->d_name, needle) != NULL;
        if (recursive && entry->d_type == DT_DIR && strcmp(entry->d_name, ".") && strcmp(entry->d_name, "..")) {
            char child[4096];      /* the quarantine may use a unique subfolder */
            snprintf(child, sizeof child, "%s/%s", folder, entry->d_name);
            count += count_tree(child, needle, 1);
        }
    }
    closedir(directory);
    return count;
}
#define count_matching(folder, needle) count_tree(folder, needle, 0)
#define count_damaged(folder, needle) count_tree(folder, needle, 1)

static void check_untouched(const char *saves, int first)
{
    static const char *const names[3] = {"A.bsb", "B.bsb", "C.bsb"};
    for (int i = first; i < 3; ++i) {
        char path[2048];
        slot_path(path, sizeof path, saves, names[i]);
        assert(same(path, slot_bytes[i], valid_size));
    }
}

static void kill_at(const char *phase, const char *dir)
{
    char saves[2048];
    fresh(dir, saves);
    assert(snprintf(log_path, sizeof log_path, "%s/child.log", dir) > 0);
    unsigned char incoming[65536];
    memcpy(incoming, valid, valid_size);
    incoming[12] = 99;
    pid_t child = fork();
    assert(child >= 0);
    if (!child) {
        char stall[64];
        snprintf(stall, sizeof stall, "%s:60000", phase);
        setenv("BIOSHOCK_SAVE_STALL", stall, 1);
        engine_overwrite(saves, "A.bsb", "NEW", incoming, valid_size);
        _exit(0);
    }
    char wanted[128];
    snprintf(wanted, sizeof wanted, "[save-stall] %s for", phase);
    int stalled = 0;
    for (int i = 0; i < 600 && !stalled; ++i) {
        unsigned char text[16384];
        size_t got = slurp(log_path, text, sizeof text - 1);
        if (got != (size_t)-1) { text[got] = 0; stalled = strstr((char *)text, wanted) != NULL; }
        if (!stalled) usleep(10000);
    }
    assert(stalled);
    assert(!kill(child, SIGKILL));
    int status;
    assert(waitpid(child, &status, 0) == child && WIFSIGNALED(status) && WTERMSIG(status) == SIGKILL);
    log_path[0] = 0;

    char a_path[2048], new_path[2048], trash[2048];
    slot_path(a_path, sizeof a_path, saves, "A.bsb");
    slot_path(new_path, sizeof new_path, saves, "NEW.bsb");
    assert(snprintf(trash, sizeof trash, "%s/.trash", saves) > 0);
    int retired = !strcmp(phase, "renamed");
    /* Right after the kill: nothing may be unrecoverable already. */
    check_untouched(saves, 1);
    assert(same(a_path, slot_bytes[0], valid_size) || (retired && count_matching(trash, "A.bsb") == 1));
    int recovered = void_bioshock_save_recover(saves);
    /* After the next start's recovery: every old slot is back or replaced by a committed save. */
    check_untouched(saves, 1);
    if (retired) {
        assert(same(new_path, incoming, valid_size));
        assert(!exists(a_path) && count_matching(trash, "A.bsb") == 1);      /* replaced, kept as the previous copy */
    } else {
        assert(same(a_path, slot_bytes[0], valid_size));
        /* NEW is either absent or a complete valid save, never a partial file. */
        if (exists(new_path)) assert(same(new_path, incoming, valid_size));
    }
    (void)recovered;
    assert(count_matching(saves, ".pending") == 0 && count_matching(saves, ".bsh") == 0);
    char damaged[2048];
    assert(snprintf(damaged, sizeof damaged, "%s/damaged", saves) > 0);
    assert(count_damaged(damaged, ".bsb") == 0);
    /* The recovery is idempotent and does not hide anything. */
    assert(void_bioshock_save_recover(saves) == 0);
    check_untouched(saves, 1);
    printf("kill at %-14s: ok (A %s, NEW %s)\n", phase, exists(a_path) ? "kept" : "in trash", exists(new_path) ? "published" : "absent");
}

static void unexpected_deletes(const char *dir)
{
    char saves[2048], path[2048];
    fresh(dir, saves);
    char names[9][32];
    for (int i = 0; i < 9; ++i) {
        snprintf(names[i], sizeof names[i], "X%d.bsb", i);
        slot_path(path, sizeof path, saves, names[i]);
        contents(path, valid, valid_size);
    }
    for (int i = 0; i < 9; ++i) {
        slot_path(path, sizeof path, saves, names[i]);
        assert(save_delete_slot(path) == EACCES);
        assert(same(path, valid, valid_size));
    }
    assert(void_bioshock_save_recover(saves) == 0);
    puts("unexpected slot deletes: every delete refused");
}

static void deliberate_delete(const char *dir)
{
    char saves[2048], path[2048];
    fresh(dir, saves);
    slot_path(path, sizeof path, saves, "B.bsb");
    void_bioshock_save_delete_intent(2);
    assert(!save_delete_slot(path) && !exists(path));
    void_bioshock_save_delete_intent(0);
    assert(void_bioshock_save_recover(saves) == 0 && !exists(path));
    check_untouched(saves, 2);
    char trash[2048];
    slot_path(trash, sizeof trash, saves, ".trash");
    assert(count_matching(trash, "-B.bsb") == 1 && save_private_path(trash));
    puts("deliberate delete survives restart with a recoverable copy");
}

static void list_time_errors(const char *dir)
{
    char saves[2048], path[2048], damaged[2048];
    fresh(dir, saves);
    slot_path(path, sizeof path, saves, "A.bsb");
    /* Transient open failures do not hide the save and never quarantine it. */
    open_failure_path = path;
    open_failures = 2;
    assert(!save_skip_damaged(path) && exists(path));
    open_failures = 3;
    assert(!save_skip_damaged(path) && exists(path));
    assert(snprintf(damaged, sizeof damaged, "%s/damaged", saves) > 0 && count_damaged(damaged, ".bsb") == 0);
    open_failure_path = NULL;
    assert(!save_skip_damaged(path));                       /* and listed again as soon as storage answers */
    /* A damaged slot is replaced by its previous copy from the trash instead of staying hidden. */
    assert(!save_keep_previous(path));
    assert(!unlink(path));                                  /* the trash copy may share the inode */
    contents(path, "broken", 6);
    assert(!save_skip_damaged(path) && same(path, slot_bytes[0], valid_size));
    assert(count_damaged(damaged, ".bsb") >= 1);
    puts("list-time errors: transient errors never hide for good, a damaged slot gets its previous copy back");
}

static void legacy_pending(const char *dir)
{
    char saves[2048], path[2048];
    fresh(dir, saves);
    slot_path(path, sizeof path, saves, ".bioshock-save-AbCdEf.pending");
    contents(path, valid, valid_size);                      /* an old build's complete pending file */
    slot_path(path, sizeof path, saves, ".bioshock-save-GhIjKl.pending");
    contents(path, valid, 100);                             /* and a truncated one */
    slot_path(path, sizeof path, saves, ".bioshock-save-MnOpQr.pending");
    contents(path, "", 0);
    assert(void_bioshock_save_recover(saves) == 1);
    char recovered[2048];
    slot_path(recovered, sizeof recovered, saves, "recovered-AbCdEf.bsb");
    assert(same(recovered, valid, valid_size));
    assert(count_matching(saves, ".pending") == 0);
    char damaged[2048];
    assert(snprintf(damaged, sizeof damaged, "%s/damaged", saves) > 0 && count_damaged(damaged, ".pending") == 1);
    check_untouched(saves, 0);
    puts("legacy pending files: complete one published as a slot, truncated one kept in damaged/, empty one removed");
}

int main(int argc, char **argv)
{
    assert(argc == 3);
    strcpy(data_root, argv[1]);
    FILE *fixture = fopen(argv[2], "rb");
    assert(fixture);
    valid_size = fread(valid, 1, sizeof valid, fixture);
    assert(feof(fixture) && valid_size && !fclose(fixture));
    char dir[2048];
    static const char *const phases[] = {"deleted", "header-staged", "header-written", "staged", "written",
                                         "validated", "synced", "backup", "published", "renamed"};
    for (unsigned i = 0; i < sizeof phases / sizeof *phases; ++i) {
        assert(snprintf(dir, sizeof dir, "%s/kill-%s", argv[1], phases[i]) > 0);
        assert(!setenv("BIOSHOCK_SAVE_STALL", "none", 1));
        kill_at(phases[i], dir);
    }
    assert(snprintf(dir, sizeof dir, "%s/burst", argv[1]) > 0);
    unexpected_deletes(dir);
    assert(snprintf(dir, sizeof dir, "%s/deliberate", argv[1]) > 0);
    deliberate_delete(dir);
    assert(snprintf(dir, sizeof dir, "%s/list", argv[1]) > 0);
    list_time_errors(dir);
    assert(snprintf(dir, sizeof dir, "%s/legacy", argv[1]) > 0);
    legacy_pending(dir);
    puts("PASS production save safety: kills at every phase of the engine's overwrite keep every save");
    return 0;
}
