// Finds the games' music and videos and copies them next to the game, from a folder, a disc or a disc
// image (.cue with .bin, .iso). Sources are only read, and files that are already there are kept.
#include "launcher.h"
#include <algorithm>
#include <stdexcept>
#include <stdio.h>
#include <string.h>

typedef std::wstring Str;
typedef LONGLONG I64;
struct Problem { Str text; };
[[noreturn]] static void fail(const Str& s) { throw Problem{ s }; }

// ---- files ----
struct File {
    HANDLE h = INVALID_HANDLE_VALUE;
    File() {}
    File(const File&) = delete;
    ~File() { if (h != INVALID_HANDLE_VALUE) CloseHandle(h); }
    bool open(const Str& p) {
        h = CreateFileW(p.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
        return h != INVALID_HANDLE_VALUE;
    }
    I64 size() { LARGE_INTEGER n = {}; GetFileSizeEx(h, &n); return n.QuadPart; }
    bool read(I64 at, void* to, DWORD n) {
        LARGE_INTEGER o; o.QuadPart = at;
        DWORD got = 0;
        return at >= 0 && SetFilePointerEx(h, o, nullptr, FILE_BEGIN) && ReadFile(h, to, n, &got, nullptr) && got == n;
    }
};
// Written under a temporary name, so a cancelled copy is never taken for a complete file.
struct NewFile {
    Str path, part;
    HANDLE h;
    NewFile(const Str& p) : path(p), part(p + L".part") {
        h = CreateFileW(part.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr);
        if (h == INVALID_HANDLE_VALUE) fail(L"Windows does not allow writing to the game folder.");
    }
    ~NewFile() { if (h != INVALID_HANDLE_VALUE) { CloseHandle(h); DeleteFileW(part.c_str()); } }
    void write(const void* p, DWORD n) {
        DWORD done;
        if (!WriteFile(h, p, n, &done, nullptr) || done != n) fail(L"Could not write the file. Is the disk full?");
    }
    void finish() {
        CloseHandle(h); h = INVALID_HANDLE_VALUE;
        if (!MoveFileW(part.c_str(), path.c_str())) { DeleteFileW(part.c_str()); fail(L"Could not save " + path); }
    }
};
static bool isFolder(const Str& p) { DWORD a = GetFileAttributesW(p.c_str()); return a != INVALID_FILE_ATTRIBUTES && a & FILE_ATTRIBUTE_DIRECTORY; }
static bool exists(const Str& p) { return GetFileAttributesW(p.c_str()) != INVALID_FILE_ATTRIBUTES; }
static Str lower(Str s) { for (auto& c : s) c = towlower(c); return s; }
static Str extension(const Str& p) { size_t d = p.find_last_of(L".\\"); return d == Str::npos || p[d] != L'.' ? L"" : lower(p.substr(d)); }
static Str folderOf(const Str& p) { size_t d = p.rfind(L'\\'); return d == Str::npos ? L"" : p.substr(0, d + 1); }
static Str nameOf(const Str& p) { return p.substr(folderOf(p).size()); }
static Str withSlash(Str p) { if (!p.empty() && p.back() != L'\\') p += L'\\'; return p; }
struct Entry { Str name; bool folder; I64 size; };
static std::vector<Entry> list(const Str& folder) {
    std::vector<Entry> v;
    WIN32_FIND_DATAW f;
    HANDLE h = FindFirstFileW((withSlash(folder) + L"*").c_str(), &f);
    if (h == INVALID_HANDLE_VALUE) return v;
    do if (wcscmp(f.cFileName, L".") && wcscmp(f.cFileName, L".."))
        v.push_back({ f.cFileName, (f.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0, I64(f.nFileSizeHigh) << 32 | f.nFileSizeLow });
    while (FindNextFileW(h, &f));
    FindClose(h);
    return v;
}
static bool isAudio(const Str& name) {
    Str e = extension(name);
    for (const wchar_t* x : kAudioTypes) if (e == Str(L".") + x) return true;
    return false;
}
static bool isVideo(const Str& name) { // intro, campaign, c1, c1m1, c1win
    Str n = lower(name);
    if (extension(n) != L".avi") return false;
    n.resize(n.size() - 4);
    if (n == L"intro" || n == L"campaign") return true;
    if (n.size() < 2 || n[0] != L'c' || !iswdigit(n[1])) return false;
    Str rest = n.substr(2);
    return rest.empty() || rest == L"win" || (rest.size() == 2 && rest[0] == L'm' && iswdigit(rest[1]));
}

// ---- disc images ----
struct Track { int number; bool audio; int sector, head; Str file; I64 first = -1, start = -1, offset = 0; };

static std::vector<Track> readCue(const Str& path) {
    File f;
    std::vector<Track> v;
    if (!f.open(path) || f.size() > 1 << 20) return v;
    std::string raw((size_t)f.size(), 0);
    if (raw.empty() || !f.read(0, &raw[0], (DWORD)raw.size())) return v;
    if (raw.compare(0, 3, "\xEF\xBB\xBF") == 0) raw.erase(0, 3);
    UINT cp = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, raw.c_str(), -1, nullptr, 0) ? CP_UTF8 : CP_ACP;
    Str text(raw.size() + 1, 0), file;
    text.resize(std::max(0, MultiByteToWideChar(cp, 0, raw.c_str(), (int)raw.size(), &text[0], (int)text.size())));
    for (size_t at = 0; at < text.size();) {
        size_t end = text.find_first_of(L"\r\n", at);
        if (end == Str::npos) end = text.size();
        Str line = text.substr(at, end - at);
        at = end + 1;
        size_t s = line.find_first_not_of(L" \t");
        if (s == Str::npos) continue;
        line.erase(0, s);
        int a, m, sec, fr; wchar_t type[32];
        if (!_wcsnicmp(line.c_str(), L"FILE ", 5)) {
            size_t q = line.find(L'"'), e = line.rfind(L'"');
            Str kind = lower(line.substr(line.find_last_of(L" \t") + 1));
            file.clear();
            if (kind != L"binary") continue;
            if (q != Str::npos && e > q) file = line.substr(q + 1, e - q - 1);
            else file = line.substr(5, line.find_last_of(L" \t") - 5);
            file = folderOf(path) + nameOf(file); // some hold the path on another PC
        } else if (swscanf_s(line.c_str(), L"TRACK %d %31s", &a, type, 32) == 2) {
            Track t = { a, !_wcsicmp(type, L"AUDIO"), 2352, 0, file };
            if (!t.audio) {
                const wchar_t* size = wcschr(type, L'/');
                t.sector = size ? _wtoi(size + 1) : 2352;
                t.head = t.sector == 2352 ? (type[4] == L'2' ? 24 : 16) : t.sector == 2336 ? 8 : 0;
            }
            v.push_back(t);
        } else if (!v.empty() && swscanf_s(line.c_str(), L"INDEX %d %d:%d:%d", &a, &m, &sec, &fr) == 4) {
            I64 p = (I64(m) * 60 + sec) * 75 + fr;
            if (v.back().first < 0) v.back().first = p; // the gap before the track
            if (a == 1) v.back().start = p;
        }
    }
    for (size_t i = 0; i < v.size(); i++) // sector sizes may differ within one file
        if (i && v[i].file == v[i - 1].file) v[i].offset = v[i - 1].offset + (v[i].first - v[i - 1].first) * v[i - 1].sector;
        else v[i].offset = v[i].first * v[i].sector;
    v.erase(std::remove_if(v.begin(), v.end(), [](const Track& t) { return t.file.empty() || t.start < 0 || t.first < 0 || t.sector <= 0; }), v.end());
    return v;
}
static bool hasAudio(const std::vector<Track>& v) { return std::any_of(v.begin(), v.end(), [](const Track& t) { return t.audio; }); }

struct Image { // the files on the disc
    File f;
    I64 base = 0;
    int sector = 0, head = 0;
    struct Item { Str name; DWORD at, size; };
    bool read(DWORD lba, BYTE* to, DWORD sectors) {
        std::vector<BYTE> raw;
        if (sector == 2048) return f.read(base + I64(lba) * 2048, to, sectors * 2048);
        raw.resize(size_t(sectors) * sector);
        if (!f.read(base + I64(lba) * sector, raw.data(), (DWORD)raw.size() - (sector - head - 2048))) return false;
        for (DWORD i = 0; i < sectors; i++) memcpy(to + i * 2048, &raw[size_t(i) * sector + head], 2048);
        return true;
    }
    bool isDisc() { BYTE b[2048]; return read(16, b, 1) && !memcmp(b + 1, "CD001", 5); }
    bool open(const Str& path) {
        Str file = path;
        if (extension(path) == L".cue") {
            for (auto& t : readCue(path)) if (!t.audio) {
                if (!f.open(t.file)) return false;
                base = t.offset + (t.start - t.first) * t.sector; sector = t.sector; head = t.head;
                return isDisc();
            }
            return false;
        }
        if (!f.open(path)) return false;
        static const int kinds[][2] = { { 2048, 0 }, { 2352, 16 }, { 2352, 24 }, { 2336, 8 } };
        for (auto& k : kinds) { sector = k[0]; head = k[1]; if (isDisc()) return true; }
        return false;
    }
    std::vector<Item> dir(DWORD lba, DWORD size) {
        std::vector<Item> v;
        if (!size || size > 1 << 20) return v;
        DWORD n = (size + 2047) / 2048;
        std::vector<BYTE> d(n * 2048 + 256);
        if (!read(lba, d.data(), n)) return v;
        for (DWORD o = 0; o + 33 < size;) {
            int len = d[o], nameLen = d[o + 32];
            if (!len) { o = (o / 2048 + 1) * 2048; continue; }
            if (len < 33 + nameLen) break;
            Str name;
            for (int i = 0; i < nameLen && d[o + 33 + i] != ';'; i++) name += wchar_t(d[o + 33 + i]);
            if (nameLen > 1) v.push_back({ name, *(DWORD*)&d[o + 2], *(DWORD*)&d[o + 10] });
            o += len;
        }
        return v;
    }
    std::vector<Item> videos() {
        std::vector<Item> v;
        BYTE b[2048];
        if (!read(16, b, 1)) return v;
        for (auto& i : dir(*(DWORD*)&b[158], *(DWORD*)&b[166]))
            if (lower(i.name) == L"video") for (auto& x : dir(i.at, i.size)) if (isVideo(x.name)) v.push_back(x);
        return v;
    }
};

// A folder may hold the image instead of the files, and people pick a .bin instead of its .cue.
static Str cueFor(const Str& path) {
    Str e = extension(path), folder = isFolder(path) ? withSlash(path) : folderOf(path);
    if (e == L".cue") return path;
    for (auto& x : list(folder)) if (!x.folder && extension(x.name) == L".cue") {
        auto t = readCue(folder + x.name);
        if (isFolder(path) ? hasAudio(t) : std::any_of(t.begin(), t.end(), [&](const Track& k) { return lower(k.file) == lower(path); })) return folder + x.name;
    }
    return L"";
}

// ---- what is there ----
MediaState mediaState(const Str& game) {
    MediaState s;
    for (auto& x : list(game + L"music")) if (!x.folder && isAudio(x.name)) {
        int t = trackOf(x.name.c_str());
        if (t) s.tracks.push_back(t);
    }
    std::sort(s.tracks.begin(), s.tracks.end());
    s.tracks.erase(std::unique(s.tracks.begin(), s.tracks.end()), s.tracks.end());
    for (auto& x : list(game + L"video")) if (!x.folder && isVideo(x.name)) {
        s.videos++;
        if (lower(x.name) == L"intro.avi") s.intro = true;
    }
    return s;
}
bool hasMusic(const Str& path) {
    if (path.empty()) return false;
    if (isFolder(path)) for (auto& x : list(path)) if (!x.folder && isAudio(x.name) && trackOf(x.name.c_str())) return true;
    Str cue = cueFor(path);
    return !cue.empty() && hasAudio(readCue(cue));
}
bool hasVideos(const Str& path) {
    if (path.empty()) return false;
    if (isFolder(path)) {
        for (Str d : { withSlash(path), withSlash(path) + L"video\\" }) if (exists(d + L"intro.avi")) return true;
        return false;
    }
    Image i;
    return i.open(path) && !i.videos().empty();
}
enum { SCAN_DEPTH = 2 }; // levels of subfolders
static void scan(const Str& folder, int depth, Str* music, Str* video) {
    auto all = list(folder);
    if (music && music->empty() && hasMusic(folder)) *music = cueFor(folder).empty() ? folder : cueFor(folder);
    if (video && video->empty() && exists(folder + L"intro.avi")) *video = folder;
    for (auto& x : all) {
        Str e = extension(x.name);
        if (!x.folder && video && video->empty() && (e == L".cue" || e == L".iso" || e == L".bin" || e == L".img") && hasVideos(folder + x.name)) *video = folder + x.name;
    }
    if (depth) for (auto& x : all) if (x.folder) {
        Str n = lower(x.name);
        bool own = depth == SCAN_DEPTH && (n == L"zbd" || n == L"wrapper" || n == L"music" || n == L"video"); // the game's
        if (!own) scan(folder + x.name + L"\\", depth - 1, music, video);
    }
}
// Looks for the files the games themselves look for on their CDs. Mounted disc images count as drives too.
wchar_t findGameCd(bool pirates) {
    wchar_t found = 0;
    UINT old = SetErrorMode(SEM_FAILCRITICALERRORS); // no "insert a disc" message
    DWORD drives = GetLogicalDrives();
    for (int i = 0; i < 26 && !found; i++) if (drives >> i & 1) {
        Str root = Str(1, wchar_t(L'A' + i)) + L":\\";
        if (GetDriveTypeW(root.c_str()) != DRIVE_CDROM) continue;
        if (!pirates) { if (exists(root + L"video\\c1.avi")) found = root[0]; continue; }
        HANDLE h = CreateFileW((root + L"data.tag").c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
        if (h == INVALID_HANDLE_VALUE) continue;
        char text[1024] = "";
        DWORD n = 0;
        ReadFile(h, text, sizeof text - 1, &n, nullptr);
        CloseHandle(h);
        if (strstr(text, "Pirate's Moon")) found = root[0];
    }
    SetErrorMode(old);
    return found;
}
void findMedia(const Str& game, Str* music, Str* video) {
    scan(game, SCAN_DEPTH, music, video);
    if (!video || !video->empty()) return;
    UINT old = SetErrorMode(SEM_FAILCRITICALERRORS); // no "insert a disc" message
    DWORD drives = GetLogicalDrives();
    for (int i = 0; i < 26 && video->empty(); i++) if (drives >> i & 1) {
        Str root = Str(1, wchar_t(L'A' + i)) + L":\\";
        if (GetDriveTypeW(root.c_str()) == DRIVE_CDROM && exists(root + L"VIDEO\\INTRO.AVI")) *video = root + L"VIDEO";
    }
    SetErrorMode(old);
}

// ---- copying ----
struct Meter {
    const Progress& p;
    I64 total, done = 0;
    void add(I64 n) {
        done += n;
        if (!p(total > 0 ? int(done * 100 / total) : 100)) fail(L"Cancelled.");
    }
};
enum { CHUNK = 1 << 20 };

static void makeFolder(const Str& p) {
    if (!isFolder(p) && !CreateDirectoryW(p.c_str(), nullptr)) fail(L"Windows does not allow writing to the game folder.");
}
static void copyBytes(File& f, I64 at, I64 size, NewFile& out, Meter& m) {
    std::vector<BYTE> b(CHUNK);
    while (size > 0) {
        DWORD n = (DWORD)std::min<I64>(size, CHUNK);
        if (!f.read(at, b.data(), n)) fail(L"Could not read the source file. It may be incomplete.");
        out.write(b.data(), n);
        at += n; size -= n; m.add(n);
    }
}
static void copyFile(const Str& from, const Str& to, Meter& m) {
    File f;
    if (!f.open(from)) fail(L"Could not open " + from);
    NewFile out(to);
    copyBytes(f, 0, f.size(), out, m);
    out.finish();
}
// Some images list all their music as one long track. Cut it where there are two seconds of silence.
static std::vector<I64> splitPoints(File& f, I64 at, I64 size, Meter& m) {
    std::vector<I64> cuts = { 0 };
    std::vector<BYTE> b(2352 * 400);
    I64 quiet = 0;
    for (I64 o = 0; o + 2352 <= size;) {
        DWORD n = (DWORD)std::min<I64>((size - o) / 2352 * 2352, (I64)b.size());
        if (!f.read(at + o, b.data(), n)) fail(L"Could not read the source file. It may be incomplete.");
        for (DWORD s = 0; s < n; s += 2352) {
            bool sound = false;
            for (DWORD i = 0; i < 2352 && !sound; i += 2) sound = abs(*(int16_t*)&b[s + i]) >= 40;
            if (!sound) { quiet++; continue; }
            I64 here = o + s;
            if (quiet >= 150 && here - cuts.back() > 60 * 176400 && size - here > 60 * 176400) cuts.push_back(here);
            quiet = 0;
        }
        o += n; m.add(n);
    }
    return cuts;
}
static Str trackList(std::vector<int> t) {
    std::sort(t.begin(), t.end());
    Str s;
    for (size_t i = 0; i < t.size(); i++) s += (i ? i + 1 == t.size() ? L" and " : L", " : L"") + std::to_wstring(t[i]);
    return s;
}
static Str musicFromCue(const Str& cue, const Str& to, const std::vector<int>& have, const Progress& p) {
    auto all = readCue(cue);
    struct Piece { int number; Str file; I64 at, size; };
    std::vector<Piece> pieces;
    for (size_t i = 0; i < all.size(); i++) {
        Track& t = all[i];
        if (!t.audio) continue;
        File f;
        if (!f.open(t.file)) fail(L"This file belongs to the image but is missing:\n" + t.file);
        I64 at = t.offset + (t.start - t.first) * t.sector, end = f.size();
        if (i + 1 < all.size() && all[i + 1].file == t.file) end = std::min(end, all[i + 1].offset);
        if (end - at >= 2352) pieces.push_back({ t.number, t.file, at, end - at });
    }
    if (pieces.empty()) fail(L"This disc image has no music tracks.");
    if (pieces.size() == 1 && pieces[0].size > I64(360) * 176400) {
        Piece whole = pieces[0];
        File f;
        f.open(whole.file);
        Meter m = { p, whole.size };
        auto cuts = splitPoints(f, whole.at, whole.size, m);
        pieces.clear();
        for (size_t i = 0; i < cuts.size(); i++)
            pieces.push_back({ whole.number + (int)i, whole.file, whole.at + cuts[i], (i + 1 < cuts.size() ? cuts[i + 1] : whole.size) - cuts[i] });
    }
    pieces.erase(std::remove_if(pieces.begin(), pieces.end(), [&](const Piece& x) { return std::count(have.begin(), have.end(), x.number) > 0; }), pieces.end());
    if (pieces.empty()) return L"";
    Meter m = { p, 0 };
    for (auto& x : pieces) m.total += x.size;
    makeFolder(to);
    std::vector<int> added;
    for (auto& x : pieces) {
        File f;
        if (!f.open(x.file)) fail(L"Could not open " + x.file);
        wchar_t name[32];
        swprintf_s(name, L"Track%02d.wav", x.number);
        NewFile out(to + name);
        DWORD n = (DWORD)x.size;
        struct { char riff[4]; DWORD all; char wave[8]; DWORD len; WORD pcm, channels; DWORD rate, bytes; WORD block, bits; char data[4]; DWORD size; }
            h = { { 'R','I','F','F' }, n + 36, { 'W','A','V','E','f','m','t',' ' }, 16, 1, 2, 44100, 176400, 4, 16, { 'd','a','t','a' }, n };
        static_assert(sizeof h == 44, "WAV header");
        out.write(&h, sizeof h);
        copyBytes(f, x.at, x.size, out, m);
        out.finish();
        added.push_back(x.number);
    }
    return trackList(added);
}
static Str addMusic(Str from, const Str& game, const Progress& p) {
    Str to = game + L"music\\";
    auto have = mediaState(game).tracks;
    if (!isFolder(from) && isAudio(from)) from = folderOf(from);
    if (isFolder(from)) {
        from = withSlash(from);
        std::vector<Entry> files;
        std::vector<int> numbers;
        bool any = false;
        Meter m = { p, 0 };
        for (auto& x : list(from)) {
            int t = x.folder || !isAudio(x.name) ? 0 : trackOf(x.name.c_str());
            if (!t) continue;
            any = true;
            if (std::count(have.begin(), have.end(), t) || std::count(numbers.begin(), numbers.end(), t)) continue;
            files.push_back(x); numbers.push_back(t); m.total += x.size;
        }
        if (any) {
            if (files.empty()) return L"These tracks are already there.";
            makeFolder(to);
            for (size_t i = 0; i < files.size(); i++) {
                wchar_t name[16];
                swprintf_s(name, L"Track%02d", numbers[i]);
                copyFile(from + files[i].name, to + name + extension(files[i].name), m);
            }
            return (numbers.size() == 1 ? L"Added track " : L"Added tracks ") + trackList(numbers) + L".";
        }
    }
    Str cue = cueFor(from);
    if (cue.empty()) {
        if (extension(from) == L".iso") fail(L"An .iso file cannot contain CD music, because it only holds the data part of the disc.\n\nUse a .cue file with its .bin files, or audio files named by track number, such as Track02.wav.");
        if (isFolder(from)) fail(L"No music found in this folder.\n\nThe files need their track number in the name, such as Track02.wav and Track03.wav.");
        fail(L"No music found here. Choose the image's .cue file, or audio files named by track number, such as Track02.wav.");
    }
    Str added = musicFromCue(cue, to, have, p);
    return added.empty() ? L"These tracks are already there." : (added.find(L' ') == Str::npos ? L"Added track " : L"Added tracks ") + added + L".";
}
static Str addVideos(const Str& from, const Str& game, const Progress& p) {
    Str to = game + L"video\\", folder;
    Meter m = { p, 0 };
    int added = 0, found = 0;
    if (isFolder(from)) {
        for (Str d : { withSlash(from), withSlash(from) + L"video\\" }) {
            if (lower(d) == lower(to)) continue;
            for (auto& x : list(d)) if (!x.folder && isVideo(x.name)) { found++; folder = d; if (!exists(to + x.name)) m.total += x.size; }
            if (found) break;
        }
        if (found) {
            makeFolder(to);
            for (auto& x : list(folder)) if (!x.folder && isVideo(x.name) && !exists(to + x.name)) { copyFile(folder + x.name, to + lower(x.name), m); added++; }
        }
    }
    if (!found) {
        Str image = from;
        if (isFolder(from)) {
            image.clear();
            for (auto& x : list(from)) {
                Str e = extension(x.name);
                if (!x.folder && image.empty() && (e == L".cue" || e == L".iso") && hasVideos(withSlash(from) + x.name)) image = withSlash(from) + x.name;
            }
        }
        Image disc;
        if (image.empty() || !disc.open(image)) fail(L"No videos found here.\n\nChoose the VIDEO folder of the MechWarrior 3 disc, or a disc image (.iso, or .cue with its .bin files).");
        auto v = disc.videos();
        found = (int)v.size();
        if (!found) fail(L"This disc image has no MechWarrior 3 videos.");
        for (auto& x : v) if (!exists(to + x.name)) m.total += x.size;
        makeFolder(to);
        std::vector<BYTE> b(CHUNK);
        for (auto& x : v) {
            if (exists(to + x.name)) continue;
            NewFile out(to + lower(x.name));
            DWORD at = x.at, left = x.size;
            while (left) {
                DWORD n = std::min<DWORD>(left, CHUNK);
                if (!disc.read(at, b.data(), (n + 2047) / 2048)) fail(L"Could not read the disc image. It may be incomplete.");
                out.write(b.data(), n);
                at += CHUNK / 2048; left -= n; m.add(n);
            }
            out.finish();
            added++;
        }
    }
    return added ? L"Added " + std::to_wstring(added) + (added == 1 ? L" video." : L" videos.") : Str(L"These videos are already there.");
}
bool importMedia(bool music, Str from, const Str& game, const Progress& p, Str* message) {
    while (!from.empty() && (from.back() == L' ' || from.back() == L'"')) from.pop_back(); // "Copy as path" adds quotes
    while (!from.empty() && (from[0] == L' ' || from[0] == L'"')) from.erase(0, 1);
    try {
        if (!exists(from)) fail(L"This file or folder does not exist.");
        *message = music ? addMusic(from, game, p) : addVideos(from, game, p);
        return true;
    } catch (const Problem& e) { *message = e.text; }
    catch (const std::exception&) { *message = L"The file could not be read."; }
    return false;
}
