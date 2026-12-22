/*
 * cpuprobe: does Wine tell programs about the processor's cores and caches?
 *
 * Game engines and runtimes size their thread pools from GetLogicalProcessorInformationEx() and
 * GetActiveProcessorCount(). Until patch 44 both failed on RenkuOS, while GetSystemInfo() was right.
 * Prints what is reported and checks that the calls agree with each other: every logical processor
 * is in exactly one core and in one package, and has a first-level data cache.
 *
 *   x86_64-w64-mingw32-gcc -O1 -Wall -o cpuprobe.exe cpuprobe.c
 *   wine cpuprobe.exe
 *
 * PASS/FAIL per check; exit code: failures. For machines with up to 64 logical processors.
 */

#define _WIN32_WINNT 0x0a00
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>

static int failures;

static void check( int ok, const char *what )
{
    printf( "%s %s\n", ok ? "PASS" : "FAIL", what );
    if (!ok) failures++;
}

static int bits( unsigned long long mask )
{
    return __builtin_popcountll( mask );
}

int main(void)
{
    SYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX *info;
    SYSTEM_LOGICAL_PROCESSOR_INFORMATION *old;
    unsigned long long core_mask = 0, package_mask = 0, data_mask = 0;
    int cores = 0, packages = 0, caches = 0, nodes = 0, groups = 0, overlap = 0, old_cores = 0;
    SYSTEM_INFO si;
    DWORD len = 0, pos, active;
    char *buffer;
    BOOL ret;

    GetSystemInfo( &si );
    active = GetActiveProcessorCount( ALL_PROCESSOR_GROUPS );
    printf( "GetSystemInfo: %lu processors; GetActiveProcessorCount: %lu\n", si.dwNumberOfProcessors, active );

    GetLogicalProcessorInformationEx( RelationAll, NULL, &len );
    buffer = malloc( len + 1 );
    ret = len && GetLogicalProcessorInformationEx( RelationAll, (void *)buffer, &len );
    check( ret, "GetLogicalProcessorInformationEx succeeds" );
    if (!ret) len = 0;

    for (pos = 0; pos < len; pos += info->Size)
    {
        info = (void *)(buffer + pos);
        switch (info->Relationship)
        {
        case RelationProcessorCore:
            cores++;
            if (core_mask & info->Processor.GroupMask[0].Mask) overlap = 1;
            core_mask |= info->Processor.GroupMask[0].Mask;
            printf( "  core: processors %llx, flags %x\n",
                    (unsigned long long)info->Processor.GroupMask[0].Mask, info->Processor.Flags );
            break;
        case RelationProcessorPackage:
            packages++;
            if (package_mask & info->Processor.GroupMask[0].Mask) overlap = 1;
            package_mask |= info->Processor.GroupMask[0].Mask;
            break;
        case RelationCache:
            caches++;
            if (info->Cache.Level == 1 && info->Cache.Type != CacheInstruction)
                data_mask |= info->Cache.GroupMask.Mask;
            printf( "  L%d %s cache: %lu KB, %d ways, %d byte lines, processors %llx\n", info->Cache.Level,
                    info->Cache.Type == CacheData ? "data" :
                    info->Cache.Type == CacheInstruction ? "instruction" : "unified",
                    info->Cache.CacheSize / 1024, info->Cache.Associativity, info->Cache.LineSize,
                    (unsigned long long)info->Cache.GroupMask.Mask );
            break;
        case RelationNumaNode: nodes++; break;
        case RelationGroup: groups++; break;
        default: break;
        }
    }
    printf( "%d cores, %d packages, %d caches, %d NUMA nodes, %d groups\n",
            cores, packages, caches, nodes, groups );

    check( active == si.dwNumberOfProcessors, "GetActiveProcessorCount agrees with GetSystemInfo" );
    check( cores > 0 && !overlap && bits( core_mask ) == (int)si.dwNumberOfProcessors,
           "every processor is in exactly one core" );
    check( packages > 0 && package_mask == core_mask, "the packages hold the same processors" );
    check( cores > 0 && data_mask == core_mask, "every processor has a first-level data cache" );
    check( nodes > 0 && groups > 0, "there is a NUMA node and a processor group" );

    len = 0;
    GetLogicalProcessorInformation( NULL, &len );
    old = malloc( len + 1 );
    ret = len && GetLogicalProcessorInformation( old, &len );
    for (pos = 0; ret && pos < len / sizeof(*old); pos++)
        old_cores += old[pos].Relationship == RelationProcessorCore;
    check( ret && old_cores == cores, "GetLogicalProcessorInformation reports the same cores" );

    printf( "%d failures\n", failures );
    return failures;
}
