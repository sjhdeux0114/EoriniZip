#include "windows_updater.hpp"
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string>

static void check(bool value, const char* message) {
  if (!value) throw std::runtime_error(message);
}

int main() {
  try {
    // 1. Verify CNG SHA-256 against NIST test vector ("abc").
    const auto tempFile = std::filesystem::temp_directory_path() / L"eorinizip-sha256-test.bin";
    {
      std::ofstream out(tempFile, std::ios::binary | std::ios::trunc);
      out.write("abc", 3);
    }
    const std::string digest = kz::win::updater::computeFileSha256(tempFile);
    std::error_code ec;
    std::filesystem::remove(tempFile, ec);
    check(digest == "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad",
          "CNG SHA-256 digest matches NIST vector");

    // 2. Verify Inno Setup deferred update script generation (Unicode paths, exclusive lock check, silent args, relaunch).
    kz::win::updater::DeferredInstallOptions setupOpts;
    setupOpts.portable = false;
    setupOpts.downloadedPath = L"C:\\Users\\홍길동\\AppData\\Local\\Temp\\EoriniZip-updates\\EoriniZip-0.5.12-windows-x64-setup.exe";
    setupOpts.appExePath = L"C:\\Users\\홍길동\\AppData\\Local\\Programs\\EoriniZip\\EoriniZip.exe";
    setupOpts.relaunch = true;
    setupOpts.pid = 12345;
    setupOpts.scriptPath = L"C:\\Users\\홍길동\\AppData\\Local\\Temp\\EoriniZip-updates\\apply.ps1";
    setupOpts.vbsPath = L"C:\\Users\\홍길동\\AppData\\Local\\Temp\\EoriniZip-updates\\launch.vbs";

    const std::wstring setupScript = kz::win::updater::buildWindowsUpdateScript(setupOpts);
    check(setupScript.find(L"/VERYSILENT /SUPPRESSMSGBOXES /NORESTART /CLOSEAPPLICATIONS") != std::wstring::npos,
          "Inno Setup silent arguments present");
    check(setupScript.find(L"[System.IO.FileShare]::None") != std::wstring::npos,
          "Exclusive file lock release check present");
    check(setupScript.find(L"Start-Process -FilePath $launchExe") != std::wstring::npos,
          "Relaunch enabled when relaunch=true");
    check(setupScript.find(L"fallback interactive installer") != std::wstring::npos,
          "Fallback interactive installer on non-zero exit");

    // 3. Verify exit update does NOT relaunch after install.
    setupOpts.relaunch = false;
    const std::wstring exitScript = kz::win::updater::buildWindowsUpdateScript(setupOpts);
    check(exitScript.find(L"Start-Process -FilePath $launchExe") == std::wstring::npos,
          "Relaunch omitted when relaunch=false");

    // 4. Verify portable ZIP update script.
    kz::win::updater::DeferredInstallOptions portableOpts = setupOpts;
    portableOpts.portable = true;
    portableOpts.relaunch = true;
    portableOpts.downloadedPath = L"C:\\Temp\\EoriniZip-0.5.12-windows-x64-portable.zip";
    const std::wstring portableScript = kz::win::updater::buildWindowsUpdateScript(portableOpts);
    check(portableScript.find(L"[System.IO.Compression.ZipFile]::ExtractToDirectory") != std::wstring::npos,
          "Portable ZIP extraction present");
    check(portableScript.find(L"EoriniZipShell_v051.dll") != std::wstring::npos,
          "Portable updater preserves identical shell DLLs");

    // 5. Verify VBS detached launcher escaping.
    const std::wstring vbs = kz::win::updater::buildWindowsVbsLauncher(
        L"C:\\Windows\\System32\\WindowsPowerShell\\v1.0\\powershell.exe",
        L"C:\\Users\\홍길동\\Temp\\apply.ps1");
    check(vbs.find(L"CreateObject(\"WScript.Shell\").Run") != std::wstring::npos, "VBS uses WScript.Shell.Run");
    check(vbs.find(L", 0, False") != std::wstring::npos, "VBS launches hidden and detached");

    std::cout << "Windows auto-updater unit checks passed\n";
    return 0;
  } catch (const std::exception& e) {
    std::cerr << e.what() << "\n";
    return 1;
  }
}
