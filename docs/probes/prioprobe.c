/*
 * prioprobe: what thread priorities Windows programs get on RenkuOS.
 *
 * Creates eight threads, one after another, each set up as a Windows program sets its threads
 * (SetThreadPriority, the MMCSS calls of avrt), prints which is which and what RenkuOS
 * priority each should have, and holds them for a while, twice: in the normal priority class,
 * then in the realtime class (as JUCE sets it for an audio thread). Read the real priorities
 * meanwhile with `ps -a <team>` on RenkuOS: the eight threads are the team's last eight, in
 * this order.
 *
 *   x86_64-w64-mingw32-gcc -O1 -Wall -o prioprobe.exe prioprobe.c -lavrt
 *   wine prioprobe.exe [seconds per phase, default 6]
 */

#include <windows.h>
#include <avrt.h>
#include <stdio.h>
#include <stdlib.h>

struct case_info
{
    const char *what;
    int priority;          /* SetThreadPriority first, or THREAD_PRIORITY_NORMAL */
    const WCHAR *task;     /* AvSetMmThreadCharacteristicsW, or NULL */
    int avrt_priority;     /* AvSetMmThreadPriority after it, if not AVRT_PRIORITY_NORMAL */
    BOOL revert;           /* AvRevertMmThreadCharacteristics after it */
    int priority_after;    /* SetThreadPriority after it, if not THREAD_PRIORITY_NORMAL */
    const char *expect;    /* normal class; realtime class */
};

static const struct case_info cases[] =
{
    { "normal",            THREAD_PRIORITY_NORMAL,        NULL,          AVRT_PRIORITY_NORMAL, FALSE, THREAD_PRIORITY_NORMAL,        "10; 20" },
    { "lowest",            THREAD_PRIORITY_LOWEST,        NULL,          AVRT_PRIORITY_NORMAL, FALSE, THREAD_PRIORITY_NORMAL,        "7; 20" },
    { "time critical",     THREAD_PRIORITY_TIME_CRITICAL, NULL,          AVRT_PRIORITY_NORMAL, FALSE, THREAD_PRIORITY_NORMAL,        "20; 20" },
    { "Pro Audio",         THREAD_PRIORITY_TIME_CRITICAL, L"Pro Audio",  AVRT_PRIORITY_NORMAL, FALSE, THREAD_PRIORITY_NORMAL,        "100; 100" },
    { "Pro Audio, high",   THREAD_PRIORITY_NORMAL,        L"Pro Audio",  AVRT_PRIORITY_HIGH,   FALSE, THREAD_PRIORITY_NORMAL,        "101; 101" },
    { "Audio, then TIME_CRITICAL", THREAD_PRIORITY_NORMAL, L"Audio",     AVRT_PRIORITY_NORMAL, FALSE, THREAD_PRIORITY_TIME_CRITICAL, "100; 100" },
    { "Games",             THREAD_PRIORITY_NORMAL,        L"Games",      AVRT_PRIORITY_NORMAL, FALSE, THREAD_PRIORITY_NORMAL,        "10; 20" },
    { "Audio, reverted",   THREAD_PRIORITY_TIME_CRITICAL, L"Audio",      AVRT_PRIORITY_NORMAL, TRUE,  THREAD_PRIORITY_NORMAL,        "20; 20" },
};

#define NUM_CASES (sizeof(cases) / sizeof(cases[0]))

static HANDLE quit_event;
static HANDLE ready[NUM_CASES];

static DWORD WINAPI case_thread(void *arg)
{
    const struct case_info *c = &cases[(INT_PTR)arg];
    HANDLE task = NULL;
    DWORD index = 0;

    if (c->priority != THREAD_PRIORITY_NORMAL)
        SetThreadPriority(GetCurrentThread(), c->priority);
    if (c->task)
    {
        task = AvSetMmThreadCharacteristicsW(c->task, &index);
        if (!task) printf("  %s: AvSetMmThreadCharacteristicsW failed, %lu\n", c->what, GetLastError());
        if (task && c->avrt_priority != AVRT_PRIORITY_NORMAL
            && !AvSetMmThreadPriority(task, c->avrt_priority))
            printf("  %s: AvSetMmThreadPriority failed, %lu\n", c->what, GetLastError());
        if (task && c->revert && !AvRevertMmThreadCharacteristics(task))
            printf("  %s: AvRevertMmThreadCharacteristics failed, %lu\n", c->what, GetLastError());
    }
    if (c->priority_after != THREAD_PRIORITY_NORMAL)
        SetThreadPriority(GetCurrentThread(), c->priority_after);

    SetEvent(ready[(INT_PTR)arg]);
    WaitForSingleObject(quit_event, INFINITE);
    return 0;
}

int main(int argc, char **argv)
{
    int seconds = argc > 1 ? atoi(argv[1]) : 6;
    HANDLE threads[NUM_CASES];
    unsigned int i;

    setvbuf(stdout, NULL, _IONBF, 0);
    quit_event = CreateEventW(NULL, TRUE, FALSE, NULL);

    /* one at a time, so that RenkuOS numbers them in this order */
    for (i = 0; i < NUM_CASES; i++)
    {
        ready[i] = CreateEventW(NULL, TRUE, FALSE, NULL);
        threads[i] = CreateThread(NULL, 0, case_thread, (void *)(INT_PTR)i, 0, NULL);
        WaitForSingleObject(ready[i], INFINITE);
    }

    printf("threads, in order (expected RenkuOS priority: normal class; realtime class):\n");
    for (i = 0; i < NUM_CASES; i++)
        printf("  %u %-26s Windows level %3d, expected %s\n", i + 1, cases[i].what,
               GetThreadPriority(threads[i]), cases[i].expect);

    printf("phase 1: normal priority class, %d s\n", seconds);
    Sleep(seconds * 1000);

    if (!SetPriorityClass(GetCurrentProcess(), REALTIME_PRIORITY_CLASS))
        printf("SetPriorityClass failed, %lu\n", GetLastError());
    printf("phase 2: realtime priority class (%#lx), %d s\n",
           GetPriorityClass(GetCurrentProcess()), seconds);
    Sleep(seconds * 1000);

    SetEvent(quit_event);
    WaitForMultipleObjects(NUM_CASES, threads, TRUE, INFINITE);
    printf("done\n");
    return 0;
}
