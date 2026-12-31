// SPDX-License-Identifier: MS-PL
// Decodes a video file with the decoders of Windows 7 and later, through Media Foundation, as Windows Media Player does.
//   mf-check video.mp4 [frames.yuv|-] [width height]   compares the pictures with those of another decoder
// The size is for files whose visible part Windows does not tell, such as WMV with 1080 lines, where it says 1088.
// It says whether the pictures are Direct3D surfaces, which means that the graphics chip has decoded them. That is not certain for
// WMV files. If the driver does not offer the mode that their decoder knows, which is older than VLD, it fills such surfaces with the
// processor. FFmpeg makes the reference, and the pictures have to be equal to it in every sample. With Direct3D, the decoder of
// Windows 7 leaves out the first pictures of some files, so the comparison begins at the picture of the reference that fits:
//   ffmpeg -i video.mp4 -fps_mode passthrough -pix_fmt yuv420p -f rawvideo frames.yuv
// Build: gcc -O2 -static -o mf-check.exe mf-check.c -ld3d9 -ldxva2 -lmfreadwrite -lmfplat -lmf -lmfuuid -lole32
#define COBJMACROS
#define INITGUID
#include <windows.h>
#include <d3d9.h>
#include <dxva2api.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <evr.h>
#include <stdio.h>
#include <stdlib.h>

static int failures;
#define CHECK(ok, ...) do { if (!(ok)) { failures++; printf("FAIL "); printf(__VA_ARGS__); printf("\n"); } } while (0)

static double milliseconds(void)
{
   LARGE_INTEGER f, t;
   QueryPerformanceFrequency(&f);
   QueryPerformanceCounter(&t);
   return t.QuadPart * 1e3 / f.QuadPart;
}

// The decoder finds the device through this object. Without it, the processor decodes.
static IDirect3DDeviceManager9 *share_device(IDirect3DDevice9 *device)
{
   UINT token = 0;
   IDirect3DDeviceManager9 *manager = NULL;
   HRESULT hr = DXVA2CreateDirect3DDeviceManager9(&token, &manager);
   if (SUCCEEDED(hr))
      hr = IDirect3DDeviceManager9_ResetDevice(manager, device, token);
   CHECK(SUCCEEDED(hr), "device manager: %08lx", hr);
   return manager;
}

// Counts the samples of a surface that differ. The rows of the surface may go on below the visible part.
static int compare(IDirect3DSurface9 *surface, const BYTE *want, int width, int height)
{
   D3DSURFACE_DESC d;
   D3DLOCKED_RECT l;
   HRESULT hr = IDirect3DSurface9_GetDesc(surface, &d);
   if (SUCCEEDED(hr))
      hr = IDirect3DSurface9_LockRect(surface, &l, NULL, D3DLOCK_READONLY);
   CHECK(SUCCEEDED(hr), "lock: %08lx", hr);
   if (FAILED(hr))
      return -1;
   int bad = 0;
   for (int c = 0; c < 3; c++) // Y, U, and V. The surface has U and V in turns.
      for (int y = 0; y < height >> !!c; y++, want += width >> !!c) {
         const BYTE *from = (BYTE *)l.pBits + (c ? ((int)d.Height + y) * l.Pitch : y * l.Pitch);
         BYTE row[4096]; // Reading single bytes of the surface would be slow.
         memcpy(row, from, width);
         for (int x = 0; x < width >> !!c; x++)
            bad += row[c ? 2 * x + c - 1 : x] != want[x];
      }
   IDirect3DSurface9_UnlockRect(surface);
   return bad;
}

static void test(IDirect3DDevice9 *device, const char *file, FILE *reference, int visible_width, int visible_height)
{
   WCHAR name[MAX_PATH];
   MultiByteToWideChar(CP_ACP, 0, file, -1, name, MAX_PATH);
   IDirect3DDeviceManager9 *manager = share_device(device);
   IMFAttributes *settings = NULL;
   IMFSourceReader *reader = NULL;
   IMFMediaType *type = NULL;
   HRESULT hr = MFCreateAttributes(&settings, 1);
   if (SUCCEEDED(hr))
      hr = IMFAttributes_SetUnknown(settings, &MF_SOURCE_READER_D3D_MANAGER, (IUnknown *)manager);
   if (SUCCEEDED(hr))
      hr = MFCreateSourceReaderFromURL(name, settings, &reader);
   if (SUCCEEDED(hr))
      hr = MFCreateMediaType(&type);
   if (SUCCEEDED(hr)) {
      IMFMediaType_SetGUID(type, &MF_MT_MAJOR_TYPE, &MFMediaType_Video);
      IMFMediaType_SetGUID(type, &MF_MT_SUBTYPE, &MFVideoFormat_NV12);
      hr = IMFSourceReader_SetCurrentMediaType(reader, MF_SOURCE_READER_FIRST_VIDEO_STREAM, NULL, type);
   }
   CHECK(SUCCEEDED(hr), "%s: %08lx", file, hr);
   if (FAILED(hr))
      return;

   int count = 0, surfaces = 0, compared = 0, wrong = 0, width = 0, height = 0;
   BYTE *want = NULL;
   const double start = milliseconds();
   for (;;) {
      DWORD flags = 0;
      IMFSample *sample = NULL;
      hr = IMFSourceReader_ReadSample(reader, MF_SOURCE_READER_FIRST_VIDEO_STREAM, 0, NULL, &flags, NULL, &sample);
      CHECK(SUCCEEDED(hr) && !(flags & MF_SOURCE_READERF_ERROR), "frame %d: %08lx", count, hr);
      if (FAILED(hr) || flags & (MF_SOURCE_READERF_ERROR | MF_SOURCE_READERF_ENDOFSTREAM))
         break;
      if (!sample)
         continue;
      if (!want) {
         IMFMediaType *now = NULL;
         UINT64 size = 0;
         MFVideoArea area = {0};
         if (SUCCEEDED(IMFSourceReader_GetCurrentMediaType(reader, MF_SOURCE_READER_FIRST_VIDEO_STREAM, &now))) {
            IMFMediaType_GetUINT64(now, &MF_MT_FRAME_SIZE, &size);
            width = size >> 32;
            height = (UINT32)size;
            // The whole macroblocks may be larger than what is visible.
            if (SUCCEEDED(IMFMediaType_GetBlob(now, &MF_MT_MINIMUM_DISPLAY_APERTURE, (UINT8 *)&area, sizeof(area), NULL)) && area.Area.cx) {
               width = area.Area.cx;
               height = area.Area.cy;
            }
            IMFMediaType_Release(now);
         }
         if (visible_width > 0 && visible_width <= width && visible_height > 0 && visible_height <= height) {
            width = visible_width;
            height = visible_height;
         }
         CHECK(width <= 4096, "%d samples in a line are too many", width);
         if (width > 4096)
            reference = NULL;
         want = malloc((size_t)width * height * 3 / 2 + 1);
      }
      IMFMediaBuffer *buffer = NULL;
      IDirect3DSurface9 *surface = NULL;
      if (SUCCEEDED(IMFSample_GetBufferByIndex(sample, 0, &buffer)) &&
          SUCCEEDED(MFGetService((IUnknown *)buffer, &MR_BUFFER_SERVICE, &IID_IDirect3DSurface9, (void **)&surface))) {
         surfaces++;
         const size_t size = (size_t)width * height * 3 / 2;
         if (reference && fread(want, size, 1, reference) == 1) {
            int bad = compare(surface, want, width, height);
            for (int i = 0; bad && !compared && i < 3 && fread(want, size, 1, reference) == 1; i++)
               bad = compare(surface, want, width, height);
            compared++;
            if (bad && wrong++ < 8)
               printf("  frame %d: %d samples differ\n", count, bad);
         }
         IDirect3DSurface9_Release(surface);
      }
      if (buffer)
         IMFMediaBuffer_Release(buffer);
      IMFSample_Release(sample);
      count++;
   }
   const double time = milliseconds() - start;
   printf("%s: %dx%d, %d frames in %.0f ms, %.1f per second, %d of them decoded by the graphics chip\n", file, width, height, count,
          time, count * 1e3 / time, surfaces);
   CHECK(count && surfaces == count, "the processor has decoded pictures");
   if (reference) {
      CHECK(compared && !wrong, "%d of %d frames differ", wrong, compared);
      if (compared && !wrong)
         printf("  %d frames are equal\n", compared);
   }
   free(want);
   IMFMediaType_Release(type);
   IMFSourceReader_Release(reader);
   IMFAttributes_Release(settings);
   IDirect3DDeviceManager9_Release(manager);
}

int main(int argc, char **argv)
{
   if (argc < 2) {
      printf("mf-check video.mp4 [frames.yuv|-] [width height]\n");
      return 1;
   }
   setvbuf(stdout, NULL, _IONBF, 0);
   SetErrorMode(SEM_NOGPFAULTERRORBOX); // A crash must not wait for somebody to close a message
   CoInitializeEx(NULL, COINIT_MULTITHREADED);
   HRESULT hr = MFStartup(MF_VERSION, MFSTARTUP_FULL);
   CHECK(SUCCEEDED(hr), "Media Foundation: %08lx", hr);
   IDirect3D9 *d3d = Direct3DCreate9(D3D_SDK_VERSION);
   IDirect3DDevice9 *device = NULL;
   HWND window = CreateWindowA("STATIC", "mf-check", WS_OVERLAPPEDWINDOW, 0, 0, 200, 200, NULL, NULL, NULL, NULL);
   D3DPRESENT_PARAMETERS p = {0};
   p.BackBufferWidth = p.BackBufferHeight = 64;
   p.BackBufferCount = 1;
   p.SwapEffect = D3DSWAPEFFECT_DISCARD;
   p.Windowed = TRUE;
   hr = d3d ? IDirect3D9_CreateDevice(d3d, 0, D3DDEVTYPE_HAL, window, D3DCREATE_HARDWARE_VERTEXPROCESSING | D3DCREATE_MULTITHREADED, &p,
                                      &device) : E_FAIL;
   if (FAILED(hr) && d3d)
      hr = IDirect3D9_CreateDevice(d3d, 0, D3DDEVTYPE_HAL, window, D3DCREATE_SOFTWARE_VERTEXPROCESSING | D3DCREATE_MULTITHREADED, &p, &device);
   CHECK(SUCCEEDED(hr), "device: %08lx", hr);
   if (device) {
      FILE *reference = argc > 2 && strcmp(argv[2], "-") ? fopen(argv[2], "rb") : NULL;
      test(device, argv[1], reference, argc > 4 ? atoi(argv[3]) : 0, argc > 4 ? atoi(argv[4]) : 0);
      if (reference)
         fclose(reference);
      IDirect3DDevice9_Release(device);
   }
   if (d3d)
      IDirect3D9_Release(d3d);
   MFShutdown();
   printf("%d failures\n", failures);
   return failures != 0;
}
