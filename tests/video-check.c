// SPDX-License-Identifier: MS-PL
// Video decoding and processing through DXVA 2.
//   video-check list             what the installed driver offers, with every setting
//   video-check decode [frames]  decodes random pictures and compares them with the CPU
//   video-check stream file.m2v [frames.yuv|-] [n]  decodes MPEG-2 from its slices on and compares the pictures with
//                                those of another decoder. mpeg2-random.py makes such files, and says how to get both.
//   video-check play file [s]   plays a file with the decoder of Windows and counts the frames
//   video-check process          converts, scales and deinterlaces patches of known colors
//   video-check deinterlace      compares the adaptive processor with the real pictures, and its speed
//   video-check film             film in interlaced video has to become whole pictures again
//   video-check filters          noise reduction and sharpening
// Build: gcc -O2 -static -o video-check.exe video-check.c -ld3d9 -ldxva2 -lole32 -lstrmiids -luuid -lgdi32
#define COBJMACROS
#define INITGUID
#include <windows.h>
#include <d3d9.h>
#include <dxva2api.h>
#include <math.h>
#include <stdio.h>
#include <string.h>
#include <dshow.h>
#include <amvideo.h>
#include <mfidl.h>
#include <evr.h>
#include "mpeg2-random.h"
#include "mpeg2-stream.h"

static int failures;
#define CHECK(ok, ...) do { if (!(ok)) { failures++; printf("FAIL "); printf(__VA_ARGS__); printf("\n"); } } while (0)

static const struct { const char *name; GUID id; } known[] = {
#define DXVA(name, n) {name, {0x1b81be00 + n, 0xa0c7, 0x11d3, {0xb9, 0x84, 0, 0xc0, 0x4f, 0x2e, 0x73, 0xc5}}}
   DXVA("MPEG1_A", 9), DXVA("MPEG2_A", 0xa), DXVA("MPEG2_B", 0xb), DXVA("MPEG2_C", 0xc), DXVA("MPEG2_D", 0xd),
   DXVA("H264_A motion", 0x64), DXVA("H264_B motion, grain", 0x65), DXVA("H264_C IDCT", 0x66),
   DXVA("H264_D IDCT, grain", 0x67), DXVA("H264_E full", 0x68), DXVA("H264_F full, grain", 0x69),
   DXVA("WMV8_A post", 0x80), DXVA("WMV8_B motion", 0x81), DXVA("WMV9_A post", 0x90), DXVA("WMV9_B motion", 0x91),
   DXVA("WMV9_C IDCT", 0x94), DXVA("VC1_A post", 0xa0), DXVA("VC1_B motion", 0xa1), DXVA("VC1_C IDCT", 0xa2),
   DXVA("VC1_D full", 0xa3), DXVA("no encryption", 0xd0),
   {"MPEG2 motion compensation", {0xe6a9f44b, 0x61b0, 0x4563, {0x9e, 0xa4, 0x63, 0xd2, 0xa3, 0xc6, 0xfe, 0x66}}},
   {"MPEG2 IDCT", {0xbf22ad00, 0x03ea, 0x4690, {0x80, 0x77, 0x47, 0x33, 0x46, 0x20, 0x9b, 0x7e}}},
   {"MPEG2 full", {0xee27417f, 0x5e28, 0x4e65, {0xbe, 0xea, 0x1d, 0x26, 0xb5, 0x08, 0xad, 0xc9}}},
   {"progressive processor", {0x5a54a0c9, 0xc7ec, 0x4bd9, {0x8e, 0xde, 0xf3, 0xc7, 0x5d, 0xc4, 0x39, 0x3b}}},
   {"bob processor", {0x335aa36e, 0x7884, 0x43a4, {0x9c, 0x91, 0x7f, 0x87, 0xfa, 0xf3, 0xe3, 0x7e}}},
   {"software processor", {0x4553d47f, 0xee7e, 0x4e3f, {0x94, 0x75, 0xdb, 0xf1, 0x37, 0x6c, 0x48, 0x10}}},
};

static const char *name_of(const GUID *g)
{
   static char text[64];
   for (unsigned i = 0; i < ARRAYSIZE(known); i++)
      if (!memcmp(g, &known[i].id, sizeof *g))
         return known[i].name;
   sprintf(text, "{%08lx-%04x-%04x-%02x%02x-%02x%02x%02x%02x%02x%02x}", g->Data1, g->Data2, g->Data3, g->Data4[0],
           g->Data4[1], g->Data4[2], g->Data4[3], g->Data4[4], g->Data4[5], g->Data4[6], g->Data4[7]);
   return text;
}

static const char *format_name(D3DFORMAT f)
{
   static char text[4][16];
   static int turn;
   char *t = text[turn++ & 3];
   if (f > 255)
      sprintf(t, "%.4s", (const char *)&f);
   else
      sprintf(t, "%s", f == D3DFMT_X8R8G8B8 ? "X8R8G8B8" : f == D3DFMT_A8R8G8B8 ? "A8R8G8B8" : f == D3DFMT_R5G6B5 ? "R5G6B5" : "other");
   return t;
}

static IDirect3DDevice9 *device;

static void list_decoders(void)
{
   IDirectXVideoDecoderService *service;
   GUID *ids = NULL;
   UINT count = 0;
   HRESULT hr = DXVA2CreateVideoService(device, &IID_IDirectXVideoDecoderService, (void **)&service);
   CHECK(SUCCEEDED(hr), "decoder service %08lx", hr);
   if (FAILED(hr))
      return;
   hr = IDirectXVideoDecoderService_GetDecoderDeviceGuids(service, &count, &ids);
   printf("decoders: %u (%08lx)\n", SUCCEEDED(hr) ? count : 0, hr);
   for (UINT i = 0; SUCCEEDED(hr) && i < count; i++) {
      static const int sizes[][2] = {{352, 288}, {720, 480}, {720, 576}, {1280, 720}, {1440, 1088}, {1920, 1088}, {2048, 1152}};
      D3DFORMAT *formats = NULL;
      UINT n = 0;
      printf(" %s:", name_of(&ids[i]));
      if (SUCCEEDED(IDirectXVideoDecoderService_GetDecoderRenderTargets(service, &ids[i], &n, &formats)))
         for (UINT f = 0; f < n; f++)
            printf(" %s", format_name(formats[f]));
      printf("\n");
      for (unsigned z = 0; n && z < ARRAYSIZE(sizes); z++) {
         DXVA2_VideoDesc desc = {sizes[z][0], sizes[z][1]};
         DXVA2_ConfigPictureDecode *configs = NULL;
         UINT c = 0;
         desc.Format = formats[0];
         desc.SampleFormat.SampleFormat = DXVA2_SampleProgressiveFrame;
         HRESULT h = IDirectXVideoDecoderService_GetDecoderConfigurations(service, &ids[i], &desc, NULL, &c, &configs);
         printf("  %dx%d: %u settings (%08lx)\n", sizes[z][0], sizes[z][1], SUCCEEDED(h) ? c : 0, h);
         for (UINT k = 0; SUCCEEDED(h) && z == 1 && k < c; k++) {
            const DXVA2_ConfigPictureDecode *p = &configs[k];
            printf("   raw %u raster %u host-residual %u spatial8 %u subtract8 %u clip %u interleaved %u unsigned %u "
                   "accelerator %u inverse-scan %u idct %u grouped %u targets %u specific %x\n",
                   p->ConfigBitstreamRaw, p->ConfigMBcontrolRasterOrder, p->ConfigResidDiffHost, p->ConfigSpatialResid8,
                   p->ConfigResid8Subtraction, p->ConfigSpatialHost8or9Clipping, p->ConfigSpatialResidInterleaved,
                   p->ConfigIntraResidUnsigned, p->ConfigResidDiffAccelerator, p->ConfigHostInverseScan,
                   p->ConfigSpecificIDCT, p->Config4GroupedCoefs, p->ConfigMinRenderTargetBuffCount, p->ConfigDecoderSpecific);
         }
         CoTaskMemFree(configs);
      }
      CoTaskMemFree(formats);
   }
   CoTaskMemFree(ids);
   IDirectXVideoDecoderService_Release(service);
}

static void list_processors(void)
{
   static const struct { D3DFORMAT format; int w, h; DXVA2_SampleFormat sample; const char *name; } streams[] = {
      {MAKEFOURCC('N','V','1','2'), 720, 480, DXVA2_SampleProgressiveFrame, "NV12 progressive"},
      {MAKEFOURCC('N','V','1','2'), 720, 480, DXVA2_SampleFieldInterleavedEvenFirst, "NV12 interlaced"},
      {MAKEFOURCC('Y','V','1','2'), 720, 480, DXVA2_SampleProgressiveFrame, "YV12 progressive"},
      {D3DFMT_YUY2, 720, 480, DXVA2_SampleProgressiveFrame, "YUY2 progressive"},
      {D3DFMT_YUY2, 720, 480, DXVA2_SampleFieldInterleavedEvenFirst, "YUY2 interlaced"},
      {D3DFMT_X8R8G8B8, 720, 480, DXVA2_SampleProgressiveFrame, "X8R8G8B8 progressive"},
   };
   IDirectXVideoProcessorService *service;
   HRESULT hr = DXVA2CreateVideoService(device, &IID_IDirectXVideoProcessorService, (void **)&service);
   CHECK(SUCCEEDED(hr), "processor service %08lx", hr);
   if (FAILED(hr))
      return;
   for (unsigned s = 0; s < ARRAYSIZE(streams); s++) {
      DXVA2_VideoDesc desc = {streams[s].w, streams[s].h};
      GUID *ids = NULL;
      UINT count = 0;
      desc.Format = streams[s].format;
      desc.SampleFormat.SampleFormat = streams[s].sample;
      desc.InputSampleFreq.Numerator = desc.OutputFrameFreq.Numerator = 60;
      desc.InputSampleFreq.Denominator = desc.OutputFrameFreq.Denominator = 1;
      hr = IDirectXVideoProcessorService_GetVideoProcessorDeviceGuids(service, &desc, &count, &ids);
      printf("%s: %u processors (%08lx)\n", streams[s].name, SUCCEEDED(hr) ? count : 0, hr);
      for (UINT i = 0; SUCCEEDED(hr) && i < count; i++) {
         D3DFORMAT *formats = NULL;
         UINT n = 0;
         DXVA2_VideoProcessorCaps caps = {0};
         printf(" %s:", name_of(&ids[i]));
         if (SUCCEEDED(IDirectXVideoProcessorService_GetVideoProcessorRenderTargets(service, &ids[i], &desc, &n, &formats)))
            for (UINT f = 0; f < n; f++)
               printf(" %s", format_name(formats[f]));
         if (n && SUCCEEDED(IDirectXVideoProcessorService_GetVideoProcessorCaps(service, &ids[i], &desc, formats[0], &caps)))
            printf("\n  device %x pool %u refs %u+%u operations %x noise %x detail %x deinterlace %x procamp %x", caps.DeviceCaps,
                   caps.InputPool, caps.NumBackwardRefSamples, caps.NumForwardRefSamples, caps.VideoProcessorOperations,
                   caps.NoiseFilterTechnology, caps.DetailFilterTechnology, caps.DeinterlaceTechnology, caps.ProcAmpControlCaps);
         printf("\n");
         CoTaskMemFree(formats);
      }
      CoTaskMemFree(ids);
   }
   IDirectXVideoProcessorService_Release(service);
}

// ---- Decoding --------------------------------------------------------------

#define FOURCC_(a) MAKEFOURCC((a)[0], (a)[1], (a)[2], (a)[3])
static const GUID mpeg2_motion = {0xe6a9f44b, 0x61b0, 0x4563, {0x9e, 0xa4, 0x63, 0xd2, 0xa3, 0xc6, 0xfe, 0x66}};

enum { PAST, FUTURE, TARGET, SURFACES };

#pragma pack(push, 1)
struct params { WORD decoded, deblocked, forward, backward, columns, rows; BYTE mbw, mbh, bw, bh, bpp, structure, second, intra, backwards, rest[32]; };
struct control { WORD address, type; DWORD skips; WORD pattern, overflow; DWORD reserved; short mv[4][2]; };
#pragma pack(pop)

static double milliseconds(void)
{
   LARGE_INTEGER f, t;
   QueryPerformanceFrequency(&f);
   QueryPerformanceCounter(&t);
   return t.QuadPart * 1e3 / f.QuadPart;
}

struct session {
   IDirectXVideoDecoderService *service;
   IDirectXVideoDecoder *decoder;
   IDirect3DSurface9 *surfaces[SURFACES];
   struct frame cpu[SURFACES];
   int width, height;
};

// IMC3: Y, then V, then U, all with the same pitch and beginning at a multiple of 16 rows
static BYTE *plane_of(const struct session *s, const D3DLOCKED_RECT *l, int plane)
{
   const int rows = (s->height + 15) & ~15, half = (rows / 2 + 15) & ~15;
   return (BYTE *)l->pBits + (plane ? rows + (plane == 1 ? half : 0) : 0) * l->Pitch;
}

static void transfer(struct session *s, int i, int write)
{
   D3DLOCKED_RECT l;
   HRESULT hr = IDirect3DSurface9_LockRect(s->surfaces[i], &l, NULL, write ? 0 : D3DLOCK_READONLY);
   CHECK(SUCCEEDED(hr), "lock of surface %d: %08lx", i, hr);
   if (FAILED(hr))
      return;
   for (int p = 0; p < 3; p++)
      for (int y = 0; y < s->height >> !!p; y++) {
         BYTE *row = plane_of(s, &l, p) + y * l.Pitch, *mine = s->cpu[i].plane[p] + y * s->cpu[i].pitch;
         memcpy(write ? row : mine, write ? mine : row, s->width >> !!p);
      }
   IDirect3DSurface9_UnlockRect(s->surfaces[i]);
}

static int open_session(struct session *s, int width, int height)
{
   DXVA2_VideoDesc desc = {width, height};
   DXVA2_ConfigPictureDecode *configs = NULL;
   UINT n = 0;
   HRESULT hr = DXVA2CreateVideoService(device, &IID_IDirectXVideoDecoderService, (void **)&s->service);
   s->width = width;
   s->height = height;
   desc.Format = FOURCC_("IMC3");
   if (SUCCEEDED(hr))
      hr = IDirectXVideoDecoderService_GetDecoderConfigurations(s->service, &mpeg2_motion, &desc, NULL, &n, &configs);
   if (SUCCEEDED(hr))
      hr = IDirectXVideoDecoderService_CreateSurface(s->service, width, height, SURFACES - 1, desc.Format, D3DPOOL_DEFAULT, 0,
                                                     DXVA2_VideoDecoderRenderTarget, s->surfaces, NULL);
   CHECK(SUCCEEDED(hr), "surfaces %dx%d: %08lx, %u settings", width, height, hr, n);
   if (SUCCEEDED(hr) && n)
      hr = IDirectXVideoDecoderService_CreateVideoDecoder(s->service, &mpeg2_motion, &desc, configs, s->surfaces, SURFACES, &s->decoder);
   CHECK(SUCCEEDED(hr) && s->decoder, "decoder %dx%d: %08lx", width, height, hr);
   CoTaskMemFree(configs);
   for (int i = 0; i < SURFACES; i++) {
      s->cpu[i].width = s->cpu[i].pitch = width;
      s->cpu[i].height = height;
      for (int p = 0; p < 3; p++)
         s->cpu[i].plane[p] = malloc(width * height);
   }
   return s->decoder != NULL;
}

static void close_session(struct session *s)
{
   if (s->decoder)
      IDirectXVideoDecoder_Release(s->decoder);
   for (int i = 0; i < SURFACES; i++) {
      if (s->surfaces[i])
         IDirect3DSurface9_Release(s->surfaces[i]);
      for (int p = 0; p < 3; p++)
         free(s->cpu[i].plane[p]);
   }
   if (s->service)
      IDirectXVideoDecoderService_Release(s->service);
}

struct piece { BYTE *data; UINT size; };

static int get(struct session *s, UINT type, struct piece *p)
{
   HRESULT hr = IDirectXVideoDecoder_GetBuffer(s->decoder, type, (void **)&p->data, &p->size);
   CHECK(SUCCEEDED(hr), "buffer %u: %08lx", type, hr);
   return SUCCEEDED(hr);
}

static void execute(struct session *s, const struct params *p, UINT controls, UINT macroblocks, UINT residual)
{
   DXVA2_DecodeBufferDesc d[3] = {{0}};
   DXVA2_DecodeExecuteParams e = {0};
   int n = 0;
   HRESULT hr;
   IDirectXVideoDecoder_ReleaseBuffer(s->decoder, DXVA2_MacroBlockControlBufferType);
   IDirectXVideoDecoder_ReleaseBuffer(s->decoder, DXVA2_ResidualDifferenceBufferType);
   if (p) {
      struct piece b;
      if (!get(s, DXVA2_PictureParametersBufferType, &b))
         return;
      memcpy(b.data, p, sizeof *p);
      IDirectXVideoDecoder_ReleaseBuffer(s->decoder, DXVA2_PictureParametersBufferType);
      d[n].CompressedBufferType = DXVA2_PictureParametersBufferType;
      d[n++].DataSize = sizeof *p;
   }
   d[n].CompressedBufferType = DXVA2_MacroBlockControlBufferType;
   d[n].NumMBsInBuffer = macroblocks;
   d[n++].DataSize = controls;
   d[n].CompressedBufferType = DXVA2_ResidualDifferenceBufferType;
   d[n].NumMBsInBuffer = macroblocks;
   d[n++].DataSize = residual;
   e.NumCompBuffers = n;
   e.pCompressedBuffers = d;
   hr = IDirectXVideoDecoder_Execute(s->decoder, &e);
   CHECK(SUCCEEDED(hr), "execute: %08lx", hr);
}

// Decodes one picture on both sides. "parts" is the number of buffers for it.
static void decode(struct session *s, const struct kind *k, int parts, int skips, int check)
{
   static struct macroblock m;
   const int field = k->structure != FRAME, columns = s->width / 16, rows = s->height / (field ? 32 : 16), total = columns * rows;
   const struct picture reference = {k->structure, k->second && k->coding == 2, &s->cpu[PAST], &s->cpu[FUTURE], &s->cpu[TARGET]};
   struct params p = {TARGET, TARGET, k->coding == 1 ? 0xffff : PAST, k->coding == 3 ? FUTURE : 0xffff, columns - 1, rows - 1,
                      15, 15, 7, 7, 7, k->structure, k->second, k->coding == 1, k->coding == 3};
   const UINT size = k->coding == 1 ? 16 : 32;
   HRESULT hr = IDirectXVideoDecoder_BeginFrame(s->decoder, s->surfaces[TARGET], NULL);
   CHECK(SUCCEEDED(hr), "begin: %08lx", hr);
   for (int part = 0, at = 0; part < parts && at < total; part++) {
      struct piece controls, residual;
      UINT n = 0, used = 0;
      const int end = part == parts - 1 ? total : total * (part + 1) / parts;
      if (!get(s, DXVA2_MacroBlockControlBufferType, &controls) || !get(s, DXVA2_ResidualDifferenceBufferType, &residual))
         return;
      CHECK(controls.size >= (UINT)total * size && residual.size >= (UINT)total * 384 * (k->coding == 1 ? 1 : 2),
            "buffers of %u and %u bytes", controls.size, residual.size);
      while (at < end) {
         struct control c = {0};
         int run = 0;
         const UINT before = used;
         if (check)
            used += randomMacroblock(k, &m, at % columns, at / columns, s->width, s->height, residual.data + used);
         else { // Always the same, to see how long the hardware takes
            m.type = k->type;
            m.motion = k->motion;
            // Neighbors differ, because a driver may draw equal ones together.
            for (int d = 0; d < 2; d++) {
               m.mv[0][d][0] = (at & 1) * 2 + k->half;
               m.mv[0][d][1] = k->half;
            }
         }
         if (skips && !(m.type & MB_INTRA) && !rnd(4))
            for (run = rnd(20); run >= end - at; run--)
               ;
         c.address = at;
         c.type = m.type | m.fieldDct << 5 | m.motion << 8 | 1 << 10 | m.select[0][0] << 12 | m.select[0][1] << 13 |
                  m.select[1][0] << 14 | m.select[1][1] << 15;
         c.skips = before / 4 | run << 24;
         c.pattern = m.pattern << 6;
         for (int v = 0; v < 4; v++) {
            // DXVA counts rows of the frame
            c.mv[v][0] = m.mv[v >> 1][v & 1][0];
            c.mv[v][1] = m.mv[v >> 1][v & 1][1] * (!field && m.motion != MOTION_FRAME ? 2 : 1);
         }
         memcpy(controls.data + n++ * size, &c, size);
         for (int r = 0; r <= run; r++, at++) {
            if (check)
               decodeMacroblock(&reference, &m, at % columns, at / columns);
            m.pattern = 0;
         }
      }
      execute(s, part ? NULL : &p, n * size, n, used);
   }
   hr = IDirectXVideoDecoder_EndFrame(s->decoder, NULL);
   CHECK(SUCCEEDED(hr), "end: %08lx", hr);
}

static int compare(struct session *s, const struct frame *want, const char *name)
{
   int bad = 0, off = 0;
   for (int p = 0; p < 3; p++)
      for (int y = 0; y < s->height >> !!p; y++)
         for (int x = 0; x < s->width >> !!p; x++) {
            const int a = s->cpu[TARGET].plane[p][y * s->width + x], b = want->plane[p][y * s->width + x];
            if (a == b)
               continue;
            if (!bad++)
               printf("  %c %d,%d is %d instead of %d\n", "YUV"[p], x, y, a, b);
            if (abs(a - b) > off)
               off = abs(a - b);
         }
   CHECK(!bad, "%s %dx%d: %d samples differ, by up to %d", name, s->width, s->height, bad, off);
   return bad;
}

static void test_decoder(int frames)
{
   static const int sizes[][2] = {{352, 288}, {720, 480}, {720, 576}, {1920, 1088}};
   for (unsigned z = 0; z < ARRAYSIZE(sizes); z++) {
      struct session s = {0};
      int good = 0, all = 0;
      if (open_session(&s, sizes[z][0], sizes[z][1])) {
         struct frame want = s.cpu[TARGET];
         for (int p = 0; p < 3; p++)
            want.plane[p] = malloc(s.width * s.height);
         for (unsigned k = 0; k < ARRAYSIZE(kinds); k++, all++) {
            for (int i = 0; i < SURFACES; i++) {
               for (int p = 0; p < 3; p++)
                  for (int y = 0; y < s.height >> !!p; y++)
                     for (int x = 0; x < s.width >> !!p; x++)
                        s.cpu[i].plane[p][y * s.width + x] = x * 3 + y * 5 + i * 40 + rnd(64);
               transfer(&s, i, 1);
            }
            decode(&s, &kinds[k], 1 + k % 3, k & 1, 1);
            for (int p = 0; p < 3; p++)
               memcpy(want.plane[p], s.cpu[TARGET].plane[p], s.width * s.height);
            transfer(&s, TARGET, 0);
            good += !compare(&s, &want, kinds[k].name);
         }
         printf("decoded %dx%d: %d of %d kinds of pictures are exact\n", s.width, s.height, good, all);
         if (frames) {
            static const struct kind speeds[] = {
               {"forward", FRAME, 2, 0, MB_FORWARD, MOTION_FRAME, 0, 0},
               {"forward, half samples", FRAME, 2, 0, MB_FORWARD, MOTION_FRAME, 0, 1},
               {"bidirectional", FRAME, 3, 0, MB_FORWARD | MB_BACKWARD, MOTION_FRAME, 0, 0},
               {"bidirectional, half samples", FRAME, 3, 0, MB_FORWARD | MB_BACKWARD, MOTION_FRAME, 0, 1},
            };
            for (unsigned k = 0; k < ARRAYSIZE(speeds); k++) {
               FILETIME c, e, k0, u0, k1, u1;
               D3DLOCKED_RECT l;
               GetThreadTimes(GetCurrentThread(), &c, &e, &k0, &u0);
               const double t = milliseconds();
               for (int i = 0; i < frames; i++)
                  decode(&s, &speeds[k], 1, 0, 0);
               const double queued = milliseconds();
               IDirect3DSurface9_LockRect(s.surfaces[TARGET], &l, NULL, D3DLOCK_READONLY);
               IDirect3DSurface9_UnlockRect(s.surfaces[TARGET]);
               const double done = milliseconds();
               GetThreadTimes(GetCurrentThread(), &c, &e, &k1, &u1);
               printf(" %d pictures, %s: %.2f ms each, of which the program waited %.2f\n", frames, speeds[k].name,
                      (done - t) / frames, (queued - t) / frames);
            }
         }
         for (int p = 0; p < 3; p++)
            free(want.plane[p]);
      }
      close_session(&s);
   }
}

// ---- Decoding of whole slices ----------------------------------------------

static const GUID mpeg2_slices = {0xee27417f, 0x5e28, 0x4e65, {0xbe, 0xea, 0x1d, 0x26, 0xb5, 0x08, 0xad, 0xc9}};

#pragma pack(push, 1)
struct slice_params { WORD x, y; DWORD bits, location; BYTE start, reserved; WORD first, count, scale, bad; };
struct matrix_params { BYTE new[4]; WORD values[4][64]; };
struct bit_params { struct params p; BYTE unused; };
#pragma pack(pop)

enum { POOL = 8 };

struct player {
   struct session s; // Without its surfaces and copies
   IDirect3DSurface9 *pool[POOL];
   FILE *reference;
   BYTE *want;
   int frame, bad, off;
   double sum;
};

// The standard leaves the rounding of the inverse DCT open, and P pictures add up the differences. Decoders that are
// right stay below these limits by a wide margin, while a single wrong block exceeds the first one.
#define LARGEST_DIFFERENCE 8
#define LARGEST_MEAN_SQUARE .1

// Compares a surface with the next frame of the reference, which has Y, U, and V one after another.
static void compare_frame(struct player *p, int i)
{
   const int w = p->s.width, h = p->s.height, frame = p->frame++;
   D3DLOCKED_RECT l;
   int bad = 0, off = 0, px = 0, py = 0, plane = 0;
   BYTE got[8], expected[8]; // Around the first difference
   if (!p->reference || fread(p->want, w * h * 3 / 2, 1, p->reference) != 1)
      return;
   HRESULT hr = IDirect3DSurface9_LockRect(p->pool[i], &l, NULL, D3DLOCK_READONLY);
   CHECK(SUCCEEDED(hr), "lock: %08lx", hr);
   if (FAILED(hr))
      return;
   const BYTE *want = p->want;
   for (int c = 0; c < 3; c++) {
      const int cw = w >> !!c, ch = h >> !!c;
      for (int y = 0; y < ch; y++, want += cw) {
         const BYTE *row = plane_of(&p->s, &l, c) + y * l.Pitch;
         if (!memcmp(row, want, cw))
            continue;
         for (int x = 0; x < cw; x++) {
            const int d = abs(row[x] - want[x]);
            if (!d)
               continue;
            if (!bad++) {
               px = x; py = y; plane = c;
               for (int j = 0; j < 8; j++) {
                  got[j] = row[(x & ~7) + j];
                  expected[j] = want[(x & ~7) + j];
               }
            }
            p->sum += d * d;
            if (d > off)
               off = d;
         }
      }
   }
   IDirect3DSurface9_UnlockRect(p->pool[i]);
   if (off > LARGEST_DIFFERENCE && p->bad++ < 12) {
      printf("  frame %d: %d samples differ, by up to %d, the first at %c %d,%d:", frame, bad, off, "YUV"[plane], px, py);
      for (int j = 0; j < 8; j++)
         printf(" %d", got[j]);
      printf(" instead of");
      for (int j = 0; j < 8; j++)
         printf(" %d", expected[j]);
      printf("\n");
   }
   if (off > p->off)
      p->off = off;
}

static int fill(struct session *s, UINT type, const void *data, UINT bytes, DXVA2_DecodeBufferDesc *d)
{
   struct piece b;
   if (!get(s, type, &b))
      return 0;
   CHECK(b.size >= bytes, "buffer %u has %u of %u bytes", type, b.size, bytes);
   if (b.size >= bytes && data)
      memcpy(b.data, data, bytes);
   IDirectXVideoDecoder_ReleaseBuffer(s->decoder, type);
   d->CompressedBufferType = type;
   d->DataSize = bytes;
   return b.size >= bytes;
}

static int decode_picture(struct player *t, const struct stream *v, int target, int forward, int backward)
{
   const struct coded_picture *c = &v->p;
   const int field = c->structure != FRAME, columns = (c->width + 15) / 16, rows = (c->height + 31) / 32 * 2 >> field;
   struct bit_params p = {{target, 0, c->type > 1 ? forward : 0xffff, c->type > 2 ? backward : 0xffff, columns - 1, rows - 1,
                           15, 15, 7, 7, 7, c->structure, c->second, c->type == 1, c->type == 3}};
   BYTE *raw = (BYTE *)&p;
   struct matrix_params m = {{1, 1, 1, 1}};
   DXVA2_DecodeBufferDesc d[4] = {{0}};
   DXVA2_DecodeExecuteParams e = {4, d};
   struct piece slices, data;
   UINT used = 0;
   raw[21] = 1; // 4:2:0
   raw[22] = 1;
   raw[23] = c->elements >> 6 & 1;
   memcpy(raw + 38, &c->codes, 2);
   memcpy(raw + 40, &c->elements, 2);
   for (int i = 0; i < 64; i++) {
      m.values[0][i] = m.values[2][i] = c->intra[i];
      m.values[1][i] = m.values[3][i] = c->inter[i];
   }
   HRESULT hr = IDirectXVideoDecoder_BeginFrame(t->s.decoder, t->pool[target], NULL);
   CHECK(SUCCEEDED(hr), "begin: %08lx", hr);
   if (!fill(&t->s, DXVA2_PictureParametersBufferType, &p, 44, &d[0]) ||
       !fill(&t->s, DXVA2_InverseQuantizationMatrixBufferType, &m, sizeof(m), &d[1]) ||
       !get(&t->s, DXVA2_SliceControlBufferType, &slices) || !get(&t->s, DXVA2_BitStreamDateBufferType, &data))
      return 0;
   for (int i = 0; i < c->nrSlices; i++) {
      const struct slice *l = &c->slices[i];
      const struct slice_params q = {l->column, l->row, l->bytes * 8, used, 0, 0, l->first, columns, l->scale, 0};
      if (used + l->bytes > data.size || (i + 1) * sizeof(q) > slices.size) {
         CHECK(0, "the buffers are too small: %u and %u", data.size, slices.size);
         break;
      }
      memcpy(slices.data + i * sizeof(q), &q, sizeof(q));
      memcpy(data.data + used, v->data + l->start, l->bytes);
      used += l->bytes;
   }
   IDirectXVideoDecoder_ReleaseBuffer(t->s.decoder, DXVA2_SliceControlBufferType);
   IDirectXVideoDecoder_ReleaseBuffer(t->s.decoder, DXVA2_BitStreamDateBufferType);
   d[2].CompressedBufferType = DXVA2_SliceControlBufferType;
   d[2].DataSize = c->nrSlices * sizeof(struct slice_params);
   d[3].CompressedBufferType = DXVA2_BitStreamDateBufferType;
   d[3].DataSize = used;
   hr = IDirectXVideoDecoder_Execute(t->s.decoder, &e);
   CHECK(SUCCEEDED(hr), "execute: %08lx", hr);
   hr = IDirectXVideoDecoder_EndFrame(t->s.decoder, NULL);
   CHECK(SUCCEEDED(hr), "end: %08lx", hr);
   return 1;
}

// Decodes an elementary stream. The reference has its frames in the order of the screen.
static void test_stream(const char *file, const char *reference, int frames)
{
   struct stream v = {0};
   struct player t = {0};
   FILE *f = fopen(file, "rb");
   DXVA2_VideoDesc desc = {0};
   DXVA2_ConfigPictureDecode *configs = NULL;
   UINT n = 0;
   if (!f) {
      CHECK(0, "no file %s", file);
      return;
   }
   _fseeki64(f, 0, SEEK_END);
   v.size = (size_t)_ftelli64(f);
   rewind(f);
   v.data = malloc(v.size + 16);
   v.size = fread(v.data, 1, v.size, f);
   fclose(f);
   if (!next_picture(&v)) {
      CHECK(0, "no picture in %s", file);
      return;
   }
   desc.SampleWidth = t.s.width = v.p.width;
   desc.SampleHeight = t.s.height = v.p.height;
   desc.Format = FOURCC_("IMC3");
   t.want = malloc(v.p.width * v.p.height * 3 / 2);
   t.reference = reference && strcmp(reference, "-") ? fopen(reference, "rb") : NULL;
   HRESULT hr = DXVA2CreateVideoService(device, &IID_IDirectXVideoDecoderService, (void **)&t.s.service);
   if (SUCCEEDED(hr))
      hr = IDirectXVideoDecoderService_GetDecoderConfigurations(t.s.service, &mpeg2_slices, &desc, NULL, &n, &configs);
   if (SUCCEEDED(hr))
      hr = IDirectXVideoDecoderService_CreateSurface(t.s.service, desc.SampleWidth, desc.SampleHeight, POOL - 1, desc.Format,
                                                     D3DPOOL_DEFAULT, 0, DXVA2_VideoDecoderRenderTarget, t.pool, NULL);
   if (SUCCEEDED(hr) && n)
      hr = IDirectXVideoDecoderService_CreateVideoDecoder(t.s.service, &mpeg2_slices, &desc, configs, t.pool, POOL, &t.s.decoder);
   CHECK(SUCCEEDED(hr) && t.s.decoder, "decoder for %ux%u: %08lx, %u settings", desc.SampleWidth, desc.SampleHeight, hr, n);
   if (t.s.decoder) {
      int forward = 0, backward = 0, target = 0, next = 0, decoded = 0, held = -1;
      const double start = milliseconds();
      do {
         if (!v.p.second) {
            // The two references must survive.
            do
               next = (next + 1) % POOL;
            while (next == forward || next == backward);
            target = next;
            if (v.p.type != 3) {
               forward = backward;
               backward = target;
            }
         }
         // The second field of a P picture may refer to the first one.
         if (!decode_picture(&t, &v, target, v.p.second && v.p.type == 2 ? target : forward, backward))
            break;
         if (v.p.structure != FRAME && !v.p.second)
            continue;
         decoded++;
         if (v.p.type == 3)
            compare_frame(&t, target);
         else {
            if (held >= 0)
               compare_frame(&t, held);
            held = target;
         }
      } while ((!frames || decoded < frames) && next_picture(&v));
      // After a limited number of pictures, those that belong before the last one are missing.
      if (held >= 0 && !frames)
         compare_frame(&t, held);
      D3DLOCKED_RECT l;
      IDirect3DSurface9_LockRect(t.pool[target], &l, NULL, D3DLOCK_READONLY);
      IDirect3DSurface9_UnlockRect(t.pool[target]);
      const double time = milliseconds() - start;
      printf("%s: %ux%u, %d frames in %.0f ms, %.1f per second\n", file, desc.SampleWidth, desc.SampleHeight, decoded, time, decoded * 1e3 / time);
      if (t.reference) {
         const double mean = t.sum / (desc.SampleWidth * desc.SampleHeight * 1.5 * t.frame);
         printf("  mean square of the differences %.6f, largest %d\n", mean, t.off);
         CHECK(t.frame && !t.bad && mean < LARGEST_MEAN_SQUARE, "%d of %d frames differ", t.bad, t.frame);
      }
      IDirectXVideoDecoder_Release(t.s.decoder);
   }
   for (int i = 0; i < POOL; i++)
      if (t.pool[i])
         IDirect3DSurface9_Release(t.pool[i]);
   if (t.s.service)
      IDirectXVideoDecoderService_Release(t.s.service);
   if (t.reference)
      fclose(t.reference);
   CoTaskMemFree(configs);
   free(t.want);
   free(v.data);
   free(v.p.slices);
}

// ---- Processing ------------------------------------------------------------

struct color { int y, u, v; };

// Studio range to full range RGB
static DWORD to_rgb(struct color c, int hd)
{
   const double y = 1.164384 * (c.y - 16), u = c.u - 128, v = c.v - 128;
   const double r = hd ? y + 1.792741 * v : y + 1.596027 * v;
   const double g = hd ? y - 0.213249 * u - 0.532909 * v : y - 0.391762 * u - 0.812968 * v;
   const double b = hd ? y + 2.112402 * u : y + 2.017232 * u;
#define BYTE_OF(x) (DWORD)((x) < 0 ? 0 : (x) > 255 ? 255 : (x) + 0.5)
   return BYTE_OF(r) << 16 | BYTE_OF(g) << 8 | BYTE_OF(b);
}

static int distance(DWORD a, DWORD b)
{
   int most = 0;
   for (int s = 0; s < 24; s += 8)
      most = max(most, abs((int)(a >> s & 255) - (int)(b >> s & 255)));
   return most;
}

// A pixel of a locked surface. Both pixels of a pair and all four of a block get the same color.
static void put(D3DFORMAT f, const D3DLOCKED_RECT *l, int height, int x, int y, struct color c)
{
   BYTE *top = l->pBits, *row = top + y * l->Pitch;
   const int rows = (height + 15) & ~15, half = (rows / 2 + 15) & ~15;
   if (f == D3DFMT_YUY2) {
      row[x * 2] = c.y;
      row[x * 2 + 1] = x & 1 ? c.v : c.u;
   } else if (f == D3DFMT_UYVY) {
      row[x * 2 + 1] = c.y;
      row[x * 2] = x & 1 ? c.v : c.u;
   } else if (f == FOURCC_("AYUV")) {
      ((DWORD *)row)[x] = 0xff000000 | c.y << 16 | c.u << 8 | c.v;
   } else if (f == D3DFMT_X8R8G8B8) {
      ((DWORD *)row)[x] = to_rgb(c, 0);
   } else {
      row[x] = c.y;
      if (f == FOURCC_("NV12")) {
         BYTE *uv = top + (height + y / 2) * l->Pitch + (x & ~1);
         uv[0] = c.u;
         uv[1] = c.v;
      } else if (f == FOURCC_("YV12")) {
         BYTE *v = top + height * l->Pitch + y / 2 * (l->Pitch / 2) + x / 2;
         v[0] = c.v;
         v[l->Pitch / 2 * (height / 2)] = c.u;
      } else { // IMC3
         BYTE *v = top + (rows + y / 2) * l->Pitch + x / 2;
         v[0] = c.v;
         v[half * l->Pitch] = c.u;
      }
   }
}

enum { SQUARE = 48, COLUMNS = 6 };
static const struct color patches[] = {
   {16, 128, 128}, {235, 128, 128}, {126, 128, 128}, {81, 90, 240}, {145, 54, 34}, {41, 240, 110}, {210, 16, 146}, {170, 166, 16},
   {106, 202, 222}, {60, 128, 128}, {180, 100, 150}, {100, 150, 100}, {200, 120, 120}, {50, 140, 120}, {90, 110, 170}, {150, 160, 140},
   {30, 120, 134}, {220, 124, 130}, {128, 80, 128}, {128, 128, 80}, {128, 176, 128}, {128, 128, 176}, {70, 90, 90}, {190, 150, 150},
};

static struct color patch(int x, int y) { return patches[(y / SQUARE % 4) * COLUMNS + x / SQUARE % COLUMNS]; }

static IDirect3DSurface9 *render_target(int w, int h)
{
   IDirect3DSurface9 *rt = NULL;
   HRESULT hr = IDirect3DDevice9_CreateRenderTarget(device, w, h, D3DFMT_X8R8G8B8, D3DMULTISAMPLE_NONE, 0, TRUE, &rt, NULL);
   CHECK(SUCCEEDED(hr), "render target: %08lx", hr);
   return rt;
}

// Compares the middle of every patch
static void check_patches(IDirect3DSurface9 *rt, const RECT *to, int sw, int sh, int shift, const char *what, D3DFORMAT f)
{
   D3DLOCKED_RECT l;
   int bad = 0, worst = 0, all = 0;
   if (FAILED(IDirect3DSurface9_LockRect(rt, &l, NULL, D3DLOCK_READONLY)))
      return;
   for (int y = SQUARE / 2; y < sh; y += SQUARE)
      for (int x = SQUARE / 2; x < sw; x += SQUARE, all++) {
         const int tx = to->left + x * (to->right - to->left) / sw, ty = to->top + y * (to->bottom - to->top) / sh;
         const DWORD got = ((DWORD *)((BYTE *)l.pBits + ty * l.Pitch))[tx] & 0xffffff;
         const DWORD want = to_rgb(patch(x + shift, y), 0);
         const int d = distance(got, want);
         worst = max(worst, d);
         if (d > 3 && !bad++)
            printf("  %d,%d is %06lx instead of %06lx\n", x, y, got, want);
      }
   IDirect3DSurface9_UnlockRect(rt);
   CHECK(!bad, "%s %s: %d of %d patches", format_name(f), what, bad, all);
   if (!bad)
      printf("%s %s: right, within %d\n", format_name(f), what, worst);
}

static void test_processor(D3DFORMAT f)
{
   static const GUID progressive = {0x5a54a0c9, 0xc7ec, 0x4bd9, {0x8e, 0xde, 0xf3, 0xc7, 0x5d, 0xc4, 0x39, 0x3b}};
   static const GUID bob = {0x335aa36e, 0x7884, 0x43a4, {0x9c, 0x91, 0x7f, 0x87, 0xfa, 0xf3, 0xe3, 0x7e}};
   enum { W = 576, H = 384 };
   IDirectXVideoProcessorService *service = NULL;
   IDirect3DSurface9 *source = NULL, *rt = render_target(1024, 700);
   D3DLOCKED_RECT l;
   HRESULT hr = DXVA2CreateVideoService(device, &IID_IDirectXVideoProcessorService, (void **)&service);
   if (SUCCEEDED(hr))
      hr = IDirectXVideoProcessorService_CreateSurface(service, W, H, 0, f, D3DPOOL_DEFAULT, 0, DXVA2_VideoSoftwareRenderTarget, &source, NULL);
   CHECK(SUCCEEDED(hr) && rt, "%s surface: %08lx", format_name(f), hr);
   if (FAILED(hr) || !rt)
      return;
   // Same size, scaled, first and second field. RGB is never interlaced.
   for (int way = 0; way < (f == D3DFMT_X8R8G8B8 ? 2 : 4); way++) {
      const char *const names[] = {"progressive", "scaled", "first field", "second field"};
      const RECT tos[] = {{8, 10, 8 + W, 10 + H}, {0, 0, 1024, 700}, {8, 10, 8 + W, 10 + H}, {0, 0, 1024, 700}};
      const RECT all = {0, 0, W, H};
      DXVA2_VideoDesc desc = {W, H};
      DXVA2_VideoProcessBltParams p = {0};
      DXVA2_VideoSample sample = {0};
      IDirectXVideoProcessor *processor = NULL;
      hr = IDirect3DSurface9_LockRect(source, &l, NULL, 0);
      CHECK(SUCCEEDED(hr), "%s lock: %08lx", format_name(f), hr);
      if (FAILED(hr))
         break;
      // The fields are pictures that are moved by a patch. Rows of 4:2:0 color belong to fields, too.
      for (int y = 0; y < H; y++)
         for (int x = 0; x < W; x++) {
            const int planar = f == FOURCC_("NV12") || f == FOURCC_("YV12") || f == FOURCC_("IMC3");
            struct color c = patch(x + (way > 1 && (y & 1) ? SQUARE : 0), y);
            if (way > 1 && planar) {
               const struct color chroma = patch(x + (y >> 1 & 1 ? SQUARE : 0), y);
               c.u = chroma.u;
               c.v = chroma.v;
            }
            put(f, &l, H, x, y, c);
         }
      IDirect3DSurface9_UnlockRect(source);
      desc.Format = f;
      desc.SampleFormat.SampleFormat = way > 1 ? DXVA2_SampleFieldInterleavedEvenFirst : DXVA2_SampleProgressiveFrame;
      desc.InputSampleFreq.Numerator = 30;
      desc.OutputFrameFreq.Numerator = way > 1 ? 60 : 30;
      desc.InputSampleFreq.Denominator = desc.OutputFrameFreq.Denominator = 1;
      hr = IDirectXVideoProcessorService_CreateVideoProcessor(service, way > 1 ? &bob : &progressive, &desc, D3DFMT_X8R8G8B8, 1, &processor);
      CHECK(SUCCEEDED(hr), "%s processor: %08lx", format_name(f), hr);
      if (FAILED(hr))
         break;
      p.TargetFrame = 3000000 + (way == 3 ? 166667 : 0);
      p.TargetRect.right = 1024;
      p.TargetRect.bottom = 700;
      p.BackgroundColor.Y = 81 << 8; // Red
      p.BackgroundColor.Cb = 90 << 8;
      p.BackgroundColor.Cr = 240 << 8;
      p.BackgroundColor.Alpha = 0xffff;
      p.ProcAmpValues.Contrast.Value = p.ProcAmpValues.Saturation.Value = 1;
      p.Alpha.Value = 1;
      p.DestFormat.VideoTransferMatrix = DXVA2_VideoTransferMatrix_BT601;
      sample.Start = 3000000;
      sample.End = 3000000 + 333333;
      sample.SampleFormat = desc.SampleFormat;
      sample.SampleFormat.VideoTransferMatrix = DXVA2_VideoTransferMatrix_BT601;
      sample.SrcSurface = source;
      sample.SrcRect = all;
      sample.DstRect = tos[way];
      sample.PlanarAlpha.Value = 1;
      hr = IDirectXVideoProcessor_VideoProcessBlt(processor, rt, &p, &sample, 1, NULL);
      CHECK(SUCCEEDED(hr), "%s %s: %08lx", format_name(f), names[way], hr);
      check_patches(rt, &tos[way], W, H, way == 3 ? SQUARE : 0, names[way], f);
      if (!way && SUCCEEDED(IDirect3DSurface9_LockRect(rt, &l, NULL, D3DLOCK_READONLY))) {
         const DWORD got = ((DWORD *)((BYTE *)l.pBits + 600 * l.Pitch))[900] & 0xffffff, want = to_rgb((struct color){81, 90, 240}, 0);
         CHECK(distance(got, want) <= 3, "background is %06lx instead of %06lx", got, want);
         IDirect3DSurface9_UnlockRect(rt);
      }
      IDirectXVideoProcessor_Release(processor);
   }
   if (f != D3DFMT_X8R8G8B8 && f != FOURCC_("AYUV")) {
      IDirect3DSurface9 *plain = NULL;
      const RECT all = {0, 0, W, H}, to = {0, 0, 1024, 700};
      hr = IDirect3DDevice9_CreateOffscreenPlainSurface(device, W, H, f, D3DPOOL_DEFAULT, &plain, NULL);
      if (SUCCEEDED(hr))
         hr = IDirect3DSurface9_LockRect(plain, &l, NULL, 0);
      CHECK(SUCCEEDED(hr), "%s plain surface: %08lx", format_name(f), hr);
      if (SUCCEEDED(hr)) {
         for (int y = 0; y < H; y++)
            for (int x = 0; x < W; x++)
               put(f, &l, H, x, y, patch(x, y));
         IDirect3DSurface9_UnlockRect(plain);
         hr = IDirect3DDevice9_StretchRect(device, plain, &all, rt, &to, D3DTEXF_LINEAR);
         CHECK(SUCCEEDED(hr), "%s StretchRect: %08lx", format_name(f), hr);
         check_patches(rt, &to, W, H, 0, "StretchRect", f);
         // From one YUV surface to the other
         hr = IDirect3DDevice9_StretchRect(device, plain, NULL, source, NULL, D3DTEXF_NONE);
         CHECK(SUCCEEDED(hr), "%s copy: %08lx", format_name(f), hr);
         IDirect3DDevice9_StretchRect(device, source, &all, rt, &to, D3DTEXF_POINT);
         check_patches(rt, &to, W, H, 0, "copy", f);
         hr = IDirect3DDevice9_ColorFill(device, source, NULL, D3DCOLOR_AYUV(255, 81, 90, 240));
         if (SUCCEEDED(hr)) {
            IDirect3DDevice9_StretchRect(device, source, &all, rt, &to, D3DTEXF_POINT);
            if (SUCCEEDED(IDirect3DSurface9_LockRect(rt, &l, NULL, D3DLOCK_READONLY))) {
               const DWORD got = ((DWORD *)((BYTE *)l.pBits + 300 * l.Pitch))[300] & 0xffffff;
               CHECK(distance(got, to_rgb((struct color){81, 90, 240}, 0)) <= 3, "%s ColorFill gives %06lx", format_name(f), got);
               IDirect3DSurface9_UnlockRect(rt);
            }
         } else
            printf("%s ColorFill: %08lx\n", format_name(f), hr);
      }
      if (plain)
         IDirect3DSurface9_Release(plain);
   }
   IDirect3D9 *d3d = NULL;
   IDirect3DDevice9_GetDirect3D(device, &d3d);
   const int texture = d3d && SUCCEEDED(IDirect3D9_CheckDeviceFormat(d3d, 0, D3DDEVTYPE_HAL, D3DFMT_X8R8G8B8, 0, D3DRTYPE_TEXTURE, f));
   if (d3d)
      IDirect3D9_Release(d3d);
   if ((f == D3DFMT_YUY2 || f == D3DFMT_UYVY) && !texture)
      printf("%s texture: not offered\n", format_name(f));
   else if (f == D3DFMT_YUY2 || f == D3DFMT_UYVY) {
      IDirect3DTexture9 *t = NULL, *staging = NULL;
      const RECT to = {0, 0, W, H};
      hr = IDirect3DDevice9_CreateTexture(device, W, H, 1, 0, f, D3DPOOL_SYSTEMMEM, &staging, NULL);
      if (SUCCEEDED(hr))
         hr = IDirect3DDevice9_CreateTexture(device, W, H, 1, 0, f, D3DPOOL_DEFAULT, &t, NULL);
      if (SUCCEEDED(hr))
         hr = IDirect3DTexture9_LockRect(staging, 0, &l, NULL, 0);
      CHECK(SUCCEEDED(hr), "%s texture: %08lx", format_name(f), hr);
      if (SUCCEEDED(hr)) {
         const struct { float x, y, z, w, u, v; } quad[4] = {
            {-0.5f, -0.5f, 0, 1, 0, 0}, {W - 0.5f, -0.5f, 0, 1, 1, 0}, {-0.5f, H - 0.5f, 0, 1, 0, 1}, {W - 0.5f, H - 0.5f, 0, 1, 1, 1}};
         for (int y = 0; y < H; y++)
            for (int x = 0; x < W; x++)
               put(f, &l, H, x, y, patch(x, y));
         IDirect3DTexture9_UnlockRect(staging, 0);
         IDirect3DDevice9_UpdateTexture(device, (IDirect3DBaseTexture9 *)staging, (IDirect3DBaseTexture9 *)t);
         IDirect3DDevice9_SetRenderTarget(device, 0, rt);
         IDirect3DDevice9_SetTexture(device, 0, (IDirect3DBaseTexture9 *)t);
         IDirect3DDevice9_SetTextureStageState(device, 0, D3DTSS_COLOROP, D3DTOP_SELECTARG1);
         IDirect3DDevice9_SetTextureStageState(device, 0, D3DTSS_COLORARG1, D3DTA_TEXTURE);
         IDirect3DDevice9_SetRenderState(device, D3DRS_LIGHTING, FALSE);
         IDirect3DDevice9_SetRenderState(device, D3DRS_ZENABLE, FALSE);
         IDirect3DDevice9_SetFVF(device, D3DFVF_XYZRHW | D3DFVF_TEX1);
         IDirect3DDevice9_BeginScene(device);
         hr = IDirect3DDevice9_DrawPrimitiveUP(device, D3DPT_TRIANGLESTRIP, 2, quad, sizeof quad[0]);
         IDirect3DDevice9_EndScene(device);
         CHECK(SUCCEEDED(hr), "%s draw: %08lx", format_name(f), hr);
         check_patches(rt, &to, W, H, 0, "texture", f);
         IDirect3DDevice9_SetTexture(device, 0, NULL);
      }
      if (t)
         IDirect3DTexture9_Release(t);
      if (staging)
         IDirect3DTexture9_Release(staging);
   }
   IDirect3DSurface9_Release(source);
   IDirect3DSurface9_Release(rt);
   IDirectXVideoProcessorService_Release(service);
}

// Processors that write YUY2: patches at the same size and scaled, fields, another matrix, and noise that must
// come out as it went in.
static void test_yuy2_target(D3DFORMAT f)
{
   static const GUID progressive = {0x5a54a0c9, 0xc7ec, 0x4bd9, {0x8e, 0xde, 0xf3, 0xc7, 0x5d, 0xc4, 0x39, 0x3b}};
   static const GUID bob = {0x335aa36e, 0x7884, 0x43a4, {0x9c, 0x91, 0x7f, 0x87, 0xfa, 0xf3, 0xe3, 0x7e}};
   static const char *const names[] = {"same size", "scaled", "second field", "to BT.709", "noise"};
   enum { W = 576, H = 384, TW = 800, TH = 600 };
   IDirectXVideoProcessorService *service = NULL;
   IDirect3DSurface9 *source = NULL, *target = NULL;
   D3DLOCKED_RECT l, m;
   HRESULT hr = DXVA2CreateVideoService(device, &IID_IDirectXVideoProcessorService, (void **)&service);
   if (SUCCEEDED(hr))
      hr = IDirectXVideoProcessorService_CreateSurface(service, W, H, 0, f, D3DPOOL_DEFAULT, 0, DXVA2_VideoSoftwareRenderTarget, &source, NULL);
   if (SUCCEEDED(hr))
      hr = IDirectXVideoProcessorService_CreateSurface(service, TW, TH, 0, D3DFMT_YUY2, D3DPOOL_DEFAULT, 0,
                                                       DXVA2_VideoProcessorRenderTarget, &target, NULL);
   CHECK(SUCCEEDED(hr), "%s to YUY2, surfaces: %08lx", format_name(f), hr);
   for (int way = 0; way < 5 && SUCCEEDED(hr); way++) {
      const RECT all = {0, 0, W, H}, scaled = {0, 0, TW, TH}, to = way == 1 ? scaled : all;
      const int fields = way == 2, noise = way == 4;
      DXVA2_VideoDesc desc = {W, H};
      DXVA2_VideoProcessBltParams p = {0};
      DXVA2_VideoSample sample = {0};
      IDirectXVideoProcessor *processor = NULL;
      if ((fields && f == D3DFMT_X8R8G8B8) || (noise && f != D3DFMT_YUY2 && f != D3DFMT_UYVY))
         continue;
      if (FAILED(IDirect3DSurface9_LockRect(source, &l, NULL, 0)))
         break;
      srand(1);
      for (int y = 0; y < H; y++)
         for (int x = 0; x < W; x++)
            if (noise)
               ((WORD *)((BYTE *)l.pBits + y * l.Pitch))[x] = (16 + rand() % 220) | (16 + rand() % 220) << 8;
            else
               put(f, &l, H, x, y, patch(x + (fields && (y >> (f == D3DFMT_YUY2 || f == D3DFMT_UYVY || f == FOURCC_("AYUV") ? 0 : 1) & 1) ? SQUARE : 0), y));
      // Rows of the planar formats belong to the other field than those of their color, so only color is tested there.
      IDirect3DSurface9_UnlockRect(source);
      desc.Format = f;
      desc.SampleFormat.SampleFormat = fields ? DXVA2_SampleFieldInterleavedEvenFirst : DXVA2_SampleProgressiveFrame;
      desc.InputSampleFreq.Numerator = 30;
      desc.OutputFrameFreq.Numerator = fields ? 60 : 30;
      desc.InputSampleFreq.Denominator = desc.OutputFrameFreq.Denominator = 1;
      hr = IDirectXVideoProcessorService_CreateVideoProcessor(service, fields ? &bob : &progressive, &desc, D3DFMT_YUY2, 1, &processor);
      CHECK(SUCCEEDED(hr), "%s to YUY2, processor: %08lx", format_name(f), hr);
      if (FAILED(hr))
         break;
      p.TargetFrame = 3000000 + (fields ? 166667 : 0);
      p.TargetRect = scaled;
      p.BackgroundColor.Y = 81 << 8;
      p.BackgroundColor.Cb = 90 << 8;
      p.BackgroundColor.Cr = 240 << 8;
      p.BackgroundColor.Alpha = 0xffff;
      p.ProcAmpValues.Contrast.Value = p.ProcAmpValues.Saturation.Value = 1;
      p.Alpha.Value = 1;
      p.DestFormat.VideoTransferMatrix = way == 3 ? DXVA2_VideoTransferMatrix_BT709 : DXVA2_VideoTransferMatrix_BT601;
      sample.Start = 3000000;
      sample.End = 3000000 + 333333;
      sample.SampleFormat = desc.SampleFormat;
      sample.SampleFormat.VideoTransferMatrix = DXVA2_VideoTransferMatrix_BT601;
      sample.SrcSurface = source;
      sample.SrcRect = all;
      sample.DstRect = to;
      sample.PlanarAlpha.Value = 1;
      hr = IDirectXVideoProcessor_VideoProcessBlt(processor, target, &p, &sample, 1, NULL);
      CHECK(SUCCEEDED(hr), "%s to YUY2, %s: %08lx", format_name(f), names[way], hr);
      IDirectXVideoProcessor_Release(processor);
      if (FAILED(hr) || FAILED(hr = IDirect3DSurface9_LockRect(target, &l, NULL, D3DLOCK_READONLY)))
         break;
      int bad = 0, worst = 0, count = 0;
#define TARGET(x, y) ((const BYTE *)l.pBits + (y) * l.Pitch + ((x) & ~1) * 2)
      if (noise && SUCCEEDED(IDirect3DSurface9_LockRect(source, &m, NULL, D3DLOCK_READONLY))) {
         for (int y = 0; y < H; y++)
            for (int b = 0; b < W * 2; b++, count++) {
               const int want = ((const BYTE *)m.pBits)[y * m.Pitch + (f == D3DFMT_UYVY ? b ^ 1 : b)];
               const int d = abs(((const BYTE *)l.pBits)[y * l.Pitch + b] - want);
               worst = max(worst, d);
               bad += d > 1;
            }
         IDirect3DSurface9_UnlockRect(source);
      } else
         for (int y = SQUARE / 2; y < H; y += SQUARE)
            for (int x = SQUARE / 2; x < W; x += SQUARE, count++) {
               const int tx = x * to.right / W, ty = y * to.bottom / H;
               const BYTE *g = TARGET(tx, ty);
               const struct color got = {g[(tx & 1) * 2], g[1], g[3]}, c = patch(x + (fields ? SQUARE : 0), y);
               // Colors that RGB cannot hold are cut off in both, so what counts is how they look.
               const int planar = f != D3DFMT_YUY2 && f != D3DFMT_UYVY && f != FOURCC_("AYUV") && f != D3DFMT_X8R8G8B8;
               int d = distance(to_rgb(got, way == 3), to_rgb(c, 0));
               if (f != D3DFMT_X8R8G8B8 && way != 3)
                  d = max(max(abs(got.u - c.u), abs(got.v - c.v)), planar && fields ? 0 : abs(got.y - c.y));
               worst = max(worst, d);
               if (d > (way == 3 || f == D3DFMT_X8R8G8B8 ? 4 : 1) && !bad++)
                  printf("  %d,%d is %d %d %d instead of %d %d %d\n", x, y, got.y, got.u, got.v, c.y, c.u, c.v);
            }
      CHECK(!bad, "%s to YUY2, %s: %d of %d wrong", format_name(f), names[way], bad, count);
      if (!bad)
         printf("%s to YUY2, %s: right, within %d\n", format_name(f), names[way], worst);
      if (way != 1 && way != 3) {
         const BYTE *g = TARGET(700, 500);
         CHECK(abs(g[0] - 81) <= 1 && abs(g[1] - 90) <= 1 && abs(g[2] - 81) <= 1 && abs(g[3] - 240) <= 1,
               "%s to YUY2, background is %d %d %d %d", format_name(f), g[0], g[1], g[2], g[3]);
      }
#undef TARGET
      IDirect3DSurface9_UnlockRect(target);
   }
   if (source)
      IDirect3DSurface9_Release(source);
   if (target)
      IDirect3DSurface9_Release(target);
   if (service)
      IDirectXVideoProcessorService_Release(service);
}

// ---- Adaptive deinterlacing ----

// The upper half has columns that move with every field, the lower half stands still and has other
// brightness in every row. A frame of this at one time is what each field should become.
static struct color scene(int x, int y, int height, int time)
{
   const int moving = y < height / 2, column = (moving ? x + time * 8 : x) / 16;
   unsigned r = column * 2654435761u;
   struct color c = {40 + (r >> 13 & 3) * 48, 80 + (r >> 17 & 1) * 96, 80 + (r >> 21 & 1) * 96};
   if (!moving) {
      r = (x / 2 * 73856093u ^ y * 19349663u) * 2654435761u;
      c.y = 40 + (r >> 13 & 3) * 48;
   }
   return c;
}

// Rows of the first field are from this time, the others from the next one
static int paint_scene(IDirect3DSurface9 *surface, D3DFORMAT f, int w, int h, int time, int fields, int noise)
{
   D3DLOCKED_RECT l;
   if (FAILED(IDirect3DSurface9_LockRect(surface, &l, NULL, 0)))
      return 0;
   const int planar = f == FOURCC_("NV12") || f == FOURCC_("YV12") || f == FOURCC_("IMC3");
   for (int y = 0; y < h; y++)
      for (int x = 0; x < w; x++) {
         struct color c = scene(x, y, h, time + (fields && (y & 1)));
         if (planar) {
            const struct color row = scene(x, y, h, time + (fields && (y >> 1 & 1)));
            c.u = row.u;
            c.v = row.v;
         }
         if (noise)
            c.y += rand() % 3 - 1;
         put(f, &l, h, x, y, c);
      }
   IDirect3DSurface9_UnlockRect(surface);
   return 1;
}

enum { FRAME_TIME = 333333 };

// Shows the last picture. The levels are those of the filters, from 0 to 100.
static void run_filters(IDirectXVideoProcessor *processor, IDirect3DSurface9 *rt, IDirect3DSurface9 **pictures, int count,
                        int w, int h, const RECT *to, int format, int second, LONGLONG start, int noise, int sharpness)
{
   DXVA2_VideoProcessBltParams p = {0};
   DXVA2_VideoSample samples[2] = {{0}};
   const RECT all = {0, 0, w, h};
   p.TargetFrame = start + (second ? 166667 : 0);
   p.TargetRect = *to;
   p.BackgroundColor.Y = 16 << 8;
   p.BackgroundColor.Cb = p.BackgroundColor.Cr = 128 << 8;
   p.BackgroundColor.Alpha = 0xffff;
   p.ProcAmpValues.Contrast.Value = p.ProcAmpValues.Saturation.Value = 1;
   p.Alpha.Value = 1;
   p.NoiseFilterLuma.Level.Value = noise;
   p.DetailFilterLuma.Level.Value = sharpness;
   for (int i = 0; i < count; i++) {
      samples[i].Start = start - (count - 1 - i) * FRAME_TIME;
      samples[i].End = samples[i].Start + FRAME_TIME;
      samples[i].SampleFormat.SampleFormat = format;
      samples[i].SrcSurface = pictures[i];
      samples[i].SrcRect = all;
      samples[i].DstRect = *to;
      samples[i].PlanarAlpha.Value = 1;
   }
   const HRESULT hr = IDirectXVideoProcessor_VideoProcessBlt(processor, rt, &p, samples, count, NULL);
   CHECK(SUCCEEDED(hr), "VideoProcessBlt of %d pictures: %08lx", count, hr);
}

static void run_processor(IDirectXVideoProcessor *processor, IDirect3DSurface9 *rt, IDirect3DSurface9 **pictures, int count,
                          int w, int h, const RECT *to, int format, int second)
{
   run_filters(processor, rt, pictures, count, w, h, to, format, second, 3000000, 0, 0);
}

// Pixels of the two halves that differ from the real picture, without the rows where they meet
static void count_wrong(IDirect3DSurface9 *got, IDirect3DSurface9 *want, const RECT *to, int wrong[2], int *worst)
{
   D3DLOCKED_RECT a, b;
   wrong[0] = wrong[1] = *worst = 0;
   if (FAILED(IDirect3DSurface9_LockRect(got, &a, NULL, D3DLOCK_READONLY)))
      return;
   if (SUCCEEDED(IDirect3DSurface9_LockRect(want, &b, NULL, D3DLOCK_READONLY))) {
      for (int y = to->top + 4; y < to->bottom - 4; y++) {
         if (abs(y - to->bottom / 2) < 8)
            continue;
         for (int x = to->left; x < to->right; x++) {
            const int d = distance(((DWORD *)((BYTE *)a.pBits + y * a.Pitch))[x], ((DWORD *)((BYTE *)b.pBits + y * b.Pitch))[x]);
            *worst = max(*worst, d);
            wrong[y > to->bottom / 2] += d > 6;
         }
      }
      IDirect3DSurface9_UnlockRect(want);
   }
   IDirect3DSurface9_UnlockRect(got);
}

static void test_deinterlacer(D3DFORMAT f, int w, int h, int speed)
{
   static const GUID progressive = {0x5a54a0c9, 0xc7ec, 0x4bd9, {0x8e, 0xde, 0xf3, 0xc7, 0x5d, 0xc4, 0x39, 0x3b}};
   static const GUID bob = {0x335aa36e, 0x7884, 0x43a4, {0x9c, 0x91, 0x7f, 0x87, 0xfa, 0xf3, 0xe3, 0x7e}};
   IDirectXVideoProcessorService *service = NULL;
   IDirectXVideoProcessor *processors[3] = {NULL}; // Adaptive, bob, progressive
   IDirect3DSurface9 *pictures[3] = {NULL}, *rt = render_target(1280, 720), *want = render_target(1280, 720);
   GUID *guids = NULL, adaptive = {0};
   UINT count = 0;
   DXVA2_VideoDesc desc = {w, h};
   DXVA2_VideoProcessorCaps caps = {0};
   HRESULT hr = DXVA2CreateVideoService(device, &IID_IDirectXVideoProcessorService, (void **)&service);
   if (SUCCEEDED(hr))
      hr = IDirectXVideoProcessorService_CreateSurface(service, w, h, 2, f, D3DPOOL_DEFAULT, 0, DXVA2_VideoSoftwareRenderTarget, pictures, NULL);
   CHECK(SUCCEEDED(hr), "%s surfaces %dx%d: %08lx", format_name(f), w, h, hr);
   if (FAILED(hr) || !rt || !want)
      return;
   desc.Format = f;
   desc.SampleFormat.SampleFormat = DXVA2_SampleFieldInterleavedEvenFirst;
   desc.InputSampleFreq.Numerator = 30;
   desc.OutputFrameFreq.Numerator = 60;
   desc.InputSampleFreq.Denominator = desc.OutputFrameFreq.Denominator = 1;
   IDirectXVideoProcessorService_GetVideoProcessorDeviceGuids(service, &desc, &count, &guids);
   for (UINT i = 0; i < count && !caps.NumBackwardRefSamples; i++) {
      adaptive = guids[i];
      IDirectXVideoProcessorService_GetVideoProcessorCaps(service, &adaptive, &desc, D3DFMT_X8R8G8B8, &caps);
   }
   CoTaskMemFree(guids);
   if (w > 768 || h > 576)
      printf("%s %dx%d: %s adaptive processor\n", format_name(f), w, h, caps.NumBackwardRefSamples ? "has an" : "no");
   else
      CHECK(caps.NumBackwardRefSamples == 1 && caps.DeinterlaceTechnology & 0x60, "%s %dx%d: no adaptive processor", format_name(f), w, h);
   const GUID *ids[3] = {&adaptive, &bob, &progressive};
   for (int i = caps.NumBackwardRefSamples ? 0 : 1; i < 3; i++) {
      hr = IDirectXVideoProcessorService_CreateVideoProcessor(service, ids[i], &desc, D3DFMT_X8R8G8B8, 0, &processors[i]);
      CHECK(SUCCEEDED(hr), "%s processor %d: %08lx", format_name(f), i, hr);
   }
   if (processors[0] && processors[1] && processors[2] && !speed) {
      for (int way = 0; way < 8; way++) { // Second field, scaled, with noise
         const int second = way & 1, noise = way & 4;
         const RECT to = {0, 0, way & 2 ? 1280 : w, way & 2 ? 720 : h};
         int adapted[2], bobbed[2], worst, unused;
         paint_scene(pictures[0], f, w, h, 10, 1, noise);
         paint_scene(pictures[1], f, w, h, 12, 1, noise);
         paint_scene(pictures[2], f, w, h, 12 + second, 0, 0);
         run_processor(processors[2], want, &pictures[2], 1, w, h, &to, DXVA2_SampleProgressiveFrame, 0);
         run_processor(processors[1], rt, &pictures[1], 1, w, h, &to, DXVA2_SampleFieldInterleavedEvenFirst, second);
         count_wrong(rt, want, &to, bobbed, &unused);
         run_processor(processors[0], rt, pictures, 2, w, h, &to, DXVA2_SampleFieldInterleavedEvenFirst, second);
         count_wrong(rt, want, &to, adapted, &worst);
         CHECK(!adapted[0] && !adapted[1], "%s %s field%s%s: %d moving and %d still pixels are wrong, by up to %d", format_name(f),
               second ? "second" : "first", way & 2 ? " scaled" : "", noise ? " with noise" : "", adapted[0], adapted[1], worst);
         CHECK(bobbed[1] > 1000, "%s: the simple processor is as good, so this test shows nothing", format_name(f));
         if (!way)
            printf("%s: still pixels wrong with the simple processor %d, with the adaptive one %d\n", format_name(f), bobbed[1], adapted[1]);
         // Without the picture before it is the simple processor
         if (way < 2) {
            run_processor(processors[1], want, &pictures[1], 1, w, h, &to, DXVA2_SampleFieldInterleavedEvenFirst, second);
            run_processor(processors[0], rt, &pictures[1], 1, w, h, &to, DXVA2_SampleFieldInterleavedEvenFirst, second);
            count_wrong(rt, want, &to, adapted, &worst);
            CHECK(!adapted[0] && !adapted[1], "%s: the first picture of a film differs", format_name(f));
         }
      }
   }
   if (processors[0] && processors[1] && speed) {
      const RECT to = {0, 0, 1280, 720};
      double ms[2];
      paint_scene(pictures[0], f, w, h, 10, 1, 0);
      paint_scene(pictures[1], f, w, h, 12, 1, 0);
      for (int way = 0; way < 2; way++) {
         enum { TIMES = 300 };
         D3DLOCKED_RECT l;
         double start = 0;
         for (int i = -10; i < TIMES; i++) {
            if (!i) {
               IDirect3DSurface9_LockRect(rt, &l, NULL, D3DLOCK_READONLY);
               IDirect3DSurface9_UnlockRect(rt);
               start = milliseconds();
            }
            run_filters(processors[way], rt, way ? pictures + 1 : pictures, way ? 1 : 2, w, h, &to, DXVA2_SampleFieldInterleavedEvenFirst, i & 1,
                        3000000 + (i + 10) / 2 * (LONGLONG)FRAME_TIME, 0, 0);
         }
         IDirect3DSurface9_LockRect(rt, &l, NULL, D3DLOCK_READONLY);
         IDirect3DSurface9_UnlockRect(rt);
         ms[way] = (milliseconds() - start) / TIMES;
      }
      printf("%s %dx%d to 1280x720: %.2f ms for a field, simple %.2f ms\n", format_name(f), w, h, ms[0], ms[1]);
   }
   for (int i = 0; i < 3; i++) {
      if (processors[i])
         IDirectXVideoProcessor_Release(processors[i]);
      IDirect3DSurface9_Release(pictures[i]);
   }
   IDirect3DSurface9_Release(rt);
   IDirect3DSurface9_Release(want);
   IDirectXVideoProcessorService_Release(service);
}

// ---- Film in interlaced video ----

enum pulldown { NO_FILM, PULLDOWN_32, PULLDOWN_22, PULLDOWN_22_CROSSED, FILM_THEN_VIDEO };
static const char *const pulldown_names[] = {"no film", "3:2", "2:2", "2:2 across frames", "3:2, then no film"};
enum { FILM_FRAMES = 45, FILM_LEARNT = 20, FILM_END = 30 };

// The picture of the film that a field shows. Fields count from the beginning in the order of the screen.
static int film_picture(enum pulldown p, int field)
{
   if (p == FILM_THEN_VIDEO)
      p = field < FILM_END * 2 ? PULLDOWN_32 : NO_FILM;
   return p == PULLDOWN_32 ? field * 2 / 5 : p == PULLDOWN_22 ? field / 2 : p == PULLDOWN_22_CROSSED ? (field + 1) / 2 : field;
}

// The even rows are the first field.
static void paint_fields(IDirect3DSurface9 *surface, D3DFORMAT f, int w, int h, int first, int second, int noise)
{
   D3DLOCKED_RECT l;
   if (FAILED(IDirect3DSurface9_LockRect(surface, &l, NULL, 0)))
      return;
   const int planar = f == FOURCC_("NV12") || f == FOURCC_("YV12") || f == FOURCC_("IMC3");
   for (int y = 0; y < h; y++)
      for (int x = 0; x < w; x++) {
         struct color c = scene(x, y, h, y & 1 ? second : first);
         if (planar) {
            const struct color row = scene(x, y, h, y >> 1 & 1 ? second : first);
            c.u = row.u;
            c.v = row.v;
         }
         if (noise)
            c.y += rand() % 3 - 1;
         put(f, &l, h, x, y, c);
      }
   IDirect3DSurface9_UnlockRect(surface);
}

static void test_film(D3DFORMAT f, enum pulldown kind, int noise)
{
   static const GUID progressive = {0x5a54a0c9, 0xc7ec, 0x4bd9, {0x8e, 0xde, 0xf3, 0xc7, 0x5d, 0xc4, 0x39, 0x3b}};
   enum { W = 720, H = 480 };
   const RECT to = {0, 0, W, H};
   IDirectXVideoProcessorService *service = NULL;
   IDirectXVideoProcessor *adaptive = NULL, *plain = NULL;
   IDirect3DSurface9 *pictures[3] = {NULL}, *rt = render_target(W, H), *want = render_target(W, H);
   GUID *guids = NULL;
   UINT count = 0;
   DXVA2_VideoDesc desc = {W, H};
   DXVA2_VideoProcessorCaps caps = {0};
   HRESULT hr = DXVA2CreateVideoService(device, &IID_IDirectXVideoProcessorService, (void **)&service);
   if (SUCCEEDED(hr))
      hr = IDirectXVideoProcessorService_CreateSurface(service, W, H, 2, f, D3DPOOL_DEFAULT, 0, DXVA2_VideoSoftwareRenderTarget, pictures, NULL);
   CHECK(SUCCEEDED(hr) && rt && want, "%s surfaces: %08lx", format_name(f), hr);
   if (FAILED(hr) || !rt || !want)
      return;
   desc.Format = f;
   desc.SampleFormat.SampleFormat = DXVA2_SampleFieldInterleavedEvenFirst;
   desc.InputSampleFreq.Numerator = 30;
   desc.OutputFrameFreq.Numerator = 60;
   desc.InputSampleFreq.Denominator = desc.OutputFrameFreq.Denominator = 1;
   IDirectXVideoProcessorService_GetVideoProcessorDeviceGuids(service, &desc, &count, &guids);
   for (UINT i = 0; i < count && !adaptive; i++) {
      IDirectXVideoProcessorService_GetVideoProcessorCaps(service, &guids[i], &desc, D3DFMT_X8R8G8B8, &caps);
      if (caps.DeinterlaceTechnology & DXVA2_DeinterlaceTech_InverseTelecine)
         IDirectXVideoProcessorService_CreateVideoProcessor(service, &guids[i], &desc, D3DFMT_X8R8G8B8, 0, &adaptive);
   }
   CoTaskMemFree(guids);
   IDirectXVideoProcessorService_CreateVideoProcessor(service, &progressive, &desc, D3DFMT_X8R8G8B8, 0, &plain);
   if (!adaptive)
      printf("%s: this driver does not look for film\n", format_name(f));
   if (adaptive && plain) {
      int bad = 0, late = 0, checked = 0, last = -1, length = 0, runs = 0, uneven = 0, before = 0;
      for (int n = 0; n < FILM_FRAMES; n++) {
         IDirect3DSurface9 *const pair[2] = {pictures[(n + 1) & 1], pictures[n & 1]};
         paint_fields(pair[1], f, W, H, film_picture(kind, 2 * n) * 2, film_picture(kind, 2 * n + 1) * 2, noise);
         for (int second = 0; second < 2 && n; second++) {
            const int shown = film_picture(kind, 2 * n + second);
            int found = -1, wrong[2], worst;
            run_filters(adaptive, rt, (IDirect3DSurface9 **)pair, 2, W, H, &to, DXVA2_SampleFieldInterleavedEvenFirst, second, 3000000 + n * (LONGLONG)FRAME_TIME, 0, 0);
            if (n < FILM_LEARNT)
               continue;
            // A film may be one picture late, because the rest of a new one may only come with the next field.
            const int film = kind != NO_FILM && !(kind == FILM_THEN_VIDEO && n >= FILM_END);
            for (int k = shown; k >= shown - film && found < 0; k--) {
               paint_scene(pictures[2], f, W, H, k * 2, 0, 0);
               run_processor(plain, want, &pictures[2], 1, W, H, &to, DXVA2_SampleProgressiveFrame, 0);
               count_wrong(rt, want, &to, wrong, &worst);
               if (!wrong[0] && !wrong[1])
                  found = k;
            }
            checked++;
            if (found < 0) {
               if (kind == FILM_THEN_VIDEO && n >= FILM_END)
                  late = max(late, n - FILM_END + 1);
               else
                  bad++;
            }
            if (!film)
               continue;
            if (found == last)
               length++;
            else {
               // The first and the last one may be cut off.
               if (runs > 1 && (kind == PULLDOWN_32 || kind == FILM_THEN_VIDEO ? length + before != 5 && runs > 2 : length != 2))
                  uneven++;
               uneven += last >= 0 && found != last + 1;
               before = length;
               length = 1;
               runs++;
               last = found;
            }
         }
      }
      CHECK(!bad, "%s, %s%s: %d of %d fields are wrong", format_name(f), pulldown_names[kind], noise ? " with noise" : "", bad, checked);
      CHECK(!uneven, "%s, %s%s: pictures stay on the screen for the wrong time, %d", format_name(f), pulldown_names[kind], noise ? " with noise" : "", uneven);
      if (kind == FILM_THEN_VIDEO)
         CHECK(late <= 5, "%s: it takes %d frames to notice the end of the film", format_name(f), late);
      printf("%s, %s%s: %d fields, %d wrong, %d frames late\n", format_name(f), pulldown_names[kind], noise ? " with noise" : "", checked, bad, late);
   }
   if (adaptive)
      IDirectXVideoProcessor_Release(adaptive);
   if (plain)
      IDirectXVideoProcessor_Release(plain);
   for (int i = 0; i < 3; i++)
      IDirect3DSurface9_Release(pictures[i]);
   IDirect3DSurface9_Release(rt);
   IDirect3DSurface9_Release(want);
   IDirectXVideoProcessorService_Release(service);
}

// ---- Filters ----

// Even areas with noise, and an edge between a dark and a bright one. Green shows brightness without color.
static void test_filters(D3DFORMAT f)
{
   static const GUID progressive = {0x5a54a0c9, 0xc7ec, 0x4bd9, {0x8e, 0xde, 0xf3, 0xc7, 0x5d, 0xc4, 0x39, 0x3b}};
   enum { W = 128, H = 64, EDGE = 64, DARK = 60, BRIGHT = 180, NOISE = 5 };
   const RECT to = {0, 0, W, H};
   IDirectXVideoProcessorService *service = NULL;
   IDirectXVideoProcessor *processor = NULL;
   IDirect3DSurface9 *picture = NULL, *rt = render_target(W, H);
   DXVA2_VideoDesc desc = {W, H};
   DXVA2_VideoProcessorCaps caps = {0};
   D3DLOCKED_RECT l;
   HRESULT hr = DXVA2CreateVideoService(device, &IID_IDirectXVideoProcessorService, (void **)&service);
   if (SUCCEEDED(hr))
      hr = IDirectXVideoProcessorService_CreateSurface(service, W, H, 0, f, D3DPOOL_DEFAULT, 0, DXVA2_VideoSoftwareRenderTarget, &picture, NULL);
   CHECK(SUCCEEDED(hr) && rt, "%s surface: %08lx", format_name(f), hr);
   if (FAILED(hr) || !rt)
      return;
   desc.Format = f;
   desc.SampleFormat.SampleFormat = DXVA2_SampleProgressiveFrame;
   IDirectXVideoProcessorService_GetVideoProcessorCaps(service, &progressive, &desc, D3DFMT_X8R8G8B8, &caps);
   hr = IDirectXVideoProcessorService_CreateVideoProcessor(service, &progressive, &desc, D3DFMT_X8R8G8B8, 0, &processor);
   CHECK(SUCCEEDED(hr), "%s processor: %08lx", format_name(f), hr);
   if (!caps.NoiseFilterTechnology && !caps.DetailFilterTechnology)
      printf("%s: this driver has no filters\n", format_name(f));
   else if (processor) {
      static const int levels[][2] = {{0, 0}, {50, 0}, {100, 0}, {0, 50}, {0, 100}, {100, 100}};
      double spread[ARRAYSIZE(levels)], step[ARRAYSIZE(levels)], mean[ARRAYSIZE(levels)];
      for (int i = DXVA2_NoiseFilterLumaLevel; i <= DXVA2_DetailFilterChromaRadius; i++) {
         DXVA2_ValueRange r = {{{{0}}}};
         hr = IDirectXVideoProcessorService_GetFilterPropertyRange(service, &progressive, &desc, D3DFMT_X8R8G8B8, i, &r);
         const int level = i == DXVA2_NoiseFilterLumaLevel || i == DXVA2_DetailFilterLumaLevel;
         CHECK(SUCCEEDED(hr) && r.MinValue.Value == 0 && r.MaxValue.Value == (level ? 100 : 0) && r.DefaultValue.Value == 0,
               "%s: range of filter setting %d: %08lx, %d to %d", format_name(f), i, hr, r.MinValue.Value, r.MaxValue.Value);
      }
      srand(1);
      if (SUCCEEDED(IDirect3DSurface9_LockRect(picture, &l, NULL, 0))) {
         for (int y = 0; y < H; y++)
            for (int x = 0; x < W; x++)
               put(f, &l, H, x, y, (struct color){(x < EDGE ? DARK : BRIGHT) + rand() % (2 * NOISE + 1) - NOISE, 128, 128});
         IDirect3DSurface9_UnlockRect(picture);
      }
      for (unsigned i = 0; i < ARRAYSIZE(levels); i++) {
         double sum = 0, squares = 0, sides[2] = {0};
         int n = 0;
         run_filters(processor, rt, &picture, 1, W, H, &to, DXVA2_SampleProgressiveFrame, 0, 3000000, levels[i][0], levels[i][1]);
         if (FAILED(IDirect3DSurface9_LockRect(rt, &l, NULL, D3DLOCK_READONLY)))
            break;
         for (int y = 4; y < H - 4; y++) {
            const DWORD *row = (const DWORD *)((const BYTE *)l.pBits + y * l.Pitch);
            for (int x = 4; x < EDGE - 4; x++, n++) {
               const double v = row[x] >> 8 & 255;
               sum += v;
               squares += v * v;
            }
            for (int side = 0; side < 2; side++)
               sides[side] += row[EDGE - 1 + side] >> 8 & 255;
         }
         IDirect3DSurface9_UnlockRect(rt);
         mean[i] = sum / n;
         spread[i] = sqrt(squares / n - mean[i] * mean[i]);
         step[i] = (sides[1] - sides[0]) / (H - 8);
         printf("%s, noise reduction %3d, sharpness %3d: mean %.2f, noise %.2f, edge %.1f\n", format_name(f), levels[i][0], levels[i][1], mean[i], spread[i], step[i]);
         CHECK(fabs(mean[i] - mean[0]) < 1, "%s: a filter changes the brightness", format_name(f));
      }
      CHECK(spread[1] < spread[0] * .85 && spread[2] < spread[1] && spread[2] < spread[0] * .6, "%s: the noise stays", format_name(f));
      CHECK(fabs(step[2] - step[0]) < 3, "%s: the noise reduction blurs edges", format_name(f));
      CHECK(step[3] > step[0] + 5 && step[4] > step[3] + 5, "%s: the edge does not get sharper", format_name(f));
      CHECK(step[4] < step[0] + 80, "%s: too sharp", format_name(f));
   }
   if (processor)
      IDirectXVideoProcessor_Release(processor);
   IDirect3DSurface9_Release(picture);
   IDirect3DSurface9_Release(rt);
   IDirectXVideoProcessorService_Release(service);
}

// What the filters cost for a large video
static void time_filters(int w, int h)
{
   static const GUID progressive = {0x5a54a0c9, 0xc7ec, 0x4bd9, {0x8e, 0xde, 0xf3, 0xc7, 0x5d, 0xc4, 0x39, 0x3b}};
   enum { TIMES = 200 };
   const RECT to = {0, 0, w, h};
   IDirectXVideoProcessorService *service = NULL;
   IDirectXVideoProcessor *processor = NULL;
   IDirect3DSurface9 *picture = NULL, *rt = render_target(w, h);
   DXVA2_VideoDesc desc = {w, h};
   double ms[2] = {0};
   desc.Format = FOURCC_("NV12");
   desc.SampleFormat.SampleFormat = DXVA2_SampleProgressiveFrame;
   if (rt && SUCCEEDED(DXVA2CreateVideoService(device, &IID_IDirectXVideoProcessorService, (void **)&service)) &&
       SUCCEEDED(IDirectXVideoProcessorService_CreateSurface(service, w, h, 0, desc.Format, D3DPOOL_DEFAULT, 0, DXVA2_VideoSoftwareRenderTarget, &picture, NULL)) &&
       SUCCEEDED(IDirectXVideoProcessorService_CreateVideoProcessor(service, &progressive, &desc, D3DFMT_X8R8G8B8, 0, &processor))) {
      paint_scene(picture, desc.Format, w, h, 10, 0, 0);
      for (int way = 0; way < 2; way++) {
         D3DLOCKED_RECT l;
         double start = 0;
         for (int i = -10; i <= TIMES; i++) {
            if (!i || i == TIMES) {
               IDirect3DSurface9_LockRect(rt, &l, NULL, D3DLOCK_READONLY);
               IDirect3DSurface9_UnlockRect(rt);
               ms[way] = (milliseconds() - start) / TIMES;
               start = milliseconds();
            }
            run_filters(processor, rt, &picture, 1, w, h, &to, DXVA2_SampleProgressiveFrame, 0, 3000000, way * 50, way * 50);
         }
      }
      printf("%dx%d: %.2f ms for a picture, with both filters %.2f ms\n", w, h, ms[0], ms[1]);
   }
   if (processor)
      IDirectXVideoProcessor_Release(processor);
   if (picture)
      IDirect3DSurface9_Release(picture);
   if (rt)
      IDirect3DSurface9_Release(rt);
   if (service)
      IDirectXVideoProcessorService_Release(service);
}

// Subtitles over a picture, as the video renderers do it
static void test_substream(D3DFORMAT f)
{
   static const GUID progressive = {0x5a54a0c9, 0xc7ec, 0x4bd9, {0x8e, 0xde, 0xf3, 0xc7, 0x5d, 0xc4, 0x39, 0x3b}};
   enum { W = 320, H = 240 };
   const struct color back = {126, 128, 128}, front = {81, 90, 240};
   IDirectXVideoProcessorService *service = NULL;
   IDirectXVideoProcessor *processor = NULL;
   IDirect3DSurface9 *s[2] = {0}, *rt = render_target(W, H);
   D3DLOCKED_RECT l;
   DXVA2_VideoDesc desc = {W, H};
   DXVA2_VideoProcessBltParams p = {0};
   DXVA2_VideoSample v[2] = {{0}};
   HRESULT hr = DXVA2CreateVideoService(device, &IID_IDirectXVideoProcessorService, (void **)&service);
   desc.Format = FOURCC_("NV12");
   desc.SampleFormat.SampleFormat = DXVA2_SampleProgressiveFrame;
   desc.InputSampleFreq.Numerator = desc.OutputFrameFreq.Numerator = 30;
   desc.InputSampleFreq.Denominator = desc.OutputFrameFreq.Denominator = 1;
   for (int i = 0; i < 2 && SUCCEEDED(hr); i++)
      hr = IDirectXVideoProcessorService_CreateSurface(service, W, H, 0, i ? f : desc.Format, D3DPOOL_DEFAULT, 0,
                                                       DXVA2_VideoSoftwareRenderTarget, &s[i], NULL);
   if (SUCCEEDED(hr))
      hr = IDirectXVideoProcessorService_CreateVideoProcessor(service, &progressive, &desc, D3DFMT_X8R8G8B8, 1, &processor);
   CHECK(SUCCEEDED(hr) && rt, "%s substream: %08lx", format_name(f), hr);
   if (FAILED(hr) || !rt)
      return;
   for (int i = 0; i < 2; i++) {
      IDirect3DSurface9_LockRect(s[i], &l, NULL, 0);
      for (int y = 0; y < H; y++)
         for (int x = 0; x < W; x++) {
            const int alpha = x * 16 / W; // From left to right
            if (!i)
               put(desc.Format, &l, H, x, y, back);
            else if (f == FOURCC_("AI44"))
               ((BYTE *)l.pBits)[y * l.Pitch + x] = alpha << 4 | (y < H / 2 ? 5 : 11);
            else if (f == FOURCC_("AYUV"))
               ((DWORD *)((BYTE *)l.pBits + y * l.Pitch))[x] = (alpha * 17u) << 24 | front.y << 16 | front.u << 8 | front.v;
            else
               ((DWORD *)((BYTE *)l.pBits + y * l.Pitch))[x] = (alpha * 17u) << 24 | to_rgb(front, 0);
         }
      IDirect3DSurface9_UnlockRect(s[i]);
      v[i].SampleFormat.SampleFormat = i ? DXVA2_SampleSubStream : DXVA2_SampleProgressiveFrame;
      v[i].End = 333333;
      v[i].SrcSurface = s[i];
      v[i].SrcRect.right = v[i].DstRect.right = W;
      v[i].SrcRect.bottom = v[i].DstRect.bottom = H;
      v[i].PlanarAlpha.Value = 1;
      for (int e = 0; e < 16; e++) {
         v[i].Pal[e].Y = e == 5 || e == 11 ? front.y : 16;
         v[i].Pal[e].Cb = e == 5 || e == 11 ? front.u : 128;
         v[i].Pal[e].Cr = e == 5 || e == 11 ? front.v : 128;
      }
   }
   p.TargetRect.right = W;
   p.TargetRect.bottom = H;
   p.BackgroundColor.Y = 16 << 8;
   p.BackgroundColor.Cb = p.BackgroundColor.Cr = 128 << 8;
   p.BackgroundColor.Alpha = 0xffff;
   p.ProcAmpValues.Contrast.Value = p.ProcAmpValues.Saturation.Value = 1;
   p.Alpha.Value = 1;
   hr = IDirectXVideoProcessor_VideoProcessBlt(processor, rt, &p, v, 2, NULL);
   CHECK(SUCCEEDED(hr), "%s substream: %08lx", format_name(f), hr);
   if (SUCCEEDED(IDirect3DSurface9_LockRect(rt, &l, NULL, D3DLOCK_READONLY))) {
      int bad = 0, worst = 0;
      for (int i = 0; i < 32; i++) {
         const int a = i & 15, x = a * W / 16 + W / 32, y = i < 16 ? H / 4 : H * 3 / 4;
         const DWORD got = ((DWORD *)((BYTE *)l.pBits + y * l.Pitch))[x] & 0xffffff, one = to_rgb(back, 0), two = to_rgb(front, 0);
         DWORD want = 0;
         for (int c = 0; c < 24; c += 8)
            want |= ((one >> c & 255) * (15 - a) + (two >> c & 255) * a + 7) / 15 << c;
         worst = max(worst, distance(got, want));
         if (distance(got, want) > 4 && !bad++)
            printf("  alpha %d is %06lx instead of %06lx\n", a, got, want);
      }
      CHECK(!bad, "%s substream: %d of 32 values", format_name(f), bad);
      if (!bad)
         printf("%s substream: right, within %d\n", format_name(f), worst);
      IDirect3DSurface9_UnlockRect(rt);
   }
   IDirectXVideoProcessor_Release(processor);
   for (int i = 0; i < 2; i++)
      IDirect3DSurface9_Release(s[i]);
   IDirect3DSurface9_Release(rt);
   IDirectXVideoProcessorService_Release(service);
}

// ---- Playing ---------------------------------------------------------------

static double processor_time(void)
{
   FILETIME c, e, k, u;
   GetProcessTimes(GetCurrentProcess(), &c, &e, &k, &u);
   return (((ULONGLONG)k.dwHighDateTime << 32 | k.dwLowDateTime) + ((ULONGLONG)u.dwHighDateTime << 32 | u.dwLowDateTime)) / 1e4;
}

// A file through DirectShow and the enhanced video renderer, with the decoders that Windows picks
static void play(const char *file, int seconds)
{
   static const GUID service = {0x1092a86c, 0xab1a, 0x459a, {0xa3, 0x36, 0x83, 0x1f, 0xbc, 0x4d, 0x11, 0xff}};
   static const GUID evr = {0xfa10746c, 0x9b63, 0x4b6c, {0xbc, 0x49, 0xfc, 0x30, 0x0e, 0xa5, 0xf2, 0x56}};
   IGraphBuilder *graph = NULL;
   IBaseFilter *renderer = NULL, *filter;
   IMediaControl *control = NULL;
   IMFGetService *services = NULL;
   IMFVideoDisplayControl *display = NULL;
   RECT area;
   IQualProp *quality = NULL;
   IEnumFilters *all = NULL;
   WCHAR name[MAX_PATH];
   MultiByteToWideChar(CP_ACP, 0, file, -1, name, MAX_PATH);
   CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
   HRESULT hr = CoCreateInstance(&CLSID_FilterGraph, NULL, CLSCTX_INPROC, &IID_IGraphBuilder, (void **)&graph);
   if (SUCCEEDED(hr))
      hr = CoCreateInstance(&evr, NULL, CLSCTX_INPROC, &IID_IBaseFilter, (void **)&renderer);
   if (SUCCEEDED(hr))
      hr = IGraphBuilder_AddFilter(graph, renderer, L"Renderer");
   if (SUCCEEDED(hr))
      hr = IBaseFilter_QueryInterface(renderer, &IID_IMFGetService, (void **)&services);
   if (SUCCEEDED(hr))
      hr = IMFGetService_GetService(services, &service, &IID_IMFVideoDisplayControl, (void **)&display);
   if (SUCCEEDED(hr)) {
      HWND window = CreateWindowA("STATIC", file, WS_OVERLAPPEDWINDOW | WS_VISIBLE, 100, 40, 1000, 620, NULL, NULL, NULL, NULL);
      GetClientRect(window, &area);
      IMFVideoDisplayControl_SetVideoWindow(display, window);
      hr = IMFVideoDisplayControl_SetVideoPosition(display, NULL, &area);
   }
   if (SUCCEEDED(hr))
      hr = IGraphBuilder_RenderFile(graph, name, NULL);
   CHECK(SUCCEEDED(hr), "%s: %08lx", file, hr);
   if (FAILED(hr))
      return;
   IGraphBuilder_EnumFilters(graph, &all);
   while (IEnumFilters_Next(all, 1, &filter, NULL) == S_OK) {
      FILTER_INFO info;
      IBaseFilter_QueryFilterInfo(filter, &info);
      printf(" filter: %ls\n", info.achName);
      if (info.pGraph)
         IFilterGraph_Release(info.pGraph);
      IBaseFilter_Release(filter);
   }
   IEnumFilters_Release(all);
   IGraphBuilder_QueryInterface(graph, &IID_IMediaControl, (void **)&control);
   IBaseFilter_QueryInterface(renderer, &IID_IQualProp, (void **)&quality);
   const double cpu = processor_time(), start = milliseconds();
   hr = IMediaControl_Run(control);
   CHECK(SUCCEEDED(hr), "run: %08lx", hr);
   for (int last = 0; milliseconds() - start < seconds * 1e3;) {
      MSG m;
      const int now = (milliseconds() - start) / 5000;
      if (quality && now != last) { // Also shows when it stops and goes on, for example around a sleep
         int frames = 0;
         SYSTEMTIME t;
         IQualProp_get_FramesDrawn(quality, &frames);
         GetLocalTime(&t);
         printf(" %02d:%02d:%02d %d frames\n", t.wHour, t.wMinute, t.wSecond, frames);
         last = now;
      }
      while (PeekMessageA(&m, NULL, 0, 0, PM_REMOVE))
         DispatchMessageA(&m);
      Sleep(5);
   }
   int drawn = 0, dropped = 0, rate = 0;
   if (quality) {
      IQualProp_get_FramesDrawn(quality, &drawn);
      IQualProp_get_FramesDroppedInRenderer(quality, &dropped);
      IQualProp_get_AvgFrameRate(quality, &rate);
   }
   printf(" %d frames drawn, %d dropped, %.2f per second, %.1f%% of one processor\n", drawn, dropped, rate / 100.,
          (processor_time() - cpu) / (milliseconds() - start) * 100);
   CHECK(drawn > 0, "no picture");
   IMediaControl_Stop(control);
   IMFVideoDisplayControl_Release(display);
   IMFGetService_Release(services);
   if (quality)
      IQualProp_Release(quality);
   IMediaControl_Release(control);
   IBaseFilter_Release(renderer);
   IGraphBuilder_Release(graph);
}

int main(int argc, char **argv)
{   const char *mode = argc > 1 ? argv[1] : "list";
   IDirect3D9 *d3d = Direct3DCreate9(D3D_SDK_VERSION);
   D3DADAPTER_IDENTIFIER9 id;
   D3DDISPLAYMODE screen;
   D3DPRESENT_PARAMETERS pp = {64, 64, D3DFMT_UNKNOWN, 1};
   HWND window = CreateWindowA("STATIC", "video-check", WS_OVERLAPPEDWINDOW, 0, 0, 200, 200, NULL, NULL, NULL, NULL);
   HRESULT hr;
   if (!d3d)
      return 1;
   setvbuf(stdout, NULL, _IONBF, 0);
   if (!strcmp(mode, "play") && argc > 2) {
      play(argv[2], argc > 3 ? atoi(argv[3]) : 5);
      printf("%d failures\n", failures);
      return failures != 0;
   }
   IDirect3D9_GetAdapterIdentifier(d3d, 0, 0, &id);
   IDirect3D9_GetAdapterDisplayMode(d3d, 0, &screen);
   printf("%s, %s %u.%u.%u.%u\n", id.Description, id.Driver, HIWORD(id.DriverVersion.HighPart), LOWORD(id.DriverVersion.HighPart),
          HIWORD(id.DriverVersion.LowPart), LOWORD(id.DriverVersion.LowPart));
   if (!strcmp(mode, "list")) {
      static const D3DFORMAT yuv[] = {MAKEFOURCC('N','V','1','2'), MAKEFOURCC('Y','V','1','2'), D3DFMT_YUY2, D3DFMT_UYVY,
                                      MAKEFOURCC('A','Y','U','V'), MAKEFOURCC('I','M','C','3'), MAKEFOURCC('A','I','4','4')};
      for (unsigned i = 0; i < ARRAYSIZE(yuv); i++)
         printf("%s: surface %d, target %d, texture %d, to RGB %d\n", format_name(yuv[i]),
                IDirect3D9_CheckDeviceFormat(d3d, 0, D3DDEVTYPE_HAL, screen.Format, 0, D3DRTYPE_SURFACE, yuv[i]) == D3D_OK,
                IDirect3D9_CheckDeviceFormat(d3d, 0, D3DDEVTYPE_HAL, screen.Format, D3DUSAGE_RENDERTARGET, D3DRTYPE_SURFACE, yuv[i]) == D3D_OK,
                IDirect3D9_CheckDeviceFormat(d3d, 0, D3DDEVTYPE_HAL, screen.Format, 0, D3DRTYPE_TEXTURE, yuv[i]) == D3D_OK,
                IDirect3D9_CheckDeviceFormatConversion(d3d, 0, D3DDEVTYPE_HAL, yuv[i], screen.Format) == D3D_OK);
   }
   pp.SwapEffect = D3DSWAPEFFECT_DISCARD;
   pp.Windowed = TRUE;
   hr = IDirect3D9_CreateDevice(d3d, 0, D3DDEVTYPE_HAL, window, D3DCREATE_SOFTWARE_VERTEXPROCESSING | D3DCREATE_MULTITHREADED, &pp, &device);
   CHECK(SUCCEEDED(hr), "device %08lx", hr);
   if (SUCCEEDED(hr)) {
      if (!strcmp(mode, "decode"))
         test_decoder(argc > 2 ? atoi(argv[2]) : 0);
      else if (!strcmp(mode, "stream") && argc > 2)
         test_stream(argv[2], argc > 3 ? argv[3] : NULL, argc > 4 ? atoi(argv[4]) : 0);
      else if (!strcmp(mode, "process")) {
         static const D3DFORMAT formats[] = {MAKEFOURCC('N','V','1','2'), MAKEFOURCC('Y','V','1','2'), MAKEFOURCC('I','M','C','3'), D3DFMT_YUY2,
                                             D3DFMT_UYVY, MAKEFOURCC('A','Y','U','V'), D3DFMT_X8R8G8B8};
         for (unsigned i = 0; i < ARRAYSIZE(formats); i++)
            test_processor(formats[i]);
         for (unsigned i = 0; i < ARRAYSIZE(formats); i++)
            test_yuy2_target(formats[i]);
         test_substream(MAKEFOURCC('A','Y','U','V'));
         test_substream(MAKEFOURCC('A','I','4','4'));
         test_substream(D3DFMT_A8R8G8B8);
      } else if (!strcmp(mode, "deinterlace")) {
         static const D3DFORMAT formats[] = {MAKEFOURCC('N','V','1','2'), MAKEFOURCC('Y','V','1','2'), MAKEFOURCC('I','M','C','3'), D3DFMT_YUY2,
                                             D3DFMT_UYVY, MAKEFOURCC('A','Y','U','V')};
         static const struct { int w, h; } sizes[] = {{720, 480}, {720, 576}, {704, 576}, {544, 576}, {1920, 1080}};
         for (unsigned i = 0; i < ARRAYSIZE(formats); i++)
            test_deinterlacer(formats[i], 720, 480, 0);
         for (unsigned i = 0; i < ARRAYSIZE(sizes); i++)
            for (unsigned k = 0; k < 5; k++)
               test_deinterlacer(formats[k], sizes[i].w, sizes[i].h, 1);
      } else if (!strcmp(mode, "film")) {
         static const D3DFORMAT formats[] = {MAKEFOURCC('N','V','1','2'), D3DFMT_YUY2, MAKEFOURCC('Y','V','1','2'), D3DFMT_UYVY};
         for (unsigned i = 0; i < ARRAYSIZE(formats); i++)
            for (int kind = NO_FILM; kind <= FILM_THEN_VIDEO; kind++)
               for (int noise = 0; noise < (i ? 1 : 2); noise++)
                  test_film(formats[i], kind, noise);
      } else if (!strcmp(mode, "filters")) {
         static const D3DFORMAT formats[] = {MAKEFOURCC('N','V','1','2'), MAKEFOURCC('Y','V','1','2'), MAKEFOURCC('I','M','C','3'), D3DFMT_YUY2,
                                             D3DFMT_UYVY, MAKEFOURCC('A','Y','U','V')};
         for (unsigned i = 0; i < ARRAYSIZE(formats); i++)
            test_filters(formats[i]);
         time_filters(720, 576);
         time_filters(1920, 1080);
      } else {
         list_decoders();
         list_processors();
      }
      IDirect3DDevice9_Release(device);
   }
   IDirect3D9_Release(d3d);
   printf("%d failures\n", failures);
   return failures != 0;
}
