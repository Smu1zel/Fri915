// SPDX-License-Identifier: MS-PL
// Reads an H.264 elementary stream as far as DXVA 2 wants a program to: the parameter sets, the headers of the slices, the
// picture order counts, and the lists of references. Everything follows ITU-T H.264, whose clauses are in brackets.
// There are no slice groups, extended profiles, missing frames, or other formats than 4:2:0 and 4:0:0 with 8 bits.
#pragma once
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { TOP = 1, BOTTOM = 2, FRAME = 3 };
enum { TYPE_P, TYPE_B, TYPE_I };

struct sps {
   int known, profile, chroma, separate, frameNumBits, orderType, orderBits, deltaZero, offsetNonReference, offsetTopBottom;
   int cycle, cycleOffsets[256], references, columns, rows, framesOnly, mbaff, direct8x8, crop[4], hasLists;
   unsigned char lists4[6][16], lists8[2][64];
};

struct pps {
   int known, sps, cabac, orderPresent, active[2], weighted, bipredicted, qp, qs, chromaQp[2], deblocking, constrained, redundant, transform8x8;
   unsigned char lists4[6][16], lists8[2][64];
};

// A frame, or its fields, in one of the surfaces
struct stored {
   int decoded, shortTerm, longTerm; // The fields: TOP, BOTTOM, or both
   int number, longIndex, order[2];
};

struct entry { signed char frame, bottom; }; // The frame is -1 if there is none.

struct slice {
   const unsigned char *data; // Without the start code
   int bytes, reference, idr, first, type, pps, number, structure, idrId, orderBits, delta[2], redundant, spatial, active[2];
   int nrChanges[2], changes[2][66][2], denominator[2], weights[2][32][3][2];
   int noOutput, longIdr, adaptive, nrMarks, marks[66][3], cabacInit, qpDelta, qsDelta, noDeblocking, alpha, beta, bit;
   struct entry lists[2][33];
};

enum { STORED = 20, MAX_SLICES = 8192 };

struct h264 {
   unsigned char *data;
   size_t size, at;
   struct sps sets[32];
   struct pps pictures[256];
   struct stored frames[STORED]; // By the number of the surface
   // The picture
   struct slice *slices;
   int nrSlices, target, second;
   struct sps *s;
   struct pps *p;
   int period; // Goes up when the order counts begin again
   // What stays from the pictures before
   int previousMsb, previousLsb, previousNumber, previousOffset, previousReset, last;
   struct slice next; // The first slice of the next picture
   int hasNext;
   const char *error;
};

struct bits { const unsigned char *p; int size, at; };

static unsigned read_bits(struct bits *b, int n)
{
   unsigned v = 0;
   while (n--) {
      v = v << 1 | (b->at < b->size * 8 ? b->p[b->at / 8] >> (7 - b->at % 8) & 1 : 0);
      b->at++;
   }
   return v;
}

static unsigned read_ue(struct bits *b)
{
   int zeros = 0;
   while (zeros < 32 && !read_bits(b, 1) && b->at < b->size * 8)
      zeros++;
   return zeros ? (1u << zeros) - 1 + read_bits(b, zeros) : 0;
}

static int read_se(struct bits *b)
{
   const unsigned v = read_ue(b);
   return v & 1 ? (int)(v / 2 + 1) : -(int)(v / 2);
}

static const unsigned char default4[2][16] = {
   {6, 13, 13, 20, 20, 20, 28, 28, 28, 28, 32, 32, 32, 37, 37, 42}, {10, 14, 14, 20, 20, 20, 24, 24, 24, 24, 27, 27, 27, 30, 30, 34},
};
static const unsigned char default8[2][64] = {
   {6, 10, 10, 13, 11, 13, 16, 16, 16, 16, 18, 18, 18, 18, 18, 23, 23, 23, 23, 23, 23, 25, 25, 25, 25, 25, 25, 25, 27, 27, 27, 27,
    27, 27, 27, 27, 29, 29, 29, 29, 29, 29, 29, 31, 31, 31, 31, 31, 31, 33, 33, 33, 33, 33, 36, 36, 36, 36, 38, 38, 38, 40, 40, 42},
   {9, 13, 13, 15, 13, 15, 17, 17, 17, 17, 19, 19, 19, 19, 19, 21, 21, 21, 21, 21, 21, 22, 22, 22, 22, 22, 22, 22, 24, 24, 24, 24,
    24, 24, 24, 24, 25, 25, 25, 25, 25, 25, 25, 27, 27, 27, 27, 27, 27, 28, 28, 28, 28, 28, 30, 30, 30, 30, 32, 32, 32, 33, 33, 35},
};

// (7.3.2.1.1.1) The first list of a kind falls back to what is given, the others to the one before.
static void read_lists(struct bits *b, int count, unsigned char lists4[6][16], unsigned char lists8[2][64],
                       const unsigned char fall4[2][16], const unsigned char fall8[2][64])
{
   for (int i = 0; i < 8; i++) {
      unsigned char *to = i < 6 ? lists4[i] : lists8[i - 6];
      const int size = i < 6 ? 16 : 64;
      const unsigned char *fall = i >= 6 ? fall8[i - 6] : i % 3 ? lists4[i - 1] : fall4[i / 3];
      if (i >= count || !read_bits(b, 1)) {
         memcpy(to, fall, size);
         continue;
      }
      int last = 8, next = 8;
      for (int k = 0; k < size; k++) {
         if (next)
            next = (last + read_se(b) + 256) % 256;
         if (!k && !next) {
            memcpy(to, i < 6 ? default4[i / 3] : default8[i - 6], size);
            break;
         }
         last = to[k] = next ? next : last;
      }
   }
}

static void read_sps(struct h264 *v, struct bits *b)
{
   struct sps s = {1};
   s.profile = read_bits(b, 8);
   read_bits(b, 16);
   const unsigned id = read_ue(b);
   s.chroma = 1;
   memset(s.lists4, 16, sizeof(s.lists4));
   memset(s.lists8, 16, sizeof(s.lists8));
   if (s.profile == 100 || s.profile == 110 || s.profile == 122 || s.profile == 244 || s.profile == 44) {
      s.chroma = read_ue(b);
      if (s.chroma == 3)
         read_bits(b, 1);
      if (read_ue(b) || read_ue(b) || s.chroma > 1)
         v->error = "a format that the chip does not have";
      read_bits(b, 1);
      if ((s.hasLists = read_bits(b, 1)))
         read_lists(b, 8, s.lists4, s.lists8, default4, default8);
   }
   s.frameNumBits = read_ue(b) + 4;
   s.orderType = read_ue(b);
   if (!s.orderType)
      s.orderBits = read_ue(b) + 4;
   else if (s.orderType == 1) {
      s.deltaZero = read_bits(b, 1);
      s.offsetNonReference = read_se(b);
      s.offsetTopBottom = read_se(b);
      s.cycle = read_ue(b) & 255;
      for (int i = 0; i < s.cycle; i++)
         s.cycleOffsets[i] = read_se(b);
   }
   s.references = read_ue(b);
   read_bits(b, 1);
   s.columns = read_ue(b) + 1;
   s.rows = read_ue(b) + 1;
   s.framesOnly = read_bits(b, 1);
   if (!s.framesOnly) {
      s.rows *= 2;
      s.mbaff = read_bits(b, 1);
   }
   s.direct8x8 = read_bits(b, 1);
   if (read_bits(b, 1))
      for (int i = 0; i < 4; i++) // Left, right, top, and bottom, in samples of the frame
         s.crop[i] = read_ue(b) * (s.chroma ? 2 : 1) * (i > 1 && !s.framesOnly ? 2 : 1);
   if (id < 32)
      v->sets[id] = s;
}

static void read_pps(struct h264 *v, struct bits *b)
{
   struct pps p = {1};
   int end = b->size * 8 - 1; // Where the last 1 is
   while (end > 0 && !(b->p[end / 8] >> (7 - end % 8) & 1))
      end--;
   const unsigned id = read_ue(b);
   p.sps = read_ue(b) & 31;
   const struct sps *s = &v->sets[p.sps];
   p.cabac = read_bits(b, 1);
   p.orderPresent = read_bits(b, 1);
   if (read_ue(b))
      v->error = "slice groups";
   p.active[0] = read_ue(b) + 1;
   p.active[1] = read_ue(b) + 1;
   p.weighted = read_bits(b, 1);
   p.bipredicted = read_bits(b, 2);
   p.qp = read_se(b);
   p.qs = read_se(b);
   p.chromaQp[0] = p.chromaQp[1] = read_se(b);
   p.deblocking = read_bits(b, 1);
   p.constrained = read_bits(b, 1);
   p.redundant = read_bits(b, 1);
   memcpy(p.lists4, s->lists4, sizeof(p.lists4));
   memcpy(p.lists8, s->lists8, sizeof(p.lists8));
   if (b->at < end) {
      p.transform8x8 = read_bits(b, 1);
      if (read_bits(b, 1)) {
         const unsigned char (*f4)[16] = default4;
         unsigned char mine[2][16];
         memcpy(mine[0], s->lists4[0], 16);
         memcpy(mine[1], s->lists4[3], 16);
         if (s->hasLists)
            f4 = mine;
         read_lists(b, 6 + 2 * p.transform8x8, p.lists4, p.lists8, f4, s->hasLists ? s->lists8 : default8);
      }
      p.chromaQp[1] = read_se(b);
   }
   if (id < 256)
      v->pictures[id] = p;
}

static int read_slice(struct h264 *v, struct slice *s, const unsigned char *nal, int bytes, const unsigned char *raw, int size)
{
   struct bits b = {raw, size, 0};
   memset(s, 0, sizeof(*s));
   s->data = nal;
   s->bytes = bytes;
   s->reference = nal[0] >> 5 & 3;
   s->idr = (nal[0] & 31) == 5;
   s->first = read_ue(&b);
   s->type = read_ue(&b) % 5;
   s->pps = read_ue(&b) & 255;
   const struct pps *p = &v->pictures[s->pps];
   const struct sps *q = &v->sets[p->sps];
   if (!p->known || !q->known || s->type > 2)
      return 0;
   s->number = read_bits(&b, q->frameNumBits);
   s->structure = q->framesOnly || !read_bits(&b, 1) ? FRAME : read_bits(&b, 1) ? BOTTOM : TOP;
   if (s->idr)
      s->idrId = read_ue(&b);
   if (!q->orderType) {
      s->orderBits = read_bits(&b, q->orderBits);
      if (p->orderPresent && s->structure == FRAME)
         s->delta[0] = read_se(&b);
   } else if (q->orderType == 1 && !q->deltaZero) {
      s->delta[0] = read_se(&b);
      if (p->orderPresent && s->structure == FRAME)
         s->delta[1] = read_se(&b);
   }
   if (p->redundant)
      s->redundant = read_ue(&b);
   if (s->type == TYPE_B)
      s->spatial = read_bits(&b, 1);
   const int lists = s->type == TYPE_I ? 0 : s->type == TYPE_P ? 1 : 2;
   memcpy(s->active, p->active, sizeof(s->active));
   if (lists && read_bits(&b, 1))
      for (int i = 0; i < lists; i++)
         s->active[i] = read_ue(&b) + 1;
   if (s->active[0] > 32 || s->active[1] > 32)
      return 0;
   for (int i = 0; i < lists; i++) {
      if (!read_bits(&b, 1))
         continue;
      unsigned op;
      while ((op = read_ue(&b)) != 3 && s->nrChanges[i] < 66) {
         s->changes[i][s->nrChanges[i]][0] = op;
         s->changes[i][s->nrChanges[i]++][1] = read_ue(&b);
      }
   }
   if ((p->weighted && s->type == TYPE_P) || (p->bipredicted == 1 && s->type == TYPE_B)) {
      s->denominator[0] = read_ue(&b);
      if (q->chroma)
         s->denominator[1] = read_ue(&b);
      for (int i = 0; i < lists; i++)
         for (int k = 0; k < s->active[i]; k++)
            for (int c = 0; c < 3; c++) {
               s->weights[i][k][c][0] = 1 << s->denominator[!!c];
               s->weights[i][k][c][1] = 0;
               static int present;
               if (c < 2)
                  present = (!c || q->chroma) && read_bits(&b, 1);
               if (present) {
                  s->weights[i][k][c][0] = read_se(&b);
                  s->weights[i][k][c][1] = read_se(&b);
               }
            }
   }
   if (s->reference) {
      if (s->idr) {
         s->noOutput = read_bits(&b, 1);
         s->longIdr = read_bits(&b, 1);
      } else if ((s->adaptive = read_bits(&b, 1))) {
         unsigned op;
         while ((op = read_ue(&b)) && s->nrMarks < 66) {
            int *m = s->marks[s->nrMarks++];
            m[0] = op;
            if (op != 5)
               m[1] = read_ue(&b);
            if (op == 3)
               m[2] = read_ue(&b);
         }
      }
   }
   if (p->cabac && s->type != TYPE_I)
      s->cabacInit = read_ue(&b);
   s->qpDelta = read_se(&b);
   if (p->deblocking) {
      s->noDeblocking = read_ue(&b);
      if (s->noDeblocking != 1) {
         s->alpha = read_se(&b);
         s->beta = read_se(&b);
      }
   }
   s->bit = b.at;
   return 1;
}

// (7.4.1.2.4)
static int new_picture(const struct h264 *v, const struct slice *a, const struct slice *b)
{
   return a->number != b->number || v->pictures[a->pps].sps != v->pictures[b->pps].sps || a->structure != b->structure ||
          !a->reference != !b->reference || a->idr != b->idr || (a->idr && a->idrId != b->idrId) || a->orderBits != b->orderBits ||
          a->delta[0] != b->delta[0] || a->delta[1] != b->delta[1];
}

static int lowest_order(const struct stored *f)
{
   return f->decoded == TOP ? f->order[0] : f->decoded == BOTTOM ? f->order[1] : f->order[0] < f->order[1] ? f->order[0] : f->order[1];
}

// (8.2.1)
static void find_order(struct h264 *v, const struct slice *s)
{
   const struct sps *q = v->s;
   struct stored *f = &v->frames[v->target];
   const int range = 1 << q->frameNumBits;
   int top, bottom;
   if (s->idr)
      v->previousMsb = v->previousLsb = 0;
   if (!q->orderType) {
      const int limit = 1 << q->orderBits;
      int msb = v->previousMsb;
      if (s->orderBits < v->previousLsb && v->previousLsb - s->orderBits >= limit / 2)
         msb += limit;
      else if (s->orderBits > v->previousLsb && s->orderBits - v->previousLsb > limit / 2)
         msb -= limit;
      top = msb + s->orderBits;
      bottom = top + s->delta[0];
      if (s->reference) {
         v->previousMsb = msb;
         v->previousLsb = s->orderBits;
      }
   } else {
      const int before = v->previousReset ? 0 : v->previousOffset, number = v->previousReset ? 0 : v->previousNumber;
      const int offset = s->idr ? 0 : number > s->number ? before + range : before;
      if (q->orderType == 2)
         top = bottom = s->idr ? 0 : 2 * (offset + s->number) - !s->reference;
      else {
         int n = q->cycle ? offset + s->number : 0, sum = 0, expected = 0;
         if (!s->reference && n > 0)
            n--;
         for (int i = 0; i < q->cycle; i++)
            sum += q->cycleOffsets[i];
         if (n > 0) {
            expected = (n - 1) / q->cycle * sum;
            for (int i = 0; i <= (n - 1) % q->cycle; i++)
               expected += q->cycleOffsets[i];
         }
         if (!s->reference)
            expected += q->offsetNonReference;
         top = expected + s->delta[0];
         bottom = (s->structure == FRAME ? top : expected + s->delta[0]) + q->offsetTopBottom + s->delta[1];
      }
      v->previousOffset = offset;
   }
   v->previousNumber = s->number;
   v->previousReset = 0;
   if (s->structure & TOP)
      f->order[0] = top;
   if (s->structure & BOTTOM)
      f->order[1] = bottom;
}

struct sortable { int key, frame; };
static int by_key(const void *a, const void *b)
{
   const int x = ((const struct sortable *)a)->key, y = ((const struct sortable *)b)->key;
   return (x > y) - (x < y);
}

// (8.2.4.2.5) The fields of these frames, with the same parity and the other one by turns
static int take_fields(const struct h264 *v, const struct sortable *from, int count, int structure, int longTerm, struct entry *to)
{
   int at[2] = {0}, n = 0;
   for (int other = 0;;) {
      const int parity = other ? FRAME - structure : structure;
      while (at[other] < count && !((longTerm ? v->frames[from[at[other]].frame].longTerm : v->frames[from[at[other]].frame].shortTerm) & parity))
         at[other]++;
      if (at[other] == count) { // The rest of the other ones
         other = !other;
         const int rest = other ? FRAME - structure : structure;
         for (; at[other] < count; at[other]++)
            if ((longTerm ? v->frames[from[at[other]].frame].longTerm : v->frames[from[at[other]].frame].shortTerm) & rest)
               to[n++] = (struct entry){from[at[other]].frame, rest == BOTTOM};
         return n;
      }
      to[n++] = (struct entry){from[at[other]++].frame, parity == BOTTOM};
      other = !other;
   }
}

static int wrapped(const struct h264 *v, const struct slice *s, int i)
{
   const int number = v->frames[i].number;
   return number > s->number ? number - (1 << v->s->frameNumBits) : number;
}

// (8.2.4)
static void make_lists(const struct h264 *v, struct slice *s)
{
   const int field = s->structure != FRAME, lists = s->type == TYPE_I ? 0 : s->type == TYPE_P ? 1 : 2;
   const int current = field ? lowest_order(&(struct stored){.decoded = s->structure, .order = {v->frames[v->target].order[0], v->frames[v->target].order[1]}})
                             : lowest_order(&v->frames[v->target]);
   memset(s->lists, -1, sizeof(s->lists));
   struct entry initial[2][80];
   int counts[2] = {0};
   for (int l = 0; l < lists; l++) {
      struct sortable shorts[STORED], longs[STORED];
      int nrShorts = 0, nrLongs = 0;
      for (int i = 0; i < STORED; i++) {
         const struct stored *f = &v->frames[i];
         const int target = i == v->target;
         if (field ? f->shortTerm : f->shortTerm == FRAME && !target) {
            const int order = lowest_order(f);
            int key = -wrapped(v, s, i);
            if (s->type == TYPE_B) { // Those before the picture come first in list 0, and those behind it in list 1.
               const int before = field ? order <= current : order < current;
               key = before == !l ? abs(order - current) : (1 << 24) + abs(order - current);
            }
            shorts[nrShorts++] = (struct sortable){key, i};
         }
         if (field ? f->longTerm : f->longTerm == FRAME && !target)
            longs[nrLongs++] = (struct sortable){f->longIndex, i};
      }
      qsort(shorts, nrShorts, sizeof(*shorts), by_key);
      qsort(longs, nrLongs, sizeof(*longs), by_key);
      if (field) {
         counts[l] = take_fields(v, shorts, nrShorts, s->structure, 0, initial[l]);
         counts[l] += take_fields(v, longs, nrLongs, s->structure, 1, initial[l] + counts[l]);
      } else {
         for (int i = 0; i < nrShorts; i++)
            initial[l][counts[l]++] = (struct entry){shorts[i].frame, 0};
         for (int i = 0; i < nrLongs; i++)
            initial[l][counts[l]++] = (struct entry){longs[i].frame, 0};
      }
   }
   if (lists == 2 && counts[1] > 1 && counts[0] == counts[1] && !memcmp(initial[0], initial[1], counts[1] * sizeof(struct entry))) {
      const struct entry e = initial[1][0];
      initial[1][0] = initial[1][1];
      initial[1][1] = e;
   }
   for (int l = 0; l < lists; l++) {
      struct entry *list = s->lists[l];
      const int n = s->active[l];
      memcpy(list, initial[l], (counts[l] < n ? counts[l] : n) * sizeof(*list));
      // (8.2.4.3)
      const int range = (1 << v->s->frameNumBits) << field;
      int number = field ? 2 * s->number + 1 : s->number;
      const int now = number;
      for (int i = 0; i < s->nrChanges[l] && i < n; i++) {
         const int op = s->changes[l][i][0], value = s->changes[l][i][1];
         struct entry e = {-1, 0};
         if (op < 2) {
            number = (number + (op ? value + 1 : -(value + 1)) + range) % range;
         }
         const int wanted = op < 2 ? (number > now ? number - range : number) : value;
         for (int k = 0; k < STORED; k++)
            for (int bottom = 0; bottom <= field; bottom++) {
               const int parts = field ? (bottom ? BOTTOM : TOP) : FRAME, marked = op < 2 ? v->frames[k].shortTerm : v->frames[k].longTerm;
               const int base = op < 2 ? wrapped(v, s, k) : v->frames[k].longIndex;
               if ((marked & parts) == parts && (field ? 2 * base + (parts == s->structure) : base) == wanted && (field || k != v->target))
                  e = (struct entry){k, bottom};
            }
         memmove(list + i + 1, list + i, (n - i) * sizeof(*list));
         list[i] = e;
         int to = i + 1;
         for (int from = i + 1; from <= n; from++)
            if (list[from].frame != e.frame || list[from].bottom != e.bottom)
               list[to++] = list[from];
      }
      memset(list + n, -1, (33 - n) * sizeof(*list));
   }
}

// (8.2.5)
static void mark(struct h264 *v)
{
   const struct slice *s = &v->slices[0];
   struct stored *t = &v->frames[v->target];
   const int field = s->structure != FRAME;
   int longTerm = 0;
   if (!s->reference)
      return;
   if (s->idr) {
      for (int i = 0; i < STORED; i++)
         if (i != v->target)
            v->frames[i].shortTerm = v->frames[i].longTerm = 0;
      if (s->longIdr) {
         longTerm = 1;
         t->longIndex = 0;
      }
   } else if (s->adaptive) {
      for (int k = 0; k < s->nrMarks; k++) {
         const int op = s->marks[k][0], a = s->marks[k][1], b = s->marks[k][2];
         const int number = (field ? 2 * s->number + 1 : s->number) - (a + 1);
         if (op == 1 || op == 3)
            for (int i = 0; i < STORED; i++)
               for (int part = TOP; part <= BOTTOM; part++) {
                  struct stored *f = &v->frames[i];
                  const int parts = field ? part : FRAME, base = wrapped(v, s, i);
                  if ((f->shortTerm & parts) != parts || (!field && i == v->target) || (field ? 2 * base + (part == s->structure) : base) != number)
                     continue;
                  f->shortTerm &= ~parts;
                  if (op == 3) {
                     for (int j = 0; j < STORED; j++)
                        if (j != i && v->frames[j].longTerm && v->frames[j].longIndex == b)
                           v->frames[j].longTerm = 0;
                     f->longTerm |= parts;
                     f->longIndex = b;
                  }
                  i = STORED;
                  break;
               }
         else if (op == 2)
            for (int i = 0; i < STORED; i++)
               for (int part = TOP; part <= BOTTOM; part++)
                  if (v->frames[i].longTerm & part && (field ? 2 * v->frames[i].longIndex + (part == s->structure) : v->frames[i].longIndex) == a)
                     v->frames[i].longTerm &= ~part;
         if (op == 4)
            for (int i = 0; i < STORED; i++)
               if (v->frames[i].longTerm && v->frames[i].longIndex > a - 1)
                  v->frames[i].longTerm = 0;
         if (op == 5) {
            for (int i = 0; i < STORED; i++)
               v->frames[i].shortTerm = v->frames[i].longTerm = 0;
            const int low = field ? t->order[s->structure == BOTTOM] : lowest_order(t);
            if (s->structure & TOP)
               t->order[0] -= low;
            if (s->structure & BOTTOM)
               t->order[1] -= low;
            v->previousMsb = 0;
            v->previousLsb = s->structure == BOTTOM ? 0 : t->order[0];
            v->previousReset = 1;
            t->number = 0;
         }
         if (op == 6) {
            for (int j = 0; j < STORED; j++)
               if (j != v->target && v->frames[j].longTerm && v->frames[j].longIndex == a)
                  v->frames[j].longTerm = 0;
            longTerm = 1;
            t->longIndex = a;
         }
      }
   } else if (!(v->second && (t->shortTerm | t->longTerm))) {
      for (;;) { // The oldest one leaves.
         int count = 0, oldest = -1;
         for (int i = 0; i < STORED; i++) {
            if (i == v->target || !(v->frames[i].shortTerm | v->frames[i].longTerm))
               continue;
            count++;
            if (v->frames[i].shortTerm && (oldest < 0 || wrapped(v, s, i) < wrapped(v, s, oldest)))
               oldest = i;
         }
         if (count < (v->s->references > 1 ? v->s->references : 1) || oldest < 0)
            break;
         v->frames[oldest].shortTerm = 0;
      }
   }
   if (longTerm)
      t->longTerm |= s->structure;
   else
      t->shortTerm |= s->structure;
}

// Reads up to the end of the next picture. Fills "slices", and "target" with a surface that is free, or the one of the first
// field. The "busy" ones stay as they are. The program calls "mark" when it has decoded the picture.
static int next_picture(struct h264 *v, unsigned busy)
{
   if (!v->slices)
      v->slices = malloc(MAX_SLICES * sizeof(*v->slices));
   v->nrSlices = 0;
   if (v->hasNext)
      v->slices[v->nrSlices++] = v->next;
   v->hasNext = 0;
   while (!v->hasNext && v->at + 3 < v->size && !v->error) {
      const unsigned char *d = v->data;
      size_t from = v->at;
      while (from + 3 < v->size && (d[from] || d[from + 1] || d[from + 2] != 1))
         from++;
      if (from + 3 >= v->size)
         break;
      from += 3;
      size_t to = from;
      while (to + 2 < v->size && (d[to] || d[to + 1] || d[to + 2] > 1))
         to++;
      if (to + 2 >= v->size)
         to = v->size;
      v->at = to;
      const int type = d[from] & 31, bytes = (int)(to - from);
      if (type != 1 && type != 5 && type != 7 && type != 8)
         continue;
      static unsigned char raw[4096]; // Enough for every header. Without the bytes that keep start codes away.
      int n = 0;
      for (int i = 1, zeros = 0; i < bytes && n < (int)sizeof(raw); i++) {
         if (zeros >= 2 && d[from + i] == 3) {
            zeros = 0;
            continue;
         }
         zeros = d[from + i] ? 0 : zeros + 1;
         raw[n++] = d[from + i];
      }
      struct bits b = {raw, n, 0};
      if (type == 7)
         read_sps(v, &b);
      else if (type == 8)
         read_pps(v, &b);
      else if (read_slice(v, &v->next, d + from, bytes, raw, n) && !v->next.redundant) {
         if (v->nrSlices && new_picture(v, &v->slices[0], &v->next))
            v->hasNext = 1;
         else if (v->nrSlices < MAX_SLICES)
            v->slices[v->nrSlices++] = v->next;
      }
   }
   if (!v->nrSlices || v->error)
      return 0;

   struct slice *s = &v->slices[0];
   v->p = &v->pictures[s->pps];
   v->s = &v->sets[v->p->sps];
   struct stored *t = &v->frames[v->last];
   // (3.30) The second field of a frame has the same number and the other parity.
   v->second = s->structure != FRAME && t->decoded == FRAME - s->structure && t->number == s->number && !(s->idr && s->structure == t->decoded) &&
               (!s->reference == !(t->shortTerm | t->longTerm) || t->shortTerm | t->longTerm);
   if (!v->second) {
      v->target = 0;
      while (v->target < STORED && (v->frames[v->target].shortTerm || v->frames[v->target].longTerm || busy >> v->target & 1))
         v->target++;
      if (v->target == STORED) {
         v->error = "no free surface";
         return 0;
      }
      v->frames[v->target] = (struct stored){.number = s->number};
      if (s->idr || v->previousReset)
         v->period++;
   }
   v->last = v->target;
   t = &v->frames[v->target];
   if (s->idr && !v->second)
      for (int i = 0; i < STORED; i++)
         v->frames[i].shortTerm = v->frames[i].longTerm = 0;
   find_order(v, s);
   t->decoded |= s->structure;
   for (int i = 0; i < v->nrSlices; i++)
      make_lists(v, &v->slices[i]);
   return 1;
}
