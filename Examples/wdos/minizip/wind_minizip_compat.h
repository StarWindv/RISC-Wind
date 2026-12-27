#ifndef WDOS_MINIZIP_COMPAT_H
#define WDOS_MINIZIP_COMPAT_H

#include "mz.h"
#include "mz_os.h"
#include "mz_strm.h"
#include "mz_strm_buf.h"
#include "mz_strm_split.h"
#include "mz_zip.h"
#include "mz_zip_rw.h"

#include <stdio.h>

#ifdef MZ_ZIP_NO_COMPRESSION
#undef MZ_COMPRESS_METHOD_DEFLATE
#define MZ_COMPRESS_METHOD_DEFLATE MZ_COMPRESS_METHOD_STORE
#undef MZ_COMPRESS_LEVEL_DEFAULT
#define MZ_COMPRESS_LEVEL_DEFAULT 0
#endif

int minizip_wind_printf(const char *format, ...);
#define printf minizip_wind_printf

#endif
