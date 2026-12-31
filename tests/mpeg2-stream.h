// Open-Source WDDM Display Driver for Intel Graphics (MS-PL)
// Reads the headers of an MPEG-2 video elementary stream, for decoders that take whole slices. Everything follows
// section 6.2 of ISO/IEC 13818-2.
#pragma once
#include <stdlib.h>
#include <string.h>

struct bits { const BYTE *data; size_t at, end; }; // In bits

static UINT take(struct bits *b, int n)
{
   UINT v = 0;
   for (; n--; b->at++)
      v = v << 1 | (b->at < b->end ? b->data[b->at >> 3] >> (7 - (b->at & 7)) & 1 : 0);
   return v;
}

struct slice { size_t start; UINT bytes; int row, column, scale, first; }; // "first" is the bit where macroblocks begin

struct coded_picture {
   int type, structure, second, codes, elements;
   int width, height, nrSlices, maxSlices;
   WORD intra[64], inter[64]; // In the order of the zigzag scan
   struct slice *slices;
};

static const BYTE defaultIntra[64] = {
   8, 16, 16, 19, 16, 19, 22, 22, 22, 22, 22, 22, 26, 24, 26, 27, 27, 27, 26, 26, 26, 26, 27, 27, 27, 29, 29, 29, 34, 34, 34, 29,
   29, 29, 27, 27, 29, 29, 32, 32, 34, 34, 37, 38, 37, 35, 35, 34, 35, 38, 38, 40, 40, 40, 48, 48, 46, 46, 56, 56, 58, 69, 69, 83
};

struct stream {
   BYTE *data;
   size_t size, at;
   struct coded_picture p;
   int open; // A picture is being collected
   int structureBefore;
};

static size_t next_code(const struct stream *s, size_t from)
{
   for (; from + 3 < s->size; from++)
      if (!s->data[from] && !s->data[from + 1] && s->data[from + 2] == 1)
         return from;
   return s->size;
}

// The first macroblock's column, from table B.1 of the standard. The codes with an escape add 33 each.
static int first_column(struct bits b)
{
   static const struct { BYTE length, code, first, last; } table[] = { // Runs of codes that count down
      {1, 1, 1, 1}, {3, 3, 2, 3}, {4, 3, 4, 5}, {5, 3, 6, 7}, {7, 7, 8, 9}, {8, 11, 10, 15}, {10, 23, 16, 21}, {11, 35, 22, 33}
   };
   int column = 0;
   for (;;) {
      struct bits c = b;
      int found = 0;
      if (take(&c, 11) == 8) {
         b = c;
         column += 33;
         continue;
      }
      for (int i = 0; i < ARRAYSIZE(table) && !found; i++) {
         c = b;
         const int v = take(&c, table[i].length), n = table[i].code - v;
         if (n >= 0 && n <= table[i].last - table[i].first)
            found = table[i].first + n;
      }
      return column + found - 1;
   }
}

// Collects the slices of the next picture, or returns zero at the end.
static int next_picture(struct stream *s)
{
   struct coded_picture *p = &s->p;
   p->nrSlices = 0;
   s->open = 0;
   for (;;) {
      const size_t at = next_code(s, s->at);
      if (at >= s->size)
         return s->open && p->nrSlices;
      const int code = s->data[at + 3];
      struct bits b = {s->data, (at + 4) * 8, s->size * 8};
      if (s->open && p->nrSlices && (!code || code > 0xaf))
         return 1;
      const size_t end = next_code(s, at + 4);
      s->at = end;
      if (code == 0xb3) { // Sequence
         p->width = take(&b, 12);
         p->height = take(&b, 12);
         b.at += 4 + 4 + 18 + 1 + 10 + 1;
         const int intra = take(&b, 1);
         for (int i = 0; i < 64; i++)
            p->intra[i] = intra ? take(&b, 8) : defaultIntra[i];
         const int inter = take(&b, 1);
         for (int i = 0; i < 64; i++)
            p->inter[i] = inter ? take(&b, 8) : 16;
         s->structureBefore = 0;
      } else if (!code) { // Picture
         b.at += 10;
         p->type = take(&b, 3);
         s->open = 1;
      } else if (code == 0xb5) {
         const int kind = take(&b, 4);
         if (kind == 1) { // Sequence extension
            b.at += 8 + 1 + 2;
            p->width |= take(&b, 2) << 12;
            p->height |= take(&b, 2) << 12;
         } else if (kind == 3) { // Matrices
            if (take(&b, 1))
               for (int i = 0; i < 64; i++)
                  p->intra[i] = take(&b, 8);
            if (take(&b, 1))
               for (int i = 0; i < 64; i++)
                  p->inter[i] = take(&b, 8);
         } else if (kind == 8) { // Picture coding extension
            p->codes = take(&b, 16);
            p->elements = take(&b, 13) << 3;
            p->structure = p->elements >> 12 & 3;
            p->second = p->structure != 3 && s->structureBefore == (p->structure ^ 3);
            s->structureBefore = p->second ? 0 : p->structure;
         }
      } else if (code <= 0xaf && s->open) {
         if (p->nrSlices == p->maxSlices)
            p->slices = realloc(p->slices, (p->maxSlices = p->maxSlices * 2 + 256) * sizeof(*p->slices));
         struct slice *l = &p->slices[p->nrSlices++];
         l->start = at;
         l->bytes = (UINT)(end - at);
         l->row = code - 1;
         if (p->height > 2800)
            l->row += take(&b, 3) << 7;
         l->scale = take(&b, 5);
         if (take(&b, 1)) {
            b.at += 8;
            while (take(&b, 1))
               b.at += 8;
         }
         l->first = (int)(b.at - at * 8);
         l->column = first_column(b);
      }
   }
}
