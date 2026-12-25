#ifndef WIND_QUICKJS_PREINCLUDE_H
#define WIND_QUICKJS_PREINCLUDE_H

/* quickjs.c is compiled with _WIN32 only to select its portable timezone
   fallback branch (wdos picolibc's struct tm has no tm_gmtoff member).  The
   Windows branch also calls _msize() in js_def_malloc_usable_size(); provide
   the same 0 result as the __EMSCRIPTEN__ branch. */
static inline __SIZE_TYPE__ _msize(void *ptr) {
    (void)ptr;
    return 0;
}

#endif
