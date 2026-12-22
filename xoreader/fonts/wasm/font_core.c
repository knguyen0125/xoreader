// The part of the font builder that needs FreeType and HarfBuzz, as one
// WebAssembly module: it draws a glyph and packs it at 2 bits per pixel, and it
// fixes the axes of a variable font. Everything else (tables, kerning, the
// file format) is TypeScript in ../src/core.
//
// Based on cpfont_ft.c of crosspoint-tools (MIT, see ../LICENSE-crosspoint-tools),
// commit 028d73d. XOReader's changes: glyphs by index only, any size in 1/64 pt
// (small caps made from capitals), letters put back to their place after the
// hinting, the top of an outline, and instances of variable fonts.
#include <math.h>
#include <stdlib.h>
#include <string.h>

#include <ft2build.h>
#include FT_FREETYPE_H
#include FT_BBOX_H
#include FT_OUTLINE_H

#include <hb-ot.h>
#include <hb-subset.h>

#define MAX_FACES 64

static FT_Library g_library = NULL;
static FT_Face g_faces[MAX_FACES];
static unsigned char* g_data[MAX_FACES];

static FT_Face face_of(int id) { return id < 0 || id >= MAX_FACES ? NULL : g_faces[id]; }

int xf_init(void) {
  if (g_library) return 0;
  return FT_Init_FreeType(&g_library) ? -1 : 0;
}

// Takes ownership of `data` (from malloc): FreeType reads it while the face exists.
int xf_face_new(unsigned char* data, int len) {
  if (!g_library || !data || len <= 0) return -1;
  int slot = 0;
  while (slot < MAX_FACES && g_faces[slot]) slot++;
  if (slot == MAX_FACES) return -1;
  FT_Face face = NULL;
  if (FT_New_Memory_Face(g_library, data, (FT_Long)len, 0, &face)) return -2;
  g_faces[slot] = face;
  g_data[slot] = data;
  return slot;
}

void xf_face_free(int id) {
  FT_Face face = face_of(id);
  if (!face) return;
  FT_Done_Face(face);
  free(g_data[id]);
  g_faces[id] = NULL;
  g_data[id] = NULL;
}

// The size in 1/64 pt, at 150 DPI.
int xf_set_size(int id, int size64) {
  FT_Face face = face_of(id);
  return !face || FT_Set_Char_Size(face, size64, size64, 150, 150) ? -1 : 0;
}

// out: line height, ascender, descender, in whole pixels.
int xf_metrics(int id, int* out) {
  FT_Face face = face_of(id);
  if (!face) return -1;
  FT_Size_Metrics m = face->size->metrics;
  out[0] = (int)ceil((double)m.height / 64.0);
  out[1] = (int)ceil((double)m.ascender / 64.0);
  out[2] = (int)floor((double)m.descender / 64.0);
  return 0;
}

// The highest point of the outline in font units; -32768: no outline.
int xf_top(int id, unsigned int glyph) {
  FT_Face face = face_of(id);
  FT_BBox box;
  if (!face || FT_Load_Glyph(face, glyph, FT_LOAD_NO_SCALE)) return -32768;
  if (face->glyph->format != FT_GLYPH_FORMAT_OUTLINE || face->glyph->outline.n_points == 0) return -32768;
  if (FT_Outline_Get_BBox(&face->glyph->outline, &box)) return -32768;
  return (int)box.yMax;
}

static const unsigned char* row_of(const FT_Bitmap* b, int y) {
  return b->pitch >= 0 ? b->buffer + y * b->pitch : b->buffer + ((int)b->rows - 1 - y) * -b->pitch;
}

// Two times the centre of the ink (coverage of 1/4 or more), so that it is a
// whole number. False without ink.
static int ink_centre2(FT_GlyphSlot slot, int* out) {
  const FT_Bitmap* b = &slot->bitmap;
  int first = -1, last = -1;
  for (int y = 0; y < (int)b->rows; y++) {
    const unsigned char* row = row_of(b, y);
    for (int x = 0; x < (int)b->width; x++) {
      if (row[x] < 64) continue;
      if (first < 0 || x < first) first = x;
      if (x > last) last = x;
    }
  }
  if (first < 0) return 0;
  *out = 2 * slot->bitmap_left + first + last;
  return 1;
}

// flags: 1 = auto-hinter, 2 = no hinting, 4 = put hinted letters back to the
// place of the unhinted ones, 8 = darker edges.
// info: width, rows, left, top, advance in 1/16 px, packed length.
int xf_render(int id, unsigned int glyph, int flags, int* info, unsigned char* out, int cap) {
  FT_Face face = face_of(id);
  if (!face) return -1;
  const int base = FT_LOAD_RENDER | FT_LOAD_NO_BITMAP;
  const int load = base | (flags & 1 ? FT_LOAD_FORCE_AUTOHINT : 0) | (flags & 2 ? FT_LOAD_NO_HINTING : 0);
  int target = 0, hinted = 0, shift = 0, known = 0;
  if ((flags & 4) && (flags & 1)) {
    if (FT_Load_Glyph(face, glyph, base | FT_LOAD_NO_HINTING)) return -1;
    known = ink_centre2(face->glyph, &target);
  }
  if (FT_Load_Glyph(face, glyph, load)) return -1;
  // Auto-hinting moves stems sideways onto the pixel grid, but the advance
  // stays: without the shift the spaces between letters are uneven.
  if (known && ink_centre2(face->glyph, &hinted)) shift = (int)rint((target - hinted) / 2.0);

  const FT_Bitmap* b = &face->glyph->bitmap;
  const int width = (int)b->width, rows = (int)b->rows;
  const int t1 = flags & 8 ? 3 : 4, t2 = flags & 8 ? 6 : 8, t3 = flags & 8 ? 10 : 12;
  const int bytes = (width * rows + 3) / 4;
  if (bytes > cap) return -2;
  memset(out, 0, (size_t)bytes);
  int at = 0;
  for (int y = 0; y < rows; y++) {
    const unsigned char* row = row_of(b, y);
    for (int x = 0; x < width; x++, at++) {
      const int v = row[x] >> 4;
      const int level = v >= t3 ? 3 : v >= t2 ? 2 : v >= t1 ? 1 : 0;
      out[at >> 2] |= (unsigned char)(level << (6 - 2 * (at & 3)));
    }
  }
  info[0] = width;
  info[1] = rows;
  info[2] = face->glyph->bitmap_left + shift;
  info[3] = face->glyph->bitmap_top;
  info[4] = (int)((face->glyph->linearHoriAdvance + (1 << 11)) >> 12);
  info[5] = bytes;
  return 0;
}

// The font with its axes at fixed values: all glyphs, no variation tables.
// Axes that are not in `tags` stay at their default. The result is malloc'd.
unsigned char* xf_instance(unsigned char* data, int len, const unsigned int* tags, const float* values, int count,
                           int* outLen) {
  unsigned char* result = NULL;
  hb_blob_t* blob = hb_blob_create((const char*)data, (unsigned)len, HB_MEMORY_MODE_READONLY, NULL, NULL);
  hb_face_t* face = hb_face_create(blob, 0);
  hb_subset_input_t* input = hb_subset_input_create_or_fail();
  if (input) {
    hb_subset_input_keep_everything(input);
    // The strokes of variable fonts overlap: with this flag FreeType draws their edges right.
    hb_subset_input_set_flags(input, hb_subset_input_get_flags(input) | HB_SUBSET_FLAGS_SET_OVERLAPS_FLAG);
    hb_subset_input_pin_all_axes_to_default(input, face);
    for (int i = 0; i < count; i++) hb_subset_input_pin_axis_location(input, face, tags[i], values[i]);
    hb_face_t* made = hb_subset_or_fail(face, input);
    if (made) {
      hb_blob_t* file = hb_face_reference_blob(made);
      unsigned int size = 0;
      const char* bytes = hb_blob_get_data(file, &size);
      if (size > 0 && (result = malloc(size))) {
        memcpy(result, bytes, size);
        *outLen = (int)size;
      }
      hb_blob_destroy(file);
      hb_face_destroy(made);
    }
    hb_subset_input_destroy(input);
  }
  hb_face_destroy(face);
  hb_blob_destroy(blob);
  return result;
}
