/*
 * growprobe.c: does a program that makes a file much larger stop every other program?
 *
 *	growprobe <size in MB> [mapping]
 *
 * One thread makes a file larger, with SetEndOfFile() or, with "mapping", CreateFileMapping(). Meanwhile the
 * main thread makes requests that Wine's server answers (it opens the registry and an event), and reports how
 * long the slowest one took. Then it checks the file: the size, the zeros at its end, making it smaller, a
 * size it can't have (disk full), a handle without write access, and shrinking a mapped file.
 *
 * Build: x86_64-w64-mingw32-gcc -O2 -o growprobe.exe growprobe.c
 */
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>

static HANDLE file;
static LARGE_INTEGER size;
static BOOL mapping;
static volatile LONG done;
static DWORD failed, took;

static DWORD WINAPI grow( void *arg )
{
    DWORD start = GetTickCount();
    if (mapping)
    {
        HANDLE map = CreateFileMappingA( file, NULL, PAGE_READWRITE, size.HighPart, size.LowPart, NULL );
        if (!map) failed = GetLastError();
        else CloseHandle( map );
    }
    else if (!SetFilePointerEx( file, size, NULL, FILE_BEGIN ) || !SetEndOfFile( file )) failed = GetLastError();
    took = GetTickCount() - start;
    done = 1;
    return 0;
}

static int errors;
static void check( BOOL ok, const char *what )
{
    printf( "%s: %s (error %lu)\n", ok ? "ok" : "FAILED", what, GetLastError() );
    if (!ok) errors++;
}

static BOOL set_end( HANDLE h, LONGLONG at )
{
    LARGE_INTEGER to;
    to.QuadPart = at;
    SetLastError( 0 );
    return SetFilePointerEx( h, to, NULL, FILE_BEGIN ) && SetEndOfFile( h );
}

int main( int argc, char **argv )
{
    LARGE_INTEGER freq, a, b, now;
    double worst = 0, ms;
    int count = 0;
    char data[4096];
    DWORD n, i;
    HANDLE thread, map, reader;

    if (argc < 2) return 2;
    size.QuadPart = _atoi64( argv[1] ) * 1024 * 1024 + 123;
    mapping = argc > 2;
    QueryPerformanceFrequency( &freq );
    file = CreateFileA( "growprobe.tmp", GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
                        CREATE_ALWAYS, FILE_FLAG_DELETE_ON_CLOSE, NULL );
    if (file == INVALID_HANDLE_VALUE) return printf( "cannot create the file: %lu\n", GetLastError() ), 1;
    thread = CreateThread( NULL, 0, grow, NULL, 0, NULL );
    while (!done)
    {
        HKEY key;
        HANDLE event;
        QueryPerformanceCounter( &a );
        if (!RegOpenKeyA( HKEY_LOCAL_MACHINE, "Software", &key )) RegCloseKey( key );
        if ((event = CreateEventA( NULL, FALSE, FALSE, NULL ))) CloseHandle( event );
        QueryPerformanceCounter( &b );
        ms = (b.QuadPart - a.QuadPart) * 1000.0 / freq.QuadPart;
        if (ms > worst) worst = ms;
        count++;
        Sleep( 5 );
    }
    WaitForSingleObject( thread, INFINITE );
    printf( "growing by %s MB took %lu ms (error %lu); %d server requests meanwhile, the slowest took %.0f ms\n",
            argv[1], took, failed, count, worst );
    check( !failed, "grow" );
    check( GetFileSizeEx( file, &now ) && now.QuadPart == size.QuadPart, "size" );
    now.QuadPart = size.QuadPart - sizeof(data);
    SetFilePointerEx( file, now, NULL, FILE_BEGIN );
    check( ReadFile( file, data, sizeof(data), &n, NULL ) && n == sizeof(data), "read the end" );
    for (i = 0; i < sizeof(data) && !data[i]; i++) ;
    check( i == sizeof(data), "zeros at the end" );
    check( set_end( file, 1000 ) && GetFileSizeEx( file, &now ) && now.QuadPart == 1000, "make it smaller" );
    check( !set_end( file, (LONGLONG)1 << 50 ), "a size the disk can't hold is refused" );
    check( GetFileSizeEx( file, &now ) && now.QuadPart == 1000, "size unchanged after that" );
    reader = CreateFileA( "growprobe.tmp", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL,
                          OPEN_EXISTING, 0, NULL );
    check( reader != INVALID_HANDLE_VALUE, "open for reading" );
    check( !set_end( reader, 5000 ), "a handle for reading can't grow it" );
    check( GetFileSizeEx( file, &now ) && now.QuadPart == 1000, "size unchanged after that" );
    map = CreateFileMappingA( file, NULL, PAGE_READWRITE, 0, 1000, NULL );
    check( map && !set_end( file, 10 ) && GetLastError() == ERROR_USER_MAPPED_FILE, "a mapped file can't be made smaller" );
    check( map && set_end( file, 70000 ) && GetFileSizeEx( file, &now ) && now.QuadPart == 70000, "but larger" );
    printf( "%d failed\n", errors );
    return errors != 0;
}
