/*
 * audioprobe: checks Wine's audio driver from a Windows program's side.
 *
 * Build: x86_64-w64-mingw32-gcc -O1 -Wall -o audioprobe.exe audioprobe.c \
 *            -lole32 -lwinmm -ldsound -luuid
 * Run:   wine audioprobe.exe [--no-capture]
 *        wine audioprobe.exe --tone <seconds>   plays the tone only, for listening, or for
 *                                                sending the process a signal while it plays
 *
 * Plays a quiet 440 Hz tone through WASAPI (event-driven and polled), waveOut and
 * DirectSound, records a second through WASAPI, and checks that the driver is
 * winemediakit.drv, that events come every period, that the padding drains and that the
 * position advances at the stream's rate. Prints PASS/FAIL per check; the exit status is the
 * number of failures.
 */

#define COBJMACROS
#define CINTERFACE
#include <initguid.h>
#include <windows.h>
#include <mmsystem.h>
#include <mmreg.h>
#include <mmdeviceapi.h>
#include <audioclient.h>
#include <dsound.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

DEFINE_GUID(probe_CLSID_MMDeviceEnumerator, 0xbcde0395, 0xe52f, 0x467c, 0x8e, 0x3d, 0xc4, 0x57, 0x92, 0x91, 0x69, 0x2e);
DEFINE_GUID(probe_IID_IMMDeviceEnumerator, 0xa95664d2, 0x9614, 0x4f35, 0xa7, 0x46, 0xde, 0x8d, 0xb6, 0x36, 0x17, 0xe6);
DEFINE_GUID(probe_IID_IAudioClient, 0x1cb9ad4c, 0xdbfa, 0x4c32, 0xb1, 0x78, 0xc2, 0xf5, 0x68, 0xa7, 0x03, 0xb2);
DEFINE_GUID(probe_IID_IAudioRenderClient, 0xf294acfc, 0x3146, 0x4483, 0xa7, 0xbf, 0xad, 0xdc, 0xa7, 0xc2, 0x60, 0xe2);
DEFINE_GUID(probe_IID_IAudioCaptureClient, 0xc8adbd64, 0xe71e, 0x48a0, 0xa4, 0xde, 0x18, 0x5c, 0x39, 0x5c, 0xd3, 0x17);
DEFINE_GUID(probe_IID_IAudioClock, 0xcd63314f, 0x3fba, 0x4a1b, 0x81, 0x2c, 0xef, 0x96, 0x35, 0x87, 0x28, 0xe7);
DEFINE_GUID(probe_SUBTYPE_PCM, 0x00000001, 0x0000, 0x0010, 0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71);
DEFINE_GUID(probe_SUBTYPE_FLOAT, 0x00000003, 0x0000, 0x0010, 0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71);
/* DEVPKEY_Device_Driver and DEVPKEY_Device_FriendlyName (devpkey.h) */
static const PROPERTYKEY probe_PKEY_Driver =
    {{0xa45c254e, 0xdf1c, 0x4efd, {0x80, 0x20, 0x67, 0xd1, 0x46, 0xa8, 0x50, 0xe0}}, 11};
static const PROPERTYKEY probe_PKEY_FriendlyName =
    {{0xa45c254e, 0xdf1c, 0x4efd, {0x80, 0x20, 0x67, 0xd1, 0x46, 0xa8, 0x50, 0xe0}}, 14};

static int failures;

static void check(BOOL ok, const char *what, const char *detail_fmt, ...)
{
    char detail[256] = "";
    va_list args;

    va_start(args, detail_fmt);
    vsnprintf(detail, sizeof(detail), detail_fmt, args);
    va_end(args);
    printf("%s %s%s%s\n", ok ? "PASS" : "FAIL", what, detail[0] ? ": " : "", detail);
    fflush(stdout);
    if (!ok) failures++;
}

static double now_seconds(void)
{
    LARGE_INTEGER c, f;
    QueryPerformanceCounter(&c);
    QueryPerformanceFrequency(&f);
    return (double)c.QuadPart / f.QuadPart;
}

/* Writes frames of a 440 Hz tone at a fifth of full scale in the format given. */
static void fill_tone(BYTE *data, UINT32 frames, const WAVEFORMATEX *fmt, double *phase)
{
    const WAVEFORMATEXTENSIBLE *ext = (const WAVEFORMATEXTENSIBLE *)fmt;
    BOOL is_float = fmt->wFormatTag == WAVE_FORMAT_IEEE_FLOAT
        || (fmt->wFormatTag == WAVE_FORMAT_EXTENSIBLE && IsEqualGUID(&ext->SubFormat, &probe_SUBTYPE_FLOAT));
    double step = 2.0 * 3.14159265358979 * 440.0 / fmt->nSamplesPerSec;
    UINT32 i, c;

    for (i = 0; i < frames; i++)
    {
        double v = 0.2 * sin(*phase);
        *phase += step;
        for (c = 0; c < fmt->nChannels; c++)
        {
            if (is_float) { *(float *)data = (float)v; data += 4; }
            else if (fmt->wBitsPerSample == 16) { *(INT16 *)data = (INT16)(v * 32767); data += 2; }
            else if (fmt->wBitsPerSample == 8) { *data = (BYTE)(v * 127 + 128); data += 1; }
            else if (fmt->wBitsPerSample == 24)
            {
                INT32 s = (INT32)(v * 8388607);
                data[0] = s & 0xff; data[1] = (s >> 8) & 0xff; data[2] = (s >> 16) & 0xff;
                data += 3;
            }
            else { *(INT32 *)data = (INT32)(v * 2147483647.0); data += 4; }
        }
    }
}

static void make_pcm(WAVEFORMATEXTENSIBLE *fmt, DWORD rate, WORD channels, WORD bits, BOOL is_float)
{
    memset(fmt, 0, sizeof(*fmt));
    fmt->Format.wFormatTag = WAVE_FORMAT_EXTENSIBLE;
    fmt->Format.nChannels = channels;
    fmt->Format.nSamplesPerSec = rate;
    fmt->Format.wBitsPerSample = bits;
    fmt->Format.nBlockAlign = channels * bits / 8;
    fmt->Format.nAvgBytesPerSec = rate * fmt->Format.nBlockAlign;
    fmt->Format.cbSize = sizeof(*fmt) - sizeof(fmt->Format);
    fmt->Samples.wValidBitsPerSample = bits;
    fmt->dwChannelMask = channels == 1 ? SPEAKER_FRONT_CENTER : SPEAKER_FRONT_LEFT | SPEAKER_FRONT_RIGHT;
    fmt->SubFormat = is_float ? probe_SUBTYPE_FLOAT : probe_SUBTYPE_PCM;
}

static IMMDevice *default_device(IMMDeviceEnumerator *en, EDataFlow flow, const char *label)
{
    IMMDevice *dev = NULL;
    IPropertyStore *ps;
    PROPVARIANT pv;
    char name[256] = "?", driver[256] = "?";
    HRESULT hr;

    hr = IMMDeviceEnumerator_GetDefaultAudioEndpoint(en, flow, eConsole, &dev);
    if (FAILED(hr))
    {
        check(FALSE, label, "no default endpoint (%#lx)", hr);
        return NULL;
    }
    if (SUCCEEDED(IMMDevice_OpenPropertyStore(dev, STGM_READ, &ps)))
    {
        PropVariantInit(&pv);
        if (SUCCEEDED(IPropertyStore_GetValue(ps, &probe_PKEY_FriendlyName, &pv)) && pv.vt == VT_LPWSTR)
            WideCharToMultiByte(CP_UTF8, 0, pv.pwszVal, -1, name, sizeof(name), NULL, NULL);
        PropVariantClear(&pv);
        if (SUCCEEDED(IPropertyStore_GetValue(ps, &probe_PKEY_Driver, &pv)) && pv.vt == VT_LPWSTR)
            WideCharToMultiByte(CP_UTF8, 0, pv.pwszVal, -1, driver, sizeof(driver), NULL, NULL);
        PropVariantClear(&pv);
        IPropertyStore_Release(ps);
    }
    check(strstr(driver, "winemediakit") != NULL, label, "\"%s\", driver %s", name, driver);
    return dev;
}

/* Event-driven shared stream in the mix format: events every period, padding, position. */
static void test_render_event(IMMDevice *dev)
{
    IAudioClient *ac = NULL;
    IAudioRenderClient *rc = NULL;
    IAudioClock *clock = NULL;
    WAVEFORMATEX *mix = NULL, *closest = NULL;
    WAVEFORMATEXTENSIBLE fmt;
    REFERENCE_TIME def_period, min_period;
    UINT32 bufsize, padding, events = 0, timeouts = 0;
    UINT64 freq, pos0, pos1, qpc;
    double phase = 0, t0, t1, rate;
    HANDLE event = CreateEventW(NULL, FALSE, FALSE, NULL);
    BYTE *data;
    HRESULT hr;

    if (FAILED(hr = IMMDevice_Activate(dev, &probe_IID_IAudioClient, CLSCTX_ALL, NULL, (void **)&ac)))
    {
        check(FALSE, "render: activate", "%#lx", hr);
        return;
    }

    hr = IAudioClient_GetMixFormat(ac, &mix);
    check(SUCCEEDED(hr) && mix->nSamplesPerSec >= 8000 && mix->nChannels >= 1, "render: mix format",
          "%#lx, %lu Hz, %u channels, %u bits", hr, mix ? mix->nSamplesPerSec : 0,
          mix ? mix->nChannels : 0, mix ? mix->wBitsPerSample : 0);
    if (FAILED(hr)) goto done;

    hr = IAudioClient_GetDevicePeriod(ac, &def_period, &min_period);
    check(hr == S_OK, "render: device period", "default %.1f ms, minimum %.1f ms",
          def_period / 10000.0, min_period / 10000.0);

    hr = IAudioClient_IsFormatSupported(ac, AUDCLNT_SHAREMODE_SHARED, mix, &closest);
    check(hr == S_OK, "render: mix format supported", "%#lx", hr);
    CoTaskMemFree(closest); closest = NULL;

    make_pcm(&fmt, mix->nSamplesPerSec, mix->nChannels, 16, FALSE);
    hr = IAudioClient_IsFormatSupported(ac, AUDCLNT_SHAREMODE_SHARED, &fmt.Format, &closest);
    check(hr == S_OK, "render: 16-bit at the mix rate supported", "%#lx", hr);
    CoTaskMemFree(closest); closest = NULL;

    make_pcm(&fmt, mix->nSamplesPerSec, mix->nChannels, 24, FALSE);
    hr = IAudioClient_IsFormatSupported(ac, AUDCLNT_SHAREMODE_SHARED, &fmt.Format, &closest);
    check(hr == S_OK, "render: packed 24-bit at the mix rate supported", "%#lx", hr);
    CoTaskMemFree(closest); closest = NULL;

    hr = IAudioClient_IsFormatSupported(ac, AUDCLNT_SHAREMODE_EXCLUSIVE, mix, NULL);
    check(FAILED(hr), "render: exclusive mode refused", "%#lx", hr);

    hr = IAudioClient_Initialize(ac, AUDCLNT_SHAREMODE_SHARED, AUDCLNT_STREAMFLAGS_EVENTCALLBACK,
                                 0, 0, mix, NULL);
    check(hr == S_OK, "render: initialize, event-driven", "%#lx", hr);
    if (FAILED(hr)) goto done;

    IAudioClient_SetEventHandle(ac, event);
    IAudioClient_GetBufferSize(ac, &bufsize);
    IAudioClient_GetService(ac, &probe_IID_IAudioRenderClient, (void **)&rc);
    IAudioClient_GetService(ac, &probe_IID_IAudioClock, (void **)&clock);
    IAudioClock_GetFrequency(clock, &freq);

    if (SUCCEEDED(IAudioRenderClient_GetBuffer(rc, bufsize, &data)))
    {
        fill_tone(data, bufsize, mix, &phase);
        IAudioRenderClient_ReleaseBuffer(rc, bufsize, 0);
    }

    hr = IAudioClient_Start(ac);
    check(hr == S_OK, "render: start", "%#lx", hr);

    /* Let the stream settle (50 events) before measuring. */
    t0 = t1 = now_seconds();
    pos0 = 0;
    while (now_seconds() - t0 < 2.5)
    {
        if (WaitForSingleObject(event, 500) != WAIT_OBJECT_0) { timeouts++; continue; }
        events++;
        IAudioClient_GetCurrentPadding(ac, &padding);
        if (bufsize - padding && SUCCEEDED(IAudioRenderClient_GetBuffer(rc, bufsize - padding, &data)))
        {
            fill_tone(data, bufsize - padding, mix, &phase);
            IAudioRenderClient_ReleaseBuffer(rc, bufsize - padding, 0);
        }
        if (events == 50)
        {
            IAudioClock_GetPosition(clock, &pos0, &qpc);
            t1 = now_seconds();
        }
    }
    IAudioClock_GetPosition(clock, &pos1, &qpc);
    t0 = now_seconds();
    rate = (double)(pos1 - pos0) / freq * mix->nSamplesPerSec / (t0 - t1);
    check(timeouts == 0 && events > 2.5 * 10000000.0 / def_period * 0.7, "render: events every period",
          "%u events in 2.5 s, %u timeouts of 500 ms", events, timeouts);
    check(fabs(rate / mix->nSamplesPerSec - 1.0) < 0.05, "render: position advances at the rate",
          "%.0f frames/s for %lu Hz", rate, mix->nSamplesPerSec);

    /* Write nothing more: the padding must drain. */
    Sleep(2 * bufsize * 1000 / mix->nSamplesPerSec + 100);
    IAudioClient_GetCurrentPadding(ac, &padding);
    check(padding == 0, "render: padding drains", "%u frames left of %u", padding, bufsize);

    hr = IAudioClient_Stop(ac);
    check(hr == S_OK, "render: stop", "%#lx", hr);
    hr = IAudioClient_Reset(ac);
    check(hr == S_OK, "render: reset", "%#lx", hr);
    IAudioClock_GetPosition(clock, &pos0, &qpc);
    check(pos0 == 0, "render: position 0 after reset", "%llu", (unsigned long long)pos0);
    hr = IAudioClient_Start(ac);
    check(hr == S_OK, "render: start again", "%#lx", hr);
    IAudioClient_Stop(ac);

done:
    if (clock) IAudioClock_Release(clock);
    if (rc) IAudioRenderClient_Release(rc);
    if (ac) IAudioClient_Release(ac);
    CoTaskMemFree(mix);
    CloseHandle(event);
}

/* Polled stream at another rate and format, converted by the system mixer. */
static void test_render_convert(IMMDevice *dev, DWORD rate, WORD bits, BOOL is_float)
{
    IAudioClient *ac = NULL;
    IAudioRenderClient *rc = NULL;
    IAudioClock *clock = NULL;
    WAVEFORMATEXTENSIBLE fmt;
    UINT32 bufsize, padding;
    UINT64 freq, pos, qpc;
    double phase = 0, t0;
    char what[96];
    BYTE *data;
    HRESULT hr;

    snprintf(what, sizeof(what), "render: %lu Hz %u-bit%s, converted", rate, bits, is_float ? " float" : "");
    make_pcm(&fmt, rate, 2, bits, is_float);
    if (FAILED(hr = IMMDevice_Activate(dev, &probe_IID_IAudioClient, CLSCTX_ALL, NULL, (void **)&ac)))
    {
        check(FALSE, what, "activate %#lx", hr);
        return;
    }
    hr = IAudioClient_Initialize(ac, AUDCLNT_SHAREMODE_SHARED,
                                 AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM | AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY,
                                 2000000, 0, &fmt.Format, NULL);
    if (FAILED(hr))
    {
        check(FALSE, what, "initialize %#lx", hr);
        IAudioClient_Release(ac);
        return;
    }
    IAudioClient_GetBufferSize(ac, &bufsize);
    IAudioClient_GetService(ac, &probe_IID_IAudioRenderClient, (void **)&rc);
    IAudioClient_GetService(ac, &probe_IID_IAudioClock, (void **)&clock);
    IAudioClock_GetFrequency(clock, &freq);
    IAudioClient_Start(ac);

    t0 = now_seconds();
    while (now_seconds() - t0 < 1.0)
    {
        IAudioClient_GetCurrentPadding(ac, &padding);
        if (bufsize - padding && SUCCEEDED(IAudioRenderClient_GetBuffer(rc, bufsize - padding, &data)))
        {
            fill_tone(data, bufsize - padding, &fmt.Format, &phase);
            IAudioRenderClient_ReleaseBuffer(rc, bufsize - padding, 0);
        }
        Sleep(10);
    }
    IAudioClock_GetPosition(clock, &pos, &qpc);
    IAudioClient_Stop(ac);
    check(pos / (double)freq > 0.8, what, "%.2f s played in 1 s", pos / (double)freq);

    IAudioClock_Release(clock);
    IAudioRenderClient_Release(rc);
    IAudioClient_Release(ac);
}

static void test_waveout(void)
{
    WAVEFORMATEX fmt = {WAVE_FORMAT_PCM, 2, 44100, 44100 * 4, 4, 16, 0};
    HANDLE event = CreateEventW(NULL, FALSE, FALSE, NULL);
    static BYTE buffer[44100 * 4 / 2];
    WAVEHDR hdr = {(char *)buffer, sizeof(buffer)};
    double phase = 0, t0;
    HWAVEOUT wo;
    MMRESULT mr;

    check(waveOutGetNumDevs() >= 1, "waveOut: devices", "%u", waveOutGetNumDevs());
    mr = waveOutOpen(&wo, WAVE_MAPPER, &fmt, (DWORD_PTR)event, 0, CALLBACK_EVENT);
    check(mr == MMSYSERR_NOERROR, "waveOut: open 44100 Hz 16-bit", "%u", mr);
    if (mr) return;
    fill_tone(buffer, sizeof(buffer) / 4, &fmt, &phase);
    waveOutPrepareHeader(wo, &hdr, sizeof(hdr));
    waveOutWrite(wo, &hdr, sizeof(hdr));
    t0 = now_seconds();
    while (!(hdr.dwFlags & WHDR_DONE) && now_seconds() - t0 < 3.0)
        WaitForSingleObject(event, 100);
    check(hdr.dwFlags & WHDR_DONE, "waveOut: 0.5 s buffer played", "in %.2f s", now_seconds() - t0);
    waveOutUnprepareHeader(wo, &hdr, sizeof(hdr));
    waveOutClose(wo);
    CloseHandle(event);
}

static void test_dsound(void)
{
    WAVEFORMATEX fmt = {WAVE_FORMAT_PCM, 2, 44100, 44100 * 4, 4, 16, 0};
    DSBUFFERDESC desc = {sizeof(desc)};
    IDirectSound *ds = NULL;
    IDirectSoundBuffer *buf = NULL;
    DWORD play0, play1, write, bytes1, bytes2;
    void *p1, *p2;
    double phase = 0;
    HRESULT hr;

    hr = DirectSoundCreate(NULL, &ds, NULL);
    check(hr == DS_OK, "dsound: create", "%#lx", hr);
    if (FAILED(hr)) return;
    IDirectSound_SetCooperativeLevel(ds, GetDesktopWindow(), DSSCL_PRIORITY);
    desc.dwFlags = DSBCAPS_GETCURRENTPOSITION2 | DSBCAPS_GLOBALFOCUS;
    desc.dwBufferBytes = fmt.nAvgBytesPerSec;
    desc.lpwfxFormat = &fmt;
    hr = IDirectSound_CreateSoundBuffer(ds, &desc, &buf, NULL);
    check(hr == DS_OK, "dsound: secondary buffer", "%#lx", hr);
    if (SUCCEEDED(hr))
    {
        if (SUCCEEDED(IDirectSoundBuffer_Lock(buf, 0, desc.dwBufferBytes, &p1, &bytes1, &p2, &bytes2, 0)))
        {
            fill_tone(p1, bytes1 / 4, &fmt, &phase);
            IDirectSoundBuffer_Unlock(buf, p1, bytes1, p2, bytes2);
        }
        IDirectSoundBuffer_Play(buf, 0, 0, 0);
        Sleep(100);
        IDirectSoundBuffer_GetCurrentPosition(buf, &play0, &write);
        Sleep(400);
        IDirectSoundBuffer_GetCurrentPosition(buf, &play1, &write);
        IDirectSoundBuffer_Stop(buf);
        check(play1 > play0, "dsound: play position advances", "%lu -> %lu bytes", play0, play1);
        IDirectSoundBuffer_Release(buf);
    }
    IDirectSound_Release(ds);
}

static void test_capture(IMMDevice *dev)
{
    IAudioClient *ac = NULL;
    IAudioCaptureClient *cc = NULL;
    WAVEFORMATEX *mix = NULL;
    UINT32 packet, frames, total = 0;
    DWORD flags;
    double t0;
    BYTE *data;
    HRESULT hr;

    if (FAILED(hr = IMMDevice_Activate(dev, &probe_IID_IAudioClient, CLSCTX_ALL, NULL, (void **)&ac)))
    {
        check(FALSE, "capture: activate", "%#lx", hr);
        return;
    }
    hr = IAudioClient_GetMixFormat(ac, &mix);
    check(SUCCEEDED(hr), "capture: mix format", "%#lx, %lu Hz, %u channels", hr,
          mix ? mix->nSamplesPerSec : 0, mix ? mix->nChannels : 0);
    if (FAILED(hr)) goto done;
    hr = IAudioClient_Initialize(ac, AUDCLNT_SHAREMODE_SHARED, 0, 1000000, 0, mix, NULL);
    check(hr == S_OK, "capture: initialize", "%#lx", hr);
    if (FAILED(hr)) goto done;
    IAudioClient_GetService(ac, &probe_IID_IAudioCaptureClient, (void **)&cc);
    hr = IAudioClient_Start(ac);
    check(hr == S_OK, "capture: start", "%#lx", hr);

    t0 = now_seconds();
    while (now_seconds() - t0 < 1.5)
    {
        while (SUCCEEDED(IAudioCaptureClient_GetNextPacketSize(cc, &packet)) && packet)
        {
            if (FAILED(IAudioCaptureClient_GetBuffer(cc, &data, &frames, &flags, NULL, NULL))) break;
            total += frames;
            IAudioCaptureClient_ReleaseBuffer(cc, frames);
        }
        Sleep(10);
    }
    IAudioClient_Stop(ac);
    check(total > mix->nSamplesPerSec * 1.5 * 0.7, "capture: frames arrive",
          "%u frames in 1.5 s at %lu Hz", total, mix->nSamplesPerSec);
    hr = IAudioClient_Reset(ac);
    check(hr == S_OK, "capture: reset", "%#lx", hr);

done:
    if (cc) IAudioCaptureClient_Release(cc);
    if (ac) IAudioClient_Release(ac);
    CoTaskMemFree(mix);
}

/* Plays the tone through an event-driven stream for the given time; no checks. */
static int play_tone(IMMDevice *dev, double seconds)
{
    IAudioClient *ac = NULL;
    IAudioRenderClient *rc = NULL;
    WAVEFORMATEX *mix = NULL;
    HANDLE event = CreateEventW(NULL, FALSE, FALSE, NULL);
    UINT32 bufsize, padding;
    double phase = 0, t0;
    BYTE *data;

    if (FAILED(IMMDevice_Activate(dev, &probe_IID_IAudioClient, CLSCTX_ALL, NULL, (void **)&ac))
        || FAILED(IAudioClient_GetMixFormat(ac, &mix))
        || FAILED(IAudioClient_Initialize(ac, AUDCLNT_SHAREMODE_SHARED, AUDCLNT_STREAMFLAGS_EVENTCALLBACK,
                                          0, 0, mix, NULL)))
        return 1;
    IAudioClient_SetEventHandle(ac, event);
    IAudioClient_GetBufferSize(ac, &bufsize);
    IAudioClient_GetService(ac, &probe_IID_IAudioRenderClient, (void **)&rc);
    printf("playing 440 Hz for %.0f s\n", seconds);
    fflush(stdout);
    IAudioClient_Start(ac);
    t0 = now_seconds();
    while (now_seconds() - t0 < seconds)
    {
        WaitForSingleObject(event, 500);
        IAudioClient_GetCurrentPadding(ac, &padding);
        if (bufsize - padding && SUCCEEDED(IAudioRenderClient_GetBuffer(rc, bufsize - padding, &data)))
        {
            fill_tone(data, bufsize - padding, mix, &phase);
            IAudioRenderClient_ReleaseBuffer(rc, bufsize - padding, 0);
        }
    }
    IAudioClient_Stop(ac);
    IAudioRenderClient_Release(rc);
    IAudioClient_Release(ac);
    CoTaskMemFree(mix);
    printf("done\n");
    return 0;
}

int main(int argc, char **argv)
{
    IMMDeviceEnumerator *en = NULL;
    IMMDevice *dev;
    BOOL no_capture = argc > 1 && !strcmp(argv[1], "--no-capture");
    HRESULT hr;

    CoInitializeEx(NULL, COINIT_MULTITHREADED);
    hr = CoCreateInstance(&probe_CLSID_MMDeviceEnumerator, NULL, CLSCTX_ALL,
                          &probe_IID_IMMDeviceEnumerator, (void **)&en);
    check(hr == S_OK, "MMDeviceEnumerator", "%#lx", hr);
    if (FAILED(hr)) return failures;

    if (argc > 2 && !strcmp(argv[1], "--tone"))
    {
        if (!(dev = default_device(en, eRender, "render endpoint"))) return failures;
        return play_tone(dev, atof(argv[2]));
    }

    if ((dev = default_device(en, eRender, "render endpoint")))
    {
        test_render_event(dev);
        test_render_convert(dev, 44100, 16, FALSE);
        test_render_convert(dev, 22050, 8, FALSE);
        test_render_convert(dev, 96000, 32, TRUE);
        IMMDevice_Release(dev);
    }

    test_waveout();
    test_dsound();

    if (!no_capture && (dev = default_device(en, eCapture, "capture endpoint")))
    {
        test_capture(dev);
        IMMDevice_Release(dev);
    }

    check(midiOutGetNumDevs() == 0, "MIDI out: no devices, no crash", "%u", midiOutGetNumDevs());

    IMMDeviceEnumerator_Release(en);
    CoUninitialize();
    printf("%d failure(s)\n", failures);
    return failures;
}
