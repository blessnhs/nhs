/**
 *  파일 : Notify.h
 *
 *  전체 기능 : 알림 함수 선언
 */
#ifndef __NOTIFY_H__
#define __NOTIFY_H__

#include "Types.h"

// Small windows above the clock that tell that something happened. They never take the keyboard from a program.
// Texts are UTF-8. A click opens the program pcExe (may be NULL) or brings the window qwWindowID to the front.
void Notify_Post( const char* pcTitle, const char* pcText, const char* pcExe, QWORD qwWindowID );

// For the task of the desktop panel
BOOL Notify_Process( void );            // call regularly: shows, closes and handles clicks. TRUE = did something
void Notify_ToggleList( void );         // the list of the last messages
BOOL Notify_HasUnread( void );
BOOL Notify_IsListOpen( void );
void Notify_CloseList( void );

// A task: reminders of the calendar, alarms of the clock and USB drives that come and go
void Notify_Task( void );

#endif /* __NOTIFY_H__ */
