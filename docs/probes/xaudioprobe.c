/*
 * xaudioprobe: streams through XAudio2 the way a game engine's mixer does.
 *
 * Build: x86_64-w64-mingw32-gcc -O1 -Wall -o xaudioprobe.exe xaudioprobe.c -lole32 -luuid
 * Run:   wine xaudioprobe.exe [seconds [frames [buffers [rate [streams [work_ms]]]]]]
 *        defaults: 10 1024 1 44100 3 0
 *
 * One stereo float source voice on a mastering voice of the same rate. "buffers" buffers of
 * "frames" frames are queued; OnBufferEnd submits the next one and sets an event, on which a
 * render thread fills the one after that (taking work_ms). The stream is then stopped and
 * destroyed, and opened again, "streams" times, as an engine does that resets its device.
 *
 * For each stream it prints how many buffers ended against how many the time should give, the
 * longest time between two, the render thread's waits that ran into 1 s, the buffers it had
 * not filled in time, and how long opening and closing took. PASS/FAIL per check; the exit
 * status is the number of failures. Plays a quiet tone.
 */
#define COBJMACROS
#include <initguid.h>
#include <windows.h>
#include <xaudio2.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>

#define CHANNELS 2

typedef HRESULT (WINAPI *create_func)(IXAudio2 **, UINT32, XAUDIO2_PROCESSOR);

static LARGE_INTEGER freq;
static int failures;

static double now(void)
{
    LARGE_INTEGER t;
    QueryPerformanceCounter(&t);
    return (double)t.QuadPart / freq.QuadPart;
}

struct stream
{
    IXAudio2VoiceCallback iface;
    IXAudio2SourceVoice *source;
    HANDLE event;
    float *data;                  /* 2 + buffers slots, used in turn */
    UINT32 frames, slots, rate, work_ms;
    volatile LONG filled, submitted, ended, late, timeouts, quit;
    double last, longest, phase;
};

static void submit(struct stream *s)
{
    XAUDIO2_BUFFER buffer = {0};

    /* not filled in time: the old contents play again, as an underrun */
    if (s->submitted >= s->filled) InterlockedIncrement(&s->late);
    buffer.AudioBytes = s->frames * CHANNELS * sizeof(float);
    buffer.pAudioData = (const BYTE *)(s->data + (s->submitted % s->slots) * s->frames * CHANNELS);
    InterlockedIncrement(&s->submitted);
    if (FAILED(IXAudio2SourceVoice_SubmitSourceBuffer(s->source, &buffer, NULL)))
    {
        printf("FAIL SubmitSourceBuffer\n");
        failures++;
    }
}

static void WINAPI pass_start(IXAudio2VoiceCallback *i, UINT32 b) {}
static void WINAPI pass_end(IXAudio2VoiceCallback *i) {}
static void WINAPI stream_end(IXAudio2VoiceCallback *i) {}
static void WINAPI buffer_start(IXAudio2VoiceCallback *i, void *c) {}
static void WINAPI loop_end(IXAudio2VoiceCallback *i, void *c) {}
static void WINAPI voice_error(IXAudio2VoiceCallback *i, void *c, HRESULT hr) {}

static void WINAPI buffer_end(IXAudio2VoiceCallback *iface, void *context)
{
    struct stream *s = CONTAINING_RECORD(iface, struct stream, iface);
    double t = now();

    if (t - s->last > s->longest) s->longest = t - s->last;
    s->last = t;
    InterlockedIncrement(&s->ended);
    if (s->quit) return;
    submit(s);
    SetEvent(s->event);
}

static IXAudio2VoiceCallbackVtbl vtbl;

static void fill(struct stream *s)
{
    float *p = s->data + (s->filled % s->slots) * s->frames * CHANNELS;
    UINT32 i;

    for (i = 0; i < s->frames; i++)
    {
        p[2 * i] = p[2 * i + 1] = 0.02f * sin(s->phase);
        s->phase += 2 * 3.14159265358979 * 440 / s->rate;
    }
    InterlockedIncrement(&s->filled);
}

static DWORD WINAPI render_thread(void *arg)
{
    struct stream *s = arg;

    while (!s->quit)
    {
        if (WaitForSingleObject(s->event, 1000) == WAIT_TIMEOUT)
        {
            InterlockedIncrement(&s->timeouts);
            continue;
        }
        while (!s->quit && s->filled <= s->submitted)
        {
            if (s->work_ms) Sleep(s->work_ms);
            fill(s);
        }
    }
    return 0;
}

static void check(BOOL ok, const char *what)
{
    if (ok) return;
    printf("FAIL %s\n", what);
    failures++;
}

static void run(create_func create, int n, double seconds, UINT32 frames, UINT32 buffers,
                UINT32 rate, UINT32 work_ms)
{
    WAVEFORMATEX fmt = {WAVE_FORMAT_IEEE_FLOAT, CHANNELS, rate, rate * 8, 8, 32, 0};
    IXAudio2MasteringVoice *master;
    IXAudio2 *xaudio;
    struct stream s = {{&vtbl}};
    double start, opened, played, expected;
    HANDLE thread;
    HRESULT hr;
    UINT32 i;

    s.frames = frames;
    s.slots = buffers + 2;
    s.rate = rate;
    s.work_ms = work_ms;
    s.data = calloc(s.slots * frames * CHANNELS, sizeof(float));
    s.event = CreateEventW(NULL, FALSE, FALSE, NULL);

    start = now();
    hr = create(&xaudio, 0, XAUDIO2_DEFAULT_PROCESSOR);
    if (SUCCEEDED(hr))
        hr = IXAudio2_CreateMasteringVoice(xaudio, &master, CHANNELS, rate, 0, NULL, NULL,
                                           AudioCategory_GameEffects);
    if (SUCCEEDED(hr))
        hr = IXAudio2_CreateSourceVoice(xaudio, &s.source, &fmt, XAUDIO2_VOICE_NOPITCH | XAUDIO2_VOICE_NOSRC, 1.0f,
                                        &s.iface, NULL, NULL);
    if (FAILED(hr))
    {
        printf("FAIL stream %d: open: %#lx\n", n, (long)hr);
        failures++;
        return;
    }
    for (i = 0; i <= buffers; i++) fill(&s);
    for (i = 0; i < buffers; i++) submit(&s);
    thread = CreateThread(NULL, 0, render_thread, &s, 0, NULL);
    IXAudio2_StartEngine(xaudio);
    opened = s.last = now();
    IXAudio2SourceVoice_Start(s.source, 0, 0);

    Sleep(seconds * 1000);
    played = now() - opened;
    expected = played * rate / frames;
    if (now() - s.last > s.longest) s.longest = now() - s.last;
    printf("stream %d: open %.0f ms, %ld buffers ended of %.0f, longest between two %.0f ms, "
           "%ld waits of 1 s, %ld late", n, (opened - start) * 1000, s.ended, expected,
           s.longest * 1000, s.timeouts, s.late);
    fflush(stdout);

    start = now();
    s.quit = 1;
    SetEvent(s.event);
    WaitForSingleObject(thread, INFINITE);
    CloseHandle(thread);
    IXAudio2SourceVoice_Stop(s.source, 0, 0);
    IXAudio2SourceVoice_DestroyVoice(s.source);
    IXAudio2MasteringVoice_DestroyVoice(master);
    IXAudio2_StopEngine(xaudio);
    IXAudio2_Release(xaudio);
    printf(", close %.0f ms\n", (now() - start) * 1000);
    check(s.ended > expected * 0.9 && s.ended < expected * 1.1, "the stream plays at its rate");
    check(s.longest < 0.5, "no gap of 0.5 s or more");
    check(!s.timeouts, "the render thread is woken in time");
    check(now() - start < 2, "closing takes less than 2 s");
    fflush(stdout);
    CloseHandle(s.event);
    free(s.data);
}

int main(int argc, char **argv)
{
    double seconds = argc > 1 ? atof(argv[1]) : 10;
    UINT32 frames = argc > 2 ? atoi(argv[2]) : 1024, buffers = argc > 3 ? atoi(argv[3]) : 1;
    UINT32 rate = argc > 4 ? atoi(argv[4]) : 44100, work = argc > 6 ? atoi(argv[6]) : 0;
    int streams = argc > 5 ? atoi(argv[5]) : 3, i;
    create_func create;

    vtbl.OnVoiceProcessingPassStart = pass_start;
    vtbl.OnVoiceProcessingPassEnd = pass_end;
    vtbl.OnStreamEnd = stream_end;
    vtbl.OnBufferStart = buffer_start;
    vtbl.OnBufferEnd = buffer_end;
    vtbl.OnLoopEnd = loop_end;
    vtbl.OnVoiceError = voice_error;

    QueryPerformanceFrequency(&freq);
    CoInitializeEx(NULL, COINIT_MULTITHREADED);
    create = (create_func)(void *)GetProcAddress(LoadLibraryW(L"xaudio2_9.dll"), "XAudio2Create");
    if (!create)
    {
        printf("FAIL no XAudio2Create in xaudio2_9.dll\n");
        return 1;
    }
    printf("%u frames, %u buffers, %u Hz, %u ms of work\n", frames, buffers, rate, work);
    for (i = 1; i <= streams; i++) run(create, i, seconds, frames, buffers, rate, work);
    printf("%s, %d failures\n", failures ? "FAIL" : "PASS", failures);
    return failures;
}
