/*
 * audioprobe: checks Wine's audio driver from a Windows program's side.
 *
 * Build: x86_64-w64-mingw32-gcc -O1 -Wall -o audioprobe.exe audioprobe.c \
 *            -lole32 -lwinmm -ldsound -luuid
 * Run:   wine audioprobe.exe [--no-capture]
 *        wine audioprobe.exe --tone <seconds>   plays the tone only, for listening, or for
 *                                                sending the process a signal while it plays
 *
 * Plays a quiet 440 Hz tone through WASAPI (shared: event-driven, at the low-latency minimum
 * period and polled; exclusive, straight to the card), waveOut and DirectSound, records
 * through WASAPI (shared and exclusive), and checks that the driver is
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
DEFINE_GUID(probe_IID_IAudioClient3, 0x7ed4ee07, 0x8e67, 0x4cd4, 0x8c, 0x1a, 0x2b, 0x7a, 0x59, 0x87, 0xad, 0x42);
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

/* The mix format with one channel, as JUCE asks for one: float, the mix format's mask. */
static void mono_of(WAVEFORMATEXTENSIBLE *fmt, const WAVEFORMATEX *mix)
{
    make_pcm(fmt, mix->nSamplesPerSec, 1, 32, TRUE);
    if (mix->wFormatTag == WAVE_FORMAT_EXTENSIBLE)
        fmt->dwChannelMask = ((const WAVEFORMATEXTENSIBLE *)mix)->dwChannelMask;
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

/* Plays an initialized event-driven render stream for the given time, writing on every
 * event: as much as there is room for (shared), or the whole buffer (exclusive, where the
 * client fills one buffer per event). Checks the events, the position and that the client
 * never found the buffer empty (shared) or could always get a whole buffer (exclusive). */
static void run_render_events(const char *label, IAudioClient *ac, const WAVEFORMATEX *fmt,
                              REFERENCE_TIME period, BOOL exclusive, double seconds)
{
    IAudioRenderClient *rc = NULL;
    IAudioClock *clock = NULL;
    HANDLE event = CreateEventW(NULL, FALSE, FALSE, NULL);
    REFERENCE_TIME latency = 0;
    UINT32 bufsize, padding, frames, events = 0, timeouts = 0, empty = 0, refused = 0;
    UINT64 freq, pos0 = 0, pos1, qpc;
    double phase = 0, t0, t1, rate;
    char what[128];
    BYTE *data;
    HRESULT hr;

    IAudioClient_SetEventHandle(ac, event);
    IAudioClient_GetBufferSize(ac, &bufsize);
    IAudioClient_GetStreamLatency(ac, &latency);
    IAudioClient_GetService(ac, &probe_IID_IAudioRenderClient, (void **)&rc);
    IAudioClient_GetService(ac, &probe_IID_IAudioClock, (void **)&clock);
    IAudioClock_GetFrequency(clock, &freq);
    snprintf(what, sizeof(what), "%s: buffer and latency", label);
    check(bufsize > 0, what, "period %.2f ms, buffer %u frames (%.2f ms), stream latency %.2f ms",
          period / 10000.0, bufsize, bufsize * 1000.0 / fmt->nSamplesPerSec, latency / 10000.0);

    if (SUCCEEDED(IAudioRenderClient_GetBuffer(rc, bufsize, &data)))
    {
        fill_tone(data, bufsize, fmt, &phase);
        IAudioRenderClient_ReleaseBuffer(rc, bufsize, 0);
    }
    hr = IAudioClient_Start(ac);
    snprintf(what, sizeof(what), "%s: start", label);
    check(hr == S_OK, what, "%#lx", hr);

    t0 = t1 = now_seconds();
    while (now_seconds() - t0 < seconds)
    {
        if (WaitForSingleObject(event, 500) != WAIT_OBJECT_0) { timeouts++; continue; }
        events++;
        if (exclusive)
            frames = bufsize;
        else
        {
            IAudioClient_GetCurrentPadding(ac, &padding);
            if (events > 20 && !padding) empty++;
            frames = bufsize - padding;
        }
        if (!frames) continue;
        if (SUCCEEDED(hr = IAudioRenderClient_GetBuffer(rc, frames, &data)))
        {
            fill_tone(data, frames, fmt, &phase);
            IAudioRenderClient_ReleaseBuffer(rc, frames, 0);
        }
        else if (events > 1)
            refused++;
        if (events == 20)
        {
            IAudioClock_GetPosition(clock, &pos0, &qpc);
            t1 = now_seconds();
        }
    }
    IAudioClock_GetPosition(clock, &pos1, &qpc);
    t0 = now_seconds();
    IAudioClient_Stop(ac);

    rate = (double)(pos1 - pos0) / freq * fmt->nSamplesPerSec / (t0 - t1);
    snprintf(what, sizeof(what), "%s: events every period", label);
    check(timeouts == 0 && events > seconds * 10000000.0 / period * 0.7, what,
          "%u events in %.1f s (%.0f expected), %u timeouts", events, seconds,
          seconds * 10000000.0 / period, timeouts);
    snprintf(what, sizeof(what), "%s: position advances at the rate", label);
    check(fabs(rate / fmt->nSamplesPerSec - 1.0) < 0.05, what, "%.0f frames/s for %lu Hz",
          rate, fmt->nSamplesPerSec);
    snprintf(what, sizeof(what), exclusive ? "%s: a whole buffer at every event"
                                           : "%s: never found empty", label);
    check(exclusive ? refused == 0 : empty <= events / 50, what, "%u of %u events",
          exclusive ? refused : empty, events);

    IAudioClock_Release(clock);
    IAudioRenderClient_Release(rc);
    CloseHandle(event);
}

/* What a program asking for low latency does (IAudioClient3): a shared stream at the
 * engine's minimum period. */
static void test_render_low_latency(IMMDevice *dev)
{
    IAudioClient3 *ac3 = NULL;
    WAVEFORMATEX *mix = NULL;
    UINT32 def_frames, unit, min_frames, max_frames;
    HRESULT hr;

    if (FAILED(hr = IMMDevice_Activate(dev, &probe_IID_IAudioClient3, CLSCTX_ALL, NULL, (void **)&ac3)))
    {
        check(FALSE, "low latency: activate IAudioClient3", "%#lx", hr);
        return;
    }
    IAudioClient3_GetMixFormat(ac3, &mix);
    hr = IAudioClient3_GetSharedModeEnginePeriod(ac3, mix, &def_frames, &unit, &min_frames, &max_frames);
    check(hr == S_OK, "low latency: engine periods", "default %u, minimum %u frames (%.2f ms)",
          def_frames, min_frames, min_frames * 1000.0 / mix->nSamplesPerSec);
    hr = IAudioClient3_InitializeSharedAudioStream(ac3, AUDCLNT_STREAMFLAGS_EVENTCALLBACK, min_frames,
                                                   mix, NULL);
    check(hr == S_OK, "low latency: initialize at the minimum period", "%#lx", hr);
    if (SUCCEEDED(hr))
        run_render_events("low latency", (IAudioClient *)ac3, mix,
                          (REFERENCE_TIME)min_frames * 10000000 / mix->nSamplesPerSec, FALSE, 2.0);
    CoTaskMemFree(mix);
    IAudioClient3_Release(ac3);
}

/* Exclusive mode: the sound card's own rate and channels, any sample format; event-driven at
 * the minimum period, one whole buffer per event. */
static void test_render_exclusive(IMMDevice *dev)
{
    IAudioClient *ac = NULL;
    WAVEFORMATEX *mix = NULL;
    WAVEFORMATEXTENSIBLE fmt;
    REFERENCE_TIME def_period, min_period;
    HRESULT hr;

    if (FAILED(hr = IMMDevice_Activate(dev, &probe_IID_IAudioClient, CLSCTX_ALL, NULL, (void **)&ac)))
    {
        check(FALSE, "exclusive: activate", "%#lx", hr);
        return;
    }
    IAudioClient_GetMixFormat(ac, &mix);
    IAudioClient_GetDevicePeriod(ac, &def_period, &min_period);

    hr = IAudioClient_IsFormatSupported(ac, AUDCLNT_SHAREMODE_EXCLUSIVE, mix, NULL);
    check(hr == S_OK, "exclusive: mix format supported", "%#lx", hr);
    make_pcm(&fmt, mix->nSamplesPerSec, mix->nChannels, 16, FALSE);
    hr = IAudioClient_IsFormatSupported(ac, AUDCLNT_SHAREMODE_EXCLUSIVE, &fmt.Format, NULL);
    check(hr == S_OK, "exclusive: 16-bit at the card's rate supported", "%#lx", hr);
    make_pcm(&fmt, mix->nSamplesPerSec == 44100 ? 48000 : 44100, mix->nChannels, 16, FALSE);
    hr = IAudioClient_IsFormatSupported(ac, AUDCLNT_SHAREMODE_EXCLUSIVE, &fmt.Format, NULL);
    check(hr == AUDCLNT_E_UNSUPPORTED_FORMAT, "exclusive: another rate refused", "%lu Hz: %#lx",
          fmt.Format.nSamplesPerSec, hr);

    /* fewer channels than the card, as a program asks that uses only the first: JUCE keeps
     * the card's channel mask */
    mono_of(&fmt, mix);
    hr = IAudioClient_IsFormatSupported(ac, AUDCLNT_SHAREMODE_EXCLUSIVE, &fmt.Format, NULL);
    check(hr == S_OK, "exclusive: one channel supported", "%#lx", hr);
    make_pcm(&fmt, mix->nSamplesPerSec, mix->nChannels + 1, 16, FALSE);
    hr = IAudioClient_IsFormatSupported(ac, AUDCLNT_SHAREMODE_EXCLUSIVE, &fmt.Format, NULL);
    check(hr == AUDCLNT_E_UNSUPPORTED_FORMAT, "exclusive: more channels than the card refused",
          "%u channels: %#lx", fmt.Format.nChannels, hr);

    hr = IAudioClient_Initialize(ac, AUDCLNT_SHAREMODE_EXCLUSIVE, AUDCLNT_STREAMFLAGS_EVENTCALLBACK,
                                 min_period, min_period, mix, NULL);
    check(hr == S_OK, "exclusive: initialize, event-driven, minimum period", "%#lx", hr);
    if (SUCCEEDED(hr))
        run_render_events("exclusive", ac, mix, min_period, TRUE, 2.0);
    IAudioClient_Release(ac);

    mono_of(&fmt, mix);
    if (SUCCEEDED(hr = IMMDevice_Activate(dev, &probe_IID_IAudioClient, CLSCTX_ALL, NULL, (void **)&ac)))
    {
        hr = IAudioClient_Initialize(ac, AUDCLNT_SHAREMODE_EXCLUSIVE, AUDCLNT_STREAMFLAGS_EVENTCALLBACK,
                                     min_period, min_period, &fmt.Format, NULL);
        check(hr == S_OK, "exclusive mono: initialize, event-driven, minimum period", "%#lx", hr);
        if (SUCCEEDED(hr))
            run_render_events("exclusive mono", ac, &fmt.Format, min_period, TRUE, 2.0);
        IAudioClient_Release(ac);
    }
    else
        check(FALSE, "exclusive mono: activate", "%#lx", hr);

    CoTaskMemFree(mix);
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

/* Exclusive, event-driven capture in the input's own format: a period at every event. */
/* mono: one channel, as a program that uses only the first input asks */
static void test_capture_exclusive(IMMDevice *dev, BOOL mono)
{
    const char *label = mono ? "exclusive mono capture" : "exclusive capture";
    char what[96];
    IAudioClient *ac = NULL;
    IAudioCaptureClient *cc = NULL;
    WAVEFORMATEX *mix = NULL, *fmt;
    WAVEFORMATEXTENSIBLE mono_fmt;
    REFERENCE_TIME def_period, min_period;
    HANDLE event = CreateEventW(NULL, FALSE, FALSE, NULL);
    UINT32 packet, frames, total = 0, events = 0, timeouts = 0;
    DWORD flags;
    double t0;
    BYTE *data;
    HRESULT hr;

    if (FAILED(hr = IMMDevice_Activate(dev, &probe_IID_IAudioClient, CLSCTX_ALL, NULL, (void **)&ac)))
    {
        snprintf(what, sizeof(what), "%s: activate", label);
        check(FALSE, what, "%#lx", hr);
        return;
    }
    IAudioClient_GetMixFormat(ac, &mix);
    IAudioClient_GetDevicePeriod(ac, &def_period, &min_period);
    fmt = mix;
    if (mono)
    {
        mono_of(&mono_fmt, mix);
        fmt = &mono_fmt.Format;
    }
    hr = IAudioClient_Initialize(ac, AUDCLNT_SHAREMODE_EXCLUSIVE, AUDCLNT_STREAMFLAGS_EVENTCALLBACK,
                                 min_period, min_period, fmt, NULL);
    snprintf(what, sizeof(what), "%s: initialize, event-driven, minimum period", label);
    check(hr == S_OK, what, "%#lx", hr);
    if (FAILED(hr)) goto done;
    IAudioClient_SetEventHandle(ac, event);
    IAudioClient_GetService(ac, &probe_IID_IAudioCaptureClient, (void **)&cc);
    IAudioClient_Start(ac);
    t0 = now_seconds();
    while (now_seconds() - t0 < 1.5)
    {
        if (WaitForSingleObject(event, 500) != WAIT_OBJECT_0) { timeouts++; continue; }
        events++;
        while (SUCCEEDED(IAudioCaptureClient_GetNextPacketSize(cc, &packet)) && packet)
        {
            if (FAILED(IAudioCaptureClient_GetBuffer(cc, &data, &frames, &flags, NULL, NULL))) break;
            total += frames;
            IAudioCaptureClient_ReleaseBuffer(cc, frames);
        }
    }
    IAudioClient_Stop(ac);
    snprintf(what, sizeof(what), "%s: frames arrive", label);
    check(total > mix->nSamplesPerSec * 1.5 * 0.7 && timeouts == 0, what,
          "%u frames in 1.5 s at %lu Hz, %u events, %u timeouts", total, mix->nSamplesPerSec,
          events, timeouts);

done:
    if (cc) IAudioCaptureClient_Release(cc);
    IAudioClient_Release(ac);
    CoTaskMemFree(mix);
    CloseHandle(event);
}

/* What an audio program's duplex loop does (JUCE's WASAPI thread, for one): one thread,
 * registered as an MMCSS "Pro Audio" task, woken by the output's events at the minimum period;
 * at each one it takes what the mono input has (without waiting for it, as JUCE does in
 * exclusive mode), uses one period of it, spends work_ms "processing", and writes one period;
 * every 25 periods it is stall_ms later still, as a program is when its GUI or the system
 * keeps the CPU from it now and then. Input lost shows as a discontinuity, as the driver
 * flags the packet after it.
 * Counts what a listener hears as a glitch: an event later than 1.5 periods, a period with
 * less input than one period, an output that ran dry. No checks: a measurement. An exclusive
 * stream may ask for a longer period, in frames, converted as JUCE converts its buffer size. */
static int verbose; /* --duplex: prints what each period short of input found, and with
                     * verbose twice what the periods around a few stalls found */

static int run_duplex(IMMDeviceEnumerator *en, double seconds, BOOL exclusive, double work_ms,
                      double stall_ms, UINT32 want_frames)
{
    HANDLE (WINAPI *pAvSetMmThreadCharacteristicsW)(const WCHAR *, DWORD *);
    HMODULE avrt = LoadLibraryW(L"avrt.dll");
    IMMDevice *out_dev = NULL, *in_dev = NULL;
    IAudioClient *out = NULL, *in = NULL;
    IAudioRenderClient *rc = NULL;
    IAudioCaptureClient *cc = NULL;
    WAVEFORMATEX *mix = NULL, *in_mix = NULL;
    WAVEFORMATEXTENSIBLE in_fmt;
    REFERENCE_TIME def_period, min_period, in_min_period;
    HANDLE out_event = CreateEventW(NULL, FALSE, FALSE, NULL);
    HANDLE in_event = CreateEventW(NULL, FALSE, FALSE, NULL);
    UINT32 bufsize, period, padding, frames, packet, in_period;
    UINT32 events = 0, late = 0, timeouts = 0, short_in = 0, dry = 0, discont = 0, counted = 0;
    UINT64 reservoir = 0, max_reservoir = 0, held_before;
    UINT32 got;
    BOOL in_set;
    double phase = 0, t0, t, last, max_gap = 0, sum_gap = 0, period_s;
    DWORD flags, task_index = 0;
    const char *mode = exclusive ? "exclusive" : "low latency shared";
    BYTE *data;
    HRESULT hr;

    if (!(out_dev = default_device(en, eRender, "render endpoint"))
        || !(in_dev = default_device(en, eCapture, "capture endpoint")))
        return 1;
    IMMDevice_Activate(out_dev, &probe_IID_IAudioClient3, CLSCTX_ALL, NULL, (void **)&out);
    IMMDevice_Activate(in_dev, &probe_IID_IAudioClient3, CLSCTX_ALL, NULL, (void **)&in);
    if (!out || !in) { printf("duplex: activate failed\n"); return 1; }
    IAudioClient_GetMixFormat(out, &mix);
    IAudioClient_GetMixFormat(in, &in_mix);
    IAudioClient_GetDevicePeriod(out, &def_period, &min_period);
    IAudioClient_GetDevicePeriod(in, &def_period, &in_min_period);
    mono_of(&in_fmt, in_mix);

    if (exclusive && want_frames)
    {
        REFERENCE_TIME want = (REFERENCE_TIME)(want_frames * 10000000.0 / mix->nSamplesPerSec + 0.5);
        if (want > min_period) min_period = want;
        if (want > in_min_period) in_min_period = want;
    }

    if (exclusive)
    {
        hr = IAudioClient_Initialize(out, AUDCLNT_SHAREMODE_EXCLUSIVE, AUDCLNT_STREAMFLAGS_EVENTCALLBACK,
                                     min_period, min_period, mix, NULL);
        if (SUCCEEDED(hr))
            hr = IAudioClient_Initialize(in, AUDCLNT_SHAREMODE_EXCLUSIVE, AUDCLNT_STREAMFLAGS_EVENTCALLBACK,
                                         in_min_period, in_min_period, &in_fmt.Format, NULL);
    }
    else
    {
        UINT32 def_frames, unit, min_frames, max_frames;

        IAudioClient3_GetSharedModeEnginePeriod((IAudioClient3 *)out, mix, &def_frames, &unit, &min_frames, &max_frames);
        hr = IAudioClient3_InitializeSharedAudioStream((IAudioClient3 *)out, AUDCLNT_STREAMFLAGS_EVENTCALLBACK,
                                                       min_frames, mix, NULL);
        min_period = (REFERENCE_TIME)min_frames * 10000000 / mix->nSamplesPerSec;
        if (SUCCEEDED(hr))
        {
            IAudioClient3_GetSharedModeEnginePeriod((IAudioClient3 *)in, &in_fmt.Format, &def_frames, &unit,
                                                    &min_frames, &max_frames);
            hr = IAudioClient3_InitializeSharedAudioStream((IAudioClient3 *)in,
                    AUDCLNT_STREAMFLAGS_EVENTCALLBACK | AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM
                    | AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY, min_frames, &in_fmt.Format, NULL);
        }
    }
    if (FAILED(hr)) { printf("duplex: %s initialize failed, %#lx\n", mode, hr); return 1; }

    IAudioClient_SetEventHandle(out, out_event);
    IAudioClient_SetEventHandle(in, in_event);
    IAudioClient_GetBufferSize(out, &bufsize);
    IAudioClient_GetService(out, &probe_IID_IAudioRenderClient, (void **)&rc);
    IAudioClient_GetService(in, &probe_IID_IAudioCaptureClient, (void **)&cc);
    period = (UINT32)((min_period * mix->nSamplesPerSec + 5000000) / 10000000);
    in_period = period; /* both run at the card's rate */
    period_s = (double)period / mix->nSamplesPerSec;

    pAvSetMmThreadCharacteristicsW = avrt ? (void *)GetProcAddress(avrt, "AvSetMmThreadCharacteristicsW") : NULL;
    if (pAvSetMmThreadCharacteristicsW) pAvSetMmThreadCharacteristicsW(L"Pro Audio", &task_index);
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_TIME_CRITICAL);

    printf("duplex, %s: %lu Hz, period %u frames (%.2f ms), output buffer %u frames, "
           "mono input, %.2f ms of work a period, %.2f ms more every 25, %.0f s\n", mode,
           mix->nSamplesPerSec, period, period_s * 1000, bufsize, work_ms, stall_ms, seconds);

    if (SUCCEEDED(IAudioRenderClient_GetBuffer(rc, bufsize, &data)))
        IAudioRenderClient_ReleaseBuffer(rc, bufsize, AUDCLNT_BUFFERFLAGS_SILENT);
    IAudioClient_Start(in);
    IAudioClient_Start(out);
    t0 = last = now_seconds();

    while ((t = now_seconds()) - t0 < seconds)
    {
        BOOL warm = t - t0 > 0.5;  /* the first half second is not counted */
        double gap;

        if (WaitForSingleObject(out_event, 200) != WAIT_OBJECT_0) { timeouts++; continue; }
        t = now_seconds();
        gap = t - last;
        last = t;
        events++;
        if (warm)
        {
            counted++;
            sum_gap += gap;
            if (gap > max_gap) max_gap = gap;
            if (gap > 1.5 * period_s) late++;
        }

        /* the input, without waiting for it */
        held_before = reservoir;
        got = 0;
        in_set = !exclusive || WaitForSingleObject(in_event, 0) == WAIT_OBJECT_0;
        if (in_set)
        {
            while (SUCCEEDED(IAudioCaptureClient_GetNextPacketSize(cc, &packet)) && packet)
            {
                if (FAILED(IAudioCaptureClient_GetBuffer(cc, &data, &frames, &flags, NULL, NULL))) break;
                if (warm && (flags & AUDCLNT_BUFFERFLAGS_DATA_DISCONTINUITY)) discont++;
                reservoir += frames;
                got += frames;
                IAudioCaptureClient_ReleaseBuffer(cc, frames);
            }
        }
        if (reservoir > max_reservoir) max_reservoir = reservoir;
        if (verbose > 1 && events >= 100 && events < 180 && (events - 1) % 25 <= 4)
            printf("  event %u (%u after a stall) at %.3f ms: gap %.2f ms, input event %s, got %u, "
                   "held %llu before\n", events, (events - 1) % 25, (t - t0) * 1000, gap * 1000,
                   in_set ? "set" : "not set", got, held_before);
        if (reservoir >= in_period) reservoir -= in_period;
        else
        {
            if (warm && verbose && short_in < 20)
            {
                if (!in_set) IAudioCaptureClient_GetNextPacketSize(cc, &packet);
                printf("  short at event %u (%u after a stall): gap %.2f ms, input event %s, "
                       "got %u, held %llu before%s\n", events, (events - 1) % 25, gap * 1000,
                       in_set ? "set" : "not set", got, held_before,
                       !in_set && packet ? ", a packet was there" : "");
            }
            if (warm) short_in++;
            reservoir = 0;
        }

        if (work_ms > 0 || (stall_ms > 0 && events % 25 == 0))
        {
            double until = now_seconds() + (work_ms + (events % 25 ? 0 : stall_ms)) / 1000.0;
            volatile double x = 1.0;
            while (now_seconds() < until) x = x * 1.0000001 + 0.1;
        }

        if (exclusive)
        {
            if (SUCCEEDED(IAudioRenderClient_GetBuffer(rc, bufsize, &data)))
            {
                fill_tone(data, bufsize, mix, &phase);
                IAudioRenderClient_ReleaseBuffer(rc, bufsize, 0);
            }
        }
        else
        {
            IAudioClient_GetCurrentPadding(out, &padding);
            if (warm && padding == 0) dry++;
            if (bufsize - padding && SUCCEEDED(IAudioRenderClient_GetBuffer(rc, bufsize - padding, &data)))
            {
                fill_tone(data, bufsize - padding, mix, &phase);
                IAudioRenderClient_ReleaseBuffer(rc, bufsize - padding, 0);
            }
        }
    }
    IAudioClient_Stop(out);
    IAudioClient_Stop(in);

    printf("events %u (%u counted, %.0f expected), mean gap %.3f ms, longest %.3f ms\n", events, counted,
           (seconds - 0.5) / period_s, counted ? sum_gap / counted * 1000 : 0, max_gap * 1000);
    printf("glitches: %u events late (> %.2f ms), %u periods short of input, %u output found dry, "
           "%u input discontinuities, %u timeouts; input held at most %llu frames\n", late,
           1.5 * period_s * 1000, short_in, dry, discont, timeouts, (unsigned long long)max_reservoir);

    IAudioRenderClient_Release(rc);
    IAudioCaptureClient_Release(cc);
    IAudioClient_Release(out);
    IAudioClient_Release(in);
    CoTaskMemFree(mix);
    CoTaskMemFree(in_mix);
    return 0;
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

    if (argc > 2 && !strcmp(argv[1], "--duplex"))
    {
        BOOL shared = FALSE;
        double work = 0, stall = 0;
        UINT32 frames = 0;
        int i;

        for (i = 3; i < argc; i++)
        {
            if (!strcmp(argv[i], "shared")) shared = TRUE;
            else if (!strcmp(argv[i], "work") && i + 1 < argc) work = atof(argv[++i]);
            else if (!strcmp(argv[i], "stall") && i + 1 < argc) stall = atof(argv[++i]);
            else if (!strcmp(argv[i], "verbose")) verbose++;
            else if (!strcmp(argv[i], "period") && i + 1 < argc) frames = atoi(argv[++i]);
        }
        return run_duplex(en, atof(argv[2]), !shared, work, stall, frames);
    }

    if (argc > 2 && !strcmp(argv[1], "--tone"))
    {
        if (!(dev = default_device(en, eRender, "render endpoint"))) return failures;
        return play_tone(dev, atof(argv[2]));
    }

    if ((dev = default_device(en, eRender, "render endpoint")))
    {
        test_render_event(dev);
        test_render_low_latency(dev);
        test_render_exclusive(dev);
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
        test_capture_exclusive(dev, FALSE);
        test_capture_exclusive(dev, TRUE);
        IMMDevice_Release(dev);
    }

    check(midiOutGetNumDevs() == 0, "MIDI out: no devices, no crash", "%u", midiOutGetNumDevs());

    IMMDeviceEnumerator_Release(en);
    CoUninitialize();
    printf("%d failure(s)\n", failures);
    return failures;
}
