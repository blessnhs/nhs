/**
 *  파일 : UserSettings.h
 *
 *  전체 기능 : 설정 값의 구조체와 범위, 함수 선언
 */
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
    int iBrightness;        // 5..100, 0 = as the firmware set it
    int iSleepMinutes;      // screen off after this time without input, 0 = never
    int iLidSleep;          // 1 = screen off when the lid is closed
    int iPowerButton;       // 0 = switches off, 1 = screen off
    int iAcpi;              // 0 = do not run the programs of the firmware (no battery, no keys). Only in the file.
    int iBluetooth;         // 0 = Bluetooth is off
    int iSoundOut;          // 0 = automatic, else number of the HD Audio output
    int iDeskAnim;          // 1 = the desktop of the pixel theme moves
    int iDisplayMode;       // two monitors: 0 = first only, 1 = the same picture, 2 = extended, 3 = second only
    int iDisplaySide;       // extended: the other monitor is 0 = right, 1 = left, 2 = above, 3 = below
    int iDisplayMain;       // 0, 1 = monitor with the task bar
    int iDisplayRotate1;    // 0..3 quarter turns clockwise
    int iDisplayRotate2;
    int iDisplayWidth;      // 0 = as the monitor
    int iDisplayHeight;
    int iMicGain;           // 25..800 percent, 100 = as the microphone sends it
    int iDiskGuard;         // VFS_GUARD_...: when the built-in disks are read only
} USERSETTINGS;

extern USERSETTINGS g_stUserSettings;

void UserSettings_Default( void );
void UserSettings_Load( void );        // once, when the disks are ready
void UserSettings_AutoSave( void );    // call regularly: writes the file after a change
void UserSettings_Flush( void );       // write a change at once (before the power goes off)
void UserSettings_ScaleMouse( int* piX, int* piY );

#endif /* __USERSETTINGS_H__ */
