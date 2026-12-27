#include <stdarg.h>
#include <stdio.h>
#include <string.h>

static void minizip_wind_help(void) {
    fputs("Usage: minizip [-x][-d dir|-l|-e][-o]", stdout);
#ifndef MZ_ZIP_NO_SYMLINK
    fputs("[-f][-y]", stdout);
#endif
    fputs("[-c cp][-a][-0 to -9][-b|-m|-t|-g][-k 512]", stdout);
#ifndef MZ_ZIP_NO_ENCRYPTION
    fputs("[-p pwd][-s]", stdout);
#endif
    fputs(" file.zip [files]\n\n"
          "  -x  Extract files\n"
          "  -l  List files\n"
          "  -d  Destination directory\n"
          "  -e  Erase files\n"
          "  -o  Overwrite existing files\n"
          "  -c  File names use cp437 encoding (or specified codepage)\n"
          "  -a  Append to existing zip file\n"
          "  -i  Include full path of files\n",
          stdout);
#ifndef MZ_ZIP_NO_SYMLINK
    fputs("  -f  Follow symbolic links\n"
          "  -y  Store symbolic links\n",
          stdout);
#endif
    fputs("  -v  Verbose info\n"
          "  -0  Store only\n",
          stdout);
#ifndef MZ_ZIP_NO_COMPRESSION
    fputs("  -1  Compress faster\n"
          "  -9  Compress better\n",
          stdout);
#endif
    fputs("  -k  Disk size in KB\n"
          "  -z  Zip central directory\n",
          stdout);
#ifndef MZ_ZIP_NO_ENCRYPTION
    fputs("  -p  Encryption password\n"
          "  -s  AES encryption\n",
          stdout);
#endif
#ifndef MZ_ZIP_NO_COMPRESSION
    fputs("  -b  BZIP2 compression\n"
          "  -m  LZMA compression\n"
          "  -n  XZ compression\n"
          "  -t  ZSTD compression\n"
          "  -g  PPMD compression\n",
          stdout);
#endif
    fputs("\n", stdout);
}

int minizip_wind_printf(const char *format, ...) {
    if (format != NULL && strncmp(format, "Usage: minizip", 14) == 0) {
        minizip_wind_help();
        return 0;
    }
    va_list arguments;
    va_start(arguments, format);
    int result = vfprintf(stdout, format, arguments);
    va_end(arguments);
    return result;
}
