#ifndef __USERSETTINGS_H__
#define __USERSETTINGS_H__

#include "Types.h"

// Values of the control panel. They are kept in X:/WinApps/settings.cfg
typedef struct
{
    int iMouseSpeed;        // 1..10, 5 = the mouse moves the pointer 1:1
    int iMouseAccel;        // 1 = fast movements go further
    int iMouseSwap;         // 1 = left and right button swapped
    int iWheelSpeed;        // 1..5 times the wheel step
    int iDoubleClickMs;     // 200..900
    int iKeyRepeat;         // 1 = a held key repeats
    int iKeyDelayMs;        // 200..1000, time before the first repetition
    int iKeyRate;           // 2..40 repetitions per second
    int iClock24;           // 1 = 24 hour clock
    int iNotify;            // 1 = messages appear on the screen, 0 = only in the list
    int iNotifySound;       // 1 = with a sound
} USERSETTINGS;

extern USERSETTINGS g_stUserSettings;

void UserSettings_Default( void );
void UserSettings_Load( void );        // once, when the disks are ready
void UserSettings_AutoSave( void );    // call regularly: writes the file after a change
void UserSettings_Flush( void );       // write a change at once (before the power goes off)
void UserSettings_ScaleMouse( int* piX, int* piY );

#endif /* __USERSETTINGS_H__ */
