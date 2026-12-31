// SPDX-License-Identifier: MS-PL
// Decodes VC-1 in the Advanced Profile through DXVA 2 and compares every sample with the pictures of another decoder. The
// standard leaves no room for differences.
//   vc1-check file.vc1 [frames.yuv|-] [n]   the first n frames. Without a reference, it only measures the speed.
// It returns 2 if the chip had to be reset. Do not go on with other files then.
// The first file is an elementary stream with start codes, and FFmpeg makes the second one:
//   ffmpeg -i file.vc1 -fps_mode passthrough -pix_fmt yuv420p -f rawvideo frames.yuv
// Build: gcc -O2 -static -o vc1-check.exe vc1-check.c -ld3d9 -ldxva2 -lole32
#define COBJMACROS
#define INITGUID
#include <windows.h>
#include <d3d9.h>
#include <dxva2api.h>
#include <dxva.h>
#include "vc1-stream.h"

static int failures, stuck;
#define CHECK(ok, ...) do { if (!(ok)) { failures++; printf("FAIL "); printf(__VA_ARGS__); printf("\n"); } } while (0)

static const GUID vc1_slices = {0x1b81bea3, 0xa0c7, 0x11d3, {0xb9, 0x84, 0x00, 0xc0, 0x4f, 0x2e, 0x73, 0xc5}};

enum { SURFACES = 8, NONE = 0xffff };

// DXVA_Status_VC1 of newer versions of dxva.h
struct status {
   USHORT number; // Of the picture, or 0 if there is no report here
   WORD decoded, smoothed;
   UCHAR structure, buffer, status, reserved;
   USHORT macroblocks;
};

static double milliseconds(void)
{
   LARGE_INTEGER f, t;
   QueryPerformanceFrequency(&f);
   QueryPerformanceCounter(&t);
   return t.QuadPart * 1e3 / f.QuadPart;
}

struct player {
   IDirectXVideoDecoderService *service;
   IDirectXVideoDecoder *decoder;
   IDirect3DSurface9 *surfaces[SURFACES];
   int rows, shown, wrong;
   int target, forward, backward; // Numbers of surfaces
   UINT sent, reported;           // Pictures, which are numbered from 1 on
   FILE *reference;
   BYTE *want;
};

static int get(struct player *t, UINT type, UINT bytes, void **data, DXVA2_DecodeBufferDesc *d)
{
   UINT size = 0;
   HRESULT hr = IDirectXVideoDecoder_GetBuffer(t->decoder, type, data, &size);
   CHECK(SUCCEEDED(hr) && size >= bytes, "buffer %u: %08lx, %u of %u bytes", type, hr, size, bytes);
   d->CompressedBufferType = type;
   d->DataSize = bytes;
   return SUCCEEDED(hr) && size >= bytes;
}

// The structure is older than VC-1. The names in brackets are those of the standard.
static void fill_picture(const struct player *t, const struct vc1 *v, const struct picture *p, DXVA_PictureParameters *d)
{
   const struct sequence *s = &v->s;
   const int b = p->type == TYPE_B, intra = p->type == TYPE_I || p->type == TYPE_BI, number = t->sent & 0xffff;
   memset(d, 0, sizeof(*d));
   d->wDecodedPictureIndex = d->wDeblockedPictureIndex = t->target;
   d->wForwardRefPictureIndex = intra ? NONE : t->forward;
   d->wBackwardRefPictureIndex = b ? t->backward : NONE;
   d->wPicWidthInMBminus1 = s->width - 1;
   d->wPicHeightInMBminus1 = s->height - 1;
   d->bMacroblockWidthMinus1 = d->bMacroblockHeightMinus1 = 15;
   d->bBlockWidthMinus1 = d->bBlockHeightMinus1 = d->bBPPminus1 = 7;
   d->bPicStructure = p->coding != FIELDS ? 3 : p->topFirst != p->second ? 1 : 2;
   d->bSecondField = p->second;
   d->bPicIntra = intra;
   d->bPicBackwardPrediction = b;
   d->bBidirectionalAveragingMode = 1 << 7 | 1 << 3 /* Advanced Profile */;
   d->bChromaFormat = 1;
   d->bPicScanFixed = number >> 8;
   d->bPicScanMethod = number & 0xff;
   d->bRcontrol = p->rounding;
   d->bPicSpatialResid8 = s->panScan << 7 | s->referenceDistance << 6 | s->loopFilter << 5 | s->fastChroma << 4 |
                          s->extendedVectors << 3 | s->dquant << 1 | s->transform;
   d->bPicOverflowBlocks = s->quantizer << 6;
   d->bPicExtrapolation = p->coding == PROGRESSIVE ? 1 : 2;
   d->bPicDeblocked = (s->overlap && !b) << 6 | s->loopFilter << 1;
   d->bPicDeblockConfined = s->postprocessing << 7 | s->pulldown << 6 | s->interlaced << 5 | s->frameCounter << 4 |
                            s->interpolation << 3 | s->segmented << 1 | s->extendedDifferences;
   d->bPic4MVallowed = 1;
   d->bPicOBMC = (s->rangeLuma & 8 ? s->rangeLuma : 0) << 4 | (s->rangeChroma & 8 ? s->rangeChroma : 0);
   d->wBitstreamFcodes = 32; // Without a change of the brightness
}

// Asks which pictures are done, as the decoder of Windows does after every picture. Each has to be reported once and in order.
static void read_reports(struct player *t)
{
   struct status list[4];
   memset(list, 0xcc, sizeof(list));
   DXVA2_DecodeExtensionData ask = {DXVA_STATUS_REPORTING_FUNCTION, NULL, 0, list, sizeof(list)};
   DXVA2_DecodeExecuteParams e = {0, NULL, &ask};
   const HRESULT hr = IDirectXVideoDecoder_Execute(t->decoder, &e);
   CHECK(SUCCEEDED(hr), "report: %08lx", hr);
   for (int i = 0; SUCCEEDED(hr) && i < 4 && list[i].number; i++) {
      const struct status *s = &list[i];
      CHECK(s->number == (++t->reported & 0xffff) && (!s->status || !t->reference), "report %u of picture %u: status %u",
            t->reported, s->number, s->status);
   }
}

static int decode_picture(struct player *t, const struct vc1 *v, const struct picture *p)
{
   HRESULT hr;
   while ((hr = IDirectXVideoDecoder_BeginFrame(t->decoder, t->surfaces[t->target], NULL)) == E_PENDING)
      Sleep(1);
   CHECK(SUCCEEDED(hr), "begin: %08lx", hr);
   DXVA2_DecodeBufferDesc d[3] = {{0}};
   DXVA2_DecodeExecuteParams e = {3, d};
   void *to[3];
   const UINT bytes = (UINT)p->bytes;
   t->sent++;
   if (!get(t, DXVA2_PictureParametersBufferType, sizeof(DXVA_PictureParameters), &to[0], &d[0]) ||
       !get(t, DXVA2_SliceControlBufferType, p->slices * sizeof(DXVA_SliceInfo), &to[1], &d[1]) ||
       !get(t, DXVA2_BitStreamDateBufferType, (bytes + 127) & ~127u, &to[2], &d[2]))
      return 0;
   fill_picture(t, v, p, to[0]);
   memset(to[2], 0, d[2].DataSize);
   memcpy(to[2], p->data, bytes);
   for (UINT i = 0, at = 0; i < (UINT)p->slices; i++) {
      UINT end = at + 4;
      while (end < bytes && (p->data[end] || p->data[end + 1] || p->data[end + 2] != 1))
         end++;
      DXVA_SliceInfo s = {0};
      // The place of the macroblocks is not known here. A program would have to read the whole header for that.
      s.wVerticalPosition = i ? p->data[at + 4] << 1 | p->data[at + 5] >> 7 : 0;
      s.dwSliceBitsInBuffer = (end - at) * 8;
      s.dwSliceDataLocation = at;
      s.wMBbitOffset = p->type == TYPE_SKIPPED ? 0xffff : 32;
      memcpy((BYTE *)to[1] + i * sizeof(s), &s, sizeof(s));
      at = end;
   }
   for (int i = 0; i < 3; i++)
      IDirectXVideoDecoder_ReleaseBuffer(t->decoder, d[i].CompressedBufferType);
   hr = IDirectXVideoDecoder_Execute(t->decoder, &e);
   CHECK(SUCCEEDED(hr), "execute: %08lx", hr);
   hr = IDirectXVideoDecoder_EndFrame(t->decoder, NULL);
   CHECK(SUCCEEDED(hr), "end: %08lx", hr);
   read_reports(t);
   return SUCCEEDED(hr);
}

// A picture that still has to be compared. Its surface is not used again before that.
struct pending { int target, place; struct picture p; };

// Compares a surface with a frame of the reference.
static void compare_frame(struct player *t, const struct vc1 *v, const struct pending *p)
{
   const int w = v->s.width, h = v->s.height, columns = (w + 15) / 16;
   const size_t size = (size_t)w * h * 3 / 2;
   if (!t->want)
      t->want = malloc(size);
   if (_fseeki64(t->reference, (long long)size * p->place, SEEK_SET) || fread(t->want, size, 1, t->reference) != 1)
      return;
   D3DLOCKED_RECT l;
   const double start = milliseconds();
   HRESULT hr = IDirect3DSurface9_LockRect(t->surfaces[p->target], &l, NULL, D3DLOCK_READONLY);
   CHECK(SUCCEEDED(hr), "lock: %08lx", hr);
   stuck = milliseconds() - start > 1500;
   CHECK(!stuck, "frame %d stopped the chip", p->place);
   if (FAILED(hr))
      return;
   int bad = 0, off = 0, blocks = 0, first[3] = {0};
   const BYTE *want = t->want;
   static BYTE seen[1 << 15];
   memset(seen, 0, sizeof(seen));
   for (int c = 0; c < 3; c++) // Y, U, and V. The surface has U and V in turns.
      for (int y = 0; y < h >> !!c; y++, want += w >> !!c) {
         const BYTE *row = (BYTE *)l.pBits + (c ? (t->rows + y) * l.Pitch + c - 1 : y * l.Pitch);
         for (int x = 0; x < w >> !!c; x++) {
            const int d = abs(row[c ? 2 * x : x] - want[x]);
            if (!d)
               continue;
            if (!bad++) {
               first[0] = c;
               first[1] = x;
               first[2] = y;
            }
            off = d > off ? d : off;
            const int block = (y << !!c) / 16 * columns + (x << !!c) / 16;
            blocks += !seen[block & 32767];
            seen[block & 32767] = 1;
         }
      }
   const char *dump = getenv("VC1_FRAMES"); // Frames as they are on the chip, for a closer look at the differences
   if (dump) {
      FILE *f = fopen(dump, p->place ? "r+b" : "wb");
      if (f) {
         _fseeki64(f, (long long)size * p->place, SEEK_SET);
         for (int c = 0; c < 3; c++)
            for (int y = 0; y < h >> !!c; y++) {
               const BYTE *row = (BYTE *)l.pBits + (c ? (t->rows + y) * l.Pitch + c - 1 : y * l.Pitch);
               for (int x = 0; x < w >> !!c; x++)
                  fputc(row[c ? 2 * x : x], f);
            }
         fclose(f);
      }
   }
   IDirect3DSurface9_UnlockRect(t->surfaces[p->target]);
   t->shown++;
   if (bad && t->wrong++ < 12)
      printf("  frame %d (%s, %s): %d samples of %d macroblocks differ, by up to %d, the first at %c %d,%d\n", p->place,
             (const char *[]){"I", "P", "B", "BI", "skipped"}[p->p.type], (const char *[]){"progressive", "interlaced", "fields"}[p->p.coding],
             bad, blocks, off, "YUV"[first[0]], first[1], first[2]);
}

static void restart(struct vc1 *v)
{
   unsigned char *data = v->data;
   const size_t size = v->size;
   memset(v, 0, sizeof(*v));
   v->data = data;
   v->size = size;
}

static void test(IDirect3DDevice9 *device, const char *file, const char *reference, int frames)
{
   struct vc1 v = {0};
   struct player t = {0};
   struct picture p;
   FILE *f = fopen(file, "rb");
   CHECK(f, "no file %s", file);
   if (!f)
      return;
   _fseeki64(f, 0, SEEK_END);
   v.size = (size_t)_ftelli64(f);
   rewind(f);
   v.data = calloc(1, v.size + 16);
   v.size = fread(v.data, 1, v.size, f);
   fclose(f);

   // The places on the screen. A B picture is shown at once, and every other one when the next of them arrives.
   int count = 0, held = -1, shown = 0, kinds[3] = {0}, types[5] = {0}, slices = 0, room = 1024;
   int *places = malloc(room * sizeof(int));
   while (next_picture(&v, &p)) {
      types[p.type]++;
      kinds[p.coding]++;
      slices = p.slices > slices ? p.slices : slices;
      if (p.second)
         continue;
      if (count == room)
         places = realloc(places, (room *= 2) * sizeof(int));
      if (p.type == TYPE_B || p.type == TYPE_BI)
         places[count++] = shown++;
      else {
         if (held >= 0)
            places[held] = shown++;
         held = count++;
      }
   }
   if (held >= 0)
      places[held] = shown++;
   CHECK(!v.error, "%s", v.error);
   CHECK(count, "no picture in %s", file);
   if (v.error || !count)
      return;
   printf("%s: %dx%d, %d frames from %d progressive pictures, %d interlaced ones, and %d fields, I %d P %d B %d BI %d skipped %d, up to %d slices\n",
          file, v.s.width, v.s.height, count, kinds[0], kinds[1], kinds[2], types[0], types[1], types[2], types[3], types[4], slices);

   DXVA2_VideoDesc desc = {0};
   DXVA2_ConfigPictureDecode *configs = NULL;
   UINT n = 0;
   desc.SampleWidth = (v.s.width + 15) & ~15;
   desc.SampleHeight = (v.s.height + 31) & ~31;
   desc.Format = MAKEFOURCC('N', 'V', '1', '2');
   t.reference = reference && strcmp(reference, "-") ? fopen(reference, "rb") : NULL;
   t.rows = desc.SampleHeight;
   HRESULT hr = DXVA2CreateVideoService(device, &IID_IDirectXVideoDecoderService, (void **)&t.service);
   if (SUCCEEDED(hr))
      hr = IDirectXVideoDecoderService_GetDecoderConfigurations(t.service, &vc1_slices, &desc, NULL, &n, &configs);
   if (SUCCEEDED(hr))
      hr = IDirectXVideoDecoderService_CreateSurface(t.service, desc.SampleWidth, desc.SampleHeight, SURFACES - 1, desc.Format,
                                                     D3DPOOL_DEFAULT, 0, DXVA2_VideoDecoderRenderTarget, t.surfaces, NULL);
   if (SUCCEEDED(hr) && n)
      hr = IDirectXVideoDecoderService_CreateVideoDecoder(t.service, &vc1_slices, &desc, configs, t.surfaces, SURFACES, &t.decoder);
   CHECK(SUCCEEDED(hr) && t.decoder, "decoder: %08lx, %u settings", hr, n);
   if (t.decoder) {
      int decoded = -1, target = 0;
      restart(&v);
      t.forward = t.backward = 0;
      const double start = milliseconds();
      // The comparison is three pictures behind the chip, because it waits for a picture, and the chip shall work on several at
      // once as it does in a player.
      struct pending pending[3];
      for (int i = 0; i < 3; i++)
         pending[i].place = -1;
      while (next_picture(&v, &p)) {
         const double before = milliseconds();
         if (!p.second) {
            if (frames && decoded + 1 == frames)
               break;
            decoded++;
            struct pending *q = &pending[decoded % 3];
            if (t.reference && q->place >= 0)
               compare_frame(&t, &v, q);
            q->place = -1;
            if (stuck) // Windows ends with a blue screen after a few resets within a minute.
               break;
            // One that is neither a reference nor waits to be compared
            for (int used = 1; used;) {
               target = (target + 1) % SURFACES;
               used = target == t.forward || target == t.backward;
               for (int i = 0; i < 3; i++)
                  used |= pending[i].place >= 0 && pending[i].target == target;
            }
            t.target = target;
            if (p.type != TYPE_B && p.type != TYPE_BI)
               t.forward = t.backward;
            *q = (struct pending){target, places[decoded], p};
         }
         if (!decode_picture(&t, &v, &p))
            break;
         // Every call waits for an older picture, so a long one means that the chip stopped.
         if (milliseconds() - before > 1500) {
            stuck = 1;
            CHECK(0, "the chip stopped near picture %d", decoded);
            break;
         }
         if (p.type != TYPE_B && p.type != TYPE_BI && (p.coding != FIELDS || p.second))
            t.backward = target;
      }
      decoded++;
      for (int i = 0; t.reference && !stuck && i < 3; i++)
         if (pending[(decoded + i) % 3].place >= 0)
            compare_frame(&t, &v, &pending[(decoded + i) % 3]);
      D3DLOCKED_RECT l;
      const double before = milliseconds();
      if (SUCCEEDED(IDirect3DSurface9_LockRect(t.surfaces[target], &l, NULL, D3DLOCK_READONLY)))
         IDirect3DSurface9_UnlockRect(t.surfaces[target]);
      const double end = milliseconds(), time = end - start;
      if (end - before > 1500 && !stuck) {
         stuck = 1;
         CHECK(0, "the chip stopped near the end");
      }
      printf("  %d frames in %.0f ms, %.1f per second\n", decoded, time, decoded * 1e3 / time);
      for (int i = 0; i < 1000 && t.reported < t.sent; i++, Sleep(i > 200))
         read_reports(&t);
      CHECK(t.reported == t.sent, "%u of %u pictures were reported", t.reported, t.sent);
      if (t.reference) {
         CHECK(t.shown && !t.wrong, "%d of %d frames differ", t.wrong, t.shown);
         if (!t.wrong)
            printf("  %d frames are equal\n", t.shown);
      }
      IDirectXVideoDecoder_Release(t.decoder);
   }
   for (int i = 0; i < SURFACES; i++)
      if (t.surfaces[i])
         IDirect3DSurface9_Release(t.surfaces[i]);
   if (t.service)
      IDirectXVideoDecoderService_Release(t.service);
   if (t.reference)
      fclose(t.reference);
   CoTaskMemFree(configs);
   free(t.want);
   free(places);
   free(v.data);
}

int main(int argc, char **argv)
{
   if (argc < 2) {
      printf("vc1-check file.vc1 [frames.yuv|-] [n]\n");
      return 1;
   }
   setvbuf(stdout, NULL, _IONBF, 0);
   IDirect3D9 *d3d = Direct3DCreate9(D3D_SDK_VERSION);
   IDirect3DDevice9 *device = NULL;
   D3DPRESENT_PARAMETERS pp = {64, 64, D3DFMT_UNKNOWN, 1};
   HWND window = CreateWindowA("STATIC", "vc1-check", WS_OVERLAPPEDWINDOW, 0, 0, 200, 200, NULL, NULL, NULL, NULL);
   pp.SwapEffect = D3DSWAPEFFECT_DISCARD;
   pp.Windowed = TRUE;
   HRESULT hr = d3d ? IDirect3D9_CreateDevice(d3d, 0, D3DDEVTYPE_HAL, window, D3DCREATE_HARDWARE_VERTEXPROCESSING | D3DCREATE_MULTITHREADED,
                                              &pp, &device) : E_FAIL;
   if (FAILED(hr) && d3d)
      hr = IDirect3D9_CreateDevice(d3d, 0, D3DDEVTYPE_HAL, window, D3DCREATE_SOFTWARE_VERTEXPROCESSING | D3DCREATE_MULTITHREADED, &pp, &device);
   CHECK(SUCCEEDED(hr), "device: %08lx", hr);
   if (device) {
      test(device, argv[1], argc > 2 ? argv[2] : NULL, argc > 3 ? atoi(argv[3]) : 0);
      IDirect3DDevice9_Release(device);
   }
   if (d3d)
      IDirect3D9_Release(d3d);
   printf("%d failures\n", failures);
   return stuck ? 2 : failures != 0;
}
