/* FreeInkBook only needs miniz's low-level streaming inflate (tinfl). The
 * archive, deflate, stdio, and zlib-compatibility layers are compiled out so
 * the vendored library stays small and never touches the filesystem or clock.
 * Include this header instead of <miniz.h> so every translation unit sees the
 * same configuration. */
#pragma once

#define MINIZ_NO_STDIO
#define MINIZ_NO_TIME
#define MINIZ_NO_ARCHIVE_APIS
#define MINIZ_NO_ARCHIVE_WRITING_APIS
#define MINIZ_NO_DEFLATE_APIS
#define MINIZ_NO_ZLIB_COMPATIBLE_NAMES

// The ESP32 mask ROM exports tinfl_* at fixed addresses via DIRECT linker
// script assignments (esp32s3.rom.ld: "tinfl_decompress = 0x40000828;"),
// which override object-file definitions — without these renames the
// firmware silently binds to the 2021 ROM build (TINFL_LESS_MEMORY, a
// different tinfl_decompressor layout) and corrupts inflate state on real
// data. PROVIDE()-style ROM symbols (like tjpgd's) lose to our
// definitions; these do not. Rename so the linker can never capture them.
#define tinfl_decompress freeink_tinfl_decompress
#define tinfl_decompress_mem_to_heap freeink_tinfl_decompress_mem_to_heap
#define tinfl_decompress_mem_to_mem freeink_tinfl_decompress_mem_to_mem
#define tinfl_decompress_mem_to_callback freeink_tinfl_decompress_mem_to_callback
#define mz_crc32 freeink_mz_crc32
#define mz_adler32 freeink_mz_adler32
#define mz_free freeink_mz_free
// XOReader: every other public miniz symbol too, so the engine links next
// to a host firmware's own miniz (CrossPoint renames its copy crosspoint_).
#define mz_version freeink_mz_version
#define mz_inflateInit2 freeink_mz_inflateInit2
#define mz_inflateInit freeink_mz_inflateInit
#define mz_inflateReset freeink_mz_inflateReset
#define mz_inflateEnd freeink_mz_inflateEnd
#define mz_inflate freeink_mz_inflate
#define mz_error freeink_mz_error
#define mz_uncompress2 freeink_mz_uncompress2
#define mz_uncompress freeink_mz_uncompress
#define tinfl_decompressor_alloc freeink_tinfl_decompressor_alloc
#define tinfl_decompressor_free freeink_tinfl_decompressor_free
#define miniz_def_alloc_func freeink_miniz_def_alloc_func
#define miniz_def_free_func freeink_miniz_def_free_func
#define miniz_def_realloc_func freeink_miniz_def_realloc_func
#define mz_compressBound freeink_mz_compressBound
#define mz_deflateBound freeink_mz_deflateBound
#define mz_compress freeink_mz_compress
#define mz_compress2 freeink_mz_compress2

// Include the vendored miniz by relative path: ESP-IDF ships a ROM miniz.h
// with the SAME include guard but a different (TINFL_LESS_MEMORY) struct
// layout — resolving <miniz.h> through the platform include path would
// silently compile against the wrong structures.
#include "../../third_party/miniz/miniz.h"
