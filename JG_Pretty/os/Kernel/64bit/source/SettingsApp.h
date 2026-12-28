/**
 *  파일 : SettingsApp.h
 *
 *  전체 기능 : 설정 창(SettingsApp.c)의 함수
 */
#ifndef __SETTINGSAPP_H__
#define __SETTINGSAPP_H__

#include "Types.h"

void SettingsAppTask( void );
extern BOOL g_bSettingsPowerPage;       // Panel.c: open with the page about power

#endif /* __SETTINGSAPP_H__ */
