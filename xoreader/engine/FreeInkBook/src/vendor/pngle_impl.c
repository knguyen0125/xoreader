/* The miniz symbol renames (MinizConfig.h) must be active before pngle.c
 * makes its tinfl_* calls, or the linker binds them to the ESP32 ROM's
 * incompatible copy. */
#include "epub/MinizConfig.h"
/* Compiles the vendored pngle against FreeInkBook's miniz (pngle.c's include
 * is patched to "../miniz/miniz.h" — ESP-IDF ships a ROM miniz.h whose
 * tinfl_decompressor layout differs, and pngle embeds that struct by value).
 * pngle allocates transient scanline buffers with calloc/free at decode time
 * only; that use is bounded by image width and never touches the page-turn
 * path. */
/* XOReader: pngle's allocations (about 43 KB: its inflate window and
 * decompressor) come from the image renderer's scratch arena when one is
 * set, so a PNG decodes inside the page-render block and not from a
 * fragmented heap. stdlib.h first, so the macros rename only pngle's calls. */
#include <stdlib.h>
#include <stddef.h>
void* xo_pngle_calloc(size_t count, size_t size);
void xo_pngle_free(void* ptr);
#define calloc(a, b) xo_pngle_calloc((a), (b))
#define free(p) xo_pngle_free(p)
#include "../../third_party/pngle/pngle.c"
#undef calloc
#undef free
