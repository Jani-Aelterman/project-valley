// Native C++20 portable self-updater for Project Valley.
// Checks GitHub Releases API (api.github.com) via WinHTTP, verifies asset size and SHA-256
// digest via Windows CNG (BCrypt), extracts ProjectValley.exe from a release .zip using
// Windows' built-in tar.exe inside a Job Object (or accepts a direct .exe asset), verifies
// the embedded VERSIONINFO matches the release tag, and performs an atomic in-place swap
// (running exe -> .old, new exe -> running path) followed by a seamless restart.
#pragma once
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <windowsx.h>
#include <shellapi.h>
#include <winhttp.h>
#include <bcrypt.h>
#include <algorithm>
#include <atomic>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <string>
#include <vector>
#include "vetro.h"
#include "testi.h"

namespace updater {

inline constexpr const wchar_t* GITHUB_REPO_API = L"/repos/Jani-Aelterman/project-valley/releases/latest";
inline constexpr const char* GITHUB_DOWNLOAD_PREFIX = "https://github.com/Jani-Aelterman/project-valley/releases/download/";
inline constexpr const char* GITHUB_REPO_URL_PREFIX = "https://github.com/Jani-Aelterman/project-valley/";
inline constexpr const wchar_t* GITHUB_RELEASES_FALLBACK = L"https://github.com/Jani-Aelterman/project-valley/releases/latest";
inline constexpr const wchar_t* EXPECTED_EXE_NAME = L"ProjectValley.exe";

struct ReleaseInfo {
    std::wstring version;          // e.g. "1.0.1"
    std::wstring pageUrl;          // GitHub release page URL
    std::string assetUrl;          // Direct download URL (restricted to GITHUB_DOWNLOAD_PREFIX)
    bool isZip = true;             // true for .zip archive, false for standalone .exe
    unsigned long long assetSize = 0;
    std::string sha256;            // 64 lowercase hex characters
};

enum CheckResult {
    CHECK_UP_TO_DATE = 0,
    CHECK_AVAILABLE = 1,
    CHECK_ERROR = 2
};

namespace detail {

inline std::atomic<bool>& stopFlag() {
    static std::atomic<bool> flag{false};
    return flag;
}

inline std::wstring utf8ToWide(const std::string& s) {
    if (s.empty()) return L"";
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0);
    std::wstring out(n > 0 ? n : 0, L'\0');
    if (n > 0) MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), out.data(), n);
    return out;
}

inline std::wstring tr(const wchar_t* nl, const wchar_t* en) {
    return (testi::attuale() == testi::NEDERLANDS) ? nl : en;
}

inline std::vector<unsigned> parseVersion(std::wstring s) {
    std::vector<unsigned> parts;
    if (!s.empty() && (s[0] == L'v' || s[0] == L'V')) s.erase(0, 1);
    unsigned val = 0;
    bool hasDigit = false;
    for (wchar_t c : s) {
        if (c >= L'0' && c <= L'9') {
            val = val * 10 + (unsigned)(c - L'0');
            hasDigit = true;
            if (val > 100000) return {};
        } else if (c == L'.' && hasDigit) {
            parts.push_back(val);
            val = 0;
            hasDigit = false;
        } else {
            return {};
        }
    }
    if (!hasDigit) return {};
    parts.push_back(val);
    return (parts.size() >= 2 && parts.size() <= 4) ? parts : std::vector<unsigned>{};
}

inline bool isNewerVersion(const std::wstring& candidate, const std::wstring& current) {
    auto a = parseVersion(candidate);
    auto b = parseVersion(current);
    if (a.empty() || b.empty()) return false;
    a.resize(4, 0);
    b.resize(4, 0);
    return a > b;
}

inline bool versionsEqual(const std::wstring& lhs, const std::wstring& rhs) {
    auto a = parseVersion(lhs);
    auto b = parseVersion(rhs);
    if (a.empty() || b.empty()) return false;
    a.resize(4, 0);
    b.resize(4, 0);
    return a == b;
}

// ---- Minimal structural JSON parser ----
constexpr size_t JSON_NPOS = std::string::npos;

inline size_t skipWs(const std::string& j, size_t p) {
    while (p < j.size() && (j[p] == ' ' || j[p] == '\n' || j[p] == '\r' || j[p] == '\t')) p++;
    return p;
}

inline size_t skipString(const std::string& j, size_t p) {
    for (p++; p < j.size(); p++) {
        if (j[p] == '\\') p++;
        else if (j[p] == '"') return p + 1;
    }
    return JSON_NPOS;
}

inline size_t skipValue(const std::string& j, size_t p) {
    p = skipWs(j, p);
    if (p >= j.size()) return JSON_NPOS;
    if (j[p] == '"') return skipString(j, p);
    if (j[p] == '{' || j[p] == '[') {
        int depth = 0;
        for (; p < j.size(); p++) {
            const char c = j[p];
            if (c == '"') {
                p = skipString(j, p);
                if (p == JSON_NPOS) return JSON_NPOS;
                p--;
            } else if (c == '{' || c == '[') {
                if (++depth > 64) return JSON_NPOS;
            } else if (c == '}' || c == ']') {
                if (--depth == 0) return p + 1;
            }
        }
        return JSON_NPOS;
    }
    while (p < j.size() && j[p] != ',' && j[p] != '}' && j[p] != ']') p++;
    return p < j.size() ? p : JSON_NPOS;
}

inline size_t findField(const std::string& j, size_t objPos, const char* key) {
    if (objPos >= j.size() || j[objPos] != '{') return JSON_NPOS;
    size_t p = objPos + 1;
    const size_t keyLen = std::strlen(key);
    for (int iter = 0; iter < 4096; iter++) {
        p = skipWs(j, p);
        if (p >= j.size() || j[p] != '"') return JSON_NPOS;
        const size_t q = skipString(j, p);
        if (q == JSON_NPOS) return JSON_NPOS;
        const bool match = (q - p - 2 == keyLen) && (j.compare(p + 1, keyLen, key) == 0);
        p = skipWs(j, q);
        if (p >= j.size() || j[p] != ':') return JSON_NPOS;
        p = skipWs(j, p + 1);
        if (match) return p;
        p = skipValue(j, p);
        if (p == JSON_NPOS) return JSON_NPOS;
        p = skipWs(j, p);
        if (p < j.size() && j[p] == ',') { p++; continue; }
        return JSON_NPOS;
    }
    return JSON_NPOS;
}

inline bool readString(const std::string& j, size_t p, std::string& out) {
    out.clear();
    if (p == JSON_NPOS) return false;
    p = skipWs(j, p);
    if (p >= j.size() || j[p] != '"') return false;
    for (p++; p < j.size() && out.size() < 65536; p++) {
        const char c = j[p];
        if (c == '"') return true;
        if (c != '\\') { out += c; continue; }
        if (++p >= j.size()) return false;
        switch (j[p]) {
            case 'n': out += '\n'; break;
            case 'r': break;
            case 't': out += ' '; break;
            case 'u': {
                if (p + 4 >= j.size()) return false;
                const unsigned u = (unsigned)std::strtoul(j.substr(p + 1, 4).c_str(), nullptr, 16);
                p += 4;
                if (u < 0x80) out += (char)u;
                else if (u < 0x800) {
                    out += (char)(0xC0 | (u >> 6));
                    out += (char)(0x80 | (u & 0x3F));
                } else {
                    out += (char)(0xE0 | (u >> 12));
                    out += (char)(0x80 | ((u >> 6) & 0x3F));
                    out += (char)(0x80 | (u & 0x3F));
                }
                break;
            }
            default: out += j[p]; break;
        }
    }
    return false;
}

// ---- WinHTTP HTTPS client ----
struct HttpClient {
    HINTERNET session = nullptr;
    HINTERNET connect = nullptr;
    HINTERNET request = nullptr;
    DWORD lastStatus = 0;

    ~HttpClient() {
        if (request) WinHttpCloseHandle(request);
        if (connect) WinHttpCloseHandle(connect);
        if (session) WinHttpCloseHandle(session);
    }

    bool open(const std::wstring& host, const std::wstring& path, const wchar_t* acceptHeader) {
        session = WinHttpOpen(L"ProjectValley", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, nullptr, nullptr, 0);
        if (!session) return false;
        WinHttpSetTimeouts(session, 8000, 8000, 15000, 30000);
        connect = WinHttpConnect(session, host.c_str(), INTERNET_DEFAULT_HTTPS_PORT, 0);
        request = connect ? WinHttpOpenRequest(connect, L"GET", path.c_str(), nullptr,
                                               WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES,
                                               WINHTTP_FLAG_SECURE) : nullptr;
        if (!request || stopFlag()) return false;
        std::wstring hdr = L"Accept: ";
        hdr += acceptHeader;
        DWORD status = 0, sz = sizeof(status);
        if (!WinHttpSendRequest(request, hdr.c_str(), (DWORD)-1L, nullptr, 0, 0, 0) ||
            !WinHttpReceiveResponse(request, nullptr) ||
            !WinHttpQueryHeaders(request, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                                 WINHTTP_HEADER_NAME_BY_INDEX, &status, &sz, WINHTTP_NO_HEADER_INDEX)) {
            return false;
        }
        lastStatus = status;
        return status == 200;
    }

    bool readAll(std::string& out, size_t maxBytes, const std::function<bool(size_t)>& onProgress = nullptr) {
        DWORD avail = 0;
        while (WinHttpQueryDataAvailable(request, &avail) && avail > 0) {
            if (stopFlag() || out.size() + avail > maxBytes) return false;
            const size_t prev = out.size();
            out.resize(prev + avail);
            DWORD read = 0;
            if (!WinHttpReadData(request, out.data() + prev, avail, &read) || !read) {
                out.resize(prev);
                return false;
            }
            out.resize(prev + read);
            if (onProgress && !onProgress(out.size())) return false;
        }
        return true;
    }
};

inline bool writeFileExact(const std::wstring& path, const std::string& data) {
    HANDLE f = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE) return false;
    DWORD written = 0;
    const bool ok = WriteFile(f, data.data(), (DWORD)data.size(), &written, nullptr) &&
                    written == data.size() && FlushFileBuffers(f);
    CloseHandle(f);
    if (!ok) DeleteFileW(path.c_str());
    return ok;
}

// Run Windows' built-in tar.exe inside a kill-on-close Job Object so it never outlives Project Valley.
inline bool runTar(const std::wstring& args, std::string& stdoutOut, DWORD timeoutMs, size_t maxBytes = 64u << 20) {
    stdoutOut.clear();
    wchar_t sysDir[MAX_PATH] = L"";
    GetSystemDirectoryW(sysDir, MAX_PATH);
    std::wstring tarExe = std::wstring(sysDir) + L"\\tar.exe";
    if (GetFileAttributesW(tarExe.c_str()) == INVALID_FILE_ATTRIBUTES) return false;

    SECURITY_ATTRIBUTES sa{sizeof(sa), nullptr, TRUE};
    HANDLE hRead = nullptr, hWrite = nullptr;
    if (!CreatePipe(&hRead, &hWrite, &sa, 0)) return false;
    SetHandleInformation(hRead, HANDLE_FLAG_INHERIT, 0);
    HANDLE hNull = CreateFileW(L"NUL", GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa, OPEN_EXISTING, 0, nullptr);

    STARTUPINFOEXW six{};
    six.StartupInfo.cb = sizeof(six);
    six.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
    six.StartupInfo.hStdOutput = hWrite;
    six.StartupInfo.hStdError = (hNull != INVALID_HANDLE_VALUE) ? hNull : nullptr;
    six.StartupInfo.hStdInput = nullptr;

    HANDLE job = CreateJobObjectW(nullptr, nullptr);
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION jli{};
    jli.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    SIZE_T attrSize = 0;
    InitializeProcThreadAttributeList(nullptr, 1, 0, &attrSize);
    std::vector<BYTE> attrBuf(attrSize);
    auto attrList = (LPPROC_THREAD_ATTRIBUTE_LIST)attrBuf.data();
    const bool jobReady = job &&
                          SetInformationJobObject(job, JobObjectExtendedLimitInformation, &jli, sizeof(jli)) &&
                          attrSize &&
                          InitializeProcThreadAttributeList(attrList, 1, 0, &attrSize) &&
                          UpdateProcThreadAttribute(attrList, 0, PROC_THREAD_ATTRIBUTE_JOB_LIST, &job, sizeof(job), nullptr, nullptr);
    six.lpAttributeList = attrList;

    std::wstring cmd = L"\"" + tarExe + L"\" " + args;
    PROCESS_INFORMATION pi{};
    const BOOL started = jobReady && CreateProcessW(tarExe.c_str(), cmd.data(), nullptr, nullptr, TRUE,
                                                    CREATE_NO_WINDOW | EXTENDED_STARTUPINFO_PRESENT,
                                                    nullptr, nullptr, &six.StartupInfo, &pi);
    if (attrSize && jobReady) DeleteProcThreadAttributeList(attrList);
    CloseHandle(hWrite);
    if (hNull != INVALID_HANDLE_VALUE) CloseHandle(hNull);
    if (!started) {
        CloseHandle(hRead);
        if (job) CloseHandle(job);
        return false;
    }

    const ULONGLONG t0 = GetTickCount64();
    bool finished = false, overflow = false;
    for (;;) {
        DWORD avail = 0;
        while (PeekNamedPipe(hRead, nullptr, 0, nullptr, &avail, nullptr) && avail > 0) {
            char buf[16384];
            DWORD got = 0;
            if (!ReadFile(hRead, buf, std::min<DWORD>(avail, sizeof(buf)), &got, nullptr) || !got) break;
            if (stdoutOut.size() + got > maxBytes) { overflow = true; break; }
            stdoutOut.append(buf, got);
        }
        if (overflow) { TerminateProcess(pi.hProcess, 1); WaitForSingleObject(pi.hProcess, 2000); break; }
        if (finished) break;
        if (WaitForSingleObject(pi.hProcess, 20) == WAIT_OBJECT_0) { finished = true; continue; }
        if (stopFlag() || GetTickCount64() - t0 > timeoutMs) {
            TerminateProcess(pi.hProcess, 1);
            WaitForSingleObject(pi.hProcess, 2000);
            break;
        }
    }
    DWORD exitCode = 1;
    GetExitCodeProcess(pi.hProcess, &exitCode);
    CloseHandle(pi.hProcess);
    CloseHandle(pi.hThread);
    CloseHandle(hRead);
    if (job) CloseHandle(job);
    return finished && !overflow && exitCode == 0;
}

inline bool isSafeArchiveEntry(const std::string& entry) {
    if (entry.empty()) return false;
    for (unsigned char c : entry) {
        if (c < 32) return false;
    }
    std::string seg;
    for (size_t i = 0; i <= entry.size(); i++) {
        char c = (i < entry.size()) ? entry[i] : '/';
        if (c == '/' || c == '\\') {
            if (seg == "..") return false;
            seg.clear();
        } else {
            seg += c;
        }
    }
    return true;
}

inline bool extractExeFromZip(const std::wstring& zipPath, std::string& exeOut) {
    // Fast path: ProjectValley.exe at archive root
    if (runTar(L"-xOf \"" + zipPath + L"\" " + EXPECTED_EXE_NAME, exeOut, 30000, 64u << 20) &&
        exeOut.size() >= 4096 && exeOut[0] == 'M' && exeOut[1] == 'Z') {
        return true;
    }
    // Fallback: list entries and locate ProjectValley.exe inside a subfolder
    std::string listing;
    if (!runTar(L"-tf \"" + zipPath + L"\"", listing, 15000, 2u << 20)) return false;
    size_t pos = 0;
    while (pos < listing.size()) {
        size_t eol = listing.find('\n', pos);
        if (eol == std::string::npos) eol = listing.size();
        std::string line = listing.substr(pos, eol - pos);
        if (!line.empty() && line.back() == '\r') line.pop_back();
        pos = eol + 1;
        if (!isSafeArchiveEntry(line)) continue;
        size_t slash = line.find_last_of("/\\");
        std::string base = (slash == std::string::npos) ? line : line.substr(slash + 1);
        for (char& c : base) c = (char)std::tolower((unsigned char)c);
        if (base == "projectvalley.exe") {
            const std::wstring entryW = utf8ToWide(line);
            if (runTar(L"-xOf \"" + zipPath + L"\" -- \"" + entryW + L"\"", exeOut, 30000, 64u << 20) &&
                exeOut.size() >= 4096 && exeOut[0] == 'M' && exeOut[1] == 'Z') {
                return true;
            }
        }
    }
    return false;
}

} // namespace detail

inline void stop() {
    detail::stopFlag().store(true, std::memory_order_relaxed);
}

inline bool isStopped() {
    return detail::stopFlag().load(std::memory_order_relaxed);
}

inline std::wstring currentExePath() {
    wchar_t path[MAX_PATH * 2] = L"";
    GetModuleFileNameW(nullptr, path, MAX_PATH * 2);
    return path;
}

inline std::wstring readFileVersion(const std::wstring& exePath) {
    DWORD dummy = 0;
    DWORD sz = GetFileVersionInfoSizeW(exePath.c_str(), &dummy);
    if (!sz) return L"";
    std::vector<BYTE> buf(sz);
    VS_FIXEDFILEINFO* fi = nullptr;
    UINT fiLen = 0;
    if (!GetFileVersionInfoW(exePath.c_str(), 0, sz, buf.data()) ||
        !VerQueryValueW(buf.data(), L"\\", (void**)&fi, &fiLen) || !fi) {
        return L"";
    }
    wchar_t ver[32] = L"";
    swprintf(ver, 32, L"%u.%u.%u",
             HIWORD(fi->dwFileVersionMS), LOWORD(fi->dwFileVersionMS), HIWORD(fi->dwFileVersionLS));
    return ver;
}

inline bool isNewerVersion(const std::wstring& candidate, const std::wstring& current) {
    return detail::isNewerVersion(candidate, current);
}

inline std::vector<unsigned> parseVersion(const std::wstring& s) {
    return detail::parseVersion(s);
}

inline std::string computeSha256(const std::string& data) {
    BCRYPT_ALG_HANDLE alg = nullptr;
    BCRYPT_HASH_HANDLE hash = nullptr;
    unsigned char digest[32]{};
    std::string hex;
    if (BCryptOpenAlgorithmProvider(&alg, BCRYPT_SHA256_ALGORITHM, nullptr, 0) == 0) {
        if (BCryptCreateHash(alg, &hash, nullptr, 0, nullptr, 0, 0) == 0 &&
            BCryptHashData(hash, (PUCHAR)data.data(), (ULONG)data.size(), 0) == 0 &&
            BCryptFinishHash(hash, digest, 32, 0) == 0) {
            static const char* hexChars = "0123456789abcdef";
            hex.reserve(64);
            for (unsigned char b : digest) {
                hex += hexChars[b >> 4];
                hex += hexChars[b & 15];
            }
        }
        if (hash) BCryptDestroyHash(hash);
        BCryptCloseAlgorithmProvider(alg, 0);
    }
    return hex;
}

inline bool parseReleaseJson(const std::string& json, ReleaseInfo& out) {
    using namespace detail;
    out = ReleaseInfo{};
    const size_t rel = skipWs(json, 0);
    std::string tag, page;
    if (!readString(json, findField(json, rel, "tag_name"), tag)) return false;
    const std::wstring verW = utf8ToWide(tag);
    if (detail::parseVersion(verW).empty()) return false;

    auto isTrueField = [&](const char* k) {
        const size_t q = findField(json, rel, k);
        return q != JSON_NPOS && json.compare(q, 4, "true") == 0;
    };
    if (isTrueField("draft") || isTrueField("prerelease")) return false;

    readString(json, findField(json, rel, "html_url"), page);
    out.version = verW;
    if (!out.version.empty() && (out.version[0] == L'v' || out.version[0] == L'V')) {
        out.version.erase(0, 1);
    }
    out.pageUrl = (page.rfind(GITHUB_REPO_URL_PREFIX, 0) == 0)
        ? utf8ToWide(page)
        : std::wstring(GITHUB_RELEASES_FALLBACK);

    // Scan release assets for a verifiable ProjectValley .zip or standalone .exe
    size_t arr = findField(json, rel, "assets");
    if (arr != JSON_NPOS && json[arr] == '[') {
        ReleaseInfo fallbackExe;
        bool hasFallbackExe = false;
        for (size_t item = skipWs(json, arr + 1); item < json.size() && json[item] == '{';) {
            std::string name;
            readString(json, findField(json, item, "name"), name);
            std::string lower = name;
            for (char& c : lower) c = (char)std::tolower((unsigned char)c);

            const bool matchesPrefix = (lower.rfind("projectvalley", 0) == 0 || lower.rfind("project-valley", 0) == 0);
            const bool isZipAsset = matchesPrefix && lower.size() > 4 && lower.compare(lower.size() - 4, 4, ".zip") == 0;
            const bool isExeAsset = matchesPrefix && lower.size() > 4 && lower.compare(lower.size() - 4, 4, ".exe") == 0;

            if (isZipAsset || isExeAsset) {
                ReleaseInfo cand;
                cand.version = out.version;
                cand.pageUrl = out.pageUrl;
                cand.isZip = isZipAsset;
                const size_t szPos = findField(json, item, "size");
                if (szPos != JSON_NPOS && json[szPos] >= '0' && json[szPos] <= '9') {
                    cand.assetSize = std::strtoull(json.c_str() + szPos, nullptr, 10);
                }
                std::string dig, url;
                readString(json, findField(json, item, "digest"), dig);
                readString(json, findField(json, item, "browser_download_url"), url);
                if (dig.rfind("sha256:", 0) == 0 && dig.size() == 71) {
                    cand.sha256 = dig.substr(7);
                    for (char& c : cand.sha256) c = (char)std::tolower((unsigned char)c);
                }
                if (url.rfind(GITHUB_DOWNLOAD_PREFIX, 0) == 0 && url.find("..") == std::string::npos) {
                    cand.assetUrl = url;
                }
                const bool verifiable = !cand.assetUrl.empty() && cand.sha256.size() == 64 && cand.assetSize > 0;
                if (verifiable && isZipAsset) {
                    out = cand;
                    return true;
                }
                if (verifiable && !hasFallbackExe) {
                    fallbackExe = cand;
                    hasFallbackExe = true;
                }
            }

            item = skipValue(json, item);
            if (item == JSON_NPOS) break;
            item = skipWs(json, item);
            if (item < json.size() && json[item] == ',') item = skipWs(json, item + 1);
            else break;
        }
        if (hasFallbackExe) {
            out = fallbackExe;
        }
    }
    return true;
}

inline bool checkLatestRelease(ReleaseInfo& out, int* outHttpStatus = nullptr) {
    detail::HttpClient http;
    std::string body;
    const bool ok = http.open(L"api.github.com", GITHUB_REPO_API, L"application/vnd.github+json") &&
                    http.readAll(body, 2u << 20);
    if (outHttpStatus) *outHttpStatus = (int)http.lastStatus;
    if (!ok) return false;
    return parseReleaseJson(body, out);
}

inline bool installRelease(const ReleaseInfo& rel, const std::wstring& targetExePath,
                           std::wstring& errorOut, const std::function<void(double)>& onProgress,
                           bool dryRun = false) {
    using namespace detail;
    if (rel.assetUrl.empty() || rel.sha256.size() != 64 || rel.assetSize == 0 || rel.assetSize > (64ull << 20)) {
        errorOut = tr(L"Deze release heeft geen verifieerbaar pakket.", L"This release has no verifiable package.");
        return false;
    }

    const std::wstring urlW = utf8ToWide(rel.assetUrl);
    const std::wstring githubOrigin = L"https://github.com";
    if (urlW.rfind(githubOrigin, 0) != 0) {
        errorOut = tr(L"Ongeldige downloadlocatie.", L"Invalid download URL.");
        return false;
    }
    const std::wstring pathW = urlW.substr(githubOrigin.size());

    HttpClient http;
    std::string payload;
    if (!http.open(L"github.com", pathW, L"application/octet-stream") ||
        !http.readAll(payload, (size_t)rel.assetSize, [&](size_t bytes) {
            if (onProgress) onProgress((double)bytes / (double)rel.assetSize);
            return !isStopped();
        })) {
        errorOut = tr(L"Downloaden mislukt.", L"Download failed.");
        return false;
    }

    if (payload.size() != rel.assetSize || computeSha256(payload) != rel.sha256) {
        errorOut = tr(L"SHA-256-verificatie mislukt.", L"Downloaded file failed SHA-256 verification.");
        return false;
    }

    std::string exeBytes;
    if (rel.isZip) {
        wchar_t localAppData[MAX_PATH] = L"";
        GetEnvironmentVariableW(L"LOCALAPPDATA", localAppData, MAX_PATH);
        if (!localAppData[0]) {
            errorOut = tr(L"Kan %LOCALAPPDATA% niet vinden.", L"Could not resolve %LOCALAPPDATA%.");
            return false;
        }
        const std::wstring pvDir = std::wstring(localAppData) + L"\\ProjectValley";
        const std::wstring updDir = pvDir + L"\\Update";
        CreateDirectoryW(pvDir.c_str(), nullptr);
        CreateDirectoryW(updDir.c_str(), nullptr);
        const std::wstring zipPath = updDir + L"\\ProjectValley.zip";
        if (!writeFileExact(zipPath, payload)) {
            errorOut = tr(L"Kan het gedownloade bestand niet opslaan.", L"Could not save the downloaded archive.");
            return false;
        }
        if (isStopped()) {
            DeleteFileW(zipPath.c_str());
            return false;
        }

        // Re-open with read-only sharing and verify disk contents match the SHA-256 verified buffer (anti-TOCTOU)
        HANDLE lockHandle = CreateFileW(zipPath.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr,
                                        OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        bool matches = false;
        if (lockHandle != INVALID_HANDLE_VALUE) {
            std::string onDisk(payload.size(), '\0');
            DWORD chunk = 0;
            size_t totalRead = 0;
            while (totalRead < onDisk.size() &&
                   ReadFile(lockHandle, onDisk.data() + totalRead,
                            (DWORD)std::min<size_t>(onDisk.size() - totalRead, 1u << 20), &chunk, nullptr) &&
                   chunk > 0) {
                totalRead += chunk;
            }
            LARGE_INTEGER fileSz{};
            GetFileSizeEx(lockHandle, &fileSz);
            matches = (totalRead == payload.size() && (ULONGLONG)fileSz.QuadPart == payload.size() && onDisk == payload);
        }
        if (!matches) {
            if (lockHandle != INVALID_HANDLE_VALUE) CloseHandle(lockHandle);
            DeleteFileW(zipPath.c_str());
            errorOut = tr(L"Gedownload archief werd gewijzigd op schijf.", L"Downloaded archive changed on disk.");
            return false;
        }

        const bool extracted = extractExeFromZip(zipPath, exeBytes);
        CloseHandle(lockHandle);
        DeleteFileW(zipPath.c_str());
        if (!extracted) {
            errorOut = tr(L"ProjectValley.exe ontbreekt in het archief.", L"ProjectValley.exe is missing from the archive.");
            return false;
        }
    } else {
        exeBytes = std::move(payload);
    }

    if (exeBytes.size() < 4096 || exeBytes[0] != 'M' || exeBytes[1] != 'Z') {
        errorOut = tr(L"Ongeldig uitvoerbaar bestand.", L"Invalid executable payload.");
        return false;
    }

    const std::wstring target = targetExePath.empty() ? currentExePath() : targetExePath;
    const std::wstring newExe = target + L".new";
    const std::wstring oldExe = target + L".old";

    if (!writeFileExact(newExe, exeBytes)) {
        errorOut = tr(L"Geen schrijfrechten in de map van Project Valley.",
                      L"Cannot write to Project Valley's folder (administrator rights needed?).");
        return false;
    }

    const std::wstring newVer = readFileVersion(newExe);
    if (!versionsEqual(newVer, rel.version)) {
        DeleteFileW(newExe.c_str());
        errorOut = tr(L"Versie in het pakket komt niet overeen.", L"Executable version does not match the release tag.");
        return false;
    }

    if (isStopped()) {
        DeleteFileW(newExe.c_str());
        return false;
    }
    if (dryRun) {
        DeleteFileW(newExe.c_str());
        return true;
    }

    // Atomic in-place swap: Windows allows renaming a running executable on the same volume.
    DeleteFileW(oldExe.c_str());
    if (!MoveFileExW(target.c_str(), oldExe.c_str(), MOVEFILE_REPLACE_EXISTING)) {
        DeleteFileW(newExe.c_str());
        errorOut = tr(L"Kan ProjectValley.exe niet vervangen.", L"Could not replace ProjectValley.exe.");
        return false;
    }
    if (!MoveFileExW(newExe.c_str(), target.c_str(), MOVEFILE_REPLACE_EXISTING)) {
        errorOut = tr(L"Kan de nieuwe versie niet plaatsen.", L"Could not move the new version into place.");
        if (MoveFileExW(oldExe.c_str(), target.c_str(), MOVEFILE_REPLACE_EXISTING)) {
            DeleteFileW(newExe.c_str());
        }
        // If rollback also failed, leave .old and .new so the guardian recovers on exit.
        return false;
    }
    SetFileAttributesW(oldExe.c_str(), FILE_ATTRIBUTE_HIDDEN);
    return true;
}

inline void recoverInterruptedSwap(const std::wstring& exePath) {
    if (exePath.empty() || GetFileAttributesW(exePath.c_str()) != INVALID_FILE_ATTRIBUTES) return;
    for (const wchar_t* suffix : {L".old", L".new"}) {
        const std::wstring candidate = exePath + suffix;
        if (GetFileAttributesW(candidate.c_str()) == INVALID_FILE_ATTRIBUTES) continue;
        SetFileAttributesW(candidate.c_str(), FILE_ATTRIBUTE_NORMAL);
        if (MoveFileExW(candidate.c_str(), exePath.c_str(), 0)) return;
    }
}

inline void cleanupArtifacts(const std::wstring& exePath) {
    if (exePath.empty()) return;
    for (const wchar_t* suffix : {L".old", L".new"}) {
        const std::wstring candidate = exePath + suffix;
        if (GetFileAttributesW(candidate.c_str()) == INVALID_FILE_ATTRIBUTES) continue;
        SetFileAttributesW(candidate.c_str(), FILE_ATTRIBUTE_NORMAL);
        DeleteFileW(candidate.c_str());
    }
}

// ---- Windows 11 Acrylic Update Toast (top-right corner) ----
class ToastWindow {
public:
    std::function<void()> onDownload;
    std::function<void()> onClosed;

    enum State {
        STATE_READY = 0,
        STATE_DOWNLOADING,
        STATE_ERROR,
        STATE_DONE
    };

    ~ToastWindow() { destroy(); }

    void showAvailable(const ReleaseInfo& rel, const std::wstring& currentVer) {
        release = rel;
        currentVersion = currentVer;
        state = STATE_READY;
        progress = smoothProgress = 0.0;
        errorText.clear();
        hoverBtn = pressBtn = -1;
        btnGlow[0] = btnGlow[1] = 0.0;
        closing = false;

        if (!win.fin && !win.crea(L"ProjectValley.UpdateToast", vetro::procedura<ToastWindow>, this, false)) return;
        win.aggiornaTema();
        loadAccentColor();

        RECT area = vetro::areaPrimaria();
        HMONITOR mon = MonitorFromPoint({area.left, area.top}, MONITOR_DEFAULTTOPRIMARY);
        win.dpi = vetro::dpiMonitor(mon);
        const float d = win.dpi;
        RECT work = area;
        MONITORINFO mi{};
        mi.cbSize = sizeof(mi);
        if (GetMonitorInfoW(mon, &mi)) work = mi.rcWork;

        width = (int)std::lround(384.0f * d);
        height = (int)std::lround(132.0f * d);
        targetX = work.right - width - (int)std::lround(16.0f * d);
        targetY = work.top + (int)std::lround(16.0f * d);

        if (fontDpi != d) {
            for (auto** f : {&tfTitle, &tfBody, &tfBtn}) {
                if (*f) { (*f)->Release(); *f = nullptr; }
            }
        }
        if (!tfTitle) {
            tfTitle = win.formato(14.5f * d, DWRITE_FONT_WEIGHT_SEMI_BOLD);
            tfBody = win.formato(12.0f * d);
            tfBtn = win.formato(12.5f * d, DWRITE_FONT_WEIGHT_MEDIUM, DWRITE_TEXT_ALIGNMENT_CENTER);
            fontDpi = d;
        }

        tEnter = tState = tPrev = now();
        kEnter = 0.0;
        kState = 1.0;
        updatePose();
        ShowWindow(win.fin, SW_SHOWNOACTIVATE);
        vetro::battito(win.fin, 1);
        paint();
    }

    void setProgress(double value) {
        progress = std::clamp(value, 0.0, 1.0);
        scheduleAnim();
    }

    void setError(const std::wstring& msg) {
        errorText = msg;
        transitionTo(STATE_ERROR);
    }

    void setDone() {
        progress = 1.0;
        transitionTo(STATE_DONE);
    }

    void hideAnimated() {
        if (!win.fin || !IsWindowVisible(win.fin) || closing) return;
        closing = true;
        tExit = now();
        kExitStart = kEnter;
        scheduleAnim();
    }

    void destroy() {
        if (win.fin) vetro::fermaBattito(win.fin, 1);
        for (auto** f : {&tfTitle, &tfBody, &tfBtn}) {
            if (*f) { (*f)->Release(); *f = nullptr; }
        }
        fontDpi = 0.0f;
        win.chiudi();
    }

    bool messaggio(HWND, UINT msg, WPARAM wp, LPARAM lp, LRESULT& res) {
        res = 0;
        switch (msg) {
            case WM_TIMER:
                if (wp == 1) stepAnim();
                return true;
            case WM_MOUSEMOVE: {
                TRACKMOUSEEVENT te{sizeof(te), TME_LEAVE, win.fin, 0};
                TrackMouseEvent(&te);
                const int hit = hitTest((float)GET_X_LPARAM(lp), (float)GET_Y_LPARAM(lp));
                if (hit != hoverBtn) { hoverBtn = hit; scheduleAnim(); }
                return true;
            }
            case WM_MOUSELEAVE:
                if (hoverBtn != -1 || pressBtn != -1) {
                    hoverBtn = pressBtn = -1;
                    scheduleAnim();
                }
                return true;
            case WM_LBUTTONDOWN:
                pressBtn = hitTest((float)GET_X_LPARAM(lp), (float)GET_Y_LPARAM(lp));
                SetCapture(win.fin);
                scheduleAnim();
                return true;
            case WM_LBUTTONUP: {
                const int hit = hitTest((float)GET_X_LPARAM(lp), (float)GET_Y_LPARAM(lp));
                const int pressed = pressBtn;
                pressBtn = -1;
                ReleaseCapture();
                scheduleAnim();
                if (hit < 0 || hit != pressed || closing) return true;
                if (hit == 0) {
                    hideAnimated();
                    if (onClosed) onClosed();
                } else if (state == STATE_READY) {
                    progress = smoothProgress = 0.0;
                    transitionTo(STATE_DOWNLOADING);
                    if (onDownload) onDownload();
                } else if (state == STATE_ERROR) {
                    ShellExecuteW(nullptr, L"open", release.pageUrl.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
                    hideAnimated();
                    if (onClosed) onClosed();
                }
                return true;
            }
            case WM_PAINT:
                paint();
                return true;
        }
        return false;
    }

private:
    vetro::Finestra win;
    IDWriteTextFormat *tfTitle = nullptr, *tfBody = nullptr, *tfBtn = nullptr;
    float fontDpi = 0.0f;
    ReleaseInfo release;
    std::wstring currentVersion;
    std::wstring errorText;
    State state = STATE_READY;
    int width = 0, height = 0, targetX = 0, targetY = 0;
    double progress = 0.0, smoothProgress = 0.0;
    double tEnter = 0.0, tExit = 0.0, tState = 0.0, tPrev = 0.0, kEnter = 0.0, kExitStart = 1.0, kState = 1.0;
    bool closing = false;
    int hoverBtn = -1, pressBtn = -1;
    double btnGlow[2] = {0.0, 0.0};
    D2D1_COLOR_F accent{0.298f, 0.761f, 1.0f, 1.0f};
    D2D1_COLOR_F accentText{0.06f, 0.06f, 0.06f, 1.0f};

    static constexpr double ENTER_DUR = 0.32, EXIT_DUR = 0.20, STATE_DUR = 0.22;
    static double now() { return vetro::secondi(); }
    static double easeOut(double k) { k = std::clamp(k, 0.0, 1.0); return 1.0 - std::pow(1.0 - k, 3.0); }
    static double easeIn(double k) { k = std::clamp(k, 0.0, 1.0); return k * k * k; }

    void loadAccentColor() {
        BYTE pal[32]{};
        DWORD palSz = sizeof(pal);
        if (RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\Accent",
                         L"AccentPalette", RRF_RT_REG_BINARY, nullptr, pal, &palSz) == ERROR_SUCCESS && palSz >= 20) {
            const int idx = win.scuro ? 4 : 16;
            accent = D2D1::ColorF(pal[idx] / 255.0f, pal[idx + 1] / 255.0f, pal[idx + 2] / 255.0f, 1.0f);
        } else {
            accent = win.scuro ? D2D1::ColorF(0.298f, 0.761f, 1.0f, 1.0f) : D2D1::ColorF(0.0f, 0.404f, 0.753f, 1.0f);
        }
        const float lum = 0.2126f * accent.r + 0.7152f * accent.g + 0.0722f * accent.b;
        accentText = (lum > 0.55f) ? D2D1::ColorF(0.06f, 0.06f, 0.06f, 1.0f) : D2D1::ColorF(1.0f, 1.0f, 1.0f, 1.0f);
    }

    void scheduleAnim() { if (win.fin) vetro::battito(win.fin, 1); }

    void transitionTo(State s) {
        state = s;
        tState = now();
        kState = 0.0;
        hoverBtn = pressBtn = -1;
        scheduleAnim();
    }

    float currentAlpha() const {
        if (closing) {
            const double e = easeIn((now() - tExit) / EXIT_DUR);
            return (float)std::clamp(kExitStart * (1.0 - e), 0.0, 1.0);
        }
        return (float)std::clamp(kEnter * 1.6, 0.0, 1.0);
    }

    void updatePose() {
        const float d = win.dpi;
        double y = targetY;
        if (closing) {
            const double e = easeIn((now() - tExit) / EXIT_DUR);
            y = targetY - 12.0 * d * e;
        } else {
            const double e = easeOut(kEnter);
            y = targetY - 14.0 * d * (1.0 - e);
        }
        win.posiziona(targetX, (int)std::lround(y), width, height, HWND_TOPMOST);
    }

    void stepAnim() {
        if (!IsWindowVisible(win.fin)) {
            vetro::fermaBattito(win.fin, 1);
            return;
        }
        const double t = now();
        const double dt = std::clamp(t - tPrev, 0.001, 0.05);
        tPrev = t;
        bool more = false;
        if (closing) {
            if (t - tExit >= EXIT_DUR) {
                closing = false;
                vetro::fermaBattito(win.fin, 1);
                ShowWindow(win.fin, SW_HIDE);
                return;
            }
            more = true;
        } else if (kEnter < 1.0) {
            kEnter = std::min(1.0, (t - tEnter) / ENTER_DUR);
            more = true;
        }
        if (kState < 1.0) {
            kState = std::min(1.0, (t - tState) / STATE_DUR);
            more = true;
        }
        for (int i = 0; i < 2; i++) {
            const double target = (hoverBtn == i) ? 1.0 : 0.0;
            if (std::fabs(btnGlow[i] - target) > 0.01) {
                btnGlow[i] += (target - btnGlow[i]) * std::min(1.0, dt * 16.0);
                more = true;
            } else {
                btnGlow[i] = target;
            }
        }
        if (std::fabs(smoothProgress - progress) > 0.002) {
            smoothProgress += (progress - smoothProgress) * std::min(1.0, dt * 9.0);
            more = true;
        } else {
            smoothProgress = progress;
        }
        updatePose();
        paint();
        if (!more) vetro::fermaBattito(win.fin, 1);
    }

    D2D1_RECT_F buttonRect(int idx) const {
        const float d = win.dpi;
        const float w = (float)win.W;
        const float h = (float)win.H;
        const float bw = 118.0f * d;
        const float bh = 30.0f * d;
        const float m = 14.0f * d;
        const float x1 = (idx == 1) ? (w - m) : (w - m - bw - 8.0f * d);
        return {x1 - bw, h - m - bh, x1, h - m};
    }

    int hitTest(float x, float y) const {
        if (state == STATE_DOWNLOADING || state == STATE_DONE || kState < 1.0) return -1;
        for (int i = 0; i < 2; i++) {
            const D2D1_RECT_F r = buttonRect(i);
            if (x >= r.left && x < r.right && y >= r.top && y < r.bottom) return i;
        }
        return -1;
    }

    void paint() {
        if (!win.fin || !win.inizia()) return;
        const float d = win.dpi;
        const float w = (float)win.W;
        const float m = 16.0f * d;
        const float masterAlpha = currentAlpha();
        const float ks = (float)easeOut(kState) * masterAlpha;
        const float slideY = (1.0f - (float)easeOut(kState)) * 4.0f * d;

        D2D1_COLOR_F ink = win.inchiostro(masterAlpha);
        D2D1_COLOR_F muted = win.inchiostro(0.66f * masterAlpha);

        wchar_t title[160] = L"";
        swprintf(title, 160,
                 detail::tr(L"Project Valley %ls is beschikbaar", L"Project Valley %ls is available").c_str(),
                 release.version.c_str());
        win.testo(title, tfTitle, {m, 12.0f * d, w - m, 36.0f * d}, ink);

        std::wstring subtitle;
        if (state == STATE_READY) {
            wchar_t buf[180] = L"";
            swprintf(buf, 180,
                     detail::tr(L"Je hebt %ls. Download van GitHub en herstart.",
                                L"You have %ls. Downloads from GitHub and restarts.").c_str(),
                     currentVersion.c_str());
            subtitle = buf;
        } else if (state == STATE_DOWNLOADING) {
            wchar_t buf[96] = L"";
            swprintf(buf, 96,
                     detail::tr(L"Downloaden… %d%%", L"Downloading… %d%%").c_str(),
                     (int)std::lround(smoothProgress * 100.0));
            subtitle = buf;
        } else if (state == STATE_DONE) {
            subtitle = detail::tr(L"Geïnstalleerd. Herstarten…", L"Installed. Restarting…");
        } else {
            subtitle = errorText;
        }

        D2D1_COLOR_F subCol = (state == STATE_ERROR)
            ? D2D1::ColorF(0.95f, 0.38f, 0.34f, 1.0f)
            : muted;
        subCol.a *= (float)easeOut(kState);
        win.testo(subtitle, tfBody, {m, 38.0f * d + slideY, w - m, 58.0f * d + slideY}, subCol);

        if (state == STATE_DOWNLOADING || state == STATE_DONE) {
            const float cx = w * 0.5f;
            const float half = (w * 0.5f - m) * (0.6f + 0.4f * (float)easeOut(kState));
            const D2D1_RECT_F bar = {cx - half, 78.0f * d, cx + half, 84.0f * d};
            win.pen->SetColor(win.scuro ? D2D1::ColorF(1, 1, 1, 0.16f * ks) : D2D1::ColorF(0, 0, 0, 0.11f * ks));
            win.rt->FillRoundedRectangle({bar, 3.0f * d, 3.0f * d}, win.pen);
            const float fillW = (bar.right - bar.left) * (float)smoothProgress;
            if (fillW > 1.0f) {
                win.pen->SetColor(D2D1::ColorF(accent.r, accent.g, accent.b, ks));
                win.rt->FillRoundedRectangle(
                    {{bar.left, bar.top, bar.left + std::max(6.0f * d, fillW), bar.bottom}, 3.0f * d, 3.0f * d},
                    win.pen);
            }
        } else {
            const std::wstring labels[2] = {
                (state == STATE_ERROR) ? detail::tr(L"Sluiten", L"Close") : detail::tr(L"Later", L"Later"),
                (state == STATE_ERROR) ? detail::tr(L"Open GitHub", L"Open GitHub") : detail::tr(L"Downloaden", L"Download")
            };
            for (int i = 0; i < 2; i++) {
                D2D1_RECT_F r = buttonRect(i);
                r.top += slideY;
                r.bottom += slideY;
                const float g = (float)btnGlow[i];
                if (pressBtn == i && hoverBtn == i) {
                    const float dx = (r.right - r.left) * 0.015f;
                    const float dy = (r.bottom - r.top) * 0.03f;
                    r = {r.left + dx, r.top + dy, r.right - dx, r.bottom - dy};
                }
                if (i == 1) {
                    win.pen->SetColor(D2D1::ColorF(accent.r, accent.g, accent.b, (0.88f + 0.12f * g) * ks));
                } else {
                    win.pen->SetColor(win.scuro
                        ? D2D1::ColorF(1, 1, 1, (0.12f + 0.08f * g) * ks)
                        : D2D1::ColorF(0, 0, 0, (0.07f + 0.05f * g) * ks));
                }
                const float rr = 6.0f * d;
                win.rt->FillRoundedRectangle({r, rr, rr}, win.pen);
                D2D1_COLOR_F tc = (i == 1) ? accentText : ink;
                tc.a *= (float)easeOut(kState);
                win.testo(labels[i], tfBtn, r, tc);
            }
        }
        win.finisci();
    }
};

} // namespace updater
