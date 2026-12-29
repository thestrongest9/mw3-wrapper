// The window shown before the game starts, and the importer for music and videos it uses.
#pragma once
#include "common.h"
#include <functional>
#include <string>

// ---- launcher.cpp ----
bool showLauncher(); // false = the player closed it, do not start the game

// ---- import.cpp ----
struct MediaState { std::vector<int> tracks; int videos = 0; bool intro = false; };
typedef std::function<bool(int percent)> Progress; // returns false to cancel
MediaState mediaState(const std::wstring& game); // "game": its folder, with trailing backslash
bool hasMusic(const std::wstring& path);
bool hasVideos(const std::wstring& path);
wchar_t findGameCd(bool pirates); // drive letter, 0 = none
void findMedia(const std::wstring& game, std::wstring* music, std::wstring* video); // null = not wanted
bool importMedia(bool music, std::wstring from, const std::wstring& game, const Progress& p, std::wstring* message);

// ---- music.cpp ----
extern const wchar_t* const kAudioTypes[6];
int trackOf(const wchar_t* name); // track number in a file name, 0 = none
