// SPDX-License-Identifier: MS-PL
// Takes a VC-1 stream in the Advanced Profile apart for vc1-check, as far as a program has to that hands the pictures to
// a driver: the headers of the sequence and the entry points, and the start of each picture. The syntax is in SMPTE 421M.
#pragma once
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { CODE_SLICE = 0x0b, CODE_FIELD, CODE_FRAME, CODE_ENTRY, CODE_SEQUENCE };
enum { PROGRESSIVE, INTERLACED_FRAME, FIELDS };
enum { TYPE_I, TYPE_P, TYPE_B, TYPE_BI, TYPE_SKIPPED };

struct bits
{
   const unsigned char *data; // Without start codes, but with the bytes that prevent false ones
   size_t bytes, at;          // In bits, without those bytes
};

struct sequence
{
   int width, height;
   int postprocessing, pulldown, interlaced, frameCounter, interpolation, segmented;
   int buffers; // Of the model that tells how much data a player has to keep
   // From the entry point
   int panScan, referenceDistance, loopFilter, fastChroma, extendedVectors, dquant, transform, overlap, quantizer, extendedDifferences;
   int rangeLuma, rangeChroma; // Three bits and a flag above them
};

// A frame, or one field of it
struct picture
{
   const unsigned char *data; // With the start code
   size_t bytes;
   int coding, type, topFirst, rounding, second;
   int slices; // Including the first one, which has no start code of its own
};

struct vc1
{
   unsigned char *data;
   size_t size, at;
   struct sequence s;
   struct picture frame; // The last frame, for its second field
   int fieldTypes, hasSecond;
   const char *error;
};

static unsigned read_bits(struct bits *b, int count)
{
   unsigned value = 0;
   for (; count > 0; count--, b->at++)
   {
      // Counting from the start every time is slow, but only a few bits of each picture are read here.
      size_t byte = 0, plain = 0;
      for (int zeros = 0; byte < b->bytes; byte++)
      {
         if (zeros >= 2 && b->data[byte] == 3)
         {
            zeros = 0;
            continue;
         }
         if (plain++ == b->at / 8)
            break;
         zeros = b->data[byte] ? 0 : zeros + 1;
      }
      value = value << 1 | (byte < b->bytes ? b->data[byte] >> (7 - b->at % 8) & 1 : 0);
   }
   return value;
}

static int read_ones(struct bits *b, int limit)
{
   int n = 0;
   while (n < limit && read_bits(b, 1))
      n++;
   return n;
}

// Finds the next start code. Returns the place of its zeros, or the end of the data.
static size_t find_code(const struct vc1 *v, size_t from)
{
   for (size_t i = from; i + 4 <= v->size; i++)
      if (!v->data[i] && !v->data[i + 1] && v->data[i + 2] == 1)
         return i;
   return v->size;
}

static void read_sequence(struct vc1 *v, struct bits b)
{
   struct sequence *s = &v->s;
   if (read_bits(&b, 2) != 3)
      v->error = "not the Advanced Profile";
   read_bits(&b, 3 + 2 + 3 + 5); // Level, color format, frame rate, and bit rate
   s->postprocessing = read_bits(&b, 1);
   s->width = (read_bits(&b, 12) + 1) * 2;
   s->height = (read_bits(&b, 12) + 1) * 2;
   s->pulldown = read_bits(&b, 1);
   s->interlaced = read_bits(&b, 1);
   s->frameCounter = read_bits(&b, 1);
   s->interpolation = read_bits(&b, 1);
   read_bits(&b, 1);
   s->segmented = read_bits(&b, 1);
   if (read_bits(&b, 1)) // What only matters for the display
   {
      read_bits(&b, 14 + 14);
      if (read_bits(&b, 1) && read_bits(&b, 4) == 15) // Shape of the samples
         read_bits(&b, 16);
      if (read_bits(&b, 1)) // Frame rate
         read_bits(&b, read_bits(&b, 1) ? 16 : 12);
      if (read_bits(&b, 1)) // Colors
         read_bits(&b, 24);
   }
   s->buffers = read_bits(&b, 1) ? read_bits(&b, 5) : 0;
}

static void read_entry(struct vc1 *v, struct bits b)
{
   struct sequence *s = &v->s;
   read_bits(&b, 2); // Broken link and closed entry
   s->panScan = read_bits(&b, 1);
   s->referenceDistance = read_bits(&b, 1);
   s->loopFilter = read_bits(&b, 1);
   s->fastChroma = read_bits(&b, 1);
   s->extendedVectors = read_bits(&b, 1);
   s->dquant = read_bits(&b, 2);
   s->transform = read_bits(&b, 1);
   s->overlap = read_bits(&b, 1);
   s->quantizer = read_bits(&b, 2);
   for (int i = 0; i < s->buffers; i++)
      read_bits(&b, 8);
   if (read_bits(&b, 1))
   {
      s->width = (read_bits(&b, 12) + 1) * 2;
      s->height = (read_bits(&b, 12) + 1) * 2;
   }
   s->extendedDifferences = s->extendedVectors ? read_bits(&b, 1) : 0;
   s->rangeLuma = read_bits(&b, 1) ? 8 | read_bits(&b, 3) : 0;
   s->rangeChroma = read_bits(&b, 1) ? 8 | read_bits(&b, 3) : 0;
}

static void read_frame(struct vc1 *v, struct bits b)
{
   static const int types[] = {TYPE_P, TYPE_B, TYPE_I, TYPE_BI, TYPE_SKIPPED};
   const struct sequence *s = &v->s;
   struct picture *p = &v->frame;
   p->coding = s->interlaced ? read_ones(&b, 2) : PROGRESSIVE;
   if (p->coding == FIELDS)
      v->fieldTypes = read_bits(&b, 3);
   else
      p->type = types[read_ones(&b, 4)];
   if (s->frameCounter)
      read_bits(&b, 8);
   p->topFirst = 1;
   if (s->pulldown)
   {
      if (!s->interlaced || s->segmented)
         read_bits(&b, 2);
      else
      {
         p->topFirst = read_bits(&b, 1);
         read_bits(&b, 1);
      }
   }
   if (s->panScan && read_bits(&b, 1))
      v->error = "pan and scan";
   p->rounding = p->coding != FIELDS && p->type == TYPE_SKIPPED ? 0 : read_bits(&b, 1);
   if (s->interlaced)
      read_bits(&b, 1);
   if (p->coding == PROGRESSIVE && p->type == TYPE_B)
   {
      if (s->interpolation)
         read_bits(&b, 1);
      if (read_bits(&b, 3) == 7 && read_bits(&b, 4) == 15)
         p->type = TYPE_BI;
   }
}

// The type of a field. The number in the stream has one bit for B pictures, and then one for each field.
static int field_type(int types, int second)
{
   const int bit = types >> !second & 1;
   return types & 4 ? bit ? TYPE_BI : TYPE_B : bit ? TYPE_P : TYPE_I;
}

// Reads on until the next frame or field is complete. Returns 0 at the end.
static int next_picture(struct vc1 *v, struct picture *p)
{
   for (;;)
   {
      const size_t code = find_code(v, v->at);
      if (code >= v->size || v->error)
         return 0;
      size_t end = find_code(v, code + 4);
      const struct bits b = {v->data + code + 4, end - code - 4, 0};
      const int kind = v->data[code + 3];
      v->at = end;
      if (kind == CODE_SEQUENCE)
         read_sequence(v, b);
      else if (kind == CODE_ENTRY)
         read_entry(v, b);
      if (kind != CODE_FRAME && kind != CODE_FIELD)
         continue;
      if (kind == CODE_FRAME)
      {
         read_frame(v, b);
         v->frame.second = 0;
      }
      else
         v->frame.second = 1;
      *p = v->frame;
      if (p->coding == FIELDS)
         p->type = field_type(v->fieldTypes, p->second);
      p->slices = 1;
      while (end + 3 < v->size && v->data[end + 3] == CODE_SLICE)
      {
         end = find_code(v, end + 4);
         p->slices++;
      }
      p->data = v->data + code;
      p->bytes = end - code;
      v->at = end;
      return 1;
   }
}
