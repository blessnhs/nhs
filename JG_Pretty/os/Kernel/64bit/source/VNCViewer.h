#ifndef __VNC_VIEWER_H__
#define __VNC_VIEWER_H__

#include "Types.h"

void VNCViewerTask(void);
BOOL LaunchVNCViewer(const char* szHost, int iPort);

#endif /* __VNC_VIEWER_H__ */
