#pragma once
#ifdef _WIN32

#include "auto_updater.hpp"
#include <atomic>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <stdexcept>
#include <string>

namespace kz::win::updater {

struct CheckOutcome {
  bool networkOk = false;
  bool notModified = false;
  bool updateAvailable = false;
  bool isPortable = false;
  std::string currentVersion;
  std::string etag;
  std::optional<kz::updater::ReleaseInfo> release;
  std::optional<kz::updater::ReleaseAsset> asset;
  std::optional<kz::updater::ReleaseAsset> checksumsAsset;
  std::string errorMessage;
};

struct DownloadProgress {
  uint64_t receivedBytes = 0;
  uint64_t totalBytes = 0;
  double bytesPerSec = 0.0;
  int streamCount = 1;
};

struct DeferredInstallOptions {
  bool portable = false;
  std::filesystem::path downloadedPath;
  std::filesystem::path appExePath;
  bool relaunch = true;
  unsigned long pid = 0;
  std::filesystem::path scriptPath;
  std::filesystem::path vbsPath;
};

// Detects whether the current executable is an Inno Setup installation (false = portable).
bool isInstalledWindowsApp(const std::filesystem::path& exePath);

// Queries GitHub Releases API (with optional ETag for zero-rate-limit 304 revalidation).
CheckOutcome checkLatestGitHubRelease(const std::string& currentVersion,
                                      int timeoutMs,
                                      const std::filesystem::path& exePath,
                                      const std::string& previousEtag = {},
                                      const std::optional<kz::updater::ReleaseInfo>& cachedRelease = std::nullopt);

// Downloads an asset using 8-connection parallel HTTP Range streams (with automatic retry & single-stream fallback).
// Throws std::runtime_error on failure, or sets error message / throws CancelledError when cancelled.
class UpdateCancelled : public std::runtime_error {
 public:
  UpdateCancelled() : std::runtime_error("USER_CANCELLED") {}
};

std::filesystem::path downloadReleaseAsset(
    const kz::updater::ReleaseAsset& asset,
    const std::optional<kz::updater::ReleaseAsset>& checksumsAsset,
    const std::filesystem::path& destinationPath,
    const std::filesystem::path& currentExePath,
    std::atomic<bool>& cancelled,
    const std::function<void(const DownloadProgress&)>& onProgress,
    int maxStreams = 8);

// Computes lowercase SHA-256 hex digest of a file using Windows CNG (bcrypt).
std::string computeFileSha256(const std::filesystem::path& path);

// Builds the detached PowerShell update script (Inno Setup silent install or Portable ZIP replacement).
std::wstring buildWindowsUpdateScript(const DeferredInstallOptions& opts);

// Builds the UTF-16LE WScript.Shell launcher so PowerShell survives parent app exit with zero console flash.
std::wstring buildWindowsVbsLauncher(const std::wstring& powershellExe, const std::wstring& scriptPath);

// Writes helper scripts and spawns the detached updater, waiting briefly until WSH has launched PowerShell.
void launchDeferredWindowsUpdate(const std::filesystem::path& downloadedPath,
                                 const std::filesystem::path& appExePath,
                                 bool isPortable,
                                 bool relaunch);

}  // namespace kz::win::updater

#endif
