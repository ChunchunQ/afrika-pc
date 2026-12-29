/* [NOBK] cellWebBrowser: a title's "open this page" is the PC's own browser, over the port's hook. The title sees a browser that opened,
 * loaded and was closed again. */
#ifndef PS3RECOMP_CELL_WEBBROWSER_H
#define PS3RECOMP_CELL_WEBBROWSER_H
#include "ps3emu/ps3types.h"
#include "ps3emu/error_codes.h"
#ifdef __cplusplus
extern "C" {
#endif
s32 cellWebBrowserConfig2(void* config, u32 version);
s32 cellWebBrowserConfigSetFunction2(void* config, u32 functions);
s32 cellWebBrowserConfigSetTabCount2(void* config, u32 count);
s32 cellWebBrowserConfigSetHeapSize2(void* config, u32 size);
s32 cellWebBrowserConfigSetFullScreen2(void* config, u32 full);
s32 cellWebBrowserConfigSetUnknownMIMETypeHook2(void* config, u32 callback, u32 arg);
s32 cellWebBrowserEstimate2(void* config, u32* memSize);
s32 cellWebBrowserInitialize(u32 callback, u32 container);
s32 cellWebBrowserCreate2(void* config, const char* url);
s32 cellWebBrowserShutdown(void);
/* url: as the title gave it */
void ps3_web_open_hook(void (*open)(const char* url));
#ifdef __cplusplus
}
#endif
#endif
