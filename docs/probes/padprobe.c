/*
 * padprobe: does a game controller reach Windows programs under Wine?
 *
 * Lists the raw input HID devices, then the XInput pads, and prints what changes on the first pad.
 *
 *   x86_64-w64-mingw32-gcc -O1 -Wall -o padprobe.exe padprobe.c -luser32
 *   wine padprobe.exe [seconds, default 10]
 *
 * Exit code: 0 if XInput reports a pad.
 */
#define _WIN32_WINNT 0x0a00
#include <windows.h>
#include <xinput.h>
#include <stdio.h>
#include <stdlib.h>

int main( int argc, char **argv )
{
    int seconds = argc > 1 ? atoi( argv[1] ) : 10, first = -1;
    DWORD (WINAPI *get_state)( DWORD, XINPUT_STATE * );
    RAWINPUTDEVICELIST list[64];
    XINPUT_STATE state, last;
    UINT count = 64, i, t;
    HMODULE xinput;
    SYSTEMTIME st;

    setvbuf( stdout, NULL, _IONBF, 0 );
    count = GetRawInputDeviceList( list, &count, sizeof(*list) );
    for (i = 0; i < count && count != ~0u; i++)
    {
        RID_DEVICE_INFO info = { .cbSize = sizeof(info) };
        char name[512] = "";
        UINT size = sizeof(name), isize = sizeof(info);
        if (list[i].dwType != RIM_TYPEHID) continue;
        GetRawInputDeviceInfoA( list[i].hDevice, RIDI_DEVICENAME, name, &size );
        GetRawInputDeviceInfoA( list[i].hDevice, RIDI_DEVICEINFO, &info, &isize );
        printf( "HID %04lx:%04lx usage %x:%x %s\n", info.hid.dwVendorId, info.hid.dwProductId,
                info.hid.usUsagePage, info.hid.usUsage, name );
    }
    if (!(xinput = LoadLibraryA( "xinput1_4.dll" ))) return 2;
    get_state = (void *)GetProcAddress( xinput, "XInputGetState" );
    for (t = 0; t < 30 && first < 0; t++)
    {
        for (i = 0; i < 4 && first < 0; i++) if (!get_state( i, &last )) first = i;
        Sleep( 100 );
    }
    if (first < 0) { printf( "XInput: no pad\n" ); return 1; }
    printf( "XInput: pad %d connected, packet %lu\n", first, last.dwPacketNumber );
    for (t = 0; t < seconds * 100; t++, Sleep( 10 ))
    {
        if (get_state( first, &state )) { printf( "pad gone\n" ); return 1; }
        /* with a third argument, only the buttons and triggers */
        if (state.dwPacketNumber == last.dwPacketNumber || (argc > 2
            && state.Gamepad.wButtons == last.Gamepad.wButtons
            && !state.Gamepad.bLeftTrigger == !last.Gamepad.bLeftTrigger
            && !state.Gamepad.bRightTrigger == !last.Gamepad.bRightTrigger)) continue;
        GetLocalTime( &st );
        printf( "%02d:%02d:%02d.%03d ", st.wHour, st.wMinute, st.wSecond, st.wMilliseconds );
        printf( "buttons %04x triggers %d %d left %d %d right %d %d\n", state.Gamepad.wButtons,
                state.Gamepad.bLeftTrigger, state.Gamepad.bRightTrigger, state.Gamepad.sThumbLX,
                state.Gamepad.sThumbLY, state.Gamepad.sThumbRX, state.Gamepad.sThumbRY );
        last = state;
    }
    return 0;
}
