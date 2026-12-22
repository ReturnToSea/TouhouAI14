// Hands every picture the game draws to Python, for recording runs (tools/train/view.py). Off unless
// Python has made this copy's video block, so training and evaluation copies never do any of it.
//
// Capturing the window from outside missed half the frames (2026-12-22), so the hook wraps the
// device's Present, which the game calls once per drawn frame, and copies the finished picture
// into a ring of frames in shared memory. If Python falls a whole ring behind, frames are dropped and
// counted rather than holding the game up.

#define COBJMACROS
#include <windows.h>
#include <d3d9.h>
#include <stdio.h>
#include <string.h>

#include "video.h"

typedef HRESULT(__stdcall *Present)(IDirect3DDevice9 *device, const RECT *a, const RECT *b, HWND window, const RGNDATA *c);
static Present g_present;
static VideoBlock *g_video = NULL;
static IDirect3DSurface9 *g_copy = NULL; // in system memory, so a device reset doesn't touch it
static unsigned long g_calls = 0;

static void find_block(void)
{
    char name[64];
    sprintf_s(name, sizeof(name), "Local\\TouhouAI14_video_%lu", GetCurrentProcessId());
    HANDLE mapping = OpenFileMappingA(FILE_MAP_ALL_ACCESS, FALSE, name);
    if (!mapping) return;
    VideoBlock *block = (VideoBlock *)MapViewOfFile(mapping, FILE_MAP_ALL_ACCESS, 0, 0, 0);
    CloseHandle(mapping);
    if (block && block->magic == VIDEO_MAGIC) g_video = block;
}

static void capture(IDirect3DDevice9 *device)
{
    VideoBlock *v = g_video;
    IDirect3DSurface9 *back = NULL;
    D3DSURFACE_DESC d;
    if (FAILED(IDirect3DDevice9_GetBackBuffer(device, 0, 0, D3DBACKBUFFER_TYPE_MONO, &back))) return;
    HRESULT r = IDirect3DSurface9_GetDesc(back, &d);
    if (SUCCEEDED(r) && (d.MultiSampleType != D3DMULTISAMPLE_NONE || d.Width != v->width || d.Height != v->height ||
                         (d.Format != D3DFMT_X8R8G8B8 && d.Format != D3DFMT_A8R8G8B8))) {
        v->back_width = d.Width;
        v->back_height = d.Height;
        v->back_format = d.Format;
        r = E_FAIL;
    }
    if (SUCCEEDED(r) && !g_copy) {
        r = IDirect3DDevice9_CreateOffscreenPlainSurface(device, d.Width, d.Height, d.Format, D3DPOOL_SYSTEMMEM, &g_copy, NULL);
    }
    if (SUCCEEDED(r)) r = IDirect3DDevice9_GetRenderTargetData(device, back, g_copy);
    IDirect3DSurface9_Release(back);
    D3DLOCKED_RECT locked;
    if (SUCCEEDED(r)) r = IDirect3DSurface9_LockRect(g_copy, &locked, NULL, D3DLOCK_READONLY);
    if (FAILED(r)) {
        v->error = r;
        return;
    }
    if (v->written - v->read >= v->frames) {
        v->dropped++;
    } else {
        unsigned long slot = v->written % v->frames;
        BYTE *to = (BYTE *)v + VIDEO_HEADER + (size_t)slot * v->width * v->height * 4;
        for (unsigned long y = 0; y < v->height; y++) {
            memcpy(to + (size_t)y * v->width * 4, (BYTE *)locked.pBits + (size_t)y * locked.Pitch, (size_t)v->width * 4);
        }
        LARGE_INTEGER now;
        QueryPerformanceCounter(&now);
        v->time[slot] = now.QuadPart;
        MemoryBarrier();
        v->written++;
    }
    IDirect3DSurface9_UnlockRect(g_copy);
}

static HRESULT __stdcall hook_present(IDirect3DDevice9 *device, const RECT *a, const RECT *b, HWND window, const RGNDATA *c)
{
    if (!g_video && g_calls++ % 30 == 0) find_block();
    if (g_video && g_video->on) capture(device); // before Present, which may discard the picture
    return g_present(device, a, b, window, c);
}

int video_wrap(void *device)
{
    void **entry = *(void ***)device + 17; // IDirect3DDevice9::Present
    DWORD old;
    if (g_present) return 1;
    if (!VirtualProtect(entry, sizeof(void *), PAGE_READWRITE, &old)) return 0;
    g_present = (Present)*entry;
    *entry = (void *)hook_present;
    VirtualProtect(entry, sizeof(void *), old, &old);
    return 1;
}
