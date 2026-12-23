// CD music from files. The games play audio tracks from their disc through MCI ("cdaudio"): track 2 in
// the menus, track 3 in missions. If there is a "music" folder next to the game, this file answers
// those commands and plays the files instead. Without one, the real CD drive is used as before.
#include "launcher.h"
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <algorithm>
#include <atomic>
#include <string>
#include <ctype.h>

enum { FIRST_TRACK = 2, MAX_TRACK = 99, BUFFERS = 4 };
static const MCIDEVICEID kDevice = 0x7C0D; // our stand-in for the CD drive
static std::wstring s_file[MAX_TRACK + 1];
static int s_last;                         // highest track number

// ---- player ----
struct Request { int track, end; DWORD ms; HWND notify; }; // plays up to, not including, track "end"
static HANDLE s_thread, s_quit;
static std::atomic<bool> s_playing, s_background;
static std::atomic<int> s_track;
static std::atomic<DWORD> s_ms, s_volume{ 0xFFFFFFFF }; // volume: left in the low word, right in the high word

static struct {
    HRESULT(WINAPI* startup)(ULONG, DWORD);
    HRESULT(WINAPI* createType)(IMFMediaType**);
    HRESULT(WINAPI* waveFormat)(IMFMediaType*, WAVEFORMATEX**, UINT32*, UINT32);
    HRESULT(WINAPI* createReader)(LPCWSTR, IMFAttributes*, IMFSourceReader**);
} mf;
static bool loadDecoder() { // loaded on demand: some Windows editions come without Media Foundation
    static bool ok = [] {
        HMODULE a = LoadLibraryA("mfplat.dll"), b = LoadLibraryA("mfreadwrite.dll");
        if (!a || !b) return false;
        mf.startup = (decltype(mf.startup))GetProcAddress(a, "MFStartup");
        mf.createType = (decltype(mf.createType))GetProcAddress(a, "MFCreateMediaType");
        mf.waveFormat = (decltype(mf.waveFormat))GetProcAddress(a, "MFCreateWaveFormatExFromMFMediaType");
        mf.createReader = (decltype(mf.createReader))GetProcAddress(b, "MFCreateSourceReaderFromURL");
        return mf.startup && mf.createType && mf.waveFormat && mf.createReader && SUCCEEDED(mf.startup(MF_VERSION, MFSTARTUP_FULL));
    }();
    if (!ok) LOG_ONCE("music: Windows Media Foundation is not available");
    return ok;
}
static IMFSourceReader* openFile(const wchar_t* path, WAVEFORMATEX** fmt) {
    IMFSourceReader* r = nullptr;
    if (FAILED(mf.createReader(path, nullptr, &r))) return nullptr;
    r->SetStreamSelection((DWORD)MF_SOURCE_READER_ALL_STREAMS, FALSE);
    r->SetStreamSelection((DWORD)MF_SOURCE_READER_FIRST_AUDIO_STREAM, TRUE);
    IMFMediaType *want = nullptr, *got = nullptr;
    HRESULT hr = mf.createType(&want);
    if (SUCCEEDED(hr)) {
        want->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio);
        want->SetGUID(MF_MT_SUBTYPE, MFAudioFormat_PCM);
        want->SetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, 16);
        hr = r->SetCurrentMediaType((DWORD)MF_SOURCE_READER_FIRST_AUDIO_STREAM, nullptr, want);
    }
    if (SUCCEEDED(hr)) hr = r->GetCurrentMediaType((DWORD)MF_SOURCE_READER_FIRST_AUDIO_STREAM, &got);
    UINT32 size;
    if (SUCCEEDED(hr)) hr = mf.waveFormat(got, fmt, &size, 0);
    if (want) want->Release();
    if (got) got->Release();
    if (SUCCEEDED(hr) && ((*fmt)->wBitsPerSample != 16 || !(*fmt)->nChannels)) { CoTaskMemFree(*fmt); hr = E_FAIL; }
    if (FAILED(hr)) { r->Release(); return nullptr; }
    return r;
}
static void applyVolume(int16_t* p, size_t samples, int channels) {
    DWORD v = s_volume;
    int left = LOWORD(v), right = HIWORD(v);
    if (left == 0xFFFF && right == 0xFFFF) return;
    if (channels == 1) left = right = (left + right) / 2;
    for (size_t i = 0; i < samples; i++) p[i] = int16_t(p[i] * (i % channels == 1 ? right : left) / 0xFFFF);
}

// Plays one file. Returns 1 at its end, 0 when told to stop, -1 if it cannot be played.
static int playFile(int track, DWORD fromMs) {
    WAVEFORMATEX* fmt = nullptr;
    IMFSourceReader* reader = openFile(s_file[track].c_str(), &fmt);
    if (!reader) { wlog("music: cannot play track %d", track); return -1; }
    if (fromMs) {
        PROPVARIANT at;
        PropVariantInit(&at);
        at.vt = VT_I8; at.hVal.QuadPart = LONGLONG(fromMs) * 10000;
        reader->SetCurrentPosition(GUID_NULL, at);
    }
    HANDLE done = CreateEventA(nullptr, FALSE, FALSE, nullptr);
    HWAVEOUT out = nullptr;
    int result = -1;
    if (waveOutOpen(&out, WAVE_MAPPER, fmt, (DWORD_PTR)done, 0, CALLBACK_EVENT) == MMSYSERR_NOERROR) {
        const size_t chunk = size_t(fmt->nSamplesPerSec / 16) * fmt->nBlockAlign; // 1/16 second
        std::vector<BYTE> mem[BUFFERS], pending;
        WAVEHDR hdr[BUFFERS] = {};
        for (int i = 0; i < BUFFERS; i++) {
            mem[i].resize(chunk);
            hdr[i].lpData = (LPSTR)mem[i].data(); hdr[i].dwBufferLength = DWORD(chunk);
            waveOutPrepareHeader(out, &hdr[i], sizeof hdr[i]);
            hdr[i].dwFlags |= WHDR_DONE;
        }
        bool ended = false, held = false;
        size_t used = 0; // bytes of "pending" already sent
        HANDLE wait[2] = { s_quit, done };
        for (;;) {
            if (WaitForSingleObject(s_quit, 0) == WAIT_OBJECT_0) { result = 0; break; }
            if (s_background != held) { held = !held; if (held) waveOutPause(out); else waveOutRestart(out); }
            MMTIME t = { TIME_SAMPLES };
            if (waveOutGetPosition(out, &t, sizeof t) == MMSYSERR_NOERROR && t.wType == TIME_SAMPLES)
                s_ms = fromMs + DWORD(ULONGLONG(t.u.sample) * 1000 / fmt->nSamplesPerSec);

            while (!ended && pending.size() - used < chunk) {
                DWORD flags = 0;
                IMFSample* sample = nullptr;
                HRESULT hr = reader->ReadSample((DWORD)MF_SOURCE_READER_FIRST_AUDIO_STREAM, 0, nullptr, &flags, nullptr, &sample);
                if (FAILED(hr) || flags & (MF_SOURCE_READERF_ENDOFSTREAM | MF_SOURCE_READERF_ERROR)) ended = true;
                if (!sample) continue;
                IMFMediaBuffer* buf = nullptr;
                BYTE* data; DWORD len;
                if (SUCCEEDED(sample->ConvertToContiguousBuffer(&buf)) && SUCCEEDED(buf->Lock(&data, nullptr, &len))) {
                    pending.erase(pending.begin(), pending.begin() + used); used = 0;
                    pending.insert(pending.end(), data, data + len);
                    buf->Unlock();
                }
                if (buf) buf->Release();
                sample->Release();
            }
            int busy = 0;
            for (auto& h : hdr) {
                if (!(h.dwFlags & WHDR_DONE)) { busy++; continue; }
                size_t n = pending.size() - used;
                if (!n || (n < chunk && !ended)) continue;
                if (n > chunk) n = chunk;
                memcpy(h.lpData, pending.data() + used, n); used += n;
                applyVolume((int16_t*)h.lpData, n / 2, fmt->nChannels);
                h.dwBufferLength = DWORD(n);
                h.dwFlags &= ~WHDR_DONE;
                if (waveOutWrite(out, &h, sizeof h) == MMSYSERR_NOERROR) busy++;
                else { h.dwFlags |= WHDR_DONE; ended = true; used = pending.size(); } // the sound device went away
            }
            if (ended && !busy && used == pending.size()) { result = 1; break; }
            WaitForMultipleObjects(2, wait, FALSE, 100);
        }
        waveOutReset(out);
        for (auto& h : hdr) waveOutUnprepareHeader(out, &h, sizeof h);
        waveOutClose(out);
    } else wlog("music: no sound device");
    CloseHandle(done);
    CoTaskMemFree(fmt);
    reader->Release();
    return result;
}
static DWORD WINAPI playerThread(LPVOID arg) {
    Request q = *(Request*)arg;
    delete (Request*)arg;
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    int result = -1;
    if (loadDecoder())
        for (int t = q.track; t < q.end; t++) {
            if (s_file[t].empty()) continue;
            s_track = t; s_ms = t == q.track ? q.ms : 0;
            result = playFile(t, s_ms);
            if (result != 1) break;
        }
    s_playing = false;
    // The game starts the track again when it hears this. Stay silent after an error, or it would try forever.
    if (result == 1 && q.notify) PostMessageA(q.notify, MM_MCINOTIFY, MCI_NOTIFY_SUCCESSFUL, kDevice);
    CoUninitialize();
    return 0;
}
static void stop() {
    if (!s_thread) return;
    SetEvent(s_quit);
    WaitForSingleObject(s_thread, INFINITE);
    CloseHandle(s_thread);
    s_thread = nullptr;
    s_playing = false;
}
static void play(const Request& q) {
    stop();
    if (!s_quit) s_quit = CreateEventA(nullptr, TRUE, FALSE, nullptr);
    ResetEvent(s_quit);
    s_track = q.track; s_ms = q.ms;
    s_playing = true;
    s_thread = CreateThread(nullptr, 0, playerThread, new Request(q), 0, nullptr);
    if (!s_thread) s_playing = false;
}
void musicBackground(bool on) { s_background = on; } // the game's other sounds fall silent then, too

// ---- the CD drive the game sees ----
static DWORD positionTmsf() {
    DWORD s = s_ms / 1000;
    return MCI_MAKE_TMSF((int)s_track, s / 60, s % 60, 0);
}
static DWORD msOfTmsf(DWORD p) { return (MCI_TMSF_MINUTE(p) * 60 + MCI_TMSF_SECOND(p)) * 1000 + MCI_TMSF_FRAME(p) * 1000 / 75; }

static MCIERROR command(UINT msg, DWORD_PTR flags, DWORD_PTR param) {
    switch (msg) {
    case MCI_STATUS: {
        auto p = (MCI_STATUS_PARMS*)param;
        if (!p || !(flags & MCI_STATUS_ITEM)) return MCIERR_MISSING_PARAMETER;
        switch (p->dwItem) {
        case MCI_STATUS_MEDIA_PRESENT: case MCI_STATUS_READY: p->dwReturn = TRUE; break;
        case MCI_STATUS_NUMBER_OF_TRACKS: p->dwReturn = s_last; break;
        case MCI_STATUS_CURRENT_TRACK: p->dwReturn = (int)s_track; break;
        case MCI_STATUS_POSITION: p->dwReturn = positionTmsf(); break;
        case MCI_STATUS_MODE: p->dwReturn = s_playing ? MCI_MODE_PLAY : MCI_MODE_STOP; break;
        case MCI_STATUS_TIME_FORMAT: p->dwReturn = MCI_FORMAT_TMSF; break;
        default: p->dwReturn = 0; // the length: read by the games, but never used
        }
        return 0;
    }
    case MCI_SEEK: {
        auto p = (MCI_SEEK_PARMS*)param;
        stop();
        if (p && flags & MCI_TO) { s_track = MCI_TMSF_TRACK(p->dwTo); s_ms = msOfTmsf(p->dwTo); }
        return 0;
    }
    case MCI_PLAY: {
        auto p = (MCI_PLAY_PARMS*)param;
        Request q = { s_track, s_last + 1, s_ms, nullptr };
        if (p && flags & MCI_FROM) { q.track = MCI_TMSF_TRACK(p->dwFrom); q.ms = msOfTmsf(p->dwFrom); }
        if (p && flags & MCI_TO) q.end = std::min(int(MCI_TMSF_TRACK(p->dwTo)), s_last + 1);
        if (p && flags & MCI_NOTIFY) q.notify = (HWND)p->dwCallback;
        bool any = false;
        for (int t = std::max(q.track, (int)FIRST_TRACK); t < q.end; t++) any = any || !s_file[t].empty();
        wlog("music: track %d%s", q.track, any ? "" : ": no file");
        if (!any) { stop(); return MCIERR_OUTOFRANGE; }
        play(q);
        return 0;
    }
    case MCI_STOP: case MCI_PAUSE: case MCI_CLOSE: stop(); return 0; // the position is kept for resuming
    }
    return 0;
}
static MCIERROR WINAPI hkMciSendCommandA(MCIDEVICEID id, UINT msg, DWORD_PTR flags, DWORD_PTR param) {
    if (msg == MCI_OPEN && param && flags & MCI_OPEN_TYPE && !(flags & MCI_OPEN_TYPE_ID)) {
        auto p = (MCI_OPEN_PARMSA*)param;
        if (p->lpstrDeviceType && !_stricmp(p->lpstrDeviceType, "cdaudio")) { p->wDeviceID = kDevice; return 0; }
    }
    return id == kDevice ? command(msg, flags, param) : mciSendCommandA(id, msg, flags, param);
}
// The music volume slider sets the "CD audio" volume, which Windows no longer has.
static UINT WINAPI hkAuxGetNumDevs() { return 1; }
static MMRESULT WINAPI hkAuxGetDevCapsA(UINT_PTR, LPAUXCAPSA c, UINT size) {
    AUXCAPSA caps = {};
    strcpy_s(caps.szPname, "Music files");
    caps.wTechnology = AUXCAPS_CDAUDIO;
    caps.dwSupport = AUXCAPS_VOLUME | AUXCAPS_LRVOLUME;
    memcpy(c, &caps, std::min(size, (UINT)sizeof caps));
    return MMSYSERR_NOERROR;
}
static MMRESULT WINAPI hkAuxGetVolume(UINT, LPDWORD v) { *v = s_volume; return MMSYSERR_NOERROR; }
static MMRESULT WINAPI hkAuxSetVolume(UINT, DWORD v) { s_volume = v; return MMSYSERR_NOERROR; }

const wchar_t* const kAudioTypes[6] = { L"wav", L"flac", L"mp3", L"m4a", L"wma", L"ogg" };
// "Track02.mp3", "Game (Track 2).wav" and "02 - Title.flac" are all track 2.
int trackOf(const wchar_t* name) {
    std::wstring s(name);
    for (auto& c : s) c = towlower(c);
    size_t i = s.rfind(L"track");
    i = i == std::wstring::npos ? 0 : i + 5;
    while (i < s.size() && (s[i] == L' ' || s[i] == L'_' || s[i] == L'-')) i++;
    int n = 0;
    for (; i < s.size() && iswdigit(s[i]) && n <= MAX_TRACK; i++) n = n * 10 + (s[i] - L'0');
    return n >= FIRST_TRACK && n <= MAX_TRACK ? n : 0;
}
void installMusic(HMODULE exe) {
    if (!cfg.music) return;
    wchar_t dir[MAX_PATH];
    GetModuleFileNameW(g_self, dir, MAX_PATH);
    wchar_t* slash = wcsrchr(dir, L'\\');
    if (!slash) return;
    slash[1] = 0;
    std::wstring folder = std::wstring(dir) + L"music\\";
    int count = 0;
    for (const wchar_t* ext : kAudioTypes) {
        WIN32_FIND_DATAW f;
        HANDLE h = FindFirstFileW((folder + L"*." + ext).c_str(), &f);
        if (h == INVALID_HANDLE_VALUE) continue;
        do {
            int t = trackOf(f.cFileName);
            if (!t || !s_file[t].empty()) continue;
            s_file[t] = folder + f.cFileName;
            if (t > s_last) s_last = t;
            count++;
        } while (FindNextFileW(h, &f));
        FindClose(h);
    }
    if (!count) { wlog("music: no files in the music folder, using the CD drive"); return; }
    wlog("music: %d file(s), last is track %d", count, s_last);
    patchImport(exe, "mciSendCommandA", (void*)hkMciSendCommandA);
    patchImport(exe, "auxGetNumDevs", (void*)hkAuxGetNumDevs);
    patchImport(exe, "auxGetDevCapsA", (void*)hkAuxGetDevCapsA);
    patchImport(exe, "auxGetVolume", (void*)hkAuxGetVolume);
    patchImport(exe, "auxSetVolume", (void*)hkAuxSetVolume);
}
