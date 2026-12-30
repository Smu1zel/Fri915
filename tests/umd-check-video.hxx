// MS-PL. The part of umd-check about video decoding and processing.
#pragma once

static UINT video_caps(D3DDDICAPS_TYPE type, void* info)
{
    UINT n = 99;
    const D3DDDIARG_GETCAPS a = {type, info, &n, sizeof(n)};
    OK(adapter_functions.pfnGetCaps(adapter, &a));
    return n;
}

enum { VIDEO_W = 720, VIDEO_H = 480, COLUMNS = VIDEO_W / 16, ROWS = VIDEO_H / 16, MBS = COLUMNS * ROWS };
static BYTE params[256], controls[MBS * 32], residuals[MBS * 768];

// Fills in the macroblocks of a picture. Returns how many there are.
static UINT macroblocks(UINT type, UINT total, UINT* used)
{
    const UINT size = type ? 32 : 16, block = type ? 128 : 64;
    UINT count = 0;
    *used = 0;
    for (UINT at = 0; at < total; ++count)
    {
        WORD* m = (WORD*)(controls + count * size);
        const UINT run = type && !(count % 7) ? std::min(count % 300 % 256, total - at - 1) : 0;
        const UINT pattern = type ? count * 5 & 63 : 63;
        UINT kind = 1; // Intra, forward 2, backward 4
        if (type == 2) kind = 2 + count % 3 * 2;
        else if (type) kind = count % 4 ? 2 : count % 8 ? 0 : 1;
        if (!(count % 50) && *used + 128 < sizeof(residuals) / 2) *used += 128; // A gap
        m[0] = (WORD)at;
        m[1] = (WORD)(kind | (count & 1) << 5 | (count % 3 + 1) << 8 | (count & 15) << 12);
        *(DWORD*)(m + 2) = *used / 4 | run << 24;
        m[4] = (WORD)(pattern << 6);
        for (UINT v = 0; type && v < 8; ++v) m[8 + v] = (WORD)((count * 37 + v * 11) % 97 - 48);
        for (UINT b = 0; b < 6; ++b) *used += pattern >> b & 1 ? block : 0;
        at += run + 1;
    }
    return count;
}

// I, P and B, as frames and as fields, with every kind of vector
static void decode_pictures(HANDLE decoder, HANDLE frames)
{
    HANDLE buffers[3] = {
        create((D3DFORMAT)150, 1, FLAG(DecodeCompressedBuffer), {surf(256, 1, 0, params, 256)}),
        create((D3DFORMAT)151, 1, FLAG(DecodeCompressedBuffer), {surf(COLUMNS * 32, ROWS, 0, controls, COLUMNS * 32)}),
        create((D3DFORMAT)152, 1, FLAG(DecodeCompressedBuffer), {surf(COLUMNS * 384, ROWS * 2, 0, residuals, COLUMNS * 384)}),
    };
    for (UINT n = 0; n < 40; ++n)
    {
        const UINT type = n % 3, structure = n / 3 % 3 + 1, field = structure != 3;
        const UINT total = field ? MBS / 2 : MBS;
        const D3DDDIARG_SETDECODERENDERTARGET st = {decoder, frames, 2};
        D3DDDIARG_DECODEBEGINFRAME begin = {decoder};
        D3DDDIARG_DECODEENDFRAME end = {decoder};
        const WORD head[6] = {2, 2, (WORD)(type ? 0 : 0xffff), (WORD)(type == 2 ? 1 : 0xffff), COLUMNS - 1,
                              (WORD)(total / COLUMNS - 1)};
        memset(params, 0, sizeof(params));
        memcpy(params, head, sizeof(head));
        params[12] = params[13] = 15;
        params[14] = params[15] = params[16] = 7;
        params[17] = (BYTE)structure;
        params[18] = field && n % 2;
        params[19] = !type;
        params[20] = type == 2;
        UINT used;
        const UINT count = macroblocks(type, total, &used), sizes[3] = {53, count * (type ? 32 : 16), used};
        DXVADDI_DECODEBUFFERDESC d[3] = {};
        for (UINT i = 0; i < 3; ++i)
        {
            d[i].hBuffer = buffers[i];
            d[i].CompressedBufferType = (D3DDDIFORMAT)(150 + i);
            d[i].DataSize = sizes[i];
            d[i].NumMBsInBuffer = i ? count : 0;
        }
        D3DDDIARG_DECODEEXECUTE e = {decoder, 3, d};
        const unsigned before = videos;
        OK(f.pfnSetDecodeRenderTarget(dev, &st));
        OK(f.pfnDecodeBeginFrame(dev, &begin));
        OK(f.pfnDecodeExecute(dev, &e));
        expect(videos > before, "nothing was decoded");
        // Nonsense must not reach the kernel driver.
        const unsigned decoded = videos;
        *(WORD*)controls = (WORD)total;
        expect(FAILED(f.pfnDecodeExecute(dev, &e)), "took a macroblock outside of the picture");
        *(WORD*)controls = 0;
        d[1].NumMBsInBuffer = MBS * 9;
        expect(FAILED(f.pfnDecodeExecute(dev, &e)), "took too many macroblocks");
        d[1].DataSize = sizeof(controls) + 1;
        expect(FAILED(f.pfnDecodeExecute(dev, &e)), "read behind the buffer");
        expect(videos == decoded, "submitted nonsense");
        OK(f.pfnDecodeEndFrame(dev, &end));
    }
    for (HANDLE b : buffers) destroy(b);
}

// Locks, fills, copies, converts and processes a surface of this format
static void process_format(D3DFORMAT four, HANDLE rt)
{
    static BYTE memory[128 * 128 * 4];
    static DXVADDI_VIDEOSAMPLE samples[3];
    const RECT all = {0, 0, 50, 34}, to = {-8, 4, 90, 60}, odd = {2, 2, 40, 30};
    HANDLE a = create(four, 2, 0, {surf(50, 34)}), c = create(four, 2, 0, {surf(50, 34)}), b = create(four, 2, 0, {surf(50, 34)});
    HANDLE m = create(four, 1, 0, {surf(50, 34, 0, memory, 256)});
    D3DDDIARG_LOCK l = {};
    l.hResource = a;
    OK(f.pfnLock(dev, &l));
    const D3DDDIARG_UNLOCK u = {a, 0};
    OK(f.pfnUnlock(dev, &u));
    const D3DDDIARG_COLORFILL fill = {a, 0, odd, 0xff102030};
    OK(f.pfnColorFill(dev, &fill));
    D3DDDIARG_BLT blt = {};
    blt.SrcRect = blt.DstRect = odd;
    HANDLE const ways[3][2] = {{a, b}, {a, m}, {m, b}};
    for (HANDLE const* w : ways)
    {
        blt.hSrcResource = w[0];
        blt.hDstResource = w[1];
        OK(f.pfnBlt(dev, &blt));
    }
    if (four != MAKEFOURCC('A', 'I', '4', '4')) // Needs a palette
    {
        blt.hSrcResource = b;
        blt.hDstResource = rt;
        blt.SrcRect = all;
        blt.DstRect = {0, 0, SIDE, SIDE};
        blt.Flags.Linear = 1;
        OK(f.pfnBlt(dev, &blt));
    }
    // Adaptive, bob and progressive. The first one takes the picture before, too.
    GUID guids[3] = {};
    DXVADDI_VIDEODESC desc = {};
    desc.Format = (D3DDDIFORMAT)four;
    const D3DDDIARG_GETCAPS list = {D3DDDICAPS_GETVIDEOPROCESSORDEVICEGUIDS, &desc, guids, sizeof(guids)};
    OK(adapter_functions.pfnGetCaps(adapter, &list));
  for (UINT way = 0; way < 3; ++way)
  {
    DXVADDI_VIDEOPROCESSORINPUT input = {};
    DXVADDI_VIDEOPROCESSORCAPS caps = {};
    input.pVideoProcGuid = &guids[way];
    input.VideoDesc = desc;
    input.RenderTargetFormat = D3DDDIFMT_X8R8G8B8;
    const D3DDDIARG_GETCAPS query = {D3DDDICAPS_GETVIDEOPROCESSORCAPS, &input, &caps, sizeof(caps)};
    OK(adapter_functions.pfnGetCaps(adapter, &query));
    expect(caps.NumBackwardRefSamples == !way && !caps.NumForwardRefSamples, "references of processor %u", way);
    D3DDDIARG_CREATEVIDEOPROCESSDEVICE cp = {};
    cp.pVideoProcGuid = &guids[way];
    cp.VideoDesc.Format = (D3DDDIFORMAT)four;
    cp.RenderTargetFormat = D3DDDIFMT_X8R8G8B8;
    OK(f.pfnCreateVideoProcessDevice(dev, &cp));
    D3DDDIARG_SETVIDEOPROCESSRENDERTARGET st = {cp.hVideoProcess, rt, 0};
    OK(f.pfnSetVideoProcessRenderTarget(dev, &st));
    OK(f.pfnVideoProcessBeginFrame(dev, cp.hVideoProcess));
    for (UINT i = 0; i < 3; ++i) // The one before, the one to show and a substream
    {
        samples[i].Start = i ? 0 : -100;
        samples[i].End = i ? 100 : 0;
        samples[i].SampleFormat.SampleFormat = i > 1 ? DXVADDI_SampleSubStream : DXVADDI_SampleFieldInterleavedOddFirst;
        samples[i].SrcResource = i > 1 ? b : i ? a : c;
        samples[i].SrcRect = all;
        samples[i].DstRect = to;
        samples[i].PlanarAlpha.ll = i > 1 ? 0x8000 : 0x10000;
    }
    D3DDDIARG_VIDEOPROCESSBLT pb = {};
    pb.hVideoProcess = cp.hVideoProcess;
    pb.TargetRect = {0, 0, SIDE, SIDE};
    pb.ProcAmpValues.Contrast.ll = pb.ProcAmpValues.Saturation.ll = pb.Alpha.ll = 0x10000;
    pb.pSrcSurfaces = samples + (way ? 1 : 0);
    pb.NumSrcSurfaces = way ? 2 : 3;
    for (pb.TargetFrame = 0; pb.TargetFrame < 100; pb.TargetFrame += 50) OK(f.pfnVideoProcessBlt(dev, &pb));
    D3DDDIARG_VIDEOPROCESSENDFRAME end = {cp.hVideoProcess};
    OK(f.pfnVideoProcessEndFrame(dev, &end));
    OK(f.pfnDestroyVideoProcessDevice(dev, cp.hVideoProcess));
  }
    destroy(a);
    destroy(b);
    destroy(c);
    destroy(m);
}

static void video()
{
    const D3DFORMAT imc3 = (D3DFORMAT)MAKEFOURCC('I', 'M', 'C', '3');
    GUID motion = {0xe6a9f44b, 0x61b0, 0x4563, {0x9e, 0xa4, 0x63, 0xd2, 0xa3, 0xc6, 0xfe, 0x66}};

    step = "video capabilities";
    DXVADDI_DECODEINPUT input = {};
    input.pGuid = &motion;
    input.VideoDesc.SampleWidth = VIDEO_W;
    input.VideoDesc.SampleHeight = VIDEO_H;
    input.VideoDesc.Format = (D3DDDIFORMAT)imc3;
    expect(video_caps(D3DDDICAPS_GETDECODEGUIDCOUNT, NULL) == (tiles && !gen4), "decoders");
    expect(video_caps(D3DDDICAPS_GETDECODERTFORMATCOUNT, &motion) == (tiles && !gen4), "decoder formats");
    expect(video_caps(D3DDDICAPS_GETDECODECONFIGURATIONCOUNT, &input) == (tiles && !gen4), "decoder settings");
    input.VideoDesc.SampleWidth = 2048;
    expect(!video_caps(D3DDDICAPS_GETDECODECONFIGURATIONCOUNT, &input), "decoder for 128 macroblocks");
    DXVADDI_VIDEODESC desc = {};
    desc.Format = D3DDDIFMT_X8R8G8B8;
    expect(video_caps(D3DDDICAPS_GETVIDEOPROCESSORDEVICEGUIDCOUNT, &desc) == 1, "processors for RGB");
    desc.Format = (D3DDDIFORMAT)imc3;
    expect(video_caps(D3DDDICAPS_GETVIDEOPROCESSORDEVICEGUIDCOUNT, &desc) == 3, "processors for YUV");

    step = "decoder";
    D3DDDIARG_CREATEDECODEDEVICE cd = {};
    DXVADDI_CONFIGPICTUREDECODE settings = {};
    cd.pGuid = &motion;
    cd.VideoDesc = desc;
    cd.VideoDesc.SampleWidth = VIDEO_W;
    cd.VideoDesc.SampleHeight = VIDEO_H;
    cd.pConfig = &settings;
    const HRESULT made = f.pfnCreateDecodeDevice(dev, &cd);
    expect(SUCCEEDED(made) == (tiles && !gen4), "create: %08lx", (unsigned long)made);
    HANDLE frames = create(imc3, 2, FLAG(DecodeRenderTarget),
                           {surf(VIDEO_W, VIDEO_H), surf(VIDEO_W, VIDEO_H), surf(VIDEO_W, VIDEO_H)});
    if (SUCCEEDED(made))
    {
        decode_pictures(cd.hDecode, frames);
        OK(f.pfnDestroyDecodeDevice(dev, cd.hDecode));
    }
    destroy(frames);

    step = "video processors";
    HANDLE rt = create(D3DFMT_X8R8G8B8, 0, FLAG(RenderTarget), {surf(SIDE, SIDE)});
    const DWORD formats[] = {MAKEFOURCC('N', 'V', '1', '2'), MAKEFOURCC('Y', 'V', '1', '2'), imc3, D3DFMT_YUY2, D3DFMT_UYVY,
                             MAKEFOURCC('A', 'Y', 'U', 'V'), MAKEFOURCC('A', 'I', '4', '4')};
    for (DWORD four : formats) process_format((D3DFORMAT)four, rt);
    destroy(rt);
}
