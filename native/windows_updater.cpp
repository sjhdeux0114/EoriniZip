#ifdef _WIN32

#include "windows_updater.hpp"
#include "core.hpp"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <winhttp.h>
#include <bcrypt.h>
#include <wintrust.h>
#include <softpub.h>
#include <wincrypt.h>

#include <algorithm>
#include <chrono>
#include <cwctype>
#include <deque>
#include <fstream>
#include <iomanip>
#include <mutex>
#include <sstream>
#include <stdexcept>
#include <thread>
#include <vector>

namespace kz::win::updater {
namespace {

constexpr const wchar_t* kUserAgent = L"EoriniZip-AutoUpdater/0.5.13";
constexpr const wchar_t* kReleaseUninstallKey =
    L"Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\{D04F21CE-490B-40EF-91BB-B5EAEE88A5B1}_is1";
constexpr size_t kIoChunkBytes = 256 * 1024;
constexpr uint64_t kMinParallelSize = 1024ULL * 1024ULL;
constexpr uint64_t kMinStreamChunk = 256ULL * 1024ULL;
constexpr uint64_t kMinValidArtifactBytes = 100ULL * 1024ULL;

class WinHttpHandle {
 public:
  WinHttpHandle() = default;
  explicit WinHttpHandle(HINTERNET h) : handle_(h) {}
  ~WinHttpHandle() { reset(); }
  WinHttpHandle(const WinHttpHandle&) = delete;
  WinHttpHandle& operator=(const WinHttpHandle&) = delete;
  WinHttpHandle(WinHttpHandle&& other) noexcept : handle_(other.handle_) { other.handle_ = nullptr; }
  WinHttpHandle& operator=(WinHttpHandle&& other) noexcept {
    if (this != &other) {
      reset();
      handle_ = other.handle_;
      other.handle_ = nullptr;
    }
    return *this;
  }

  void reset(HINTERNET h = nullptr) {
    if (handle_) {
      WinHttpCloseHandle(handle_);
    }
    handle_ = h;
  }

  HINTERNET get() const { return handle_; }
  explicit operator bool() const { return handle_ != nullptr; }

 private:
  HINTERNET handle_ = nullptr;
};

struct ParsedUrl {
  std::wstring host;
  std::wstring pathAndQuery;
  INTERNET_PORT port = INTERNET_DEFAULT_HTTPS_PORT;
  bool isHttps = true;
};

ParsedUrl crackUrl(const std::wstring& url) {
  URL_COMPONENTS uc{};
  uc.dwStructSize = sizeof(uc);
  uc.dwSchemeLength = static_cast<DWORD>(-1);
  uc.dwHostNameLength = static_cast<DWORD>(-1);
  uc.dwUrlPathLength = static_cast<DWORD>(-1);
  uc.dwExtraInfoLength = static_cast<DWORD>(-1);

  if (!WinHttpCrackUrl(url.c_str(), static_cast<DWORD>(url.size()), 0, &uc)) {
    throw std::runtime_error("URL 형식이 올바르지 않습니다.");
  }

  ParsedUrl out;
  out.isHttps = (uc.nScheme == INTERNET_SCHEME_HTTPS);
  if (!out.isHttps) {
    throw std::runtime_error("HTTPS 연결만 지원합니다.");
  }
  out.port = uc.nPort;
  if (uc.lpszHostName && uc.dwHostNameLength > 0) {
    out.host.assign(uc.lpszHostName, uc.dwHostNameLength);
  }
  if (uc.lpszUrlPath && uc.dwUrlPathLength > 0) {
    out.pathAndQuery.assign(uc.lpszUrlPath, uc.dwUrlPathLength);
  } else {
    out.pathAndQuery = L"/";
  }
  if (uc.lpszExtraInfo && uc.dwExtraInfoLength > 0) {
    out.pathAndQuery.append(uc.lpszExtraInfo, uc.dwExtraInfoLength);
  }
  return out;
}

WinHttpHandle openSession(int timeoutMs, int maxConnsPerServer = 12) {
  HINTERNET raw = WinHttpOpen(kUserAgent,
                              WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
                              WINHTTP_NO_PROXY_NAME,
                              WINHTTP_NO_PROXY_BYPASS,
                              0);
  if (!raw) {
    raw = WinHttpOpen(kUserAgent,
                      WINHTTP_ACCESS_TYPE_DEFAULT_PROXY,
                      WINHTTP_NO_PROXY_NAME,
                      WINHTTP_NO_PROXY_BYPASS,
                      0);
  }
  if (!raw) {
    throw std::runtime_error("WinHTTP 세션을 초기화하지 못했습니다.");
  }
  WinHttpHandle session(raw);

  // Enforce TLS 1.2+ (enable TLS 1.3 if supported by OS).
#ifdef WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_3
  DWORD protocols = WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_2 | WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_3;
  if (!WinHttpSetOption(session.get(), WINHTTP_OPTION_SECURE_PROTOCOLS, &protocols, sizeof(protocols))) {
    protocols = WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_2;
    WinHttpSetOption(session.get(), WINHTTP_OPTION_SECURE_PROTOCOLS, &protocols, sizeof(protocols));
  }
#else
  DWORD protocols = WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_2;
  WinHttpSetOption(session.get(), WINHTTP_OPTION_SECURE_PROTOCOLS, &protocols, sizeof(protocols));
#endif

  DWORD maxConns = static_cast<DWORD>(std::clamp(maxConnsPerServer, 2, 16));
  WinHttpSetOption(session.get(), WINHTTP_OPTION_MAX_CONNS_PER_SERVER, &maxConns, sizeof(maxConns));

  const int clamped = std::clamp(timeoutMs, 1500, 60000);
  WinHttpSetTimeouts(session.get(), clamped, clamped, clamped, clamped);
  return session;
}

DWORD queryStatusCode(HINTERNET hRequest) {
  DWORD status = 0;
  DWORD size = sizeof(status);
  if (!WinHttpQueryHeaders(hRequest,
                           WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                           WINHTTP_HEADER_NAME_BY_INDEX,
                           &status,
                           &size,
                           WINHTTP_NO_HEADER_INDEX)) {
    return 0;
  }
  return status;
}

std::wstring queryHeaderString(HINTERNET hRequest, DWORD queryLevel, const wchar_t* customName = WINHTTP_HEADER_NAME_BY_INDEX) {
  DWORD size = 0;
  WinHttpQueryHeaders(hRequest, queryLevel, customName, nullptr, &size, WINHTTP_NO_HEADER_INDEX);
  if (GetLastError() != ERROR_INSUFFICIENT_BUFFER || size < sizeof(wchar_t)) return {};
  std::wstring value(size / sizeof(wchar_t), L'\0');
  if (!WinHttpQueryHeaders(hRequest, queryLevel, customName, value.data(), &size, WINHTTP_NO_HEADER_INDEX)) {
    return {};
  }
  while (!value.empty() && value.back() == L'\0') value.pop_back();
  return value;
}

std::wstring queryFinalUrl(HINTERNET hRequest, const std::wstring& fallback) {
  DWORD size = 0;
  WinHttpQueryOption(hRequest, WINHTTP_OPTION_URL, nullptr, &size);
  if (GetLastError() != ERROR_INSUFFICIENT_BUFFER || size < sizeof(wchar_t)) return fallback;
  std::wstring url(size / sizeof(wchar_t), L'\0');
  if (!WinHttpQueryOption(hRequest, WINHTTP_OPTION_URL, url.data(), &size)) return fallback;
  while (!url.empty() && url.back() == L'\0') url.pop_back();
  return url.empty() ? fallback : url;
}

struct HttpGetResult {
  DWORD statusCode = 0;
  std::string body;
  std::string etag;
};

HttpGetResult httpGetText(const std::wstring& url,
                          int timeoutMs,
                          const std::wstring& extraHeaders = {},
                          size_t maxBytes = 4 * 1024 * 1024) {
  auto session = openSession(timeoutMs, 4);
  const auto parsed = crackUrl(url);

  WinHttpHandle connect(WinHttpConnect(session.get(), parsed.host.c_str(), parsed.port, 0));
  if (!connect) throw std::runtime_error("업데이트 서버에 연결하지 못했습니다.");

  WinHttpHandle request(WinHttpOpenRequest(connect.get(),
                                           L"GET",
                                           parsed.pathAndQuery.c_str(),
                                           nullptr,
                                           WINHTTP_NO_REFERER,
                                           WINHTTP_DEFAULT_ACCEPT_TYPES,
                                           WINHTTP_FLAG_SECURE));
  if (!request) throw std::runtime_error("HTTP 요청을 생성하지 못했습니다.");

  DWORD redirectPolicy = WINHTTP_OPTION_REDIRECT_POLICY_ALWAYS;
  WinHttpSetOption(request.get(), WINHTTP_OPTION_REDIRECT_POLICY, &redirectPolicy, sizeof(redirectPolicy));

  if (!extraHeaders.empty()) {
    WinHttpAddRequestHeaders(request.get(),
                             extraHeaders.c_str(),
                             static_cast<DWORD>(extraHeaders.size()),
                             WINHTTP_ADDREQ_FLAG_ADD | WINHTTP_ADDREQ_FLAG_REPLACE);
  }

  if (!WinHttpSendRequest(request.get(), WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) ||
      !WinHttpReceiveResponse(request.get(), nullptr)) {
    throw std::runtime_error("업데이트 서버 응답을 받지 못했습니다.");
  }

  HttpGetResult res;
  res.statusCode = queryStatusCode(request.get());
  res.etag = kz::narrow(queryHeaderString(request.get(), WINHTTP_QUERY_ETAG));

  if (res.statusCode == 304) {
    return res;
  }

  std::vector<char> buf(32 * 1024);
  for (;;) {
    DWORD available = 0;
    if (!WinHttpQueryDataAvailable(request.get(), &available)) {
      throw std::runtime_error("응답 데이터를 읽는 중 오류가 발생했습니다.");
    }
    if (available == 0) break;
    const DWORD toRead = static_cast<DWORD>(std::min<size_t>(available, buf.size()));
    DWORD read = 0;
    if (!WinHttpReadData(request.get(), buf.data(), toRead, &read)) {
      throw std::runtime_error("응답 데이터를 읽는 중 오류가 발생했습니다.");
    }
    if (read == 0) break;
    if (res.body.size() + read > maxBytes) {
      throw std::runtime_error("업데이트 응답 크기가 허용 한도를 초과했습니다.");
    }
    res.body.append(buf.data(), read);
  }
  return res;
}

struct DownloadProbe {
  std::wstring finalUrl;
  uint64_t totalBytes = 0;
  bool supportsRange = false;
};

DownloadProbe probeDownloadUrl(const std::wstring& url, int timeoutMs) {
  auto session = openSession(timeoutMs, 4);
  const auto parsed = crackUrl(url);

  WinHttpHandle connect(WinHttpConnect(session.get(), parsed.host.c_str(), parsed.port, 0));
  if (!connect) throw std::runtime_error("다운로드 서버에 연결하지 못했습니다.");

  WinHttpHandle request(WinHttpOpenRequest(connect.get(),
                                           L"GET",
                                           parsed.pathAndQuery.c_str(),
                                           nullptr,
                                           WINHTTP_NO_REFERER,
                                           WINHTTP_DEFAULT_ACCEPT_TYPES,
                                           WINHTTP_FLAG_SECURE));
  if (!request) throw std::runtime_error("다운로드 요청을 생성하지 못했습니다.");

  DWORD redirectPolicy = WINHTTP_OPTION_REDIRECT_POLICY_ALWAYS;
  WinHttpSetOption(request.get(), WINHTTP_OPTION_REDIRECT_POLICY, &redirectPolicy, sizeof(redirectPolicy));

  const std::wstring headers = L"Range: bytes=0-0\r\nAccept-Encoding: identity\r\n";
  WinHttpAddRequestHeaders(request.get(),
                           headers.c_str(),
                           static_cast<DWORD>(headers.size()),
                           WINHTTP_ADDREQ_FLAG_ADD | WINHTTP_ADDREQ_FLAG_REPLACE);

  if (!WinHttpSendRequest(request.get(), WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) ||
      !WinHttpReceiveResponse(request.get(), nullptr)) {
    throw std::runtime_error("다운로드 서버 응답 시간이 초과되었습니다.");
  }

  DownloadProbe probe;
  probe.finalUrl = queryFinalUrl(request.get(), url);
  // Verify redirected URL is still HTTPS.
  crackUrl(probe.finalUrl);

  const DWORD status = queryStatusCode(request.get());
  if (status == 206) {
    const std::string cr = kz::narrow(queryHeaderString(request.get(), WINHTTP_QUERY_CONTENT_RANGE));
    const auto slash = cr.rfind('/');
    if (slash != std::string::npos && slash + 1 < cr.size()) {
      try {
        probe.totalBytes = std::stoull(kz::updater::trimAscii(cr.substr(slash + 1)));
      } catch (...) {
        probe.totalBytes = 0;
      }
    }
    probe.supportsRange = (probe.totalBytes > 0);
    return probe;
  }

  if (status == 200) {
    const std::string cl = kz::narrow(queryHeaderString(request.get(), WINHTTP_QUERY_CONTENT_LENGTH));
    if (!cl.empty()) {
      try {
        probe.totalBytes = std::stoull(kz::updater::trimAscii(cl));
      } catch (...) {
        probe.totalBytes = 0;
      }
    }
    const std::string ar = kz::updater::toLowerAscii(
        kz::narrow(queryHeaderString(request.get(), WINHTTP_QUERY_ACCEPT_RANGES)));
    probe.supportsRange = (ar.find("bytes") != std::string::npos && probe.totalBytes > 0);
    return probe;
  }

  throw std::runtime_error("다운로드 준비 실패 (HTTP " + std::to_string(status) + ")");
}

void downloadSingleStream(const std::wstring& url,
                          const std::filesystem::path& partPath,
                          uint64_t expectedSize,
                          std::atomic<bool>& cancelled,
                          const std::function<void(const DownloadProgress&)>& onProgress) {
  auto session = openSession(30000, 2);
  const auto parsed = crackUrl(url);

  WinHttpHandle connect(WinHttpConnect(session.get(), parsed.host.c_str(), parsed.port, 0));
  if (!connect) throw std::runtime_error("다운로드 서버에 연결하지 못했습니다.");

  WinHttpHandle request(WinHttpOpenRequest(connect.get(),
                                           L"GET",
                                           parsed.pathAndQuery.c_str(),
                                           nullptr,
                                           WINHTTP_NO_REFERER,
                                           WINHTTP_DEFAULT_ACCEPT_TYPES,
                                           WINHTTP_FLAG_SECURE));
  if (!request) throw std::runtime_error("다운로드 요청을 생성하지 못했습니다.");

  DWORD redirectPolicy = WINHTTP_OPTION_REDIRECT_POLICY_ALWAYS;
  WinHttpSetOption(request.get(), WINHTTP_OPTION_REDIRECT_POLICY, &redirectPolicy, sizeof(redirectPolicy));

  const std::wstring headers = L"Accept-Encoding: identity\r\n";
  WinHttpAddRequestHeaders(request.get(),
                           headers.c_str(),
                           static_cast<DWORD>(headers.size()),
                           WINHTTP_ADDREQ_FLAG_ADD | WINHTTP_ADDREQ_FLAG_REPLACE);

  if (!WinHttpSendRequest(request.get(), WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) ||
      !WinHttpReceiveResponse(request.get(), nullptr)) {
    throw std::runtime_error("다운로드 서버 응답이 중단되었습니다.");
  }

  const DWORD status = queryStatusCode(request.get());
  if (status != 200) {
    throw std::runtime_error("다운로드 실패 (HTTP " + std::to_string(status) + ")");
  }

  uint64_t headerLen = 0;
  const std::string cl = kz::narrow(queryHeaderString(request.get(), WINHTTP_QUERY_CONTENT_LENGTH));
  if (!cl.empty()) {
    try {
      headerLen = std::stoull(kz::updater::trimAscii(cl));
    } catch (...) {
      headerLen = 0;
    }
  }
  const uint64_t totalBytes = headerLen > 0 ? headerLen : expectedSize;

  HANDLE hFile = CreateFileW(partPath.c_str(),
                             GENERIC_WRITE,
                             0,
                             nullptr,
                             CREATE_ALWAYS,
                             FILE_ATTRIBUTE_NORMAL,
                             nullptr);
  if (hFile == INVALID_HANDLE_VALUE) {
    throw std::runtime_error("업데이트 임시 파일을 만들 수 없습니다.");
  }

  struct FileGuard {
    HANDLE h = INVALID_HANDLE_VALUE;
    ~FileGuard() {
      if (h != INVALID_HANDLE_VALUE) CloseHandle(h);
    }
  } fileGuard{hFile};

  std::vector<char> buffer(kIoChunkBytes);
  uint64_t received = 0;
  const auto started = std::chrono::steady_clock::now();
  auto lastReport = started;

  for (;;) {
    if (cancelled.load()) {
      throw UpdateCancelled();
    }
    DWORD read = 0;
    if (!WinHttpReadData(request.get(), buffer.data(), static_cast<DWORD>(buffer.size()), &read)) {
      throw std::runtime_error("다운로드 데이터를 읽지 못했습니다.");
    }
    if (read == 0) break;

    DWORD written = 0;
    if (!WriteFile(fileGuard.h, buffer.data(), read, &written, nullptr) || written != read) {
      throw std::runtime_error("업데이트 파일을 저장하지 못했습니다.");
    }
    received += read;

    const auto now = std::chrono::steady_clock::now();
    if (onProgress &&
        (std::chrono::duration_cast<std::chrono::milliseconds>(now - lastReport).count() >= 100 ||
         (totalBytes > 0 && received >= totalBytes))) {
      lastReport = now;
      const double sec = std::max(0.15, std::chrono::duration<double>(now - started).count());
      onProgress({received, totalBytes, static_cast<double>(received) / sec, 1});
    }
  }

  FlushFileBuffers(fileGuard.h);
  CloseHandle(fileGuard.h);
  fileGuard.h = INVALID_HANDLE_VALUE;

  if (headerLen > 0 && received != headerLen) {
    throw std::runtime_error("다운로드가 완전히 끝나지 않았습니다.");
  }
  if (received < kMinValidArtifactBytes) {
    throw std::runtime_error("다운로드된 파일 크기가 비정상적으로 작습니다.");
  }
}

void downloadParallelStreams(const std::wstring& finalUrl,
                             const std::filesystem::path& partPath,
                             uint64_t totalBytes,
                             int maxStreams,
                             std::atomic<bool>& cancelled,
                             const std::function<void(const DownloadProgress&)>& onProgress) {
  const int streamLimit = std::clamp(maxStreams, 2, 12);
  const uint64_t byChunk = std::max<uint64_t>(1, totalBytes / kMinStreamChunk);
  const int numStreams = static_cast<int>(std::min<uint64_t>(static_cast<uint64_t>(streamLimit), byChunk));

  // Pre-allocate full file size up front to eliminate fragmentation and detect low disk space immediately.
  {
    HANDLE hInit = CreateFileW(partPath.c_str(),
                               GENERIC_WRITE,
                               FILE_SHARE_READ | FILE_SHARE_WRITE,
                               nullptr,
                               CREATE_ALWAYS,
                               FILE_ATTRIBUTE_NORMAL,
                               nullptr);
    if (hInit == INVALID_HANDLE_VALUE) {
      throw std::runtime_error("업데이트 임시 파일을 만들 수 없습니다.");
    }
    LARGE_INTEGER li{};
    li.QuadPart = static_cast<LONGLONG>(totalBytes);
    const BOOL ok = SetFilePointerEx(hInit, li, nullptr, FILE_BEGIN) && SetEndOfFile(hInit);
    CloseHandle(hInit);
    if (!ok) {
      throw std::runtime_error("업데이트 파일 공간을 할당하지 못했습니다. 디스크 여유 공간을 확인하세요.");
    }
  }

  const auto parsed = crackUrl(finalUrl);
  const uint64_t chunkSize = (totalBytes + static_cast<uint64_t>(numStreams) - 1) / static_cast<uint64_t>(numStreams);

  struct ByteRange {
    uint64_t start = 0;
    uint64_t end = 0;
  };
  std::vector<ByteRange> ranges;
  for (int i = 0; i < numStreams; ++i) {
    const uint64_t start = static_cast<uint64_t>(i) * chunkSize;
    if (start >= totalBytes) break;
    const uint64_t end = std::min<uint64_t>(totalBytes - 1, start + chunkSize - 1);
    ranges.push_back({start, end});
  }

  std::atomic<uint64_t> totalReceived{0};
  std::atomic<bool> failed{false};
  std::atomic<int> finishedWorkers{0};
  std::mutex errorMutex;
  std::string firstError;

  auto recordError = [&](const std::string& msg) {
    std::lock_guard<std::mutex> lock(errorMutex);
    if (firstError.empty()) firstError = msg;
    failed.store(true);
  };

  auto workerFn = [&](ByteRange range) {
    const uint64_t expectedLen = range.end - range.start + 1;
    std::vector<char> buffer(kIoChunkBytes);

    HANDLE hFile = CreateFileW(partPath.c_str(),
                               GENERIC_WRITE,
                               FILE_SHARE_READ | FILE_SHARE_WRITE,
                               nullptr,
                               OPEN_EXISTING,
                               FILE_ATTRIBUTE_NORMAL,
                               nullptr);
    if (hFile == INVALID_HANDLE_VALUE) {
      recordError("업데이트 임시 파일에 쓰기 핸들을 열지 못했습니다.");
      finishedWorkers.fetch_add(1);
      return;
    }

    bool chunkDone = false;
    std::string lastErr;

    for (int attempt = 0; attempt < 3 && !chunkDone; ++attempt) {
      if (cancelled.load() || failed.load()) break;
      uint64_t chunkWritten = 0;
      try {
        LARGE_INTEGER offset{};
        offset.QuadPart = static_cast<LONGLONG>(range.start);
        if (!SetFilePointerEx(hFile, offset, nullptr, FILE_BEGIN)) {
          throw std::runtime_error("임시 파일 오프셋 이동에 실패했습니다.");
        }

        // Dedicated session per worker avoids HTTP/1.1 connection serialization and maximizes throughput.
        auto session = openSession(30000, 4);
        WinHttpHandle connect(WinHttpConnect(session.get(), parsed.host.c_str(), parsed.port, 0));
        if (!connect) throw std::runtime_error("다운로드 서버 연결 실패");

        WinHttpHandle request(WinHttpOpenRequest(connect.get(),
                                                 L"GET",
                                                 parsed.pathAndQuery.c_str(),
                                                 nullptr,
                                                 WINHTTP_NO_REFERER,
                                                 WINHTTP_DEFAULT_ACCEPT_TYPES,
                                                 WINHTTP_FLAG_SECURE));
        if (!request) throw std::runtime_error("Range 요청 생성 실패");

        DWORD redirectPolicy = WINHTTP_OPTION_REDIRECT_POLICY_ALWAYS;
        WinHttpSetOption(request.get(), WINHTTP_OPTION_REDIRECT_POLICY, &redirectPolicy, sizeof(redirectPolicy));

        const std::wstring rangeHeader =
            L"Range: bytes=" + std::to_wstring(range.start) + L"-" + std::to_wstring(range.end) +
            L"\r\nAccept-Encoding: identity\r\n";
        WinHttpAddRequestHeaders(request.get(),
                                 rangeHeader.c_str(),
                                 static_cast<DWORD>(rangeHeader.size()),
                                 WINHTTP_ADDREQ_FLAG_ADD | WINHTTP_ADDREQ_FLAG_REPLACE);

        if (!WinHttpSendRequest(request.get(), WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) ||
            !WinHttpReceiveResponse(request.get(), nullptr)) {
          throw std::runtime_error("Range 응답 수신 실패");
        }

        const DWORD status = queryStatusCode(request.get());
        if (status != 206) {
          throw std::runtime_error("Range 응답 오류 (HTTP " + std::to_string(status) + ")");
        }

        while (chunkWritten < expectedLen) {
          if (cancelled.load() || failed.load()) break;
          const uint64_t remaining = expectedLen - chunkWritten;
          const DWORD toRead = static_cast<DWORD>(std::min<uint64_t>(remaining, buffer.size()));
          DWORD read = 0;
          if (!WinHttpReadData(request.get(), buffer.data(), toRead, &read)) {
            throw std::runtime_error("청크 데이터 읽기 오류");
          }
          if (read == 0) break;

          DWORD written = 0;
          if (!WriteFile(hFile, buffer.data(), read, &written, nullptr) || written != read) {
            throw std::runtime_error("청크 디스크 쓰기 오류");
          }
          chunkWritten += read;
          totalReceived.fetch_add(read);
        }

        if (cancelled.load() || failed.load()) break;
        if (chunkWritten != expectedLen) {
          throw std::runtime_error("청크 크기 불일치 (" + std::to_string(chunkWritten) + "/" +
                                   std::to_string(expectedLen) + ")");
        }
        chunkDone = true;
      } catch (const std::exception& e) {
        lastErr = e.what();
        if (chunkWritten > 0) {
          // Roll back progress counter for this failed attempt before retrying.
          uint64_t cur = totalReceived.load();
          while (cur >= chunkWritten && !totalReceived.compare_exchange_weak(cur, cur - chunkWritten)) {
          }
        }
        if (attempt < 2 && !cancelled.load() && !failed.load()) {
          std::this_thread::sleep_for(std::chrono::milliseconds(250 * (attempt + 1)));
        }
      }
    }

    FlushFileBuffers(hFile);
    CloseHandle(hFile);

    if (!chunkDone && !cancelled.load() && !failed.load()) {
      recordError(lastErr.empty() ? "병렬 청크 다운로드에 실패했습니다." : lastErr);
    }
    finishedWorkers.fetch_add(1);
  };

  std::vector<std::thread> threads;
  threads.reserve(ranges.size());
  for (const auto& r : ranges) {
    threads.emplace_back(workerFn, r);
  }

  // Sliding-window progress reporter on calling thread until all workers finish.
  struct Sample {
    std::chrono::steady_clock::time_point t;
    uint64_t b = 0;
  };
  std::deque<Sample> samples;
  const auto startTime = std::chrono::steady_clock::now();
  samples.push_back({startTime, 0});

  while (finishedWorkers.load() < static_cast<int>(ranges.size())) {
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
    if (onProgress && !cancelled.load()) {
      const auto now = std::chrono::steady_clock::now();
      const uint64_t cur = std::min<uint64_t>(totalReceived.load(), totalBytes);
      samples.push_back({now, cur});
      while (samples.size() > 2 &&
             std::chrono::duration_cast<std::chrono::milliseconds>(now - samples.front().t).count() > 2500) {
        samples.pop_front();
      }
      const double dt = std::max(0.15, std::chrono::duration<double>(now - samples.front().t).count());
      const double speed = cur >= samples.front().b ? static_cast<double>(cur - samples.front().b) / dt : 0.0;
      onProgress({cur, totalBytes, speed, static_cast<int>(ranges.size())});
    }
  }

  for (auto& t : threads) {
    if (t.joinable()) t.join();
  }

  if (cancelled.load()) {
    throw UpdateCancelled();
  }
  if (failed.load()) {
    std::lock_guard<std::mutex> lock(errorMutex);
    throw std::runtime_error(firstError.empty() ? "병렬 다운로드 중 오류가 발생했습니다." : firstError);
  }

  if (onProgress) {
    const double dt = std::max(0.15, std::chrono::duration<double>(std::chrono::steady_clock::now() - startTime).count());
    onProgress({totalBytes, totalBytes, static_cast<double>(totalBytes) / dt, static_cast<int>(ranges.size())});
  }

  std::error_code ec;
  const uint64_t diskSize = std::filesystem::file_size(partPath, ec);
  if (ec || diskSize != totalBytes || diskSize < kMinValidArtifactBytes) {
    throw std::runtime_error("다운로드 크기 검증에 실패했습니다.");
  }
}

std::wstring normalizeDirForCompare(const std::filesystem::path& p) {
  std::error_code ec;
  auto absPath = std::filesystem::weakly_canonical(p, ec);
  std::wstring s = ec ? p.wstring() : absPath.wstring();
  std::replace(s.begin(), s.end(), L'/', L'\\');
  while (s.size() > 3 && s.back() == L'\\') s.pop_back();
  std::transform(s.begin(), s.end(), s.begin(), [](wchar_t c) {
    return static_cast<wchar_t>(std::towlower(c));
  });
  return s;
}

std::wstring stripTrailingSlash(std::wstring s) {
  std::replace(s.begin(), s.end(), L'/', L'\\');
  while (s.size() > 3 && s.back() == L'\\') s.pop_back();
  return s;
}

std::wstring escapePsSingle(const std::wstring& s) {
  std::wstring out;
  out.reserve(s.size() + 8);
  for (wchar_t c : s) {
    if (c == L'\'') out.append(L"''");
    else out.push_back(c);
  }
  return out;
}

std::wstring escapeVbsQuotes(const std::wstring& s) {
  std::wstring out;
  out.reserve(s.size() + 8);
  for (wchar_t c : s) {
    if (c == L'"') out.append(L"\"\"");
    else out.push_back(c);
  }
  return out;
}

// Returns lowercase SHA-1 signer thumbprint if file has a valid trusted Authenticode signature; empty if unsigned/untrusted.
std::string getValidAuthenticodeThumbprint(const std::filesystem::path& filePath) {
  WINTRUST_FILE_INFO fileInfo{};
  fileInfo.cbStruct = sizeof(fileInfo);
  const std::wstring wpath = filePath.wstring();
  fileInfo.pcwszFilePath = wpath.c_str();

  WINTRUST_DATA trustData{};
  trustData.cbStruct = sizeof(trustData);
  trustData.dwUIChoice = WTD_UI_NONE;
  trustData.fdwRevocationChecks = WTD_REVOKE_NONE;
  trustData.dwUnionChoice = WTD_CHOICE_FILE;
  trustData.pFile = &fileInfo;
  trustData.dwStateAction = WTD_STATEACTION_VERIFY;
  trustData.dwProvFlags = WTD_SAFER_FLAG;

  GUID action = WINTRUST_ACTION_GENERIC_VERIFY_V2;
  const LONG status = WinVerifyTrust(nullptr, &action, &trustData);

  trustData.dwStateAction = WTD_STATEACTION_CLOSE;
  WinVerifyTrust(nullptr, &action, &trustData);

  if (status != ERROR_SUCCESS) {
    return {};
  }

  HCERTSTORE hStore = nullptr;
  HCRYPTMSG hMsg = nullptr;
  if (!CryptQueryObject(CERT_QUERY_OBJECT_FILE,
                        wpath.c_str(),
                        CERT_QUERY_CONTENT_FLAG_PKCS7_SIGNED_EMBED,
                        CERT_QUERY_FORMAT_FLAG_BINARY,
                        0,
                        nullptr,
                        nullptr,
                        nullptr,
                        &hStore,
                        &hMsg,
                        nullptr)) {
    return {};
  }

  std::string thumbprint;
  DWORD signerSize = 0;
  if (CryptMsgGetParam(hMsg, CMSG_SIGNER_INFO_PARAM, 0, nullptr, &signerSize) && signerSize > 0) {
    std::vector<BYTE> signerBuf(signerSize);
    if (CryptMsgGetParam(hMsg, CMSG_SIGNER_INFO_PARAM, 0, signerBuf.data(), &signerSize)) {
      auto* signerInfo = reinterpret_cast<PCMSG_SIGNER_INFO>(signerBuf.data());
      CERT_INFO certInfo{};
      certInfo.Issuer = signerInfo->Issuer;
      certInfo.SerialNumber = signerInfo->SerialNumber;
      PCCERT_CONTEXT cert = CertFindCertificateInStore(
          hStore, X509_ASN_ENCODING | PKCS_7_ASN_ENCODING, 0, CERT_FIND_SUBJECT_CERT, &certInfo, nullptr);
      if (cert) {
        BYTE hash[20]{};
        DWORD hashLen = sizeof(hash);
        if (CertGetCertificateContextProperty(cert, CERT_SHA1_HASH_PROP_ID, hash, &hashLen)) {
          std::ostringstream oss;
          oss << std::hex << std::setfill('0');
          for (DWORD i = 0; i < hashLen; ++i) {
            oss << std::setw(2) << static_cast<int>(hash[i]);
          }
          thumbprint = oss.str();
        }
        CertFreeCertificateContext(cert);
      }
    }
  }

  if (hStore) CertCloseStore(hStore, 0);
  if (hMsg) CryptMsgClose(hMsg);
  return thumbprint;
}

void writeUtf8BomFile(const std::filesystem::path& path, const std::wstring& content) {
  const std::string utf8 = kz::narrow(content);
  std::ofstream out(path, std::ios::binary | std::ios::trunc);
  if (!out) throw std::runtime_error("업데이트 스크립트 파일을 저장하지 못했습니다.");
  const unsigned char bom[3] = {0xEF, 0xBB, 0xBF};
  out.write(reinterpret_cast<const char*>(bom), 3);
  out.write(utf8.data(), static_cast<std::streamsize>(utf8.size()));
  out.flush();
  if (!out) throw std::runtime_error("업데이트 스크립트 파일 쓰기에 실패했습니다.");
}

void writeUtf16LeBomFile(const std::filesystem::path& path, const std::wstring& content) {
  std::ofstream out(path, std::ios::binary | std::ios::trunc);
  if (!out) throw std::runtime_error("업데이트 런처 파일을 저장하지 못했습니다.");
  const unsigned char bom[2] = {0xFF, 0xFE};
  out.write(reinterpret_cast<const char*>(bom), 2);
  out.write(reinterpret_cast<const char*>(content.data()),
            static_cast<std::streamsize>(content.size() * sizeof(wchar_t)));
  out.flush();
  if (!out) throw std::runtime_error("업데이트 런처 파일 쓰기에 실패했습니다.");
}

}  // namespace

bool isInstalledWindowsApp(const std::filesystem::path& exePath) {
  const auto exeDir = exePath.parent_path();
  std::error_code ec;

  // Check Inno Setup uninstall registry entry matching this directory.
  wchar_t installLoc[32768]{};
  DWORD size = sizeof(installLoc);
  if (RegGetValueW(HKEY_CURRENT_USER,
                   kReleaseUninstallKey,
                   L"InstallLocation",
                   RRF_RT_REG_SZ,
                   nullptr,
                   installLoc,
                   &size) == ERROR_SUCCESS &&
      installLoc[0] != L'\0') {
    if (normalizeDirForCompare(installLoc) == normalizeDirForCompare(exeDir)) {
      return true;
    }
  }

  // Fallback check: Inno Setup uninstaller executable right beside EoriniZip.exe.
  if (std::filesystem::is_regular_file(exeDir / L"unins000.exe", ec)) {
    return true;
  }
  return false;
}

CheckOutcome checkLatestGitHubRelease(const std::string& currentVersion,
                                      int timeoutMs,
                                      const std::filesystem::path& exePath,
                                      const std::string& previousEtag,
                                      const std::optional<kz::updater::ReleaseInfo>& cachedRelease) {
  CheckOutcome outcome;
  outcome.currentVersion = kz::updater::normalizeVersion(currentVersion);
  outcome.isPortable = !isInstalledWindowsApp(exePath);

  const std::wstring baseHeaders =
      L"Accept: application/vnd.github+json\r\nX-GitHub-Api-Version: 2022-11-28\r\n";
  std::wstring latestHeaders = baseHeaders;
  if (!previousEtag.empty() && cachedRelease.has_value()) {
    latestHeaders += L"If-None-Match: " + kz::widen(previousEtag) + L"\r\n";
  }

  const std::wstring latestUrl =
      L"https://api.github.com/repos/" + kz::widen(kz::updater::kGithubOwner) + L"/" +
      kz::widen(kz::updater::kGithubRepo) + L"/releases/latest";
  const std::wstring listUrl =
      L"https://api.github.com/repos/" + kz::widen(kz::updater::kGithubOwner) + L"/" +
      kz::widen(kz::updater::kGithubRepo) + L"/releases?per_page=5";

  try {
    std::optional<kz::updater::ReleaseInfo> rel;
    std::string newEtag = previousEtag;

    try {
      auto resp = httpGetText(latestUrl, timeoutMs, latestHeaders);
      if (resp.statusCode == 304 && cachedRelease.has_value()) {
        outcome.networkOk = true;
        outcome.notModified = true;
        outcome.etag = previousEtag;
        rel = cachedRelease;
      } else if (resp.statusCode == 200) {
        outcome.networkOk = true;
        if (!resp.etag.empty()) newEtag = resp.etag;
        rel = kz::updater::parseLatestReleaseJson(resp.body);
      } else if (resp.statusCode != 404) {
        outcome.errorMessage = "GitHub API 오류 (HTTP " + std::to_string(resp.statusCode) + ")";
      }
    } catch (const std::exception& e) {
      outcome.errorMessage = e.what();
    }

    if (!rel && !outcome.notModified) {
      try {
        auto listResp = httpGetText(listUrl, timeoutMs, baseHeaders);
        if (listResp.statusCode == 200) {
          outcome.networkOk = true;
          outcome.errorMessage.clear();
          rel = kz::updater::parseLatestReleaseJson(listResp.body);
        }
      } catch (const std::exception& e) {
        if (outcome.errorMessage.empty()) outcome.errorMessage = e.what();
      }
    }

    // If network failed/rate-limited on exit check, fall back gracefully to cached startup release.
    if (!rel && cachedRelease.has_value()) {
      rel = cachedRelease;
    }

    outcome.etag = newEtag;
    if (!rel) {
      return outcome;
    }

    outcome.release = rel;
    outcome.updateAvailable = kz::updater::isNewerVersion(rel->version, outcome.currentVersion);
    if (outcome.updateAvailable) {
      outcome.asset = kz::updater::selectWindowsReleaseAsset(rel->assets, outcome.isPortable);
      outcome.checksumsAsset = kz::updater::selectChecksumsAsset(rel->assets);
    }
    return outcome;
  } catch (const std::exception& e) {
    outcome.errorMessage = e.what();
    return outcome;
  }
}

std::string computeFileSha256(const std::filesystem::path& path) {
  BCRYPT_ALG_HANDLE hAlg = nullptr;
  BCRYPT_HASH_HANDLE hHash = nullptr;
  DWORD hashObjSize = 0;
  DWORD dataLen = 0;

  auto cleanup = [&]() {
    if (hHash) BCryptDestroyHash(hHash);
    if (hAlg) BCryptCloseAlgorithmProvider(hAlg, 0);
  };

  if (BCryptOpenAlgorithmProvider(&hAlg, BCRYPT_SHA256_ALGORITHM, nullptr, 0) != 0) {
    throw std::runtime_error("SHA-256 알고리즘을 초기화하지 못했습니다.");
  }
  if (BCryptGetProperty(hAlg, BCRYPT_OBJECT_LENGTH, reinterpret_cast<PUCHAR>(&hashObjSize), sizeof(hashObjSize), &dataLen, 0) != 0) {
    cleanup();
    throw std::runtime_error("SHA-256 해시 속성을 조회하지 못했습니다.");
  }
  std::vector<BYTE> hashObj(hashObjSize);
  if (BCryptCreateHash(hAlg, &hHash, hashObj.data(), hashObjSize, nullptr, 0, 0) != 0) {
    cleanup();
    throw std::runtime_error("SHA-256 해시 컨텍스트를 생성하지 못했습니다.");
  }

  std::ifstream in(path, std::ios::binary);
  if (!in) {
    cleanup();
    throw std::runtime_error("다운로드된 파일을 열 수 없습니다.");
  }

  std::vector<char> buf(kIoChunkBytes);
  while (in) {
    in.read(buf.data(), static_cast<std::streamsize>(buf.size()));
    const std::streamsize count = in.gcount();
    if (count > 0) {
      if (BCryptHashData(hHash, reinterpret_cast<PUCHAR>(buf.data()), static_cast<ULONG>(count), 0) != 0) {
        cleanup();
        throw std::runtime_error("SHA-256 해시 계산 중 오류가 발생했습니다.");
      }
    }
  }

  BYTE digest[32]{};
  if (BCryptFinishHash(hHash, digest, sizeof(digest), 0) != 0) {
    cleanup();
    throw std::runtime_error("SHA-256 해시 마무리에 실패했습니다.");
  }
  cleanup();

  std::ostringstream oss;
  oss << std::hex << std::setfill('0');
  for (BYTE b : digest) {
    oss << std::setw(2) << static_cast<int>(b);
  }
  return oss.str();
}

std::filesystem::path downloadReleaseAsset(
    const kz::updater::ReleaseAsset& asset,
    const std::optional<kz::updater::ReleaseAsset>& checksumsAsset,
    const std::filesystem::path& destinationPath,
    const std::filesystem::path& currentExePath,
    std::atomic<bool>& cancelled,
    const std::function<void(const DownloadProgress&)>& onProgress,
    int maxStreams) {
  if (!kz::updater::isAllowedDownloadUrl(asset.downloadUrl)) {
    throw std::runtime_error("허용되지 않은 다운로드 경로입니다.");
  }

  std::error_code ec;
  std::filesystem::create_directories(destinationPath.parent_path(), ec);
  auto partPath = destinationPath;
  partPath += L".part";

  auto cleanupPart = [&]() {
    std::error_code delEc;
    std::filesystem::remove(partPath, delEc);
  };

  try {
    const std::wstring wUrl = kz::widen(asset.downloadUrl);
    DownloadProbe probe;
    bool probed = false;
    try {
      probe = probeDownloadUrl(wUrl, 12000);
      probed = true;
    } catch (...) {
      probed = false;
    }

    if (cancelled.load()) throw UpdateCancelled();

    const uint64_t totalBytes = (probed && probe.totalBytes > 0) ? probe.totalBytes : asset.size;
    const bool canParallel = probed && probe.supportsRange && totalBytes >= kMinParallelSize && maxStreams > 1;

    if (canParallel) {
      try {
        downloadParallelStreams(probe.finalUrl, partPath, totalBytes, maxStreams, cancelled, onProgress);
      } catch (const UpdateCancelled&) {
        throw;
      } catch (...) {
        // Automatic fallback to single stream if CDN rejected Range mid-transfer.
        cleanupPart();
        if (cancelled.load()) throw UpdateCancelled();
        downloadSingleStream(probe.finalUrl, partPath, totalBytes, cancelled, onProgress);
      }
    } else {
      downloadSingleStream(probed ? probe.finalUrl : wUrl, partPath, totalBytes, cancelled, onProgress);
    }

    if (cancelled.load()) throw UpdateCancelled();

    // Verify SHA-256 checksum if SHA256SUMS asset is published alongside this release.
    if (checksumsAsset.has_value() && kz::updater::isAllowedDownloadUrl(checksumsAsset->downloadUrl)) {
      try {
        const auto sumResp = httpGetText(kz::widen(checksumsAsset->downloadUrl), 10000);
        if (sumResp.statusCode == 200) {
          const auto expected = kz::updater::findExpectedSha256(sumResp.body, asset.name);
          if (expected.has_value()) {
            const std::string actual = computeFileSha256(partPath);
            if (actual != *expected) {
              throw std::runtime_error("다운로드 파일의 SHA-256 무결성 검증에 실패했습니다.");
            }
          }
        }
      } catch (const std::runtime_error& e) {
        if (std::string(e.what()).find("SHA-256") != std::string::npos) {
          throw;
        }
        // Transient failure fetching optional checksums file shouldn't break valid download.
      }
    }

    // If the currently installed app has a valid trusted Authenticode signature, require the same signer.
    if (kz::updater::endsWithCaseInsensitive(asset.name, ".exe") &&
        std::filesystem::is_regular_file(currentExePath, ec)) {
      const std::string installedSigner = getValidAuthenticodeThumbprint(currentExePath);
      if (!installedSigner.empty()) {
        const std::string downloadedSigner = getValidAuthenticodeThumbprint(partPath);
        if (downloadedSigner.empty() || downloadedSigner != installedSigner) {
          throw std::runtime_error("다운로드한 설치 파일의 서명이 기존 앱의 서명자와 일치하지 않습니다.");
        }
      }
    }

    if (!MoveFileExW(partPath.c_str(), destinationPath.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_COPY_ALLOWED)) {
      throw std::runtime_error("다운로드된 업데이트 파일을 최종 위치로 이동하지 못했습니다.");
    }
    return destinationPath;
  } catch (...) {
    cleanupPart();
    throw;
  }
}

std::wstring buildWindowsUpdateScript(const DeferredInstallOptions& opts) {
  const std::wstring logPath = (opts.downloadedPath.parent_path() / L"last-update.log").wstring();
  const std::wstring appExe = opts.appExePath.wstring();
  const std::wstring installDir = stripTrailingSlash(opts.appExePath.parent_path().wstring());
  const std::wstring downloaded = opts.downloadedPath.wstring();
  const bool usePortableZip =
      opts.portable && kz::updater::endsWithCaseInsensitive(opts.downloadedPath.extension().u8string(), ".zip");

  std::wostringstream ps;
  ps << L"$ErrorActionPreference = 'SilentlyContinue'\r\n";
  ps << L"$log = '" << escapePsSingle(logPath) << L"'\r\n";
  ps << L"\"$(Get-Date -Format o) [" << (usePortableZip ? L"portable" : L"setup") << L"] start pid=" << opts.pid
     << L" relaunch=" << (opts.relaunch ? L"1" : L"0") << L"\" | Out-File -LiteralPath $log -Encoding UTF8\r\n";
  ps << L"$targetPid = " << opts.pid << L"\r\n";
  ps << L"$appExe = '" << escapePsSingle(appExe) << L"'\r\n";
  ps << L"$installDir = '" << escapePsSingle(installDir) << L"'\r\n";

  // 1) Wait for our main PID to terminate (up to 30s).
  ps << L"for ($i = 0; $i -lt 120; $i++) { if (-not (Get-Process -Id $targetPid -ErrorAction SilentlyContinue)) { break }; Start-Sleep -Milliseconds 250 }\r\n";

  // 2) Wait for any other EoriniZip processes running from the same binary path (up to 15s).
  ps << L"for ($i = 0; $i -lt 60; $i++) {\r\n";
  ps << L"  $rem = @(Get-Process -Name 'EoriniZip' -ErrorAction SilentlyContinue | Where-Object { $_.Path -eq $appExe })\r\n";
  ps << L"  if ($rem.Count -eq 0) { break }\r\n";
  ps << L"  Start-Sleep -Milliseconds 250\r\n";
  ps << L"}\r\n";

  // 3) Explicitly verify exclusive file lock on EoriniZip.exe is released (matches Inno Setup fmShareExclusive check!).
  ps << L"for ($i = 0; $i -lt 60; $i++) {\r\n";
  ps << L"  if (-not (Test-Path -LiteralPath $appExe)) { break }\r\n";
  ps << L"  try {\r\n";
  ps << L"    $fs = [System.IO.File]::Open($appExe, [System.IO.FileMode]::Open, [System.IO.FileAccess]::ReadWrite, [System.IO.FileShare]::None)\r\n";
  ps << L"    $fs.Close()\r\n";
  ps << L"    break\r\n";
  ps << L"  } catch {\r\n";
  ps << L"    Start-Sleep -Milliseconds 250\r\n";
  ps << L"  }\r\n";
  ps << L"}\r\n";
  ps << L"Start-Sleep -Milliseconds 500\r\n";

  if (usePortableZip) {
    const std::wstring stageDir = (opts.downloadedPath.parent_path() / (L"stage-" + std::to_wstring(GetTickCount64()))).wstring();
    ps << L"$zipPath = '" << escapePsSingle(downloaded) << L"'\r\n";
    ps << L"$stageDir = '" << escapePsSingle(stageDir) << L"'\r\n";
    ps << L"$ok = $false\r\n";
    ps << L"try {\r\n";
    ps << L"  if (Test-Path -LiteralPath $stageDir) { Remove-Item -LiteralPath $stageDir -Recurse -Force }\r\n";
    ps << L"  Add-Type -AssemblyName System.IO.Compression.FileSystem\r\n";
    ps << L"  [System.IO.Compression.ZipFile]::ExtractToDirectory($zipPath, $stageDir)\r\n";
    ps << L"  $srcRoot = $stageDir\r\n";
    ps << L"  if (-not (Test-Path -LiteralPath (Join-Path $srcRoot 'EoriniZip.exe'))) {\r\n";
    ps << L"    $foundExe = Get-ChildItem -LiteralPath $stageDir -Filter 'EoriniZip.exe' -Recurse -File | Select-Object -First 1\r\n";
    ps << L"    if ($foundExe) { $srcRoot = $foundExe.DirectoryName }\r\n";
    ps << L"  }\r\n";
    ps << L"  \"extract srcRoot=$srcRoot\" | Add-Content -LiteralPath $log -Encoding UTF8\r\n";
    ps << L"  $files = Get-ChildItem -LiteralPath $srcRoot -Recurse -File\r\n";
    ps << L"  foreach ($f in $files) {\r\n";
    ps << L"    $rel = $f.FullName.Substring($srcRoot.Length).TrimStart('\\', '/')\r\n";
    ps << L"    $dst = Join-Path $installDir $rel\r\n";
    ps << L"    $dstDir = Split-Path -Parent $dst\r\n";
    ps << L"    if (-not (Test-Path -LiteralPath $dstDir)) { New-Item -ItemType Directory -Path $dstDir -Force | Out-Null }\r\n";
    ps << L"    if (($f.Name -ieq 'EoriniZipShell_v051.dll' -or $f.Name -ieq 'EoriniZipModernShell_v051.dll') -and (Test-Path -LiteralPath $dst)) {\r\n";
    ps << L"      try {\r\n";
    ps << L"        if ((Get-FileHash -LiteralPath $f.FullName -Algorithm SHA256).Hash -eq (Get-FileHash -LiteralPath $dst -Algorithm SHA256).Hash) { continue }\r\n";
    ps << L"      } catch {}\r\n";
    ps << L"      Get-ChildItem -LiteralPath $dstDir -Filter ($f.Name + '.old*') -File -ErrorAction SilentlyContinue | ForEach-Object {\r\n";
    ps << L"        Remove-Item -LiteralPath $_.FullName -Force -ErrorAction SilentlyContinue\r\n";
    ps << L"      }\r\n";
    ps << L"      try {\r\n";
    ps << L"        Move-Item -LiteralPath $dst -Destination ($dst + '.old.' + [DateTimeOffset]::UtcNow.ToUnixTimeMilliseconds()) -Force -ErrorAction Stop\r\n";
    ps << L"      } catch {}\r\n";
    ps << L"    }\r\n";
    ps << L"    $copied = $false\r\n";
    ps << L"    for ($r = 0; $r -lt 20; $r++) {\r\n";
    ps << L"      try { Copy-Item -LiteralPath $f.FullName -Destination $dst -Force -ErrorAction Stop; $copied = $true; break } catch { Start-Sleep -Milliseconds 250 }\r\n";
    ps << L"    }\r\n";
    ps << L"    if (-not $copied -and ($f.Name -notlike '*Shell_v051.dll')) { throw \"Copy failed: $rel\" }\r\n";
    ps << L"  }\r\n";
    ps << L"  $ok = $true\r\n";
    ps << L"} catch {\r\n";
    ps << L"  \"portable error: $($_.Exception.Message)\" | Add-Content -LiteralPath $log -Encoding UTF8\r\n";
    ps << L"}\r\n";
    ps << L"\"portable ok=$ok\" | Add-Content -LiteralPath $log -Encoding UTF8\r\n";
    ps << L"Remove-Item -LiteralPath $stageDir -Recurse -Force -ErrorAction SilentlyContinue\r\n";
    ps << L"if ($ok) { Remove-Item -LiteralPath $zipPath -Force -ErrorAction SilentlyContinue }\r\n";
    if (opts.relaunch) {
      ps << L"if ($ok -and (Test-Path -LiteralPath $appExe)) { Start-Process -FilePath $appExe }\r\n";
    }
  } else {
    // Windows Inno Setup silent upgrade: /VERYSILENT /SUPPRESSMSGBOXES /NORESTART /CLOSEAPPLICATIONS
    const std::wstring innoLog = (opts.downloadedPath.parent_path() / L"inno-install.log").wstring();
    ps << L"$installer = '" << escapePsSingle(downloaded) << L"'\r\n";
    ps << L"$innoLog = '" << escapePsSingle(innoLog) << L"'\r\n";
    ps << L"$innoArgs = '/VERYSILENT /SUPPRESSMSGBOXES /NORESTART /CLOSEAPPLICATIONS /DIR=\"' + $installDir + '\" /LOG=\"' + $innoLog + '\"'\r\n";
    ps << L"\"running: $installer $innoArgs\" | Add-Content -LiteralPath $log -Encoding UTF8\r\n";
    ps << L"$proc = Start-Process -FilePath $installer -ArgumentList $innoArgs -Wait -PassThru\r\n";
    ps << L"$code = if ($proc) { $proc.ExitCode } else { -1 }\r\n";
    ps << L"\"silent exit=$code\" | Add-Content -LiteralPath $log -Encoding UTF8\r\n";
    ps << L"if (-not $proc -or $code -ne 0) {\r\n";
    ps << L"  \"fallback interactive installer\" | Add-Content -LiteralPath $log -Encoding UTF8\r\n";
    ps << L"  Start-Process -FilePath $installer -Wait\r\n";
    ps << L"}\r\n";
    if (opts.relaunch) {
      ps << L"$launchExe = $appExe\r\n";
      ps << L"if (-not (Test-Path -LiteralPath $launchExe)) {\r\n";
      ps << L"  $regLoc = (Get-ItemProperty -Path 'HKCU:\\" << kReleaseUninstallKey << L"' -Name 'InstallLocation' -ErrorAction SilentlyContinue).InstallLocation\r\n";
      ps << L"  if ($regLoc) { $launchExe = Join-Path $regLoc 'EoriniZip.exe' }\r\n";
      ps << L"}\r\n";
      ps << L"if (Test-Path -LiteralPath $launchExe) { Start-Process -FilePath $launchExe }\r\n";
    }
    ps << L"Remove-Item -LiteralPath $installer -Force -ErrorAction SilentlyContinue\r\n";
  }

  if (!opts.vbsPath.empty()) {
    ps << L"Remove-Item -LiteralPath '" << escapePsSingle(opts.vbsPath.wstring()) << L"' -Force -ErrorAction SilentlyContinue\r\n";
  }
  if (!opts.scriptPath.empty()) {
    ps << L"Remove-Item -LiteralPath '" << escapePsSingle(opts.scriptPath.wstring()) << L"' -Force -ErrorAction SilentlyContinue\r\n";
  }
  return ps.str();
}

std::wstring buildWindowsVbsLauncher(const std::wstring& powershellExe, const std::wstring& scriptPath) {
  const std::wstring cmdLine =
      L"\"" + powershellExe + L"\" -NoProfile -NonInteractive -ExecutionPolicy Bypass -WindowStyle Hidden -File \"" +
      scriptPath + L"\"";
  return L"CreateObject(\"WScript.Shell\").Run \"" + escapeVbsQuotes(cmdLine) + L"\", 0, False\r\n";
}

void launchDeferredWindowsUpdate(const std::filesystem::path& downloadedPath,
                                 const std::filesystem::path& appExePath,
                                 bool isPortable,
                                 bool relaunch) {
  const auto workDir = downloadedPath.parent_path();
  const auto stamp = std::to_wstring(GetTickCount64()) + L"-" + std::to_wstring(GetCurrentProcessId());
  const auto scriptPath = workDir / (L"apply-update-" + stamp + L".ps1");
  const auto vbsPath = workDir / (L"launch-update-" + stamp + L".vbs");

  wchar_t sysDir[MAX_PATH]{};
  if (GetSystemDirectoryW(sysDir, MAX_PATH) == 0) {
    throw std::runtime_error("Windows 시스템 경로를 확인할 수 없습니다.");
  }
  const std::filesystem::path sysPath(sysDir);
  const std::filesystem::path psExe = sysPath / L"WindowsPowerShell\\v1.0\\powershell.exe";
  const std::filesystem::path wscriptExe = sysPath / L"wscript.exe";
  const std::filesystem::path cmdExe = sysPath / L"cmd.exe";

  DeferredInstallOptions opts;
  opts.portable = isPortable;
  opts.downloadedPath = downloadedPath;
  opts.appExePath = appExePath;
  opts.relaunch = relaunch;
  opts.pid = GetCurrentProcessId();
  opts.scriptPath = scriptPath;
  opts.vbsPath = vbsPath;

  const std::wstring psContent = buildWindowsUpdateScript(opts);
  writeUtf8BomFile(scriptPath, psContent);

  std::error_code ec;
  if (std::filesystem::is_regular_file(wscriptExe, ec)) {
    const std::wstring vbsContent = buildWindowsVbsLauncher(psExe.wstring(), scriptPath.wstring());
    writeUtf16LeBomFile(vbsPath, vbsContent);

    std::wstring cmdLine = kz::quoteWindows(wscriptExe.wstring()) + L" //B //Nologo " + kz::quoteWindows(vbsPath.wstring());
    STARTUPINFOW si{sizeof(si)};
    si.dwFlags = STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;
    PROCESS_INFORMATION pi{};
    const DWORD flags = DETACHED_PROCESS | CREATE_NEW_PROCESS_GROUP | CREATE_NO_WINDOW;
    if (!CreateProcessW(wscriptExe.c_str(), cmdLine.data(), nullptr, nullptr, FALSE, flags, nullptr, workDir.c_str(), &si, &pi)) {
      throw std::runtime_error("자동 업데이트 런처(wscript)를 시작하지 못했습니다.");
    }
    // WScript.Shell.Run(..., 0, False) spawns PowerShell asynchronously and exits immediately.
    // Waiting up to 3s for wscript.exe guarantees PowerShell is already alive before EoriniZip exits!
    WaitForSingleObject(pi.hProcess, 3000);
    CloseHandle(pi.hProcess);
    CloseHandle(pi.hThread);
    return;
  }

  // Fallback via cmd /d /c start "" /min powershell.exe ...
  std::wstring cmdLine =
      kz::quoteWindows(cmdExe.wstring()) + L" /d /c start \"\" /min " + kz::quoteWindows(psExe.wstring()) +
      L" -NoProfile -NonInteractive -ExecutionPolicy Bypass -WindowStyle Hidden -File " +
      kz::quoteWindows(scriptPath.wstring());
  STARTUPINFOW si{sizeof(si)};
  si.dwFlags = STARTF_USESHOWWINDOW;
  si.wShowWindow = SW_HIDE;
  PROCESS_INFORMATION pi{};
  const DWORD flags = DETACHED_PROCESS | CREATE_NEW_PROCESS_GROUP | CREATE_NO_WINDOW;
  if (!CreateProcessW(cmdExe.c_str(), cmdLine.data(), nullptr, nullptr, FALSE, flags, nullptr, workDir.c_str(), &si, &pi)) {
    throw std::runtime_error("자동 업데이트 스크립트를 시작하지 못했습니다.");
  }
  WaitForSingleObject(pi.hProcess, 2000);
  CloseHandle(pi.hProcess);
  CloseHandle(pi.hThread);
}

}  // namespace kz::win::updater

#endif
