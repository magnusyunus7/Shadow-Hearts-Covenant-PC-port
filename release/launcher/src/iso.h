// Reads the player's disc images (ISO9660, 2048-byte sectors) and copies files out of them.
#pragma once
#include <windows.h>

#include <atomic>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

struct IsoFile
{
    std::wstring path; // "MODULES\SDRV_IOP.IRX"
    uint32_t sector = 0;
    uint32_t size = 0;
};

struct IsoInfo
{
    int disc = 0;           // 1 or 2
    std::wstring bootName;  // "SLUS_210.41"
    std::vector<IsoFile> files;
};

// Opens the image and finds out which disc it is. False: error holds a text for the player.
bool readDisc(const std::wstring &image, IsoInfo &info, std::wstring &error);

// The files the game needs outside the image, as a list for one disc (see kFilesToCopy in iso.cpp).
// extra: more patterns from settings.ini, separated by commas.
bool filesToCopy(const IsoInfo &info, const std::wstring &extra, std::vector<IsoFile> &out, std::wstring &error);

// The files of the list that are missing in the folder or have the wrong size.
std::vector<IsoFile> missingFiles(const std::vector<IsoFile> &files, const std::wstring &folder);

enum class CopyResult { Done, Cancelled, Failed };
CopyResult copyFiles(const std::wstring &image, const std::vector<IsoFile> &files, const std::wstring &folder,
                     const std::atomic<bool> &cancel, const std::function<void(uint64_t done, uint64_t all)> &progress,
                     std::wstring &error);

// Makes a folder and the folders above it. True if it is there afterwards.
bool makeFolder(const std::wstring &path);

// CRC-32 as in zip files; start with crc = 0.
uint32_t crc32(uint32_t crc, const uint8_t *data, size_t size);
