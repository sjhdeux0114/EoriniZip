#pragma once
#include <algorithm>
#include <array>
#include <atomic>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <functional>
#include <stdexcept>
#include <string>
#include <vector>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <bcrypt.h>
#elif defined(__APPLE__)
#include <CommonCrypto/CommonCryptor.h>
#include <CommonCrypto/CommonDigest.h>
#include <CommonCrypto/CommonHMAC.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <unistd.h>
#endif

namespace kz::fef {

namespace detail {

inline void secureZero(void* ptr, size_t size) {
  if (!ptr || size == 0) return;
#ifdef _WIN32
  SecureZeroMemory(ptr, size);
#else
  volatile unsigned char* p = static_cast<volatile unsigned char*>(ptr);
  while (size--) *p++ = 0;
#endif
}

inline bool constantTimeEqual(const uint8_t* a, const uint8_t* b, size_t n) {
  uint8_t diff = 0;
  for (size_t i = 0; i < n; ++i) diff |= static_cast<uint8_t>(a[i] ^ b[i]);
  return diff == 0;
}

// Convert UTF-8 string to UTF-16LE bytes (matching FocusOnCrypt / AES Crypt v2 KDF).
inline std::vector<uint8_t> utf8ToUtf16Le(const std::string& utf8) {
  std::vector<uint8_t> out;
  out.reserve(utf8.size() * 2);
  auto pushUnit = [&](uint16_t u) {
    out.push_back(static_cast<uint8_t>(u & 0xFF));
    out.push_back(static_cast<uint8_t>((u >> 8) & 0xFF));
  };
  size_t i = 0;
  while (i < utf8.size()) {
    uint32_t cp = 0;
    unsigned char c = static_cast<unsigned char>(utf8[i]);
    if (c < 0x80) {
      cp = c;
      i += 1;
    } else if ((c & 0xE0) == 0xC0 && i + 1 < utf8.size()) {
      cp = ((c & 0x1F) << 6) | (static_cast<unsigned char>(utf8[i + 1]) & 0x3F);
      i += 2;
    } else if ((c & 0xF0) == 0xE0 && i + 2 < utf8.size()) {
      cp = ((c & 0x0F) << 12) |
           ((static_cast<unsigned char>(utf8[i + 1]) & 0x3F) << 6) |
           (static_cast<unsigned char>(utf8[i + 2]) & 0x3F);
      i += 3;
    } else if ((c & 0xF8) == 0xF0 && i + 3 < utf8.size()) {
      cp = ((c & 0x07) << 18) |
           ((static_cast<unsigned char>(utf8[i + 1]) & 0x3F) << 12) |
           ((static_cast<unsigned char>(utf8[i + 2]) & 0x3F) << 6) |
           (static_cast<unsigned char>(utf8[i + 3]) & 0x3F);
      i += 4;
    } else {
      throw std::runtime_error("비밀번호 인코딩이 올바르지 않습니다.");
    }
    if (cp <= 0xFFFF) {
      pushUnit(static_cast<uint16_t>(cp));
    } else {
      cp -= 0x10000;
      pushUnit(static_cast<uint16_t>(0xD800 + (cp >> 10)));
      pushUnit(static_cast<uint16_t>(0xDC00 + (cp & 0x3FF)));
    }
  }
  return out;
}

#ifdef _WIN32

struct AlgHandle {
  BCRYPT_ALG_HANDLE h = nullptr;
  ~AlgHandle() { if (h) BCryptCloseAlgorithmProvider(h, 0); }
};

struct HashHandle {
  BCRYPT_HASH_HANDLE h = nullptr;
  ~HashHandle() { if (h) BCryptDestroyHash(h); }
};

struct KeyHandle {
  BCRYPT_KEY_HANDLE h = nullptr;
  ~KeyHandle() { if (h) BCryptDestroyKey(h); }
};

struct FileHandle {
  HANDLE h = INVALID_HANDLE_VALUE;
  ~FileHandle() { if (h != INVALID_HANDLE_VALUE) CloseHandle(h); }
  void close() { if (h != INVALID_HANDLE_VALUE) { CloseHandle(h); h = INVALID_HANDLE_VALUE; } }
};

inline void readExact(HANDLE h, void* dst, size_t len) {
  uint8_t* p = static_cast<uint8_t*>(dst);
  size_t remaining = len;
  while (remaining > 0) {
    DWORD toRead = static_cast<DWORD>(std::min<size_t>(remaining, 0x40000000ULL));
    DWORD got = 0;
    if (!ReadFile(h, p, toRead, &got, nullptr) || got == 0) {
      throw std::runtime_error("FEF 파일이 손상되었거나 잘렸습니다.");
    }
    p += got;
    remaining -= got;
  }
}

inline void writeExact(HANDLE h, const void* src, size_t len) {
  const uint8_t* p = static_cast<const uint8_t*>(src);
  size_t remaining = len;
  while (remaining > 0) {
    DWORD toWrite = static_cast<DWORD>(std::min<size_t>(remaining, 0x40000000ULL));
    DWORD written = 0;
    if (!WriteFile(h, p, toWrite, &written, nullptr) || written != toWrite) {
      throw std::runtime_error("복호화 결과를 저장하지 못했습니다. 디스크 여유 공간을 확인하세요.");
    }
    p += written;
    remaining -= written;
  }
}

inline uint64_t fileTell(HANDLE h) {
  LARGE_INTEGER zero{};
  LARGE_INTEGER pos{};
  if (!SetFilePointerEx(h, zero, &pos, FILE_CURRENT)) {
    throw std::runtime_error("FEF 파일 위치를 읽지 못했습니다.");
  }
  return static_cast<uint64_t>(pos.QuadPart);
}

inline void fileSeek(HANDLE h, uint64_t offset) {
  LARGE_INTEGER pos{};
  pos.QuadPart = static_cast<LONGLONG>(offset);
  if (!SetFilePointerEx(h, pos, nullptr, FILE_BEGIN)) {
    throw std::runtime_error("FEF 파일 탐색에 실패했습니다.");
  }
}

inline void deriveKey1(const uint8_t iv1[16], const std::vector<uint8_t>& pwUtf16, uint8_t key1[32]) {
  AlgHandle shaAlg;
  if (BCryptOpenAlgorithmProvider(&shaAlg.h, BCRYPT_SHA256_ALGORITHM, nullptr, BCRYPT_HASH_REUSABLE_FLAG) != 0) {
    throw std::runtime_error("SHA-256 알고리즘을 초기화하지 못했습니다.");
  }
  HashHandle shaHash;
  if (BCryptCreateHash(shaAlg.h, &shaHash.h, nullptr, 0, nullptr, 0, BCRYPT_HASH_REUSABLE_FLAG) != 0) {
    throw std::runtime_error("SHA-256 해시 컨텍스트를 생성하지 못했습니다.");
  }
  std::memset(key1, 0, 32);
  std::memcpy(key1, iv1, 16);
  std::vector<uint8_t> block(32 + pwUtf16.size());
  if (!pwUtf16.empty()) {
    std::memcpy(block.data() + 32, pwUtf16.data(), pwUtf16.size());
  }
  for (int round = 0; round < 8192; ++round) {
    std::memcpy(block.data(), key1, 32);
    if (BCryptHashData(shaHash.h, block.data(), static_cast<ULONG>(block.size()), 0) != 0 ||
        BCryptFinishHash(shaHash.h, key1, 32, 0) != 0) {
      secureZero(block.data(), block.size());
      throw std::runtime_error("FEF 키 유도 중 오류가 발생했습니다.");
    }
  }
  secureZero(block.data(), block.size());
}

inline void hmacSha256Once(const uint8_t key[32], const uint8_t* data, size_t len, uint8_t out[32]) {
  AlgHandle alg;
  if (BCryptOpenAlgorithmProvider(&alg.h, BCRYPT_SHA256_ALGORITHM, nullptr, BCRYPT_ALG_HANDLE_HMAC_FLAG) != 0) {
    throw std::runtime_error("HMAC-SHA256 알고리즘을 초기화하지 못했습니다.");
  }
  HashHandle hash;
  if (BCryptCreateHash(alg.h, &hash.h, nullptr, 0, const_cast<PUCHAR>(key), 32, 0) != 0 ||
      BCryptHashData(hash.h, const_cast<PUCHAR>(data), static_cast<ULONG>(len), 0) != 0 ||
      BCryptFinishHash(hash.h, out, 32, 0) != 0) {
    throw std::runtime_error("HMAC-SHA256 계산에 실패했습니다.");
  }
}

inline void aes256CbcCrypt(const uint8_t key[32], const uint8_t iv[16],
                           const uint8_t* input, uint8_t* output, size_t len, bool encrypt) {
  AlgHandle alg;
  if (BCryptOpenAlgorithmProvider(&alg.h, BCRYPT_AES_ALGORITHM, nullptr, 0) != 0) {
    throw std::runtime_error("AES 알고리즘을 초기화하지 못했습니다.");
  }
  if (BCryptSetProperty(alg.h, BCRYPT_CHAINING_MODE,
                        reinterpret_cast<PUCHAR>(const_cast<wchar_t*>(BCRYPT_CHAIN_MODE_CBC)),
                        static_cast<ULONG>(sizeof(BCRYPT_CHAIN_MODE_CBC)), 0) != 0) {
    throw std::runtime_error("AES-CBC 모드를 설정하지 못했습니다.");
  }
  KeyHandle keyHandle;
  if (BCryptGenerateSymmetricKey(alg.h, &keyHandle.h, nullptr, 0, const_cast<PUCHAR>(key), 32, 0) != 0) {
    throw std::runtime_error("AES 키 생성에 실패했습니다.");
  }
  uint8_t ivCopy[16];
  std::memcpy(ivCopy, iv, 16);
  ULONG outLen = 0;
  NTSTATUS st = encrypt
      ? BCryptEncrypt(keyHandle.h, const_cast<PUCHAR>(input), static_cast<ULONG>(len),
                      nullptr, ivCopy, 16, output, static_cast<ULONG>(len), &outLen, 0)
      : BCryptDecrypt(keyHandle.h, const_cast<PUCHAR>(input), static_cast<ULONG>(len),
                      nullptr, ivCopy, 16, output, static_cast<ULONG>(len), &outLen, 0);
  secureZero(ivCopy, sizeof(ivCopy));
  if (st != 0 || outLen != len) {
    throw std::runtime_error(encrypt ? "AES-256 암호화에 실패했습니다." : "AES-256 복호화에 실패했습니다.");
  }
}

#elif defined(__APPLE__)

struct FdHandle {
  int fd = -1;
  ~FdHandle() { if (fd >= 0) ::close(fd); }
  void close() { if (fd >= 0) { ::close(fd); fd = -1; } }
};

inline void readExact(int fd, void* dst, size_t len) {
  uint8_t* p = static_cast<uint8_t*>(dst);
  size_t remaining = len;
  while (remaining > 0) {
    ssize_t got = ::read(fd, p, remaining);
    if (got <= 0) throw std::runtime_error("FEF 파일이 손상되었거나 잘렸습니다.");
    p += got;
    remaining -= static_cast<size_t>(got);
  }
}

inline void writeExact(int fd, const void* src, size_t len) {
  const uint8_t* p = static_cast<const uint8_t*>(src);
  size_t remaining = len;
  while (remaining > 0) {
    ssize_t written = ::write(fd, p, remaining);
    if (written <= 0) throw std::runtime_error("복호화 결과를 저장하지 못했습니다. 디스크 여유 공간을 확인하세요.");
    p += written;
    remaining -= static_cast<size_t>(written);
  }
}

inline uint64_t fileTell(int fd) {
  off_t pos = ::lseek(fd, 0, SEEK_CUR);
  if (pos < 0) throw std::runtime_error("FEF 파일 위치를 읽지 못했습니다.");
  return static_cast<uint64_t>(pos);
}

inline void fileSeek(int fd, uint64_t offset) {
  if (::lseek(fd, static_cast<off_t>(offset), SEEK_SET) < 0) {
    throw std::runtime_error("FEF 파일 탐색에 실패했습니다.");
  }
}

inline void deriveKey1(const uint8_t iv1[16], const std::vector<uint8_t>& pwUtf16, uint8_t key1[32]) {
  std::memset(key1, 0, 32);
  std::memcpy(key1, iv1, 16);
  std::vector<uint8_t> block(32 + pwUtf16.size());
  if (!pwUtf16.empty()) {
    std::memcpy(block.data() + 32, pwUtf16.data(), pwUtf16.size());
  }
  for (int round = 0; round < 8192; ++round) {
    std::memcpy(block.data(), key1, 32);
    CC_SHA256(block.data(), static_cast<CC_LONG>(block.size()), key1);
  }
  secureZero(block.data(), block.size());
}

inline void hmacSha256Once(const uint8_t key[32], const uint8_t* data, size_t len, uint8_t out[32]) {
  CCHmac(kCCHmacAlgSHA256, key, 32, data, len, out);
}

inline void aes256CbcCrypt(const uint8_t key[32], const uint8_t iv[16],
                           const uint8_t* input, uint8_t* output, size_t len, bool encrypt) {
  size_t outLen = 0;
  CCCryptorStatus st = CCCrypt(encrypt ? kCCEncrypt : kCCDecrypt, kCCAlgorithmAES, 0,
                               key, 32, iv, input, len, output, len, &outLen);
  if (st != kCCSuccess || outLen != len) {
    throw std::runtime_error(encrypt ? "AES-256 암호화에 실패했습니다." : "AES-256 복호화에 실패했습니다.");
  }
}

#endif

}  // namespace detail

// Checks if the file begins with the FocusOnCrypt FEF magic header ("FEF\x00").
inline bool isFefMagic(const std::filesystem::path& path) {
#ifdef _WIN32
  detail::FileHandle f;
  f.h = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                    nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
  if (f.h == INVALID_HANDLE_VALUE) return false;
  uint8_t hdr[4]{};
  DWORD got = 0;
  if (!ReadFile(f.h, hdr, 4, &got, nullptr) || got != 4) return false;
  return hdr[0] == 'F' && hdr[1] == 'E' && hdr[2] == 'F' && hdr[3] == 0;
#elif defined(__APPLE__)
  detail::FdHandle f;
  f.fd = ::open(path.c_str(), O_RDONLY);
  if (f.fd < 0) return false;
  uint8_t hdr[4]{};
  if (::read(f.fd, hdr, 4) != 4) return false;
  return hdr[0] == 'F' && hdr[1] == 'E' && hdr[2] == 'F' && hdr[3] == 0;
#else
  (void)path;
  return false;
#endif
}

// Decrypts a FocusOnCrypt FEF file (".fef" / ".eee") into an exclusive new output path.
// Restores the original modified timestamp from the "fef:mft" extension when present.
inline void decryptFile(const std::filesystem::path& inputPath,
                        const std::filesystem::path& outputPath,
                        const std::string& password,
                        const std::atomic<bool>& cancelled,
                        const std::function<void(int)>& onProgress) {
#if defined(_WIN32) || defined(__APPLE__)
  if (password.empty()) {
    throw std::runtime_error("비밀번호를 입력하세요.");
  }

#ifdef _WIN32
  detail::FileHandle inFile;
  inFile.h = CreateFileW(inputPath.c_str(), GENERIC_READ, FILE_SHARE_READ,
                         nullptr, OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
  if (inFile.h == INVALID_HANDLE_VALUE) {
    throw std::runtime_error("FEF 파일을 열 수 없습니다.");
  }
  LARGE_INTEGER sizeLi{};
  if (!GetFileSizeEx(inFile.h, &sizeLi) || sizeLi.QuadPart < 0) {
    throw std::runtime_error("FEF 파일 크기를 읽을 수 없습니다.");
  }
  const uint64_t totalSize = static_cast<uint64_t>(sizeLi.QuadPart);
  auto inHandle = inFile.h;
#else
  detail::FdHandle inFile;
  inFile.fd = ::open(inputPath.c_str(), O_RDONLY);
  if (inFile.fd < 0) {
    throw std::runtime_error("FEF 파일을 열 수 없습니다.");
  }
  struct stat st{};
  if (::fstat(inFile.fd, &st) != 0 || st.st_size < 0) {
    throw std::runtime_error("FEF 파일 크기를 읽을 수 없습니다.");
  }
  const uint64_t totalSize = static_cast<uint64_t>(st.st_size);
  auto inHandle = inFile.fd;
#endif

  // Minimum FEF file: 5 (header) + 2 (ext end) + 16 (IV1) + 48 (encKey) + 32 (HMAC1) + 1 (mod16) + 32 (HMAC2) = 136 bytes.
  if (totalSize < 136) {
    throw std::runtime_error("FEF 파일이 손상되었거나 지원하지 않는 형식입니다.");
  }

  uint8_t header[5]{};
  detail::readExact(inHandle, header, sizeof(header));
  if (header[0] != 'F' || header[1] != 'E' || header[2] != 'F') {
    throw std::runtime_error("FocusOnCrypt FEF 형식의 파일이 아닙니다.");
  }
  if (header[3] != 0) {
    throw std::runtime_error("지원하지 않는 FEF 파일 버전입니다.");
  }

  bool hasMft = false;
  uint64_t mftFileTime = 0;
  size_t totalExtBytes = 0;
  constexpr size_t kMaxExtBytes = 65536;
  while (true) {
    uint8_t lenBytes[2]{};
    detail::readExact(inHandle, lenBytes, 2);
    const uint16_t extLen = static_cast<uint16_t>((static_cast<uint16_t>(lenBytes[0]) << 8) | lenBytes[1]);
    if (extLen == 0) break;
    totalExtBytes += extLen;
    if (totalExtBytes > kMaxExtBytes) {
      throw std::runtime_error("FEF 확장 헤더 크기가 허용 범위를 초과했습니다.");
    }
    std::vector<uint8_t> ext(extLen);
    detail::readExact(inHandle, ext.data(), extLen);
    if (extLen == 16 && std::memcmp(ext.data(), "fef:mft\0", 8) == 0) {
      mftFileTime = 0;
      for (int i = 0; i < 8; ++i) {
        mftFileTime |= static_cast<uint64_t>(ext[8 + i]) << (i * 8);
      }
      hasMft = true;
    }
  }

  uint8_t iv1[16]{};
  uint8_t encKeyBlock[48]{};
  uint8_t expectedHmac1[32]{};
  detail::readExact(inHandle, iv1, sizeof(iv1));
  detail::readExact(inHandle, encKeyBlock, sizeof(encKeyBlock));
  detail::readExact(inHandle, expectedHmac1, sizeof(expectedHmac1));

  const uint64_t payloadStart = detail::fileTell(inHandle);
  if (totalSize < payloadStart + 33) {
    throw std::runtime_error("FEF 파일이 손상되었거나 잘렸습니다.");
  }
  const uint64_t cipherLen = totalSize - payloadStart - 33;
  if (cipherLen % 16 != 0) {
    throw std::runtime_error("FEF 암호문 블록 크기가 올바르지 않습니다.");
  }

  uint8_t key1[32]{};
  uint8_t actualHmac1[32]{};
  uint8_t iv2Key2[48]{};
  uint8_t iv2[16]{};
  uint8_t key2[32]{};

  auto wipeSecrets = [&]() {
    detail::secureZero(key1, sizeof(key1));
    detail::secureZero(actualHmac1, sizeof(actualHmac1));
    detail::secureZero(iv2Key2, sizeof(iv2Key2));
    detail::secureZero(iv2, sizeof(iv2));
    detail::secureZero(key2, sizeof(key2));
  };

  try {
    auto pwUtf16 = detail::utf8ToUtf16Le(password);
    detail::deriveKey1(iv1, pwUtf16, key1);
    detail::secureZero(pwUtf16.data(), pwUtf16.size());

    detail::hmacSha256Once(key1, encKeyBlock, sizeof(encKeyBlock), actualHmac1);
    if (!detail::constantTimeEqual(actualHmac1, expectedHmac1, 32)) {
      throw std::runtime_error("비밀번호가 올바르지 않거나 FEF 헤더가 손상되었습니다.");
    }

    detail::aes256CbcCrypt(key1, iv1, encKeyBlock, iv2Key2, sizeof(encKeyBlock), false);
    std::memcpy(iv2, iv2Key2, 16);
    std::memcpy(key2, iv2Key2 + 16, 32);

    // Read trailer (1-byte mod16 + 32-byte HMAC2)
    detail::fileSeek(inHandle, payloadStart + cipherLen);
    uint8_t trailer[33]{};
    detail::readExact(inHandle, trailer, sizeof(trailer));
    const uint8_t mod16 = trailer[0];
    const uint8_t* expectedHmac2 = trailer + 1;
    if (mod16 >= 16 || (cipherLen == 0 && mod16 != 0)) {
      throw std::runtime_error("FEF 파일 끝부분 메타데이터가 손상되었습니다.");
    }
    detail::fileSeek(inHandle, payloadStart);

    if (cancelled.load()) {
      throw std::runtime_error("Operation cancelled.");
    }

#ifdef _WIN32
    detail::FileHandle outFile;
    outFile.h = CreateFileW(outputPath.c_str(), GENERIC_WRITE, 0, nullptr,
                            CREATE_NEW, FILE_ATTRIBUTE_NORMAL | FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
    if (outFile.h == INVALID_HANDLE_VALUE) {
      throw std::runtime_error("출력 파일을 생성할 수 없습니다.");
    }

    detail::AlgHandle hmacAlg;
    detail::HashHandle hmacHash;
    if (BCryptOpenAlgorithmProvider(&hmacAlg.h, BCRYPT_SHA256_ALGORITHM, nullptr, BCRYPT_ALG_HANDLE_HMAC_FLAG) != 0 ||
        BCryptCreateHash(hmacAlg.h, &hmacHash.h, nullptr, 0, key2, 32, 0) != 0) {
      outFile.close();
      std::error_code ec;
      std::filesystem::remove(outputPath, ec);
      throw std::runtime_error("HMAC-SHA256 컨텍스트를 생성하지 못했습니다.");
    }

    detail::AlgHandle aesAlg;
    detail::KeyHandle aesKey;
    if (BCryptOpenAlgorithmProvider(&aesAlg.h, BCRYPT_AES_ALGORITHM, nullptr, 0) != 0 ||
        BCryptSetProperty(aesAlg.h, BCRYPT_CHAINING_MODE,
                          reinterpret_cast<PUCHAR>(const_cast<wchar_t*>(BCRYPT_CHAIN_MODE_CBC)),
                          static_cast<ULONG>(sizeof(BCRYPT_CHAIN_MODE_CBC)), 0) != 0 ||
        BCryptGenerateSymmetricKey(aesAlg.h, &aesKey.h, nullptr, 0, key2, 32, 0) != 0) {
      outFile.close();
      std::error_code ec;
      std::filesystem::remove(outputPath, ec);
      throw std::runtime_error("AES-256 복호화 키를 초기화하지 못했습니다.");
    }
#else
    detail::FdHandle outFile;
    outFile.fd = ::open(outputPath.c_str(), O_WRONLY | O_CREAT | O_EXCL, 0644);
    if (outFile.fd < 0) {
      throw std::runtime_error("출력 파일을 생성할 수 없습니다.");
    }

    CCHmacContext hmacCtx{};
    CCHmacInit(&hmacCtx, kCCHmacAlgSHA256, key2, 32);

    CCCryptorRef cryptor = nullptr;
    if (CCCryptorCreate(kCCDecrypt, kCCAlgorithmAES, 0, key2, 32, iv2, &cryptor) != kCCSuccess) {
      outFile.close();
      std::error_code ec;
      std::filesystem::remove(outputPath, ec);
      throw std::runtime_error("AES-256 복호화 컨텍스트를 초기화하지 못했습니다.");
    }
    struct CryptorGuard {
      CCCryptorRef ref;
      ~CryptorGuard() { if (ref) CCCryptorRelease(ref); }
    } cryptorGuard{cryptor};
#endif

    try {
      constexpr size_t kChunkSize = 256 * 1024;  // 256 KiB (multiple of 16)
      std::vector<uint8_t> buffer(kChunkSize);
      uint64_t remaining = cipherLen;
      int lastPercent = -1;
      if (onProgress) onProgress(0);

      while (remaining > 0) {
        if (cancelled.load()) {
          throw std::runtime_error("Operation cancelled.");
        }
        const size_t chunk = static_cast<size_t>(std::min<uint64_t>(remaining, kChunkSize));
        detail::readExact(inHandle, buffer.data(), chunk);
        remaining -= chunk;

#ifdef _WIN32
        if (BCryptHashData(hmacHash.h, buffer.data(), static_cast<ULONG>(chunk), 0) != 0) {
          throw std::runtime_error("FEF 무결성 해시 계산에 실패했습니다.");
        }
        ULONG outLen = 0;
        if (BCryptDecrypt(aesKey.h, buffer.data(), static_cast<ULONG>(chunk),
                          nullptr, iv2, 16, buffer.data(), static_cast<ULONG>(chunk), &outLen, 0) != 0 ||
            outLen != chunk) {
          throw std::runtime_error("FEF 데이터 복호화에 실패했습니다.");
        }
#else
        CCHmacUpdate(&hmacCtx, buffer.data(), chunk);
        size_t outLen = 0;
        if (CCCryptorUpdate(cryptor, buffer.data(), chunk, buffer.data(), chunk, &outLen) != kCCSuccess ||
            outLen != chunk) {
          throw std::runtime_error("FEF 데이터 복호화에 실패했습니다.");
        }
#endif

        size_t writeLen = chunk;
        if (remaining == 0 && mod16 != 0) {
          writeLen -= static_cast<size_t>(16 - mod16);
        }
        if (writeLen > 0) {
#ifdef _WIN32
          detail::writeExact(outFile.h, buffer.data(), writeLen);
#else
          detail::writeExact(outFile.fd, buffer.data(), writeLen);
#endif
        }

        if (onProgress && cipherLen > 0) {
          const int pct = static_cast<int>(std::min<uint64_t>(99, ((cipherLen - remaining) * 99) / cipherLen));
          if (pct != lastPercent) {
            lastPercent = pct;
            onProgress(pct);
          }
        }
      }

      uint8_t actualHmac2[32]{};
#ifdef _WIN32
      if (BCryptFinishHash(hmacHash.h, actualHmac2, 32, 0) != 0) {
        throw std::runtime_error("FEF 무결성 검증을 완료하지 못했습니다.");
      }
#else
      CCHmacFinal(&hmacCtx, actualHmac2);
#endif
      if (!detail::constantTimeEqual(actualHmac2, expectedHmac2, 32)) {
        throw std::runtime_error("FEF 파일 무결성 검사에 실패했습니다.");
      }

      if (hasMft && mftFileTime != 0) {
#ifdef _WIN32
        FILETIME ft{};
        ft.dwLowDateTime = static_cast<DWORD>(mftFileTime & 0xFFFFFFFFULL);
        ft.dwHighDateTime = static_cast<DWORD>(mftFileTime >> 32);
        SetFileTime(outFile.h, nullptr, nullptr, &ft);
#endif
      }
      outFile.close();

#ifdef __APPLE__
      if (hasMft && mftFileTime >= 116444736000000000ULL) {
        const uint64_t unix100ns = mftFileTime - 116444736000000000ULL;
        struct timeval tv[2]{};
        tv[0].tv_sec = static_cast<time_t>(unix100ns / 10000000ULL);
        tv[0].tv_usec = static_cast<suseconds_t>((unix100ns % 10000000ULL) / 10ULL);
        tv[1] = tv[0];
        ::utimes(outputPath.c_str(), tv);
      }
#endif

      if (onProgress) onProgress(100);
    } catch (...) {
      outFile.close();
      std::error_code ec;
      std::filesystem::remove(outputPath, ec);
      throw;
    }

    wipeSecrets();
  } catch (...) {
    wipeSecrets();
    throw;
  }
#else
  (void)inputPath;
  (void)outputPath;
  (void)password;
  (void)cancelled;
  (void)onProgress;
  throw std::runtime_error("이 플랫폼에서는 FEF 복호화를 지원하지 않습니다.");
#endif
}

// Helper for unit tests: creates a valid FocusOnCrypt 1.0 FEF file from plaintext bytes.
inline void encryptForTest(const std::filesystem::path& outputPath,
                           const std::vector<uint8_t>& plaintext,
                           const std::string& password,
                           uint64_t mftFileTime = 0) {
#if defined(_WIN32) || defined(__APPLE__)
  std::vector<uint8_t> out;
  // Header: "FEF", version 0, reserved 0
  out.insert(out.end(), {'F', 'E', 'F', 0x00, 0x00});
  auto appendExt = [&](const std::vector<uint8_t>& payload) {
    out.push_back(static_cast<uint8_t>((payload.size() >> 8) & 0xFF));
    out.push_back(static_cast<uint8_t>(payload.size() & 0xFF));
    out.insert(out.end(), payload.begin(), payload.end());
  };
  {
    const char tag[] = "CREATED_BY\0FocusOnCrypt 1.0";
    appendExt(std::vector<uint8_t>(tag, tag + sizeof(tag) - 1));
  }
  if (mftFileTime != 0) {
    std::vector<uint8_t> mft(16);
    std::memcpy(mft.data(), "fef:mft\0", 8);
    for (int i = 0; i < 8; ++i) {
      mft[8 + i] = static_cast<uint8_t>((mftFileTime >> (i * 8)) & 0xFF);
    }
    appendExt(mft);
  }
  out.push_back(0x00);
  out.push_back(0x00);

  uint8_t iv1[16];
  uint8_t iv2Key2[48];
  for (int i = 0; i < 16; ++i) iv1[i] = static_cast<uint8_t>(0xA1 + i);
  for (int i = 0; i < 48; ++i) iv2Key2[i] = static_cast<uint8_t>(0x30 + i);

  uint8_t key1[32]{};
  auto pwUtf16 = detail::utf8ToUtf16Le(password);
  detail::deriveKey1(iv1, pwUtf16, key1);

  uint8_t encKeyBlock[48]{};
  detail::aes256CbcCrypt(key1, iv1, iv2Key2, encKeyBlock, 48, true);
  uint8_t hmac1[32]{};
  detail::hmacSha256Once(key1, encKeyBlock, 48, hmac1);

  out.insert(out.end(), iv1, iv1 + 16);
  out.insert(out.end(), encKeyBlock, encKeyBlock + 48);
  out.insert(out.end(), hmac1, hmac1 + 32);

  const uint8_t* iv2 = iv2Key2;
  const uint8_t* key2 = iv2Key2 + 16;
  const uint8_t mod16 = static_cast<uint8_t>(plaintext.size() % 16);
  const size_t paddedLen = plaintext.empty() ? 0 : ((plaintext.size() + 15) / 16) * 16;
  std::vector<uint8_t> padded(paddedLen, 0);
  if (!plaintext.empty()) {
    std::memcpy(padded.data(), plaintext.data(), plaintext.size());
  }
  std::vector<uint8_t> ciphertext(paddedLen);
  if (paddedLen > 0) {
    detail::aes256CbcCrypt(key2, iv2, padded.data(), ciphertext.data(), paddedLen, true);
    out.insert(out.end(), ciphertext.begin(), ciphertext.end());
  }
  out.push_back(mod16);
  uint8_t hmac2[32]{};
  detail::hmacSha256Once(key2, ciphertext.data(), ciphertext.size(), hmac2);
  out.insert(out.end(), hmac2, hmac2 + 32);

#ifdef _WIN32
  detail::FileHandle f;
  f.h = CreateFileW(outputPath.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
  if (f.h == INVALID_HANDLE_VALUE) throw std::runtime_error("Cannot write test FEF file.");
  detail::writeExact(f.h, out.data(), out.size());
#else
  detail::FdHandle f;
  f.fd = ::open(outputPath.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0644);
  if (f.fd < 0) throw std::runtime_error("Cannot write test FEF file.");
  detail::writeExact(f.fd, out.data(), out.size());
#endif
#else
  (void)outputPath;
  (void)plaintext;
  (void)password;
  (void)mftFileTime;
  throw std::runtime_error("Unsupported platform.");
#endif
}

}  // namespace kz::fef
