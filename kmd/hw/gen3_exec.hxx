// MS-PL. Validation of general Gen 3 command streams (IGFX_EXEC_COMMAND).
// Independent of WDK types so tests/exec-test.cpp can run it on the host.
//
// Gen 3 has one GTT shared by every process, so the stream itself has to be
// safe. The rules are:
//  * Only known state, blit and primitive packets are accepted.
//  * Every address operand is zero in the stream and covered by a relocation.
//    The kernel fills it in from the VidMm placement.
//  * No state is inherited. A primitive needs its targets, drawing rectangle,
//    write enables and shader to be set earlier in the same stream, and so do the
//    samplers and textures that the shader reads. The ones of another program may
//    be gone, which stops the 3D engine too.
//  * Every pixel and vertex access stays inside the allocation it names.
//    Texture reads are checked for the base level only. They can never write.
//  * Tiled surfaces need no fence on the G33 class, only on older chips. There they
//    are refused. They cover whole tiles, so the last row of tiles has to fit.
//  * Vertices have the size of their format, and triangles, lines and rectangles are
//    complete. The 3D engine waits forever for the missing words.
//  * Pixel shaders hold known instructions only and no more than there is room for.
//    tests/hang-check.c probes all this on the hardware.
#pragma once
#include "../../common/igfx_shared.h"

struct GEN3_EXEC_BUFFER
{
    UINT32 Size;     // Zero for an unused allocation list entry
    UINT32 Writable;
};

struct GEN3_EXEC_SURFACE
{
    UINT32 Set, Size, Offset, Pitch;
    UINT32 TileRows; // Zero for a linear surface
};

inline UINT32 Gen3BitCount(UINT32 v)
{
    UINT32 n = 0;
    for (; v; v &= v - 1) ++n;
    return n;
}

// Words of a vertex in the format of S2 (texture coordinates) and S4, or zero for none
inline UINT32 Gen3VertexWords(UINT32 s2, UINT32 s4)
{
    UINT32 n = 0;
    switch ((s4 >> 6) & 7)
    {
    case 1: case 4: n = 3; break; // XYZ, XYW
    case 2: n = 4; break;         // XYZW
    case 3: n = 2; break;         // XY
    default: return 0;
    }
    // Point width, specular color, diffuse color, depth offset, fog
    n += Gen3BitCount(s4 & 0x1e04u);
    for (UINT32 i = 0; i < 8; ++i, s2 >>= 4)
    {
        switch (s2 & 0xf)
        {
        case 0: case 5: n += 2; break; // 2D, 4D with 16 bits
        case 1: n += 3; break;
        case 2: n += 4; break;
        case 3: case 4: ++n; break;    // 1D, 2D with 16 bits
        case 0xf: break;
        default: return 0;
        }
    }
    return n;
}

// Does a primitive of this type end with this vertex?
inline bool Gen3Complete(UINT32 type, UINT32 vertices)
{
    switch (type)
    {
    case 0: case 7: return vertices && !(vertices % 3);        // Triangle and rectangle lists
    case 1: case 2: case 3: case 4: return vertices >= 3;      // Strips, fan, polygon
    case 5: return vertices && !(vertices & 1);                // Line list
    case 6: return vertices >= 2;                              // Line strip
    case 8: return vertices != 0;                              // Points
    default: return false;
    }
}

class GEN3_EXEC_VALIDATOR
{
public:
    bool AnyRop = false; // Host tests of GDI streams
    bool Tiles = false;  // The chip reads and writes tiled surfaces without a fence
    // Returns true when the whole stream is safe to run. BadWord names the
    // packet that failed.
    bool Run(const UINT32* words, UINT32 count, const IGFX_EXEC_RELOC* relocs, UINT32 relocCount,
             const GEN3_EXEC_BUFFER* buffers, UINT32 bufferCount, UINT32* badWord)
    {
        w = words;
        r = relocs;
        nr = relocCount;
        b = buffers;
        nb = bufferCount;
        next = 0;
        color.Set = depth.Set = vertex.Set = 0;
        color.Size = color.Offset = color.Pitch = color.TileRows = 0;
        depth = vertex = color;
        s1 = s2 = s4 = s5 = s6 = dstVars = xmax = ymax = clearFlags = vertexWords = 0;
        immediates = 0;
        maps = samplers = sampled = 0;
        haveVars = haveRect = haveClear = haveShader = false;

        *badWord = 0;
        if (!count || count > IGFX_EXEC_MAX_WORDS || nr > IGFX_EXEC_MAX_RELOCS) return false;
        for (UINT32 pos = 0; pos < count;)
        {
            *badWord = pos;
            const UINT32 n = Operands(w[pos]);
            if (n == Invalid || n > count - pos - 1) return false;
            if (!Packet(w[pos], pos + 1, n)) return false;
            pos += 1 + n;
        }
        return next == nr;
    }

private:
    static const UINT32 Invalid = 0xffffffffu;

    const UINT32* w;
    const IGFX_EXEC_RELOC* r;
    const GEN3_EXEC_BUFFER* b;
    UINT32 nr, nb, next;
    GEN3_EXEC_SURFACE color, depth, vertex;
    UINT32 s1, s2, s4, s5, s6, dstVars, xmax, ymax, clearFlags, vertexWords, immediates;
    UINT32 maps, samplers, sampled; // One bit each: textures, samplers, what the shader reads
    UINT32 samplerMap[16];          // The texture of a sampler
    bool haveVars, haveRect, haveClear, haveShader;

    // Operand count after the header, or Invalid for anything not accepted.
    static UINT32 Operands(UINT32 h)
    {
        switch (h >> 29)
        {
        case 0: // MI: no-op and flush only
            return !h || (h & ~7u) == 0x02000000u ? 0 : Invalid;
        case 2: // Linear XY fill and copy
            if ((h & ~0x00300000u) == 0x54000004u) return 5;
            if ((h & ~0x00300000u) == 0x54C00006u) return 7;
            return Invalid;
        case 3:
            break;
        default:
            return Invalid;
        }
        const UINT32 low = h & 0xffffu;
        switch ((h >> 24) & 0x1f)
        {
        case 0x06: case 0x07: case 0x08: case 0x09: case 0x0b:
        case 0x0c: case 0x0d: case 0x15: case 0x16:
            return 0;
        case 0x1c: // Scissor enable, depth subrectangle disable
            return (h & ~3u) == 0x7c800000u || h == 0x7c880002u ? 0 : Invalid;
        case 0x1f:
        {
            const UINT32 type = (h >> 18) & 0x1f;
            if (type > 8 && type != 0xa) return Invalid;
            if (!(h & (1u << 23))) return (h & 0x3ffffu) + 1;
            if (!low || (h & (1u << 16))) return Invalid;
            return (h & (1u << 17)) ? (low + 1) / 2 : 1;
        }
        case 0x1d:
            break;
        default:
            return Invalid;
        }
        switch ((h >> 16) & 0xff)
        {
        case 0x00: case 0x01: // Maps, samplers: mask plus three words for each of 16 units
            return low && low <= 48 && !(low % 3) ? low + 1 : Invalid;
        case 0x04: // Immediate state S0..S7
            return !(low & 0xf000u) && (low >> 4) && Gen3BitCount(low >> 4) == (low & 0xfu) + 1
                       ? (low & 0xfu) + 1 : Invalid;
        case 0x05: // Pixel shader: three words per instruction
            return low < 0x200 && !((low + 1) % 3) ? low + 1 : Invalid;
        case 0x06: // Constants: mask plus four words each
            return low && low <= 128 && !(low & 3) ? low + 1 : Invalid;
        case 0x07: return low == 0 ? 1 : Invalid; // Indirect state stays disabled
        case 0x80: return low == 3 ? 4 : Invalid;
        case 0x81: return low == 1 ? 2 : Invalid;
        case 0x83: case 0x85: case 0x88: case 0x97: case 0x98: case 0x99: case 0x9a:
            return low == 0 ? 1 : Invalid;
        case 0x86: return low == 2 ? 3 : Invalid; // Color key
        case 0x89: return low == 2 ? 3 : Invalid;
        case 0x8e: return low == 1 ? 2 : Invalid;
        case 0x8f: return low == 15 ? 16 : Invalid; // Palette
        case 0x9c: return low == 5 ? 6 : Invalid;
        case 0x9d: return low == 63 ? 64 : Invalid; // Coefficients of 4x4 filters
        default: return Invalid;
        }
    }

    bool Address(UINT32 word, bool write, GEN3_EXEC_SURFACE* s)
    {
        if (next >= nr || r[next].Word != word || w[word]) return false;
        const IGFX_EXEC_RELOC& reloc = r[next++];
        if (reloc.Buffer >= nb || (reloc.Flags & ~IGFX_EXEC_WRITE) || (reloc.Offset & 3)) return false;
        const GEN3_EXEC_BUFFER& buffer = b[reloc.Buffer];
        if (reloc.Offset >= buffer.Size) return false;
        if (write && (!buffer.Writable || !(reloc.Flags & IGFX_EXEC_WRITE))) return false;
        s->Set = 1;
        s->Size = buffer.Size;
        s->Offset = reloc.Offset;
        s->TileRows = 0;
        return true;
    }

    // X tiles are 512 bytes by 8 rows, Y tiles 128 bytes by 32 rows. Both fill a page.
    // A tiled surface with a pitch that is not a power of two hangs the 3D engine.
    bool Tiled(GEN3_EXEC_SURFACE* s, bool tiled, bool walkY) const
    {
        if (!tiled) return !walkY;
        s->TileRows = walkY ? 32 : 8;
        return Tiles && !(s->Offset & 4095) && s->Pitch >= (walkY ? 128u : 512u) &&
               s->Pitch <= 8192 && !(s->Pitch & (s->Pitch - 1));
    }

    // Rows of rowBytes at the surface pitch, counted from its first row.
    static bool Fits(const GEN3_EXEC_SURFACE& s, UINT32 rows, UINT32 rowBytes)
    {
        // At most 65536 rows of 65536 bytes, checked without overflowing.
        const UINT32 space = s.Size - s.Offset;
        if (!rows || !rowBytes || rowBytes > space) return false;
        if (s.TileRows)
            return s.Pitch && rowBytes <= s.Pitch &&
                   (rows + s.TileRows - 1) / s.TileRows <= space / (s.Pitch * s.TileRows);
        return rows == 1 || (s.Pitch && rowBytes <= s.Pitch && rows - 1 <= (space - rowBytes) / s.Pitch);
    }

    bool Blit(UINT32 h, UINT32 d)
    {
        const bool copy = (h & 0x1fc00000u) == 0x14c00000u;
        const UINT32 br13 = w[d];
        const UINT32 cpp = ((br13 >> 24) & 3) == 0 ? 1 : ((br13 >> 24) & 3) == 3 ? 4 : 2;
        const UINT32 left = w[d + 1] & 0xffff, top = w[d + 1] >> 16;
        const UINT32 right = w[d + 2] & 0xffff, bottom = w[d + 2] >> 16;
        if ((br13 & 0xfc000000u) || (!AnyRop && ((br13 >> 16) & 0xff) != (copy ? 0xccu : 0xf0u))) return false;
        if ((br13 & 0x8003u) || left >= right || top >= bottom || right > 0x7fff || bottom > 0x7fff)
            return false;
        GEN3_EXEC_SURFACE dst, src;
        dst.Pitch = br13 & 0xffff; // The blitter stays linear, it would need fences
        if (!Address(d + 3, true, &dst) || !Fits(dst, bottom, right * cpp)) return false;
        if (!copy) return true;
        const UINT32 srcLeft = w[d + 4] & 0xffff, srcTop = w[d + 4] >> 16;
        if ((w[d + 5] & 0xffff8003u) || srcLeft > 0x7fff || srcTop > 0x7fff) return false;
        src.Pitch = w[d + 5];
        return Address(d + 6, false, &src) &&
               Fits(src, srcTop + bottom - top, (srcLeft + right - left) * cpp);
    }

    bool Maps(UINT32 h, UINT32 d)
    {
        const UINT32 mask = w[d];
        if (mask > 0xffff || Gen3BitCount(mask) * 3 != (h & 0xffff)) return false;
        for (UINT32 i = 0; i < Gen3BitCount(mask); ++i)
        {
            const UINT32 at = d + 1 + i * 3;
            const UINT32 ms3 = w[at + 1], ms4 = w[at + 2];
            // No fences. Base level bounds.
            GEN3_EXEC_SURFACE map;
            if ((ms3 & 4) || !Address(at, false, &map)) return false;
            const UINT32 height = (ms3 >> 21) + 1;
            const UINT32 surface = (ms3 >> 7) & 7;
            if (!surface || surface == 4) return false; // Unknown types stop the 3D engine
            const bool compressed = surface == 6;
            map.Pitch = ((ms4 >> 21) + 1) * 4;
            if (!Tiled(&map, (ms3 & 2) != 0, (ms3 & 1) != 0)) return false;
            if (!Fits(map, compressed ? (height + 3) / 4 : height, 4)) return false;
        }
        maps |= mask;
        return true;
    }

    bool Samplers(UINT32 h, UINT32 d)
    {
        const UINT32 mask = w[d];
        if (mask > 0xffff || Gen3BitCount(mask) * 3 != (h & 0xffff)) return false;
        for (UINT32 i = 0; i < 16; ++i)
        {
            if (!(mask & (1u << i))) continue;
            samplerMap[i] = (w[d + 2] >> 1) & 0xf;
            d += 3;
        }
        samplers |= mask;
        return true;
    }

    // Too many instructions, unknown ones and reserved bits stop the 3D engine even before anything
    // is drawn. Other mistakes in a shader give wrong pixels at worst.
    bool Shader(UINT32 d, UINT32 n)
    {
        UINT32 calculations = 0, reads = 0, declarations = 0;
        sampled = 0;
        for (UINT32 i = 0; i < n; i += 3)
        {
            const UINT32 word = w[d + i], op = word >> 24, type = (word >> 19) & 7, number = (word >> 14) & 0x1f;
            if (op == 0x19)
            {
                // Coordinates and colors or samplers
                if (!(type == 1 && number <= 10) && !(type == 3 && number < 16)) return false;
                ++declarations;
                continue;
            }
            // Results go to R0..R15, the color, the depth or U0..U2.
            if (op > 0x18 || !(type == 0 ? number < 16 : type == 4 || type == 5 ? !number : type == 6 && number < 3))
                return false;
            if (op < 0x15) ++calculations;
            else
            {
                ++reads;
                if (op != 0x18) sampled |= 1u << (word & 0xf); // TEXKILL reads no texture
            }
        }
        haveShader = calculations <= 64 && reads <= 32 && declarations <= 27;
        return haveShader;
    }

    bool Textures() const
    {
        if (!haveShader || (sampled & ~samplers)) return false;
        for (UINT32 i = 0; i < 16; ++i)
            if ((sampled & (1u << i)) && !(maps & (1u << samplerMap[i]))) return false;
        return true;
    }

    bool Immediates(UINT32 h, UINT32 d)
    {
        for (UINT32 i = 0; i < 8; ++i)
        {
            if (!(h & (1u << (4 + i)))) continue;
            if (i == 0)
            {
                vertex.Set = 0;
                // A zero without a relocation leaves vertex buffers unusable.
                if (next < nr && r[next].Word == d && !Address(d, false, &vertex)) return false;
                if (w[d]) return false;
            }
            else if (i == 1) s1 = w[d];
            else if (i == 2) s2 = w[d];
            else if (i == 4) s4 = w[d];
            else if (i == 5) s5 = w[d];
            else if (i == 6) s6 = w[d];
            immediates |= 1u << i;
            ++d;
        }
        vertexWords = Gen3VertexWords(s2, s4); // Only drawing needs a valid one
        return true;
    }

    bool Target(const GEN3_EXEC_SURFACE& s, UINT32 cpp) const
    {
        return Fits(s, ymax + 1, (xmax + 1) * cpp);
    }

    bool Primitive(UINT32 h, UINT32 d, UINT32 n)
    {
        const UINT32 type = (h >> 18) & 0x1f;
        if (!haveRect || !haveVars || (immediates & 0x7e) != 0x7e) return false;

        bool writesColor, usesDepth;
        if (type == 0xa)
        {
            // Clears ignore S5/S6 and take their enables from the parameters.
            if (!haveClear || (h & (1u << 23)) || n != 6) return false;
            writesColor = (clearFlags & 4) != 0;
            usesDepth = (clearFlags & 3) != 0;
        }
        else
        {
            writesColor = (s6 & (1u << 2)) != 0;
            usesDepth = (s6 & ((1u << 19) | (1u << 3))) != 0 || (s5 & 0xc) != 0;
        }
        const UINT32 format = (dstVars >> 8) & 0xf;
        const UINT32 colorCpp = format == 0 ? 1 : (format == 3 || format == 10) ? 4 : 2;
        const UINT32 depthCpp = ((dstVars >> 2) & 3) == 2 ? 4 : 2;
        // A bound surface may be touched even with writes off, so check it always.
        if ((writesColor && !color.Set) || (usesDepth && !depth.Set)) return false;
        if (color.Set && !Target(color, colorCpp)) return false;
        if (depth.Set && !Target(depth, depthCpp)) return false;
        if (type == 0xa) return true;
        if (!vertexWords || !Textures()) return false;
        if (!(h & (1u << 23))) return !(n % vertexWords) && Gen3Complete(type, n / vertexWords);

        // Vertices come from S0. S1 holds the width and pitch in words.
        const UINT32 width = (s1 >> 24) & 0x3f, pitch = (s1 >> 16) & 0x3f;
        const UINT32 count = h & 0xffff;
        if (!vertex.Set || width != vertexWords || pitch < width || !Gen3Complete(type, count)) return false;
        UINT32 last = 0;
        if (h & (1u << 17))
        {
            // Games send several hundred thousand of these per frame.
            const UINT32* pair = w + d;
            for (UINT32 i = count / 2; i; --i, ++pair)
            {
                const UINT32 low = *pair & 0xffff, high = *pair >> 16;
                if (low > last) last = low;
                if (high > last) last = high;
            }
            if ((count & 1) && (*pair & 0xffff) > last) last = *pair & 0xffff;
        }
        else
        {
            if (w[d] > 0x1ffff) return false;
            last = w[d] + count - 1;
        }
        GEN3_EXEC_SURFACE v = vertex;
        v.Pitch = pitch * 4;
        return Fits(v, last + 1, width * 4);
    }

    bool Packet(UINT32 h, UINT32 d, UINT32 n)
    {
        if (h >> 29 == 2) return Blit(h, d);
        if (h >> 24 == 0x7f) return Primitive(h, d, n);
        if (h >> 24 != 0x7d) return true;
        switch ((h >> 16) & 0xff)
        {
        case 0x00: return Maps(h, d);
        case 0x01: return Samplers(h, d);
        case 0x04: return Immediates(h, d);
        case 0x05: return Shader(d, n);
        case 0x06: return Gen3BitCount(w[d]) * 4 == (h & 0xffff);
        case 0x07: return !w[d];
        case 0x80:
            // Inclusive rectangle in pixels of the target.
            xmax = w[d + 2] & 0xffff;
            ymax = w[d + 2] >> 16;
            haveRect = !(w[d] & ~(1u << 30)) && xmax < 2048 && ymax < 2048 &&
                       (w[d + 1] & 0xffff) <= xmax && (w[d + 1] >> 16) <= ymax;
            return haveRect;
        case 0x85:
            // The low bits double the distance between rows, which would leave the surface.
            if ((w[d] & 3) || ((w[d] >> 8) & 0xf) > 10 || ((w[d] >> 2) & 3) == 3) return false;
            dstVars = w[d];
            haveVars = true;
            return true;
        case 0x8e:
        {
            // Color or depth buffer without a fence.
            const UINT32 id = w[d] >> 24;
            if ((w[d] & 0x009fc003u) || (id != 3 && id != 7)) return false;
            GEN3_EXEC_SURFACE& s = id == 3 ? color : depth;
            s.Pitch = w[d] & 0x3ffcu;
            return s.Pitch && Address(d + 1, true, &s) &&
                   Tiled(&s, (w[d] & (1u << 22)) != 0, (w[d] & (1u << 21)) != 0);
        }
        case 0x9c:
            clearFlags = w[d];
            // Rectangle clears only. Zone initialisation ignores the drawing rectangle.
            haveClear = (clearFlags & ~7u) == (1u << 16);
            return haveClear;
        default:
            return true;
        }
    }
};
