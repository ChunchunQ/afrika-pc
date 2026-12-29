/* [NOBK] cellWebBrowser (cellWebBrowser.h) */
#include "cellWebBrowser.h"
#include "cellSysutil.h"
#include <stdio.h>
#include <string.h>
#include "../../runtime/ppu/ppu_memory.h"

enum { WEB_INITIALIZED = 1, WEB_SHUT_DOWN = 4, WEB_LOADED = 5, WEB_UNLOADED = 7, WEB_RELEASED = 9 };

static u32 s_callback;
static void (*s_open)(const char* url);
void ps3_web_open_hook(void (*open)(const char* url)) { s_open = open; }

static void web_event(u32 type)
{
    if (!s_callback) return;
    const u64 args[8] = { type, 0, 0, 0, 0, 0, 0, 0 };
    cellSysutilQueueGuestCallbackArgs(s_callback, args);
}

s32 cellWebBrowserConfig2(void* config, u32 version)
{
    if (config) { memset(vm_base + (u32)(uintptr_t)config, 0, 68); vm_write32((u32)(uintptr_t)config, version); }
    return CELL_OK;
}
s32 cellWebBrowserConfigSetFunction2(void* config, u32 functions) { (void)config; (void)functions; return CELL_OK; }
s32 cellWebBrowserConfigSetTabCount2(void* config, u32 count) { (void)config; (void)count; return CELL_OK; }
s32 cellWebBrowserConfigSetHeapSize2(void* config, u32 size) { (void)config; (void)size; return CELL_OK; }
s32 cellWebBrowserConfigSetFullScreen2(void* config, u32 full) { (void)config; (void)full; return CELL_OK; }
s32 cellWebBrowserConfigSetUnknownMIMETypeHook2(void* config, u32 callback, u32 arg) { (void)config; (void)callback; (void)arg; return CELL_OK; }
s32 cellWebBrowserEstimate2(void* config, u32* memSize)
{
    (void)config;
    if (memSize) vm_write32((u32)(uintptr_t)memSize, 1u << 20);
    return CELL_OK;
}
s32 cellWebBrowserInitialize(u32 callback, u32 container)
{
    (void)container;
    s_callback = callback;
    web_event(WEB_INITIALIZED);
    return CELL_OK;
}
s32 cellWebBrowserCreate2(void* config, const char* param)
{
    (void)config;
    char url[1024] = "";
    if (param) snprintf(url, sizeof url, "%s", (const char*)vm_base + (u32)(uintptr_t)param);
    printf("[cellWebBrowser] Create2 \"%s\"\n", url);
    if (s_open) s_open(url);
    web_event(WEB_LOADED);
    web_event(WEB_UNLOADED);
    web_event(WEB_RELEASED);   /* the player has closed it: the title shuts it down and goes on */
    return CELL_OK;
}
s32 cellWebBrowserShutdown(void)
{
    web_event(WEB_SHUT_DOWN);
    return CELL_OK;
}
