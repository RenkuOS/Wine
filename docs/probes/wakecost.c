/*
 * wakecost: what waking a thread costs under Wine.
 *
 * Two threads hand a turn to and fro, by each means Windows offers; then several threads take
 * one lock in turns. Prints the time of a round trip (two wakes), or of one lock and unlock.
 *
 *   x86_64-w64-mingw32-gcc -O2 -Wall -o wakecost.exe wakecost.c -lsynchronization
 *   wine wakecost.exe [seconds per test, default 1]
 */

#include <windows.h>
#include <stdio.h>
#include <stdlib.h>

static volatile LONG stop, turn;
static volatile LONG64 rounds;
static HANDLE events[2];
static SRWLOCK srw = SRWLOCK_INIT;
static CONDITION_VARIABLE cond = CONDITION_VARIABLE_INIT;
static CRITICAL_SECTION cs;

static DWORD WINAPI by_event( void *arg )
{
    int me = (int)(INT_PTR)arg;
    while (!stop)
    {
        if (WaitForSingleObject( events[me], 100 ) != WAIT_OBJECT_0) continue;
        if (!me) rounds++;
        SetEvent( events[!me] );
    }
    return 0;
}

static DWORD WINAPI by_address( void *arg )
{
    LONG me = (LONG)(INT_PTR)arg, not_me = !me;
    while (!stop)
    {
        while (turn != me && !stop) WaitOnAddress( &turn, &not_me, sizeof(turn), 100 );
        if (!me) rounds++;
        turn = not_me;
        WakeByAddressSingle( (void *)&turn );
    }
    return 0;
}

static DWORD WINAPI by_condvar( void *arg )
{
    LONG me = (LONG)(INT_PTR)arg;
    AcquireSRWLockExclusive( &srw );
    while (!stop)
    {
        while (turn != me && !stop) SleepConditionVariableSRW( &cond, &srw, 100, 0 );
        if (!me) rounds++;
        turn = !me;
        WakeConditionVariable( &cond );
    }
    ReleaseSRWLockExclusive( &srw );
    return 0;
}

/* Work under the lock for about a microsecond, and as long outside it. */
static void work( void )
{
    int i;
    for (i = 0; i < 40; i++) YieldProcessor();
}

static DWORD WINAPI by_srwlock( void *arg )
{
    while (!stop)
    {
        AcquireSRWLockExclusive( &srw );
        rounds++;
        work();
        ReleaseSRWLockExclusive( &srw );
        work();
    }
    return 0;
}

static DWORD WINAPI by_section( void *arg )
{
    while (!stop)
    {
        EnterCriticalSection( &cs );
        rounds++;
        work();
        LeaveCriticalSection( &cs );
        work();
    }
    return 0;
}

static void run( const char *name, LPTHREAD_START_ROUTINE proc, int threads, double seconds )
{
    HANDLE handles[16];
    LARGE_INTEGER frequency, start, end;
    int i;

    stop = turn = 0;
    rounds = 0;
    QueryPerformanceFrequency( &frequency );
    QueryPerformanceCounter( &start );
    for (i = 0; i < threads; i++) handles[i] = CreateThread( NULL, 0, proc, (void *)(INT_PTR)i, 0, NULL );
    if (proc == by_event) SetEvent( events[0] );
    Sleep( (DWORD)(seconds * 1000) );
    QueryPerformanceCounter( &end );
    stop = 1;
    printf( "%-34s %8.2f us (x%lld)\n", name,
            (end.QuadPart - start.QuadPart) * 1e6 / frequency.QuadPart / (rounds ? rounds : 1),
            (long long)rounds );
    fflush( stdout );
    WaitForMultipleObjects( threads, handles, TRUE, 5000 );
    for (i = 0; i < threads; i++) CloseHandle( handles[i] );
}

int main( int argc, char **argv )
{
    double seconds = argc > 1 ? atof( argv[1] ) : 1;

    events[0] = CreateEventA( NULL, FALSE, FALSE, NULL );
    events[1] = CreateEventA( NULL, FALSE, FALSE, NULL );
    InitializeCriticalSection( &cs );
    run( "event, there and back", by_event, 2, seconds );
    run( "WaitOnAddress, there and back", by_address, 2, seconds );
    run( "condition variable, there and back", by_condvar, 2, seconds );
    run( "SRW lock, 1 thread", by_srwlock, 1, seconds );
    run( "SRW lock, 4 threads", by_srwlock, 4, seconds );
    run( "SRW lock, 12 threads", by_srwlock, 12, seconds );
    run( "critical section, 4 threads", by_section, 4, seconds );
    run( "critical section, 12 threads", by_section, 12, seconds );
    return 0;
}
