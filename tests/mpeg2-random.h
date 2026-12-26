// MS-PL. Random macroblocks of every kind for the video tests
#pragma once
#include "mpeg2.h"

static unsigned seed = 1;

static unsigned rnd(unsigned n)
{
    seed = seed * 1103515245 + 12345;
    return (seed >> 8) % n;
}

struct kind
{
    const char* name;
    int structure, coding, second, type, motion, pattern, half;
};

// A vector that keeps the block inside of the reference, as the standard demands
static int vector(int at, int size, int limit, int half)
{
    const int low = -at, high = limit - size - at - 1;
    int v = low + (int)rnd(high - low + 1);
    if (v < -60 && -60 >= low) v = -(int)rnd(60);
    if (v > 60 && 60 <= high) v = rnd(60);
    return v * 2 + (half ? (int)rnd(2) : 0);
}

static const struct kind kinds[] = {
    {"I frame", FRAME, 1, 0, MB_INTRA, 0, 1, 0},
    {"copy", FRAME, 2, 0, MB_FORWARD, MOTION_FRAME, 0, 0},
    {"P frame, frame vectors", FRAME, 2, 0, MB_FORWARD, MOTION_FRAME, 0, 1},
    {"P frame, residuals", FRAME, 2, 0, MB_FORWARD, MOTION_FRAME, 1, 1},
    {"P frame, field vectors", FRAME, 2, 0, MB_FORWARD, MOTION_FIELD, 0, 1},
    {"P frame, dual prime", FRAME, 2, 0, MB_FORWARD, MOTION_DUAL, 0, 1},
    {"P frame, all", FRAME, 2, 0, 0, 0, 1, 1},
    {"B frame, backward", FRAME, 3, 0, MB_BACKWARD, MOTION_FRAME, 0, 1},
    {"B frame, both", FRAME, 3, 0, MB_FORWARD | MB_BACKWARD, MOTION_FRAME, 0, 1},
    {"B frame, both, field vectors", FRAME, 3, 0, MB_FORWARD | MB_BACKWARD, MOTION_FIELD, 0, 1},
    {"B frame, all", FRAME, 3, 0, 0, 0, 1, 1},
    {"I top field", TOP, 1, 0, MB_INTRA, 0, 1, 0},
    {"I bottom field", BOTTOM, 1, 1, MB_INTRA, 0, 1, 0},
    {"P top field first", TOP, 2, 0, MB_FORWARD, MOTION_FIELD, 0, 1},
    {"P bottom field second", BOTTOM, 2, 1, MB_FORWARD, MOTION_FIELD, 0, 1},
    {"P bottom field first", BOTTOM, 2, 0, MB_FORWARD, MOTION_FIELD, 0, 1},
    {"P top field second", TOP, 2, 1, MB_FORWARD, MOTION_FIELD, 0, 1},
    {"P field, 16x8", TOP, 2, 0, MB_FORWARD, MOTION_16X8, 0, 1},
    {"P second field, 16x8", BOTTOM, 2, 1, MB_FORWARD, MOTION_16X8, 0, 1},
    {"P field, dual prime", TOP, 2, 0, MB_FORWARD, MOTION_DUAL, 0, 1},
    {"P second field, dual prime", BOTTOM, 2, 1, MB_FORWARD, MOTION_DUAL, 0, 1},
    {"P field, all", TOP, 2, 0, 0, 0, 1, 1},
    {"P second field, all", BOTTOM, 2, 1, 0, 0, 1, 1},
    {"B field, all", TOP, 3, 0, 0, 0, 1, 1},
    {"B second field, all", BOTTOM, 3, 1, 0, 0, 1, 1},
};

// Fills in a macroblock and its residual. Returns the size of the latter.
static unsigned randomMacroblock(const struct kind* k, struct macroblock* m, int x, int y, int width, int height,
                                 uint8_t* residual)
{
    const int field = k->structure != FRAME, limit = field ? height / 2 : height;
    unsigned used = 0;
    int b, i, s, d;
    memset(m, 0, sizeof(*m));
    m->type = k->type ? k->type : k->coding == 1 ? MB_INTRA : 0;
    if (!m->type)
    {
        m->type = rnd(12) ? k->coding == 2 ? MB_FORWARD : 1 + rnd(3) : 0;
        m->type = !m->type ? MB_INTRA : k->coding == 2 ? MB_FORWARD : m->type << 1;
    }
    m->motion = k->motion ? k->motion : k->coding == 2 && !rnd(4) ? MOTION_DUAL : 1 + (int)rnd(2);
    m->fieldDct = !field && k->pattern && rnd(2);
    m->pattern = m->type & MB_INTRA ? 63 : k->pattern ? (int)rnd(64) : 0;
    for (s = 0; s < 2; ++s)
        for (d = 0; d < 2; ++d)
        {
            const int split = field ? m->motion == MOTION_16X8 : m->motion != MOTION_FRAME;
            const int inField = !field && split;
            m->select[s][d] = field || inField ? rnd(2) : 0;
            m->mv[s][d][0] = vector(x * 16, 16, width, k->half);
            m->mv[s][d][1] = inField ? vector(y * 8, 8, height / 2, k->half) :
                            vector(y * 16 + (field && split ? s * 8 : 0), field && split ? 8 : 16, limit, k->half);
        }
    if (m->motion == MOTION_DUAL) // The other half has the same first vector
    {
        memcpy(m->mv[1][0], m->mv[0][0], sizeof(m->mv[0][0]));
        memset(m->select, 0, sizeof(m->select));
    }
    for (b = 0; b < 6; ++b)
    {
        if (!(m->pattern >> (5 - b) & 1)) continue;
        for (i = 0; i < 64; ++i)
            m->block[b][i] = (int16_t)(m->type & MB_INTRA ? (int)rnd(256) - 128 : (int)rnd(8) ? (int)rnd(33) - 16 : (int)rnd(511) - 255);
        if (k->coding == 1)
            for (i = 0; i < 64; ++i) residual[used++] = (uint8_t)m->block[b][i];
        else
        {
            memcpy(residual + used, m->block[b], 128);
            used += 128;
        }
    }
    return used;
}
