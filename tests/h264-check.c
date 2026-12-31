// SPDX-License-Identifier: MS-PL
// Decodes H.264 through DXVA 2 and compares every sample with the pictures of another decoder. The standard leaves no
// room for differences.
//   h264-check file.h264 [frames.yuv|-] [n]   the first n frames. Without a reference, it only measures the speed.
// It returns 2 if the chip had to be reset. Do not go on with other files then.
// Both files come from FFmpeg, for example:
//   ffmpeg -i video.mp4 -c:v libx264 -pix_fmt yuv420p -bsf:v h264_mp4toannexb -f h264 file.h264
//   ffmpeg -i file.h264 -fps_mode passthrough -pix_fmt yuv420p -f rawvideo frames.yuv
// Build: gcc -O2 -static -o h264-check.exe h264-check.c -ld3d9 -ldxva2 -lole32
#define COBJMACROS
#define INITGUID
#include <windows.h>
#include <d3d9.h>
#include <dxva2api.h>
#include <dxva.h>
#include "h264-stream.h"

static int failures, stuck;
#define CHECK(ok, ...) do { if (!(ok)) { failures++; printf("FAIL "); printf(__VA_ARGS__); printf("\n"); } } while (0)

static const GUID h264_slices = {0x1b81be68, 0xa0c7, 0x11d3, {0xb9, 0x84, 0x00, 0xc0, 0x4f, 0x2e, 0x73, 0xc5}};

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
   IDirect3DSurface9 *surfaces[STORED];
   int width, height, rows, shown, wrong;
   UINT sent, reported; // Pictures, which are numbered from 1 on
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

static void fill_picture(const struct h264 *v, DXVA_PicParams_H264 *p, int places[STORED])
{
   const struct slice *s = &v->slices[0];
   const struct sps *q = v->s;
   const struct pps *r = v->p;
   const struct stored *t = &v->frames[v->target];
   memset(p, 0, sizeof(*p));
   p->wFrameWidthInMbsMinus1 = q->columns - 1;
   p->wFrameHeightInMbsMinus1 = q->rows - 1;
   p->CurrPic.Index7Bits = v->target;
   p->CurrPic.AssociatedFlag = s->structure == BOTTOM;
   p->num_ref_frames = q->references;
   p->field_pic_flag = s->structure != FRAME;
   p->MbaffFrameFlag = q->mbaff && s->structure == FRAME;
   p->chroma_format_idc = q->chroma;
   p->RefPicFlag = s->reference != 0;
   p->constrained_intra_pred_flag = r->constrained;
   p->weighted_pred_flag = r->weighted;
   p->weighted_bipred_idc = r->bipredicted;
   p->MbsConsecutiveFlag = 1;
   p->frame_mbs_only_flag = q->framesOnly;
   p->transform_8x8_mode_flag = r->transform8x8;
   p->MinLumaBipredSize8x8Flag = 1;
   p->IntraPicFlag = s->type == TYPE_I;
   p->StatusReportFeedbackNumber = 1;
   if (s->structure & TOP)
      p->CurrFieldOrderCnt[0] = t->order[0];
   if (s->structure & BOTTOM)
      p->CurrFieldOrderCnt[1] = t->order[1];
   int n = 0;
   for (int i = 0; i < 16; i++)
      p->RefFrameList[i].bPicEntry = 0xff;
   for (int i = 0; i < STORED; i++) {
      const struct stored *f = &v->frames[i];
      const int parts = f->shortTerm | f->longTerm;
      places[i] = 0x7f;
      if (!parts || n == 16)
         continue;
      places[i] = n;
      p->RefFrameList[n].Index7Bits = i;
      p->RefFrameList[n].AssociatedFlag = f->longTerm != 0;
      p->FieldOrderCntList[n][0] = parts & TOP ? f->order[0] : 0;
      p->FieldOrderCntList[n][1] = parts & BOTTOM ? f->order[1] : 0;
      p->FrameNumList[n] = f->longTerm ? f->longIndex : f->number;
      p->UsedForReferenceFlags |= parts << 2 * n++;
   }
   p->pic_init_qs_minus26 = r->qs;
   p->pic_init_qp_minus26 = r->qp;
   p->chroma_qp_index_offset = r->chromaQp[0];
   p->second_chroma_qp_index_offset = r->chromaQp[1];
   p->ContinuationFlag = 1;
   p->num_ref_idx_l0_active_minus1 = r->active[0] - 1;
   p->num_ref_idx_l1_active_minus1 = r->active[1] - 1;
   p->frame_num = s->number;
   p->log2_max_frame_num_minus4 = q->frameNumBits - 4;
   p->pic_order_cnt_type = q->orderType;
   p->log2_max_pic_order_cnt_lsb_minus4 = q->orderType ? 0 : q->orderBits - 4;
   p->delta_pic_order_always_zero_flag = q->deltaZero;
   p->direct_8x8_inference_flag = q->direct8x8;
   p->entropy_coding_mode_flag = r->cabac;
   p->pic_order_present_flag = r->orderPresent;
   p->deblocking_filter_control_present_flag = r->deblocking;
   p->redundant_pic_cnt_present_flag = r->redundant;
}

static void fill_slice(const struct slice *s, int number, const int places[STORED], UINT at, DXVA_Slice_H264_Long *p)
{
   memset(p, 0, sizeof(*p));
   p->BSNALunitDataLocation = at;
   p->SliceBytesInBuffer = s->bytes + 3;
   p->first_mb_in_slice = s->first;
   p->BitOffsetToSliceData = s->bit;
   p->slice_type = s->type;
   p->luma_log2_weight_denom = s->denominator[0];
   p->chroma_log2_weight_denom = s->denominator[1];
   p->num_ref_idx_l0_active_minus1 = s->type == TYPE_I ? 0 : s->active[0] - 1;
   p->num_ref_idx_l1_active_minus1 = s->type == TYPE_B ? s->active[1] - 1 : 0;
   p->slice_alpha_c0_offset_div2 = s->alpha;
   p->slice_beta_offset_div2 = s->beta;
   for (int l = 0; l < 2; l++)
      for (int i = 0; i < 32; i++) {
         const struct entry e = s->lists[l][i];
         p->RefPicList[l][i].bPicEntry = 0xff;
         if (e.frame < 0 || places[e.frame] > 15)
            continue;
         p->RefPicList[l][i].Index7Bits = places[e.frame];
         p->RefPicList[l][i].AssociatedFlag = e.bottom;
         for (int c = 0; c < 6; c++)
            p->Weights[l][i][c / 2][c % 2] = s->weights[l][i][c / 2][c % 2];
      }
   p->slice_qp_delta = s->qpDelta;
   p->direct_spatial_mv_pred_flag = s->spatial;
   p->cabac_init_idc = s->cabacInit;
   p->disable_deblocking_filter_idc = s->noDeblocking;
   p->slice_id = number;
}

// Asks which pictures are done, as the decoder of Windows does after every picture. Each has to be reported once and in order.
static void read_reports(struct player *t)
{
   DXVA_Status_H264 list[4];
   memset(list, 0xcc, sizeof(list));
   DXVA2_DecodeExtensionData ask = {DXVA_STATUS_REPORTING_FUNCTION, NULL, 0, list, sizeof(list)};
   DXVA2_DecodeExecuteParams e = {0, NULL, &ask};
   const HRESULT hr = IDirectXVideoDecoder_Execute(t->decoder, &e);
   CHECK(SUCCEEDED(hr), "report: %08lx", hr);
   for (int i = 0; SUCCEEDED(hr) && i < 4 && list[i].StatusReportFeedbackNumber; i++) {
      const DXVA_Status_H264 *s = &list[i];
      CHECK(s->StatusReportFeedbackNumber == ++t->reported && s->bDXVA_Func == 1 && (!s->bStatus || !t->reference),
            "report %u of picture %u: function %u, status %u", t->reported, s->StatusReportFeedbackNumber, s->bDXVA_Func, s->bStatus);
   }
}

static int decode_picture(struct player *t, const struct h264 *v)
{
   DXVA_PicParams_H264 picture;
   DXVA_Qmatrix_H264 matrices;
   int places[STORED];
   fill_picture(v, &picture, places);
   picture.StatusReportFeedbackNumber = ++t->sent;
   memcpy(matrices.bScalingLists4x4, v->p->lists4, sizeof(v->p->lists4));
   memcpy(matrices.bScalingLists8x8, v->p->lists8, sizeof(v->p->lists8));
   HRESULT hr;
   while ((hr = IDirectXVideoDecoder_BeginFrame(t->decoder, t->surfaces[v->target], NULL)) == E_PENDING)
      Sleep(1);
   CHECK(SUCCEEDED(hr), "begin: %08lx", hr);
   UINT bytes = 0;
   for (int i = 0; i < v->nrSlices; i++)
      bytes += v->slices[i].bytes + 3;
   DXVA2_DecodeBufferDesc d[4] = {{0}};
   DXVA2_DecodeExecuteParams e = {4, d};
   void *to[4];
   if (!get(t, DXVA2_PictureParametersBufferType, sizeof(picture), &to[0], &d[0]) ||
       !get(t, DXVA2_InverseQuantizationMatrixBufferType, sizeof(matrices), &to[1], &d[1]) ||
       !get(t, DXVA2_SliceControlBufferType, v->nrSlices * sizeof(DXVA_Slice_H264_Long), &to[2], &d[2]) ||
       !get(t, DXVA2_BitStreamDateBufferType, (bytes + 127) & ~127u, &to[3], &d[3]))
      return 0;
   memcpy(to[0], &picture, sizeof(picture));
   memcpy(to[1], &matrices, sizeof(matrices));
   memset(to[3], 0, d[3].DataSize);
   for (int i = 0, at = 0; i < v->nrSlices; i++) {
      const struct slice *s = &v->slices[i];
      DXVA_Slice_H264_Long l;
      fill_slice(s, i, places, at, &l);
      memcpy((BYTE *)to[2] + i * sizeof(l), &l, sizeof(l));
      memcpy((BYTE *)to[3] + at, "\0\0\1", 3);
      memcpy((BYTE *)to[3] + at + 3, s->data, s->bytes);
      at += s->bytes + 3;
   }
   for (int i = 0; i < 4; i++)
      IDirectXVideoDecoder_ReleaseBuffer(t->decoder, d[i].CompressedBufferType);
   hr = IDirectXVideoDecoder_Execute(t->decoder, &e);
   CHECK(SUCCEEDED(hr), "execute: %08lx", hr);
   hr = IDirectXVideoDecoder_EndFrame(t->decoder, NULL);
   CHECK(SUCCEEDED(hr), "end: %08lx", hr);
   read_reports(t);
   return SUCCEEDED(hr);
}

// A picture that still has to be compared. Its surface is not used again before that.
struct pending { int target, place, order; char type; };

// Compares a surface with a frame of the reference, which only has the visible part.
static void compare_frame(struct player *t, const struct h264 *v, const struct pending *p)
{
   const int place = p->place;
   const struct sps *q = v->s;
   const int x0 = q->crop[0], y0 = q->crop[2], w = q->columns * 16 - x0 - q->crop[1], h = q->rows * 16 - y0 - q->crop[3];
   const size_t size = (size_t)w * h * 3 / 2;
   if (!t->want)
      t->want = malloc(size);
   if (_fseeki64(t->reference, (long long)size * place, SEEK_SET) || fread(t->want, size, 1, t->reference) != 1)
      return;
   D3DLOCKED_RECT l;
   const double start = milliseconds();
   HRESULT hr = IDirect3DSurface9_LockRect(t->surfaces[p->target], &l, NULL, D3DLOCK_READONLY);
   CHECK(SUCCEEDED(hr), "lock: %08lx", hr);
   stuck = milliseconds() - start > 1500;
   CHECK(!stuck, "frame %d stopped the chip", place);
   if (FAILED(hr))
      return;
   int bad = 0, off = 0, blocks = 0, first[3] = {0};
   const BYTE *want = t->want;
   static BYTE seen[8192];
   memset(seen, 0, sizeof(seen));
   for (int c = 0; c < 3; c++) // Y, U, and V. The surface has U and V in turns.
      for (int y = 0; y < h >> !!c; y++, want += w >> !!c) {
         const BYTE *row = (BYTE *)l.pBits + (c ? t->rows * l.Pitch + (y0 / 2 + y) * l.Pitch + x0 + c - 1 : (y0 + y) * l.Pitch + x0);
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
            const int block = ((y << !!c) + y0) / 16 * q->columns + ((x << !!c) + x0) / 16;
            blocks += !seen[block & 8191];
            seen[block & 8191] = 1;
         }
      }
   IDirect3DSurface9_UnlockRect(t->surfaces[p->target]);
   t->shown++;
   if (bad && t->wrong++ < 12)
      printf("  frame %d (%c, order %d): %d samples of %d macroblocks differ, by up to %d, the first at %c %d,%d\n", place,
             p->type, p->order, bad, blocks, off, "YUV"[first[0]], first[1], first[2]);
}

struct shown { int period, order; };
static int by_order(const void *a, const void *b)
{
   const struct shown *x = a, *y = b;
   return x->period != y->period ? x->period - y->period : x->order - y->order;
}

static int complete(const struct h264 *v)
{
   // A frame, two fields, or a single field that is followed by something else
   const struct slice *s = &v->slices[0];
   return s->structure == FRAME || v->second || !v->hasNext || v->next.structure == FRAME || v->next.structure == s->structure ||
          v->next.number != s->number;
}

static void restart(struct h264 *v)
{
   unsigned char *data = v->data;
   const size_t size = v->size;
   free(v->slices);
   memset(v, 0, sizeof(*v));
   v->data = data;
   v->size = size;
}

static void test(IDirect3DDevice9 *device, const char *file, const char *reference, int frames)
{
   struct h264 v = {0};
   struct player t = {0};
   FILE *f = fopen(file, "rb");
   CHECK(f, "no file %s", file);
   if (!f)
      return;
   _fseeki64(f, 0, SEEK_END);
   v.size = (size_t)_ftelli64(f);
   rewind(f);
   v.data = malloc(v.size + 16);
   v.size = fread(v.data, 1, v.size, f);
   fclose(f);

   // The order on the screen follows from the numbers of all pictures.
   int count = 0, room = 1024, kinds[3] = {0}, slices = 0;
   struct shown *order = malloc(room * sizeof(*order));
   DXVA2_VideoDesc desc = {0};
   while (next_picture(&v, 0)) {
      mark(&v);
      kinds[v.slices[0].structure == FRAME ? v.s->mbaff : 2]++;
      slices = v.nrSlices > slices ? v.nrSlices : slices;
      if (!complete(&v))
         continue;
      if (count == room)
         order = realloc(order, (room *= 2) * sizeof(*order));
      order[count++] = (struct shown){v.period, lowest_order(&v.frames[v.target])};
      desc.SampleWidth = v.s->columns * 16;
      desc.SampleHeight = v.s->rows * 16;
   }
   CHECK(!v.error, "%s", v.error);
   CHECK(count, "no picture in %s", file);
   if (v.error || !count)
      return;
   qsort(order, count, sizeof(*order), by_order);
   printf("%s: %ux%u, %d frames from %d plain pictures, %d with MBAFF, and %d fields, up to %d slices\n", file, desc.SampleWidth,
          desc.SampleHeight, count, kinds[0], kinds[1], kinds[2], slices);

   DXVA2_ConfigPictureDecode *configs = NULL;
   UINT n = 0;
   desc.Format = MAKEFOURCC('N', 'V', '1', '2');
   t.reference = reference && strcmp(reference, "-") ? fopen(reference, "rb") : NULL;
   t.rows = desc.SampleHeight;
   HRESULT hr = DXVA2CreateVideoService(device, &IID_IDirectXVideoDecoderService, (void **)&t.service);
   if (SUCCEEDED(hr))
      hr = IDirectXVideoDecoderService_GetDecoderConfigurations(t.service, &h264_slices, &desc, NULL, &n, &configs);
   if (SUCCEEDED(hr))
      hr = IDirectXVideoDecoderService_CreateSurface(t.service, desc.SampleWidth, desc.SampleHeight, STORED - 1, desc.Format,
                                                     D3DPOOL_DEFAULT, 0, DXVA2_VideoDecoderRenderTarget, t.surfaces, NULL);
   if (SUCCEEDED(hr) && n)
      hr = IDirectXVideoDecoderService_CreateVideoDecoder(t.service, &h264_slices, &desc, configs, t.surfaces, STORED, &t.decoder);
   CHECK(SUCCEEDED(hr) && t.decoder, "decoder: %08lx, %u settings", hr, n);
   if (t.decoder) {
      int decoded = 0;
      restart(&v);
      const double start = milliseconds();
      // The last pictures stay as if they were on the screen. The comparison is three of them behind the chip, because
      // it waits for a picture, and the chip shall work on several at once as it does in a player.
      unsigned busy = 0, recent[4] = {0};
      struct pending pending[3];
      for (int i = 0; i < 3; i++)
         pending[i].place = -1;
      while ((!frames || decoded < frames) && next_picture(&v, busy)) {
         // Every call waits for an older picture, so a long one means that the chip stopped.
         const double before = milliseconds();
         if (!decode_picture(&t, &v))
            break;
         if (milliseconds() - before > 1500) {
            stuck = 1;
            CHECK(0, "the chip stopped near picture %d", decoded);
         }
         if (complete(&v)) {
            const struct shown now = {v.period, lowest_order(&v.frames[v.target])};
            const struct shown *at = bsearch(&now, order, count, sizeof(now), by_order);
            struct pending *p = &pending[decoded % 3];
            if (t.reference && p->place >= 0)
               compare_frame(&t, &v, p);
            *p = (struct pending){v.target, at ? (int)(at - order) : -1, now.order, "PBI"[v.slices[0].type]};
            if (stuck) // Windows ends with a blue screen after a few resets within a minute.
               break;
            recent[decoded++ % 4] = 1u << v.target;
            busy = recent[0] | recent[1] | recent[2] | recent[3];
         }
         mark(&v);
      }
      for (int i = 0; t.reference && !stuck && i < 3; i++)
         if (pending[(decoded + i) % 3].place >= 0)
            compare_frame(&t, &v, &pending[(decoded + i) % 3]);
      D3DLOCKED_RECT l;
      const double before = milliseconds();
      if (SUCCEEDED(IDirect3DSurface9_LockRect(t.surfaces[v.target], &l, NULL, D3DLOCK_READONLY)))
         IDirect3DSurface9_UnlockRect(t.surfaces[v.target]);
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
   for (int i = 0; i < STORED; i++)
      if (t.surfaces[i])
         IDirect3DSurface9_Release(t.surfaces[i]);
   if (t.service)
      IDirectXVideoDecoderService_Release(t.service);
   if (t.reference)
      fclose(t.reference);
   CoTaskMemFree(configs);
   free(t.want);
   free(order);
   free(v.slices);
   free(v.data);
}

int main(int argc, char **argv)
{
   if (argc < 2) {
      printf("h264-check file.h264 [frames.yuv|-] [n]\n");
      return 1;
   }
   setvbuf(stdout, NULL, _IONBF, 0);
   IDirect3D9 *d3d = Direct3DCreate9(D3D_SDK_VERSION);
   IDirect3DDevice9 *device = NULL;
   D3DPRESENT_PARAMETERS pp = {64, 64, D3DFMT_UNKNOWN, 1};
   HWND window = CreateWindowA("STATIC", "h264-check", WS_OVERLAPPEDWINDOW, 0, 0, 200, 200, NULL, NULL, NULL, NULL);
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
