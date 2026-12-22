/*
 * sdlpad: what SDL makes of the connected controllers, as Wine's winebus sees them.
 *
 * Prints each joystick's name, GUID (what a button layout is matched by), vendor and product, and
 * whether SDL has a layout for it. With seconds, prints the gamepad buttons and axes as they change.
 *
 *   gcc -O1 -Wall -o sdlpad sdlpad.c /boot/system/lib/libSDL2-2.0.so.0
 *   [SDL_GAMECONTROLLERCONFIG=<layout>] ./sdlpad [seconds]
 *
 * RenkuOS opens a joystick exclusively, so run it while no other program uses the controller. The
 * declarations are SDL 2's own, so that libsdl2_devel is not needed.
 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

typedef struct { uint8_t data[16]; } SDL_JoystickGUID;
int SDL_Init( uint32_t );
void SDL_Quit( void );
void SDL_Delay( uint32_t );
const char *SDL_GetError( void );
int SDL_SetHint( const char *, const char * );
int SDL_NumJoysticks( void );
const char *SDL_JoystickNameForIndex( int );
SDL_JoystickGUID SDL_JoystickGetDeviceGUID( int );
uint16_t SDL_JoystickGetDeviceVendor( int );
uint16_t SDL_JoystickGetDeviceProduct( int );
int SDL_IsGameController( int );
void *SDL_GameControllerOpen( int );
char *SDL_GameControllerMapping( void * );
void SDL_GameControllerUpdate( void );
uint8_t SDL_GameControllerGetButton( void *, int );
int16_t SDL_GameControllerGetAxis( void *, int );
const char *SDL_GameControllerGetStringForButton( int );
const char *SDL_GameControllerGetStringForAxis( int );

#define SDL_INIT_GAMECONTROLLER 0x2000
#define BUTTONS 15
#define AXES 6

int main( int argc, char **argv )
{
    int seconds = argc > 1 ? atoi( argv[1] ) : 0, i, j;
    void *pad = NULL;

    setvbuf( stdout, NULL, _IOLBF, 0 );
    if (SDL_Init( SDL_INIT_GAMECONTROLLER ) < 0)
    {
        printf( "SDL_Init: %s\n", SDL_GetError() );
        return 1;
    }
    printf( "%d joystick(s)\n", SDL_NumJoysticks() );
    for (i = 0; i < SDL_NumJoysticks(); i++)
    {
        SDL_JoystickGUID guid = SDL_JoystickGetDeviceGUID( i );
        printf( "%d: name \"%s\", guid ", i, SDL_JoystickNameForIndex( i ) );
        for (j = 0; j < 16; j++) printf( "%02x", guid.data[j] );
        printf( ", %04x:%04x, %s\n", SDL_JoystickGetDeviceVendor( i ), SDL_JoystickGetDeviceProduct( i ),
                SDL_IsGameController( i ) ? "has a gamepad layout" : "no gamepad layout" );
        if (!pad && SDL_IsGameController( i )) pad = SDL_GameControllerOpen( i );
    }
    if (pad)
    {
        uint8_t button[BUTTONS] = {0};
        int16_t axis[AXES] = {0};

        printf( "layout: %s\n", SDL_GameControllerMapping( pad ) );
        for (i = 0; i < seconds * 100; i++)
        {
            SDL_GameControllerUpdate();
            for (j = 0; j < BUTTONS; j++)
            {
                uint8_t now = SDL_GameControllerGetButton( pad, j );
                if (now != button[j]) printf( "%s %s\n", SDL_GameControllerGetStringForButton( j ), now ? "down" : "up" );
                button[j] = now;
            }
            for (j = 0; j < AXES; j++)
            {
                int16_t now = SDL_GameControllerGetAxis( pad, j );
                if (abs( now - axis[j] ) < 8000) continue;
                printf( "%s %d\n", SDL_GameControllerGetStringForAxis( j ), now );
                axis[j] = now;
            }
            SDL_Delay( 10 );
        }
    }
    SDL_Quit();
    return 0;
}
