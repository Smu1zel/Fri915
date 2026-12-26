// MS-PL. MPEG-2 motion compensation on the CPU after ISO/IEC 13818-2, 7.6.
// Written for clarity, the video tests compare the hardware with it.
#pragma once
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

enum { MB_INTRA = 1, MB_FORWARD = 2, MB_BACKWARD = 4 };
enum { MOTION_FIELD = 1, MOTION_FRAME = 2, MOTION_16X8 = 2, MOTION_DUAL = 3 };
enum { TOP = 1, BOTTOM = 2, FRAME = 3 };

struct frame
{
    uint8_t* plane[3]; // Y, Cb, Cr
    int pitch, width, height;
};

struct macroblock
{
    int type, motion, fieldDct;
    // Vectors in half samples of the frame or field that they point into. The first index
    // is the half of the macroblock or its field, the second forward or backward. With dual
    // prime the second one points into the field of the other parity.
    int mv[2][2][2];
    int select[2][2];     // Field that the vector points into, 1 is the bottom field
    int pattern;          // Bit 5 is the first block
    int16_t block[6][64]; // Y0..Y3, Cb, Cr
};

struct picture
{
    int structure, second; // Of a P picture, where it may refer to the first field of the same frame
    const struct frame *forward, *backward;
    struct frame* target;
};

static int clampTo(int v, int max) { return v < 0 ? 0 : v > max ? max : v; }

// step is 2 for a field, which begins at line first.
static int sampleAt(const struct frame* f, int plane, int first, int step, int x, int y)
{
    const int w = plane ? f->width / 2 : f->width, h = (plane ? f->height / 2 : f->height) / step;
    return f->plane[plane][(clampTo(y, h - 1) * step + first) * f->pitch + clampTo(x, w - 1)];
}

static void predictBlock(const struct frame* f, int plane, int first, int step, int x, int y, int w, int h,
                         const int* mv, uint8_t* out, int outPitch)
{
    // Chroma vectors are half as long and lose the fraction towards zero.
    const int vx = plane ? mv[0] / 2 : mv[0], vy = plane ? mv[1] / 2 : mv[1];
    const int hx = vx & 1, hy = vy & 1, sx = x + (vx >> 1), sy = y + (vy >> 1);
    int i, j;
    for (j = 0; j < h; ++j)
        for (i = 0; i < w; ++i)
        {
            const int a = sampleAt(f, plane, first, step, sx + i, sy + j);
            const int b = sampleAt(f, plane, first, step, sx + i + hx, sy + j);
            const int c = sampleAt(f, plane, first, step, sx + i, sy + j + hy);
            const int d = sampleAt(f, plane, first, step, sx + i + hx, sy + j + hy);
            out[j * outPitch + i] = (uint8_t)(hx && hy ? (a + b + c + d + 2) >> 2 :
                                              hx ? (a + b + 1) >> 1 : hy ? (a + c + 1) >> 1 : a);
        }
}

static void decodeMacroblock(const struct picture* p, const struct macroblock* m, int mbx, int mby)
{
    const int field = p->structure != FRAME, parity = p->structure == BOTTOM;
    int plane, i, j, b;
    for (plane = 0; plane < 3; ++plane)
    {
        const int size = plane ? 8 : 16, x = mbx * size, y = mby * size;
        const int step = field ? 2 : 1;
        uint8_t pred[2][256];
        uint8_t* out = p->target->plane[plane] + (y * step + (field && parity)) * p->target->pitch + x;
        int used[2] = {0, 0};
        memset(pred, 128, sizeof(pred));
        if (!(m->type & MB_INTRA))
        {
            const int dual = m->motion == MOTION_DUAL;
            const int split = field ? m->motion == MOTION_16X8 : m->motion != MOTION_FRAME;
            int half, dir;
            for (dir = 0; dir < 2; ++dir)
            {
                if (!dual && !(m->type & (dir ? MB_BACKWARD : MB_FORWARD))) continue;
                used[dir] = 1;
                for (half = 0; half <= split; ++half)
                {
                    const struct frame* ref = dir && !dual ? p->backward : p->forward;
                    int from = m->select[half][dir];
                    if (!field && !split)
                    {
                        predictBlock(ref, plane, 0, 1, x, y, size, size, m->mv[0][dir], pred[dir], size);
                        continue;
                    }
                    if (dual) from = (field ? parity : half) ^ dir;
                    // The field of the other parity is already in the same frame.
                    if (field && p->second && from != parity && (!dir || dual)) ref = p->target;
                    if (field)
                        predictBlock(ref, plane, from, 2, x, y + half * size / 2, size, split ? size / 2 : size,
                                     m->mv[half][dir], pred[dir] + half * size / 2 * size, size);
                    else // Every other line belongs to this half.
                        predictBlock(ref, plane, from, 2, x, y / 2, size, size / 2, m->mv[half][dir],
                                     pred[dir] + half * size, 2 * size);
                }
            }
        }
        for (j = 0; j < size; ++j)
            for (i = 0; i < size; ++i)
            {
                const int at = j * size + i;
                int v = used[0] && used[1] ? (pred[0][at] + pred[1][at] + 1) >> 1 : pred[used[1] && !used[0]][at];
                int row = j, line = j & 7;
                if (plane) b = 3 + plane;
                else
                {
                    if (m->fieldDct)
                    {
                        row = (j & 1) * 8;
                        line = j >> 1;
                    }
                    b = (row >= 8) * 2 + (i >= 8);
                }
                if (m->pattern >> (5 - b) & 1) v += m->block[b][line * 8 + (i & 7)];
                out[j * step * p->target->pitch + i] = (uint8_t)clampTo(v, 255);
            }
    }
}
