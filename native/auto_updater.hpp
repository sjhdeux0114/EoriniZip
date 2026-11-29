#pragma once
#include <algorithm>
#include <cctype>
#include <cstdint>
#include <iomanip>
#include <map>
#include <optional>
#include <sstream>
#include <string>
#include <vector>

namespace kz::updater {

inline constexpr const char* kAppVersion = "0.5.11";
inline constexpr const wchar_t* kAppVersionW = L"0.5.11";
inline constexpr const char* kGithubOwner = "sjhdeux0114";
inline constexpr const char* kGithubRepo = "EoriniZip";

inline std::string toLowerAscii(std::string s) {
  std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) {
    return static_cast<char>(std::tolower(c));
  });
  return s;
}

inline std::string trimAscii(const std::string& s) {
  const auto first = s.find_first_not_of(" \t\r\n");
  if (first == std::string::npos) return {};
  const auto last = s.find_last_not_of(" \t\r\n");
  return s.substr(first, last - first + 1);
}

inline bool endsWithCaseInsensitive(const std::string& value, const std::string& suffix) {
  if (suffix.size() > value.size()) return false;
  return toLowerAscii(value.substr(value.size() - suffix.size())) == toLowerAscii(suffix);
}

inline bool containsCaseInsensitive(const std::string& value, const std::string& needle) {
  if (needle.empty()) return true;
  return toLowerAscii(value).find(toLowerAscii(needle)) != std::string::npos;
}

inline std::string normalizeVersion(const std::string& raw) {
  std::string s = trimAscii(raw);
  while (!s.empty() && (s.front() == 'v' || s.front() == 'V')) {
    s.erase(s.begin());
  }
  return s;
}

struct SemVer {
  uint64_t major = 0;
  uint64_t minor = 0;
  uint64_t patch = 0;
  uint64_t build = 0;
  std::string prerelease;
  bool valid = false;
};

inline SemVer parseSemVer(const std::string& raw) {
  SemVer v;
  const std::string norm = normalizeVersion(raw);
  if (norm.empty()) return v;

  size_t pos = 0;
  auto readPart = [&](uint64_t& out) -> bool {
    if (pos >= norm.size() || !std::isdigit(static_cast<unsigned char>(norm[pos]))) return false;
    uint64_t acc = 0;
    while (pos < norm.size() && std::isdigit(static_cast<unsigned char>(norm[pos]))) {
      const uint64_t digit = static_cast<uint64_t>(norm[pos] - '0');
      if (acc > (UINT64_MAX - digit) / 10) return false;
      acc = acc * 10 + digit;
      ++pos;
    }
    out = acc;
    return true;
  };

  if (!readPart(v.major)) return v;
  if (pos < norm.size() && norm[pos] == '.') {
    ++pos;
    if (!readPart(v.minor)) return v;
  }
  if (pos < norm.size() && norm[pos] == '.') {
    ++pos;
    if (!readPart(v.patch)) return v;
  }
  if (pos < norm.size() && norm[pos] == '.') {
    ++pos;
    if (!readPart(v.build)) return v;
  }
  if (pos < norm.size() && norm[pos] == '-') {
    ++pos;
    const size_t plus = norm.find('+', pos);
    v.prerelease = plus == std::string::npos ? norm.substr(pos) : norm.substr(pos, plus - pos);
    pos = plus == std::string::npos ? norm.size() : plus;
  }
  if (pos < norm.size() && norm[pos] == '+') {
    pos = norm.size();
  }
  if (pos != norm.size()) return v;

  v.valid = true;
  return v;
}

inline int compareVersions(const std::string& a, const std::string& b) {
  const SemVer pa = parseSemVer(a);
  const SemVer pb = parseSemVer(b);
  if (!pa.valid || !pb.valid) return 0;

  if (pa.major != pb.major) return pa.major > pb.major ? 1 : -1;
  if (pa.minor != pb.minor) return pa.minor > pb.minor ? 1 : -1;
  if (pa.patch != pb.patch) return pa.patch > pb.patch ? 1 : -1;
  if (pa.build != pb.build) return pa.build > pb.build ? 1 : -1;

  // Stable release > prerelease of same version.
  if (pa.prerelease.empty() && !pb.prerelease.empty()) return 1;
  if (!pa.prerelease.empty() && pb.prerelease.empty()) return -1;
  if (pa.prerelease == pb.prerelease) return 0;
  return pa.prerelease > pb.prerelease ? 1 : -1;
}

inline bool isNewerVersion(const std::string& latestTag, const std::string& currentVersion) {
  return compareVersions(latestTag, currentVersion) > 0;
}

// Minimal RFC-8259 JSON parser (no external dependencies).
struct JsonValue {
  enum class Type { Null, Bool, Number, String, Array, Object };
  Type type = Type::Null;
  bool boolValue = false;
  double numberValue = 0.0;
  uint64_t uintValue = 0;
  bool hasUint = false;
  std::string stringValue;
  std::vector<JsonValue> arrayValue;
  std::map<std::string, JsonValue> objectValue;

  bool isObject() const { return type == Type::Object; }
  bool isArray() const { return type == Type::Array; }
  bool isString() const { return type == Type::String; }
  bool isBool() const { return type == Type::Bool; }
  bool isNumber() const { return type == Type::Number; }

  const JsonValue* get(const std::string& key) const {
    if (type != Type::Object) return nullptr;
    const auto it = objectValue.find(key);
    return it == objectValue.end() ? nullptr : &it->second;
  }

  std::string getString(const std::string& key, const std::string& fallback = {}) const {
    const auto* v = get(key);
    return (v && v->isString()) ? v->stringValue : fallback;
  }

  bool getBool(const std::string& key, bool fallback = false) const {
    const auto* v = get(key);
    return (v && v->isBool()) ? v->boolValue : fallback;
  }

  uint64_t getUint64(const std::string& key, uint64_t fallback = 0) const {
    const auto* v = get(key);
    if (!v || !v->isNumber()) return fallback;
    if (v->hasUint) return v->uintValue;
    return v->numberValue >= 0.0 ? static_cast<uint64_t>(v->numberValue) : fallback;
  }
};

namespace detail {

inline void appendUtf8CodePoint(std::string& out, uint32_t cp) {
  if (cp <= 0x7F) {
    out.push_back(static_cast<char>(cp));
  } else if (cp <= 0x7FF) {
    out.push_back(static_cast<char>(0xC0 | ((cp >> 6) & 0x1F)));
    out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
  } else if (cp <= 0xFFFF) {
    out.push_back(static_cast<char>(0xE0 | ((cp >> 12) & 0x0F)));
    out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
    out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
  } else if (cp <= 0x10FFFF) {
    out.push_back(static_cast<char>(0xF0 | ((cp >> 18) & 0x07)));
    out.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F)));
    out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
    out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
  }
}

class JsonParser {
 public:
  explicit JsonParser(const std::string& text) : s_(text) {}

  std::optional<JsonValue> parse() {
    skipWs();
    auto val = parseValue(0);
    if (!val) return std::nullopt;
    skipWs();
    if (pos_ != s_.size()) return std::nullopt;
    return val;
  }

 private:
  void skipWs() {
    while (pos_ < s_.size() &&
           (s_[pos_] == ' ' || s_[pos_] == '\t' || s_[pos_] == '\r' || s_[pos_] == '\n')) {
      ++pos_;
    }
  }

  bool parseHex4(uint32_t& out) {
    if (pos_ + 4 > s_.size()) return false;
    uint32_t val = 0;
    for (int i = 0; i < 4; ++i) {
      const char c = s_[pos_++];
      val <<= 4;
      if (c >= '0' && c <= '9') val |= static_cast<uint32_t>(c - '0');
      else if (c >= 'a' && c <= 'f') val |= static_cast<uint32_t>(c - 'a' + 10);
      else if (c >= 'A' && c <= 'F') val |= static_cast<uint32_t>(c - 'A' + 10);
      else return false;
    }
    out = val;
    return true;
  }

  std::optional<std::string> parseString() {
    if (pos_ >= s_.size() || s_[pos_] != '"') return std::nullopt;
    ++pos_;
    std::string out;
    while (pos_ < s_.size()) {
      const char c = s_[pos_++];
      if (c == '"') return out;
      if (static_cast<unsigned char>(c) < 0x20) return std::nullopt;
      if (c == '\\') {
        if (pos_ >= s_.size()) return std::nullopt;
        const char esc = s_[pos_++];
        switch (esc) {
          case '"': out.push_back('"'); break;
          case '\\': out.push_back('\\'); break;
          case '/': out.push_back('/'); break;
          case 'b': out.push_back('\b'); break;
          case 'f': out.push_back('\f'); break;
          case 'n': out.push_back('\n'); break;
          case 'r': out.push_back('\r'); break;
          case 't': out.push_back('\t'); break;
          case 'u': {
            uint32_t code = 0;
            if (!parseHex4(code)) return std::nullopt;
            if (code >= 0xD800 && code <= 0xDBFF) {
              if (pos_ + 2 <= s_.size() && s_[pos_] == '\\' && s_[pos_ + 1] == 'u') {
                pos_ += 2;
                uint32_t low = 0;
                if (!parseHex4(low) || low < 0xDC00 || low > 0xDFFF) return std::nullopt;
                code = 0x10000u + (((code - 0xD800u) << 10) | (low - 0xDC00u));
              }
            }
            appendUtf8CodePoint(out, code);
            break;
          }
          default:
            return std::nullopt;
        }
      } else {
        out.push_back(c);
      }
    }
    return std::nullopt;
  }

  std::optional<JsonValue> parseNumber() {
    const size_t start = pos_;
    bool negative = false;
    if (pos_ < s_.size() && s_[pos_] == '-') {
      negative = true;
      ++pos_;
    }
    if (pos_ >= s_.size() || !std::isdigit(static_cast<unsigned char>(s_[pos_]))) return std::nullopt;
    if (s_[pos_] == '0') {
      ++pos_;
    } else {
      while (pos_ < s_.size() && std::isdigit(static_cast<unsigned char>(s_[pos_]))) ++pos_;
    }
    bool isFloat = false;
    if (pos_ < s_.size() && s_[pos_] == '.') {
      isFloat = true;
      ++pos_;
      if (pos_ >= s_.size() || !std::isdigit(static_cast<unsigned char>(s_[pos_]))) return std::nullopt;
      while (pos_ < s_.size() && std::isdigit(static_cast<unsigned char>(s_[pos_]))) ++pos_;
    }
    if (pos_ < s_.size() && (s_[pos_] == 'e' || s_[pos_] == 'E')) {
      isFloat = true;
      ++pos_;
      if (pos_ < s_.size() && (s_[pos_] == '+' || s_[pos_] == '-')) ++pos_;
      if (pos_ >= s_.size() || !std::isdigit(static_cast<unsigned char>(s_[pos_]))) return std::nullopt;
      while (pos_ < s_.size() && std::isdigit(static_cast<unsigned char>(s_[pos_]))) ++pos_;
    }

    const std::string token = s_.substr(start, pos_ - start);
    JsonValue val;
    val.type = JsonValue::Type::Number;
    try {
      val.numberValue = std::stod(token);
      if (!negative && !isFloat) {
        val.uintValue = std::stoull(token);
        val.hasUint = true;
      }
    } catch (...) {
      return std::nullopt;
    }
    return val;
  }

  std::optional<JsonValue> parseValue(int depth) {
    if (depth > 64) return std::nullopt;
    skipWs();
    if (pos_ >= s_.size()) return std::nullopt;

    const char c = s_[pos_];
    if (c == '"') {
      auto str = parseString();
      if (!str) return std::nullopt;
      JsonValue v;
      v.type = JsonValue::Type::String;
      v.stringValue = std::move(*str);
      return v;
    }
    if (c == '{') {
      ++pos_;
      JsonValue obj;
      obj.type = JsonValue::Type::Object;
      skipWs();
      if (pos_ < s_.size() && s_[pos_] == '}') {
        ++pos_;
        return obj;
      }
      while (true) {
        skipWs();
        auto key = parseString();
        if (!key) return std::nullopt;
        skipWs();
        if (pos_ >= s_.size() || s_[pos_] != ':') return std::nullopt;
        ++pos_;
        auto val = parseValue(depth + 1);
        if (!val) return std::nullopt;
        obj.objectValue[std::move(*key)] = std::move(*val);
        skipWs();
        if (pos_ >= s_.size()) return std::nullopt;
        if (s_[pos_] == '}') {
          ++pos_;
          return obj;
        }
        if (s_[pos_] != ',') return std::nullopt;
        ++pos_;
      }
    }
    if (c == '[') {
      ++pos_;
      JsonValue arr;
      arr.type = JsonValue::Type::Array;
      skipWs();
      if (pos_ < s_.size() && s_[pos_] == ']') {
        ++pos_;
        return arr;
      }
      while (true) {
        auto val = parseValue(depth + 1);
        if (!val) return std::nullopt;
        arr.arrayValue.push_back(std::move(*val));
        skipWs();
        if (pos_ >= s_.size()) return std::nullopt;
        if (s_[pos_] == ']') {
          ++pos_;
          return arr;
        }
        if (s_[pos_] != ',') return std::nullopt;
        ++pos_;
      }
    }
    if (s_.compare(pos_, 4, "true") == 0) {
      pos_ += 4;
      JsonValue v;
      v.type = JsonValue::Type::Bool;
      v.boolValue = true;
      return v;
    }
    if (s_.compare(pos_, 5, "false") == 0) {
      pos_ += 5;
      JsonValue v;
      v.type = JsonValue::Type::Bool;
      v.boolValue = false;
      return v;
    }
    if (s_.compare(pos_, 4, "null") == 0) {
      pos_ += 4;
      JsonValue v;
      v.type = JsonValue::Type::Null;
      return v;
    }
    if (c == '-' || std::isdigit(static_cast<unsigned char>(c))) {
      return parseNumber();
    }
    return std::nullopt;
  }

  const std::string& s_;
  size_t pos_ = 0;
};

}  // namespace detail

inline std::optional<JsonValue> parseJson(const std::string& text) {
  detail::JsonParser parser(text);
  return parser.parse();
}

struct ReleaseAsset {
  std::string name;
  std::string downloadUrl;
  uint64_t size = 0;
};

struct ReleaseInfo {
  std::string tagName;
  std::string version;
  std::string name;
  std::string htmlUrl;
  std::string body;
  bool draft = false;
  bool prerelease = false;
  std::vector<ReleaseAsset> assets;
};

inline std::optional<ReleaseInfo> extractReleaseFromObject(const JsonValue& obj) {
  if (!obj.isObject()) return std::nullopt;
  ReleaseInfo info;
  info.tagName = obj.getString("tag_name");
  info.version = normalizeVersion(info.tagName);
  info.name = obj.getString("name");
  info.htmlUrl = obj.getString("html_url");
  info.body = obj.getString("body");
  info.draft = obj.getBool("draft", false);
  info.prerelease = obj.getBool("prerelease", false);

  if (info.tagName.empty() || !parseSemVer(info.version).valid) return std::nullopt;

  if (const auto* assets = obj.get("assets"); assets && assets->isArray()) {
    for (const auto& item : assets->arrayValue) {
      if (!item.isObject()) continue;
      ReleaseAsset asset;
      asset.name = item.getString("name");
      asset.downloadUrl = item.getString("browser_download_url");
      asset.size = item.getUint64("size", 0);
      if (!asset.name.empty() && !asset.downloadUrl.empty()) {
        info.assets.push_back(std::move(asset));
      }
    }
  }
  return info;
}

inline std::optional<ReleaseInfo> parseLatestReleaseJson(const std::string& jsonText) {
  auto root = parseJson(jsonText);
  if (!root) return std::nullopt;

  if (root->isObject()) {
    auto rel = extractReleaseFromObject(*root);
    if (rel && !rel->draft && !rel->prerelease) return rel;
    return std::nullopt;
  }

  if (root->isArray()) {
    for (const auto& item : root->arrayValue) {
      auto rel = extractReleaseFromObject(item);
      if (rel && !rel->draft && !rel->prerelease) return rel;
    }
  }
  return std::nullopt;
}

inline bool isAllowedDownloadUrl(const std::string& url,
                                 const std::string& owner = kGithubOwner,
                                 const std::string& repo = kGithubRepo) {
  const std::string prefix = "https://github.com/" + owner + "/" + repo + "/releases/download/";
  if (url.size() <= prefix.size()) return false;
  return toLowerAscii(url.substr(0, prefix.size())) == toLowerAscii(prefix);
}

inline std::optional<ReleaseAsset> selectWindowsReleaseAsset(
    const std::vector<ReleaseAsset>& assets,
    bool isPortable,
    const std::string& owner = kGithubOwner,
    const std::string& repo = kGithubRepo) {
  std::vector<ReleaseAsset> valid;
  for (const auto& a : assets) {
    if (a.name.empty() || !isAllowedDownloadUrl(a.downloadUrl, owner, repo)) continue;
    if (endsWithCaseInsensitive(a.name, ".blockmap")) continue;
    valid.push_back(a);
  }
  if (valid.empty()) return std::nullopt;

  auto findFirst = [&](auto pred) -> std::optional<ReleaseAsset> {
    for (const auto& a : valid) {
      if (pred(a)) return a;
    }
    return std::nullopt;
  };

  if (isPortable) {
    if (auto a = findFirst([](const ReleaseAsset& x) {
          return endsWithCaseInsensitive(x.name, "windows-x64-portable.zip");
        })) {
      return a;
    }
    if (auto a = findFirst([](const ReleaseAsset& x) {
          return endsWithCaseInsensitive(x.name, ".zip") && containsCaseInsensitive(x.name, "portable");
        })) {
      return a;
    }
    if (auto a = findFirst([](const ReleaseAsset& x) {
          return endsWithCaseInsensitive(x.name, "windows-x64-setup.exe");
        })) {
      return a;
    }
    if (auto a = findFirst([](const ReleaseAsset& x) {
          return endsWithCaseInsensitive(x.name, "setup.exe");
        })) {
      return a;
    }
    return findFirst([](const ReleaseAsset& x) { return endsWithCaseInsensitive(x.name, ".exe"); });
  }

  if (auto a = findFirst([](const ReleaseAsset& x) {
        return endsWithCaseInsensitive(x.name, "windows-x64-setup.exe");
      })) {
    return a;
  }
  if (auto a = findFirst([](const ReleaseAsset& x) {
        return endsWithCaseInsensitive(x.name, "setup.exe");
      })) {
    return a;
  }
  if (auto a = findFirst([](const ReleaseAsset& x) {
        return endsWithCaseInsensitive(x.name, ".exe") && !containsCaseInsensitive(x.name, "portable");
      })) {
    return a;
  }
  return findFirst([](const ReleaseAsset& x) { return endsWithCaseInsensitive(x.name, ".exe"); });
}

inline std::optional<ReleaseAsset> selectMacReleaseAsset(
    const std::vector<ReleaseAsset>& assets,
    const std::string& arch,
    const std::string& owner = kGithubOwner,
    const std::string& repo = kGithubRepo) {
  std::vector<ReleaseAsset> macZips;
  for (const auto& a : assets) {
    if (a.name.empty() || !isAllowedDownloadUrl(a.downloadUrl, owner, repo)) continue;
    if (endsWithCaseInsensitive(a.name, ".zip") &&
        (containsCaseInsensitive(a.name, "mac") || containsCaseInsensitive(a.name, "darwin"))) {
      macZips.push_back(a);
    }
  }
  if (macZips.empty()) return std::nullopt;

  const std::string lowerArch = toLowerAscii(arch);
  const bool isArm = (lowerArch == "arm64" || lowerArch == "aarch64");
  for (const auto& a : macZips) {
    if (isArm && endsWithCaseInsensitive(a.name, "macos-arm64.zip")) return a;
    if (!isArm && (endsWithCaseInsensitive(a.name, "macos-x86_64.zip") ||
                   endsWithCaseInsensitive(a.name, "macos-x64.zip"))) {
      return a;
    }
  }
  for (const auto& a : macZips) {
    if (isArm && containsCaseInsensitive(a.name, "arm64")) return a;
    if (!isArm && (containsCaseInsensitive(a.name, "x86_64") || containsCaseInsensitive(a.name, "x64"))) {
      return a;
    }
  }
  return macZips.front();
}

inline std::optional<ReleaseAsset> selectChecksumsAsset(
    const std::vector<ReleaseAsset>& assets,
    const std::string& owner = kGithubOwner,
    const std::string& repo = kGithubRepo) {
  std::optional<ReleaseAsset> fallback;
  for (const auto& a : assets) {
    if (!isAllowedDownloadUrl(a.downloadUrl, owner, repo)) continue;
    if (!containsCaseInsensitive(a.name, "sha256sums") || !endsWithCaseInsensitive(a.name, ".txt")) {
      continue;
    }
    if (!containsCaseInsensitive(a.name, "macos")) return a;
    if (!fallback) fallback = a;
  }
  return fallback;
}

inline std::optional<std::string> findExpectedSha256(const std::string& checksumsText,
                                                     const std::string& assetName) {
  const std::string target = toLowerAscii(assetName);
  std::istringstream stream(checksumsText);
  std::string line;
  while (std::getline(stream, line)) {
    line = trimAscii(line);
    if (line.size() < 66) continue;
    std::string hash = line.substr(0, 64);
    bool validHex = true;
    for (char& c : hash) {
      if (!std::isxdigit(static_cast<unsigned char>(c))) {
        validHex = false;
        break;
      }
      c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    if (!validHex) continue;
    if (line[64] != ' ' && line[64] != '\t') continue;
    std::string file = trimAscii(line.substr(65));
    if (!file.empty() && file.front() == '*') file.erase(file.begin());
    if (toLowerAscii(file) == target) return hash;
  }
  return std::nullopt;
}

inline std::string formatBytes(uint64_t bytes) {
  std::ostringstream oss;
  oss << std::fixed;
  if (bytes >= 1024ULL * 1024ULL * 1024ULL) {
    oss << std::setprecision(2) << (static_cast<double>(bytes) / (1024.0 * 1024.0 * 1024.0)) << " GB";
  } else if (bytes >= 1024ULL * 1024ULL) {
    oss << std::setprecision(1) << (static_cast<double>(bytes) / (1024.0 * 1024.0)) << " MB";
  } else if (bytes >= 1024ULL) {
    oss << std::setprecision(0) << (static_cast<double>(bytes) / 1024.0) << " KB";
  } else {
    oss << bytes << " B";
  }
  return oss.str();
}

inline std::string formatReleaseNotesPreview(const std::string& body,
                                             size_t maxLines = 6,
                                             size_t maxChars = 320) {
  if (body.empty()) return {};
  std::istringstream stream(body);
  std::string line;
  std::vector<std::string> lines;
  while (std::getline(stream, line) && lines.size() < maxLines) {
    line = trimAscii(line);
    if (line.empty()) continue;
    // Strip leading markdown heading '#'
    size_t idx = 0;
    while (idx < line.size() && line[idx] == '#') ++idx;
    if (idx > 0 && idx < line.size() && line[idx] == ' ') {
      line = trimAscii(line.substr(idx + 1));
    }
    // Strip markdown bold '**' and backticks '`'
    std::string cleaned;
    cleaned.reserve(line.size());
    for (size_t i = 0; i < line.size(); ++i) {
      if (line[i] == '`') continue;
      if (line[i] == '*' && i + 1 < line.size() && line[i + 1] == '*') {
        ++i;
        continue;
      }
      cleaned.push_back(line[i]);
    }
    cleaned = trimAscii(cleaned);
    if (!cleaned.empty()) lines.push_back(std::move(cleaned));
  }

  std::string result;
  for (size_t i = 0; i < lines.size(); ++i) {
    if (i > 0) result.push_back('\n');
    result += lines[i];
  }
  if (result.size() > maxChars) {
    // Truncate cleanly on UTF-8 boundary
    size_t cut = maxChars;
    while (cut > 0 && (static_cast<unsigned char>(result[cut]) & 0xC0) == 0x80) {
      --cut;
    }
    result.resize(cut);
    result = trimAscii(result);
    result += "...";
  }
  return result;
}

}  // namespace kz::updater
