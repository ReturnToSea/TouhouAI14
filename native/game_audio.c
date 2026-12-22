// Records one program's sound, and nothing else playing on the PC: Windows' per-process loopback
// capture (Windows 10 build 19041 on). For recording runs with tools/train/view.py.
//
//   game_audio.exe <pid> <file>     writes 48,000 Hz stereo 32-bit float samples to the file until the
//                                   recorded program exits or this one is stopped. The first line it
//                                   prints is the performance-counter time, in 100 ns units, of the
//                                   file's first sample. Gaps are filled with silence, so a sample's
//                                   place in the file is always its time.
//
// Built by native/build.bat.

#define COBJMACROS
#define INITGUID
#include <windows.h>
#include <initguid.h>
#include <mmdeviceapi.h>
#include <audioclient.h>
#include <audioclientactivationparams.h>
#include <stdio.h>
#include <stdlib.h>

static const GUID IID_AUDIO_CLIENT = {0x1CB9AD4C, 0xDBFA, 0x4C32, {0xB1, 0x78, 0xC2, 0xF5, 0x68, 0xA7, 0x03, 0xB2}};
static const GUID IID_CAPTURE_CLIENT = {0xC8ADBD64, 0xE71E, 0x48A0, {0xA4, 0xDE, 0x18, 0x5C, 0x39, 0x5C, 0xD3, 0x17}};
static const GUID IID_HANDLER = {0x41D949AB, 0x9862, 0x444A, {0x80, 0xF6, 0xC2, 0x61, 0x33, 0x4D, 0xA5, 0xEB}};
static const GUID IID_AGILE = {0x94EA2B94, 0xE9CC, 0x49E0, {0xC0, 0xFF, 0xEE, 0x64, 0xCA, 0x8F, 0x5B, 0x90}};
static const GUID IID_ANY = {0x00000000, 0x0000, 0x0000, {0xC0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x46}};

static HANDLE g_ready;

static HRESULT STDMETHODCALLTYPE handler_query(IActivateAudioInterfaceCompletionHandler *self, REFIID id, void **out)
{
    if (IsEqualGUID(id, &IID_ANY) || IsEqualGUID(id, &IID_AGILE) || IsEqualGUID(id, &IID_HANDLER)) {
        *out = self;
        return S_OK;
    }
    *out = NULL;
    return E_NOINTERFACE;
}
static ULONG STDMETHODCALLTYPE handler_ref(IActivateAudioInterfaceCompletionHandler *self)
{
    (void)self;
    return 1; // static, never freed
}
static HRESULT STDMETHODCALLTYPE handler_done(IActivateAudioInterfaceCompletionHandler *self,
                                              IActivateAudioInterfaceAsyncOperation *operation)
{
    (void)self;
    (void)operation;
    SetEvent(g_ready);
    return S_OK;
}
static IActivateAudioInterfaceCompletionHandlerVtbl g_table = {handler_query, handler_ref, handler_ref, handler_done};
static IActivateAudioInterfaceCompletionHandler g_handler = {&g_table};

static int fail(const char *what, HRESULT result)
{
    fprintf(stderr, "%s failed: %08lx\n", what, (unsigned long)result);
    return 1;
}

int main(int argc, char **argv)
{
    if (argc != 3) {
        fprintf(stderr, "usage: game_audio <pid> <file>\n");
        return 2;
    }
    DWORD pid = strtoul(argv[1], NULL, 10);
    HANDLE program = OpenProcess(SYNCHRONIZE, FALSE, pid);
    if (!program) return fail("opening the program", HRESULT_FROM_WIN32(GetLastError()));
    g_ready = CreateEventA(NULL, FALSE, FALSE, NULL);
    HRESULT r = CoInitializeEx(NULL, COINIT_MULTITHREADED);
    if (FAILED(r)) return fail("CoInitializeEx", r);

    AUDIOCLIENT_ACTIVATION_PARAMS params = {0};
    params.ActivationType = AUDIOCLIENT_ACTIVATION_TYPE_PROCESS_LOOPBACK;
    params.ProcessLoopbackParams.TargetProcessId = pid;
    params.ProcessLoopbackParams.ProcessLoopbackMode = PROCESS_LOOPBACK_MODE_INCLUDE_TARGET_PROCESS_TREE;
    PROPVARIANT value;
    memset(&value, 0, sizeof(value));
    value.vt = VT_BLOB;
    value.blob.cbSize = sizeof(params);
    value.blob.pBlobData = (BYTE *)&params;

    IActivateAudioInterfaceAsyncOperation *operation = NULL;
    r = ActivateAudioInterfaceAsync(VIRTUAL_AUDIO_DEVICE_PROCESS_LOOPBACK, &IID_AUDIO_CLIENT, &value, &g_handler, &operation);
    if (FAILED(r)) return fail("ActivateAudioInterfaceAsync", r);
    if (WaitForSingleObject(g_ready, 10000) != WAIT_OBJECT_0) return fail("activation (no answer)", E_FAIL);
    HRESULT activated = E_FAIL;
    IAudioClient *client = NULL;
    r = IActivateAudioInterfaceAsyncOperation_GetActivateResult(operation, &activated, (IUnknown **)&client);
    if (FAILED(r) || FAILED(activated)) return fail("activation", FAILED(r) ? r : activated);

    WAVEFORMATEX format = {WAVE_FORMAT_IEEE_FLOAT, 2, 48000, 48000 * 8, 8, 32, 0};
    HANDLE filled = CreateEventA(NULL, FALSE, FALSE, NULL);
    r = IAudioClient_Initialize(client, AUDCLNT_SHAREMODE_SHARED,
                                AUDCLNT_STREAMFLAGS_LOOPBACK | AUDCLNT_STREAMFLAGS_EVENTCALLBACK |
                                    AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM | AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY,
                                2000000, 0, &format, NULL);
    if (FAILED(r)) return fail("Initialize", r);
    IAudioClient_SetEventHandle(client, filled);
    IAudioCaptureClient *capture = NULL;
    r = IAudioClient_GetService(client, &IID_CAPTURE_CLIENT, (void **)&capture);
    if (FAILED(r)) return fail("GetService", r);
    FILE *out = NULL;
    if (fopen_s(&out, argv[2], "wb")) return fail("opening the file", E_FAIL);
    static BYTE silence[48000 * 8];
    r = IAudioClient_Start(client);
    if (FAILED(r)) return fail("Start", r);
    UINT64 first = 0, samples = 0; // the first sample's time, and samples written since

    HANDLE waits[2] = {filled, program};
    for (;;) {
        if (WaitForMultipleObjects(2, waits, FALSE, 1000) == WAIT_OBJECT_0 + 1) break; // the program exited
        UINT32 frames = 0;
        while (SUCCEEDED(IAudioCaptureClient_GetNextPacketSize(capture, &frames)) && frames) {
            BYTE *data = NULL;
            DWORD flags = 0;
            UINT64 when = 0;
            r = IAudioCaptureClient_GetBuffer(capture, &data, &frames, &flags, NULL, &when);
            if (FAILED(r)) return fail("GetBuffer", r);
            if (!first) {
                first = when;
                printf("%llu\n", first);
                fflush(stdout);
            }
            // Behind the clock by over 20 ms: the program played nothing for a while.
            INT64 behind = (INT64)((when - first) * 48 / 10000) - (INT64)samples;
            while (when > first && behind > 960) {
                size_t some = behind > 48000 ? 48000 : (size_t)behind;
                fwrite(silence, 8, some, out);
                samples += some;
                behind -= (INT64)some;
            }
            size_t bytes = (size_t)frames * 8;
            const BYTE *from = (flags & AUDCLNT_BUFFERFLAGS_SILENT) && bytes <= sizeof(silence) ? silence : data;
            size_t written = fwrite(from, 1, bytes, out);
            samples += frames;
            IAudioCaptureClient_ReleaseBuffer(capture, frames);
            if (written != bytes) return fail("writing", E_FAIL);
        }
        fflush(out);
    }
    return 0;
}
