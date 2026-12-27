#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <time.h>
#include <unistd.h>
#include <utime.h>

#define FS_API_ROOT "/fs_api_test"
#define FS_API_FILE FS_API_ROOT "/file.txt"
#define FS_API_INNER FS_API_ROOT "/inner"
#define FS_API_CHILD FS_API_INNER "/child.txt"

static int failures = 0;

static void check(int condition, const char *name, int error) {
    if (condition) {
        printf("FSAPI PASS %s\n", name);
    } else {
        printf("FSAPI FAIL %s (errno=%d)\n", name, error);
        failures++;
    }
}

int main(void) {
    printf("FSAPI START\n");

    time_t now = time(NULL);
    check(now > 1000000000, "time", 0);
    struct timespec ts;
    check(clock_gettime(CLOCK_REALTIME, &ts) == 0 && ts.tv_sec > 1000000000, "clock_gettime realtime", errno);
    check(clock_gettime(CLOCK_MONOTONIC, &ts) == 0, "clock_gettime monotonic", errno);
    struct timeval tv;
    check(gettimeofday(&tv, NULL) == 0 && tv.tv_sec > 1000000000, "gettimeofday", errno);

    errno = 0;
    check(mkdir(FS_API_ROOT, 0755) == 0, "mkdir root", errno);
    struct stat status;
    memset(&status, 0, sizeof(status));
    check(
        stat(FS_API_ROOT, &status) == 0
            && S_ISDIR(status.st_mode)
            && status.st_nlink >= 2
            && status.st_atime > 0
            && status.st_mtime > 0
            && status.st_ctime > 0,
        "stat mkdir times",
        errno
    );

    errno = 0;
    check(mkdir(FS_API_ROOT, 0755) == -1 && errno == EEXIST, "mkdir duplicate", errno);
    errno = 0;
    check(
        mkdir(FS_API_ROOT "/missing/child", 0755) == -1 && errno == ENOENT,
        "mkdir missing parent",
        errno
    );

    int fd = open(FS_API_FILE, O_CREAT | O_WRONLY | O_TRUNC, 0644);
    check(fd >= 0, "open create", errno);
    if (fd >= 0) {
        check(write(fd, "alpha", 5) == 5, "write file", errno);
        check(close(fd) == 0, "close file", errno);
    }
    memset(&status, 0, sizeof(status));
    check(
        stat(FS_API_FILE, &status) == 0
            && S_ISREG(status.st_mode)
            && status.st_size == 5
            && status.st_atime > 0
            && status.st_mtime > 0
            && status.st_ctime > 0,
        "stat file times",
        errno
    );
    memset(&status, 0, sizeof(status));
    check(
        lstat(FS_API_FILE, &status) == 0 && S_ISREG(status.st_mode) && status.st_size == 5,
        "lstat file",
        errno
    );

    struct utimbuf times;
    times.actime = 1234567890;
    times.modtime = 1234567891;
    check(utime(FS_API_FILE, &times) == 0, "utime explicit", errno);
    memset(&status, 0, sizeof(status));
    check(
        stat(FS_API_FILE, &status) == 0
            && status.st_atime == 1234567890
            && status.st_mtime == 1234567891
            && status.st_ctime > 1000000000,
        "stat explicit times",
        errno
    );

    check(chmod(FS_API_FILE, 0) == 0, "chmod noop", errno);
    fd = open(FS_API_FILE, O_RDONLY);
    char buffer[16];
    memset(buffer, 0, sizeof(buffer));
    ssize_t read_length = fd >= 0 ? read(fd, buffer, sizeof(buffer) - 1) : -1;
    if (fd >= 0) {
        close(fd);
    }
    check(
        fd >= 0 && read_length == 5 && strcmp(buffer, "alpha") == 0,
        "permissions ignored",
        errno
    );
    memset(&status, 0, sizeof(status));
    check(
        stat(FS_API_FILE, &status) == 0
            && status.st_mtime == 1234567891
            && status.st_atime > 1234567890,
        "read updates atime",
        errno
    );

    check(utime(FS_API_FILE, NULL) == 0, "utime now", errno);
    memset(&status, 0, sizeof(status));
    check(
        stat(FS_API_FILE, &status) == 0
            && status.st_atime > 1000000000
            && status.st_mtime > 1000000000,
        "utime now values",
        errno
    );

    errno = 0;
    check(mkdir(FS_API_INNER, 0) == 0, "mkdir ignores mode", errno);
    fd = open(FS_API_CHILD, O_CREAT | O_WRONLY | O_TRUNC, 0);
    check(fd >= 0, "open in mode-zero dir", errno);
    if (fd >= 0) {
        check(write(fd, "child", 5) == 5, "write child", errno);
        check(close(fd) == 0, "close child", errno);
    }

    DIR *directory = opendir(FS_API_ROOT);
    check(directory != NULL, "opendir", errno);
    if (directory != NULL) {
        int found_file = 0;
        int found_inner = 0;
        int count = 0;
        errno = 0;
        struct dirent *entry;
        while ((entry = readdir(directory)) != NULL) {
            count++;
            if (strcmp(entry->d_name, "file.txt") == 0 && entry->d_type == DT_REG) {
                found_file = 1;
            }
            if (strcmp(entry->d_name, "inner") == 0 && entry->d_type == DT_DIR) {
                found_inner = 1;
            }
        }
        check(errno == 0, "readdir end", errno);
        check(found_file && found_inner && count == 2, "readdir entries", 0);
        check(closedir(directory) == 0, "closedir", errno);
    }
    errno = 0;
    check(
        opendir(FS_API_FILE) == NULL && errno == ENOTDIR,
        "opendir file rejected",
        errno
    );

    errno = 0;
    check(rmdir(FS_API_ROOT) == -1 && errno == ENOTEMPTY, "rmdir non-empty", errno);
    errno = 0;
    check(rmdir(FS_API_FILE) == -1 && errno == ENOTDIR, "rmdir file rejected", errno);

    char temp_template[64];
    strcpy(temp_template, FS_API_ROOT "/tmpXXXXXX");
    char *temp_dir = mkdtemp(temp_template);
    check(
        temp_dir != NULL
            && strcmp(temp_dir, temp_template) == 0
            && strstr(temp_template, "XXXXXX") == NULL,
        "mkdtemp",
        errno
    );
    memset(&status, 0, sizeof(status));
    check(
        temp_dir != NULL && stat(temp_template, &status) == 0 && S_ISDIR(status.st_mode),
        "mkdtemp directory",
        errno
    );
    if (temp_dir != NULL) {
        check(rmdir(temp_template) == 0, "rmdir mkdtemp", errno);
    }

    check(unlink(FS_API_CHILD) == 0, "unlink child", errno);
    check(rmdir(FS_API_INNER) == 0, "rmdir inner", errno);
    check(unlink(FS_API_FILE) == 0, "unlink file", errno);
    check(rmdir(FS_API_ROOT) == 0, "rmdir root", errno);

    if (failures != 0) {
        printf("FSAPI FAILED %d\n", failures);
        return 1;
    }
    printf("FSAPI OK\n");
    return 0;
}
