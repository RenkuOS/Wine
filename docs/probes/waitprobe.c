/*
 * waitprobe: do waits under Wine on RenkuOS end only when they should?
 *
 * Each phase runs several threads hard for a few seconds and counts the waits that broke the
 * rules: a wait that reported success before its signal was sent, two threads let through by
 * one signal, a time-out that came early, or a signal that never arrived. The "stack job"
 * phases copy what a game engine does: a thread hands another one a job that points at a local
 * variable, waits for it to finish, and then reuses the stack. If the wait ends early, the job
 * finds the variable overwritten.
 *
 *   x86_64-w64-mingw32-gcc -O2 -Wall -D__USE_MINGW_ANSI_STDIO=1 -o waitprobe.exe waitprobe.c -lsynchronization \
 *     -lwinmm
 *   wine waitprobe.exe [seconds per phase, default 4] [thread pairs, default 8] [phase name]
 *
 * "note" lines are allowed by Windows and are information only. Exit code: phases that failed, or 99
 * when a phase never ended (the lines it prints then say where each thread was).
 */

#include <windows.h>
#include <mmsystem.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MAGIC   0x5AFEC0DE5AFEC0DEull
#define POISON  0xDEADDEADDEADDEADull
#define LOST_MS 5000            /* a signal not seen after this long counts as lost */
#define MAX_PAIRS 32

static volatile LONG stop_flag;
static volatile LONG64 rounds, early, lost, spurious, other;
static int pairs = 8, seconds = 4;
static LARGE_INTEGER qpc_freq;

static double now_ms(void)
{
    LARGE_INTEGER t;
    QueryPerformanceCounter( &t );
    return t.QuadPart * 1000.0 / qpc_freq.QuadPart;
}

static void spin( unsigned int *seed, unsigned int max )
{
    unsigned int n = (*seed = *seed * 1103515245 + 12345) >> 16;
    for (n %= max + 1; n; n--) YieldProcessor();
}

/* ---- stack jobs ------------------------------------------------------------------------ */

enum done_kind { DONE_ADDRESS, DONE_MANUAL_EVENT, DONE_AUTO_EVENT, DONE_CONDVAR };

struct payload
{
    volatile ULONG64 magic;
    volatile ULONG64 result;
};

struct job_pair
{
    enum done_kind kind;
    struct payload *volatile job;    /* points into the owner's stack */
    HANDLE wake;                     /* auto-reset: a job is there */
    HANDLE done_event;
    volatile LONG done;
    volatile LONG owner_at, worker_at;   /* line each thread is at, for the watchdog */
    volatile LONG jobs_given, jobs_taken;
    SRWLOCK lock;
    CONDITION_VARIABLE cond;
};

#define AT(who) (p->who##_at = __LINE__)

static struct job_pair job_pairs[MAX_PAIRS];

static DWORD WINAPI job_worker( void *arg )
{
    struct job_pair *p = arg;
    unsigned int seed = GetCurrentThreadId();

    for (;;)
    {
        struct payload *job;

        AT(worker);
        WaitForSingleObject( p->wake, INFINITE );
        AT(worker);
        if (!(job = InterlockedExchangePointer( (void *volatile *)&p->job, NULL )))
        {
            if (stop_flag) return 0;
            InterlockedIncrement64( &early );  /* woken with no job */
            continue;
        }
        p->jobs_taken++;
        spin( &seed, 2000 );
        /* The owner must still be waiting, so its local must still be whole. */
        if (job->magic != MAGIC) InterlockedIncrement64( &early );
        else job->result = MAGIC + 1;

        switch (p->kind)
        {
        case DONE_ADDRESS:
            InterlockedExchange( &p->done, 1 );
            AT(worker);
            WakeByAddressSingle( (void *)&p->done );
            break;
        case DONE_MANUAL_EVENT:
        case DONE_AUTO_EVENT:
            InterlockedExchange( &p->done, 1 );
            AT(worker);
            SetEvent( p->done_event );
            break;
        case DONE_CONDVAR:
            AT(worker);
            AcquireSRWLockExclusive( &p->lock );
            p->done = 1;
            ReleaseSRWLockExclusive( &p->lock );
            WakeConditionVariable( &p->cond );
            break;
        }
    }
}

static void wait_done( struct job_pair *p )
{
    while (!p->done) Sleep( 1 );
}

static __attribute__((noinline)) BOOL run_job( struct job_pair *p )
{
    struct payload local = { MAGIC, 0 };
    LONG zero = 0;
    DWORD ret;
    BOOL ok = TRUE;

    p->done = 0;
    if (p->kind == DONE_MANUAL_EVENT) ResetEvent( p->done_event );
    p->jobs_given++;
    InterlockedExchangePointer( (void *volatile *)&p->job, &local );
    AT(owner);
    SetEvent( p->wake );
    AT(owner);

    switch (p->kind)
    {
    case DONE_ADDRESS:
        while (!p->done)
        {
            if (!WaitOnAddress( &p->done, &zero, sizeof(zero), LOST_MS ))
            {
                if (p->done) break;
                InterlockedIncrement64( GetLastError() == ERROR_TIMEOUT ? &lost : &other );
                ok = FALSE;
                AT(owner), wait_done( p );
            }
            else if (!p->done) InterlockedIncrement64( &spurious );
        }
        break;
    case DONE_MANUAL_EVENT:
    case DONE_AUTO_EVENT:
        /* No loop on purpose: an event must not let a wait end before SetEvent. */
        ret = WaitForSingleObject( p->done_event, LOST_MS );
        if (ret != WAIT_OBJECT_0)
        {
            InterlockedIncrement64( ret == WAIT_TIMEOUT ? &lost : &other );
            ok = FALSE;
        }
        else if (!p->done)
        {
            InterlockedIncrement64( &early );
            ok = FALSE;
        }
        AT(owner), wait_done( p );
        break;
    case DONE_CONDVAR:
        AcquireSRWLockExclusive( &p->lock );
        while (!p->done)
        {
            if (!SleepConditionVariableSRW( &p->cond, &p->lock, LOST_MS, 0 ))
            {
                if (p->done) break;
                InterlockedIncrement64( GetLastError() == ERROR_TIMEOUT ? &lost : &other );
                ok = FALSE;
            }
            else if (!p->done) InterlockedIncrement64( &spurious );
        }
        ReleaseSRWLockExclusive( &p->lock );
        break;
    }
    if (ok && local.result != MAGIC + 1) InterlockedIncrement64( &early );
    /* What returning and calling something else does to this stack. */
    local.magic = POISON;
    local.result = POISON;
    return ok;
}

static DWORD WINAPI job_owner( void *arg )
{
    struct job_pair *p = arg;
    unsigned int seed = GetCurrentThreadId();

    while (!stop_flag)
    {
        run_job( p );
        InterlockedIncrement64( &rounds );
        spin( &seed, 500 );
    }
    return 0;
}

static void stack_jobs( enum done_kind kind )
{
    struct job_pair *p = job_pairs;
    HANDLE owners[MAX_PAIRS], workers[MAX_PAIRS];
    int i;

    memset( job_pairs, 0, sizeof(job_pairs) );
    for (i = 0; i < pairs; i++)
    {
        p[i].kind = kind;
        p[i].wake = CreateEventW( NULL, FALSE, FALSE, NULL );
        p[i].done_event = CreateEventW( NULL, kind == DONE_MANUAL_EVENT, FALSE, NULL );
        InitializeSRWLock( &p[i].lock );
        InitializeConditionVariable( &p[i].cond );
        workers[i] = CreateThread( NULL, 0, job_worker, &p[i], 0, NULL );
        owners[i] = CreateThread( NULL, 0, job_owner, &p[i], 0, NULL );
    }
    Sleep( seconds * 1000 );
    stop_flag = 1;
    WaitForMultipleObjects( pairs, owners, TRUE, INFINITE );
    for (i = 0; i < pairs; i++) SetEvent( p[i].wake );
    WaitForMultipleObjects( pairs, workers, TRUE, INFINITE );
    for (i = 0; i < pairs; i++)
    {
        CloseHandle( owners[i] );
        CloseHandle( workers[i] );
        CloseHandle( p[i].wake );
        CloseHandle( p[i].done_event );
    }
}

static void phase_address( void )      { stack_jobs( DONE_ADDRESS ); }
static void phase_manual_event( void ) { stack_jobs( DONE_MANUAL_EVENT ); }
static void phase_auto_event( void )   { stack_jobs( DONE_AUTO_EVENT ); }
static void phase_condvar( void )      { stack_jobs( DONE_CONDVAR ); }

/* ---- the same, while other threads suspend, inspect and queue APCs ------------------------ */

static HANDLE disturbed[MAX_PAIRS];

static void CALLBACK empty_apc( ULONG_PTR arg ) { }

static DWORD WINAPI disturber( void *arg )
{
    unsigned int seed = GetCurrentThreadId();
    CONTEXT ctx;

    while (!stop_flag)
    {
        HANDLE thread = disturbed[(seed >> 16) % pairs];

        if (SuspendThread( thread ) != ~0u)
        {
            memset( &ctx, 0, sizeof(ctx) );
            ctx.ContextFlags = CONTEXT_CONTROL | CONTEXT_INTEGER;
            GetThreadContext( thread, &ctx );
            ResumeThread( thread );
        }
        /* A wait that isn't alertable must not end for this. */
        QueueUserAPC( empty_apc, thread, 0 );
        spin( &seed, 20000 );
        Sleep( 0 );
    }
    return 0;
}

static void phase_disturbed( void )
{
    struct job_pair *p = job_pairs;
    HANDLE workers[MAX_PAIRS], thread;
    int i;

    memset( job_pairs, 0, sizeof(job_pairs) );
    for (i = 0; i < pairs; i++)
    {
        p[i].kind = (i & 1) ? DONE_ADDRESS : DONE_AUTO_EVENT;
        p[i].wake = CreateEventW( NULL, FALSE, FALSE, NULL );
        p[i].done_event = CreateEventW( NULL, FALSE, FALSE, NULL );
        workers[i] = CreateThread( NULL, 0, job_worker, &p[i], 0, NULL );
        disturbed[i] = CreateThread( NULL, 0, job_owner, &p[i], 0, NULL );
    }
    thread = CreateThread( NULL, 0, disturber, NULL, 0, NULL );
    Sleep( seconds * 1000 );
    stop_flag = 1;
    WaitForSingleObject( thread, INFINITE );
    CloseHandle( thread );
    WaitForMultipleObjects( pairs, disturbed, TRUE, INFINITE );
    for (i = 0; i < pairs; i++) SetEvent( p[i].wake );
    WaitForMultipleObjects( pairs, workers, TRUE, INFINITE );
}

/* ---- counting: one permit or one auto-reset signal lets one thread through ---------------- */

static HANDLE shared_sem, shared_event;
static volatile LONG64 released, acquired, inside;

static DWORD WINAPI sem_taker( void *arg )
{
    for (;;)
    {
        DWORD ret = WaitForSingleObject( shared_sem, 200 );
        if (ret == WAIT_OBJECT_0)
        {
            LONG64 got = InterlockedIncrement64( &acquired );
            if (got > InterlockedAdd64( &released, 0 )) InterlockedIncrement64( &early );
            InterlockedIncrement64( &rounds );
        }
        else if (ret != WAIT_TIMEOUT) InterlockedIncrement64( &other );
        else if (stop_flag) return 0;
    }
}

static void phase_semaphore( void )
{
    HANDLE threads[MAX_PAIRS];
    unsigned int seed = 1;
    double end;
    int i;

    released = acquired = 0;
    shared_sem = CreateSemaphoreW( NULL, 0, 0x7fffffff, NULL );
    for (i = 0; i < pairs; i++) threads[i] = CreateThread( NULL, 0, sem_taker, NULL, 0, NULL );
    for (end = now_ms() + seconds * 1000; now_ms() < end; )
    {
        LONG n = 1 + (seed >> 16) % 3;
        InterlockedAdd64( &released, n );
        ReleaseSemaphore( shared_sem, n, NULL );
        spin( &seed, 3000 );
    }
    stop_flag = 1;
    WaitForMultipleObjects( pairs, threads, TRUE, INFINITE );
    if (acquired != released)
    {
        printf( "    %lld released, %lld acquired\n", released, acquired );
        InterlockedIncrement64( &lost );
    }
    CloseHandle( shared_sem );
}

static DWORD WINAPI lock_event_user( void *arg )
{
    unsigned int seed = GetCurrentThreadId();

    while (!stop_flag)
    {
        DWORD ret = WaitForSingleObject( shared_event, LOST_MS );
        if (ret != WAIT_OBJECT_0)
        {
            InterlockedIncrement64( ret == WAIT_TIMEOUT ? &lost : &other );
            continue;
        }
        /* The auto-reset event is a lock here: nobody else may be inside. */
        if (InterlockedIncrement64( &inside ) != 1) InterlockedIncrement64( &early );
        spin( &seed, 300 );
        InterlockedDecrement64( &inside );
        InterlockedIncrement64( &rounds );
        SetEvent( shared_event );
    }
    return 0;
}

static void phase_event_lock( void )
{
    HANDLE threads[MAX_PAIRS];
    int i;

    inside = 0;
    shared_event = CreateEventW( NULL, FALSE, TRUE, NULL );
    for (i = 0; i < pairs; i++)
        threads[i] = CreateThread( NULL, 0, lock_event_user, NULL, 0, NULL );
    Sleep( seconds * 1000 );
    stop_flag = 1;
    WaitForMultipleObjects( pairs, threads, TRUE, INFINITE );
    CloseHandle( shared_event );
}

/* ---- SRW locks and critical sections ------------------------------------------------------ */

static SRWLOCK srw = SRWLOCK_INIT;
static CRITICAL_SECTION cs;
static volatile LONG writers, readers, cs_users;

static DWORD WINAPI lock_user( void *arg )
{
    unsigned int seed = GetCurrentThreadId();

    while (!stop_flag)
    {
        switch ((seed >> 16) % 3)
        {
        case 0:
            AcquireSRWLockExclusive( &srw );
            if (InterlockedIncrement( &writers ) != 1 || readers) InterlockedIncrement64( &early );
            spin( &seed, 200 );
            InterlockedDecrement( &writers );
            ReleaseSRWLockExclusive( &srw );
            break;
        case 1:
            AcquireSRWLockShared( &srw );
            InterlockedIncrement( &readers );
            if (writers) InterlockedIncrement64( &early );
            spin( &seed, 200 );
            InterlockedDecrement( &readers );
            ReleaseSRWLockShared( &srw );
            break;
        case 2:
            EnterCriticalSection( &cs );
            if (InterlockedIncrement( &cs_users ) != 1) InterlockedIncrement64( &early );
            spin( &seed, 200 );
            InterlockedDecrement( &cs_users );
            LeaveCriticalSection( &cs );
            break;
        }
        InterlockedIncrement64( &rounds );
        spin( &seed, 100 );
    }
    return 0;
}

static void phase_locks( void )
{
    HANDLE threads[MAX_PAIRS];
    int i;

    InitializeCriticalSection( &cs );
    for (i = 0; i < pairs; i++) threads[i] = CreateThread( NULL, 0, lock_user, NULL, 0, NULL );
    Sleep( seconds * 1000 );
    stop_flag = 1;
    if (WaitForMultipleObjects( pairs, threads, TRUE, LOST_MS * 2 ) == WAIT_TIMEOUT)
        InterlockedIncrement64( &lost );
}

/* ---- waiting for all, and time-outs -------------------------------------------------------- */

struct all_set
{
    HANDLE events[4];
    HANDLE go;
    volatile LONG sent;
    volatile LONG rounds, sender_at, waiter_at, finished;
    DWORD sender_id, waiter_id;
};

static struct all_set all_sets[MAX_PAIRS];

static DWORD WINAPI all_sender( void *arg )
{
    struct all_set *s = arg;
    unsigned int seed = GetCurrentThreadId();
    int i;

    for (;;)
    {
        s->sender_at = 0;                      /* waiting for go */
        WaitForSingleObject( s->go, INFINITE );
        if (s->finished) return 0;             /* not stop_flag: the waiter may be in a round */
        for (i = 0; i < 4; i++)
        {
            spin( &seed, 1000 );
            InterlockedIncrement( &s->sent );
            s->sender_at = 10 + i;             /* in SetEvent for event i */
            SetEvent( s->events[i] );
            s->sender_at = 20 + i;             /* back from it */
        }
    }
}

static DWORD WINAPI all_waiter( void *arg )
{
    struct all_set *s = arg;

    while (!stop_flag)
    {
        DWORD ret;

        s->sent = 0;
        s->waiter_at = 1;                      /* in SetEvent for go */
        SetEvent( s->go );
        s->waiter_at = 2;                      /* waiting for all four */
        ret = WaitForMultipleObjects( 4, s->events, TRUE, LOST_MS );
        s->waiter_at = 3;                      /* waiting for sent to reach 4 */
        if (ret == WAIT_TIMEOUT) InterlockedIncrement64( &lost );
        else if (ret > WAIT_OBJECT_0 + 3) InterlockedIncrement64( &other );
        else if (s->sent != 4) InterlockedIncrement64( &early );
        while (s->sent != 4) Sleep( 1 );
        s->rounds++;
        InterlockedIncrement64( &rounds );
    }
    s->waiter_at = 4;                          /* ending */
    s->finished = 1;
    SetEvent( s->go );
    return 0;
}

static void phase_wait_all( void )
{
    struct all_set *s = all_sets;
    HANDLE senders[MAX_PAIRS], waiters[MAX_PAIRS];
    int i, j;

    memset( all_sets, 0, sizeof(all_sets) );
    for (i = 0; i < pairs; i++)
    {
        for (j = 0; j < 4; j++) s[i].events[j] = CreateEventW( NULL, FALSE, FALSE, NULL );
        s[i].go = CreateEventW( NULL, FALSE, FALSE, NULL );
        senders[i] = CreateThread( NULL, 0, all_sender, &s[i], 0, &s[i].sender_id );
        waiters[i] = CreateThread( NULL, 0, all_waiter, &s[i], 0, &s[i].waiter_id );
    }
    Sleep( seconds * 1000 );
    stop_flag = 1;
    WaitForMultipleObjects( pairs, waiters, TRUE, INFINITE );
    WaitForMultipleObjects( pairs, senders, TRUE, INFINITE );
}

static volatile LONG worst_early_us, worst_late_us;

static void note_worst( volatile LONG *worst, LONG value )
{
    LONG old;
    while (value > (old = *worst) && InterlockedCompareExchange( worst, value, old ) != old) {}
}

static DWORD WINAPI timeout_waiter( void *arg )
{
    HANDLE never = CreateEventW( NULL, FALSE, FALSE, NULL );
    unsigned int seed = GetCurrentThreadId();
    LONG value = 0, same = 0;

    while (!stop_flag)
    {
        DWORD ms = 1 + (seed >> 16) % 60, by_address = (seed >> 24) & 1;
        double start = now_ms(), took;

        if (by_address)
        {
            if (WaitOnAddress( &value, &same, sizeof(value), ms ))
            {
                InterlockedIncrement64( &spurious );
                spin( &seed, 10 );
                continue;
            }
            if (GetLastError() != ERROR_TIMEOUT) InterlockedIncrement64( &other );
        }
        else if (WaitForSingleObject( never, ms ) != WAIT_TIMEOUT)
        {
            InterlockedIncrement64( &early );  /* never set */
            continue;
        }
        took = now_ms() - start;
        note_worst( &worst_early_us, (LONG)((ms - took) * 1000) );
        note_worst( &worst_late_us, (LONG)((took - ms) * 1000) );
        /* Windows rounds to its tick, so up to one 1 ms tick early is normal there too. */
        if (took < ms - 1.0) InterlockedIncrement64( &early );
        InterlockedIncrement64( &rounds );
        spin( &seed, 10 );
    }
    CloseHandle( never );
    return 0;
}

static void phase_timeouts( void )
{
    HANDLE threads[MAX_PAIRS];
    int i;

    worst_early_us = worst_late_us = 0;
    for (i = 0; i < pairs; i++)
        threads[i] = CreateThread( NULL, 0, timeout_waiter, NULL, 0, NULL );
    Sleep( seconds * 1000 );
    stop_flag = 1;
    WaitForMultipleObjects( pairs, threads, TRUE, INFINITE );
    printf( "    earliest %.3f ms early, latest %.3f ms late\n",
            worst_early_us / 1000.0, worst_late_us / 1000.0 );
}

/* ---- watchdog: a phase that never ends says where its threads are ------------------------- */

static volatile LONG phase_id;

static DWORD WINAPI watchdog( void *arg )
{
    LONG id = phase_id;
    int i, waited = 0;

    for (;;)
    {
        Sleep( 1000 );
        if (id != phase_id)
        {
            id = phase_id;
            waited = 0;
        }
        if (++waited < seconds + 3 * LOST_MS / 1000) continue;
        printf( "FAIL stuck: %lld rounds, %lld early, %lld lost, %lld other errors\n",
                rounds, early, lost, other );
        for (i = 0; i < pairs && job_pairs[i].wake; i++)
            printf( "    pair %d: given %ld taken %ld done %ld, owner after line %ld, worker after line %ld\n",
                    i, job_pairs[i].jobs_given, job_pairs[i].jobs_taken, job_pairs[i].done,
                    job_pairs[i].owner_at, job_pairs[i].worker_at );
        for (i = 0; i < pairs && all_sets[i].go; i++)
            printf( "    set %d (threads %04lx, %04lx): round %ld, sent %ld, sender at %ld, waiter at %ld, events set %d%d%d%d, go %d\n",
                    i, all_sets[i].sender_id, all_sets[i].waiter_id, all_sets[i].rounds, all_sets[i].sent, all_sets[i].sender_at, all_sets[i].waiter_at,
                    !WaitForSingleObject( all_sets[i].events[0], 0 ), !WaitForSingleObject( all_sets[i].events[1], 0 ),
                    !WaitForSingleObject( all_sets[i].events[2], 0 ), !WaitForSingleObject( all_sets[i].events[3], 0 ),
                    !WaitForSingleObject( all_sets[i].go, 0 ));
        ExitProcess( 99 );
    }
}

/* ---- main ---------------------------------------------------------------------------------- */

static const struct
{
    const char *name;
    void (*run)( void );
} phases[] =
{
    { "stackjob-address",      phase_address },
    { "stackjob-manual-event", phase_manual_event },
    { "stackjob-auto-event",   phase_auto_event },
    { "stackjob-condvar",      phase_condvar },
    { "stackjob-disturbed",    phase_disturbed },
    { "semaphore",             phase_semaphore },
    { "event-as-lock",         phase_event_lock },
    { "srw-and-cs",            phase_locks },
    { "wait-all",              phase_wait_all },
    { "timeouts",              phase_timeouts },
};

int main( int argc, char **argv )
{
    int i, failed = 0;

    setvbuf( stdout, NULL, _IONBF, 0 );
    if (argc > 1) seconds = atoi( argv[1] );
    if (argc > 2) pairs = atoi( argv[2] );
    if (seconds < 1) seconds = 1;
    if (pairs < 1) pairs = 1;
    if (pairs > MAX_PAIRS) pairs = MAX_PAIRS;
    QueryPerformanceFrequency( &qpc_freq );
    timeBeginPeriod( 1 );
    printf( "%d pairs of threads, %d s per phase\n", pairs, seconds );
    CloseHandle( CreateThread( NULL, 0, watchdog, NULL, 0, NULL ));

    for (i = 0; i < (int)ARRAYSIZE(phases); i++)
    {
        BOOL bad;

        if (argc > 3 && strcmp( argv[3], phases[i].name )) continue;
        stop_flag = 0;
        phase_id++;
        rounds = early = lost = spurious = other = 0;
        phases[i].run();
        bad = early || lost || other || !rounds;
        printf( "%s %s: %lld rounds, %lld early, %lld lost, %lld other errors\n",
                bad ? "FAIL" : "PASS", phases[i].name, rounds, early, lost, other );
        if (spurious) printf( "note  %lld wake-ups without a signal (allowed)\n", spurious );
        failed += bad;
    }
    timeEndPeriod( 1 );
    printf( "%d phases failed\n", failed );
    return failed;
}
