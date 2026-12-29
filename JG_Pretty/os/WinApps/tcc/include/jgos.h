/* jgos.h - functions that only JG OS has. Include after windows.h. Texts are UTF-8. */
#ifndef JGOS_H
#define JGOS_H
/* A message at the bottom right of the screen; a click on it brings the window to the front (0: no window) */
__declspec(dllimport) int JG_Notify(void* window, const char* title, const char* text);
/* The user may change the size of the window, not below this size of its inside */
__declspec(dllimport) int JG_SetResizable(void* window, int min_width, int min_height);
/* The end of the log of the system */
__declspec(dllimport) int JG_ReadDebugLog(char* out, unsigned size, unsigned* length);
/* A line in the log of the system */
__declspec(dllimport) void JG_WriteDebugLog(const char* tag, const char* text);
/* Calls the driver file (.sys) that registered name with JgDeviceRegister(). 0 or more: it worked */
__declspec(dllimport) int JG_DriverCall(const char* name, unsigned code, const void* in, unsigned in_length, void* out, unsigned out_capacity, unsigned* returned);
#endif
