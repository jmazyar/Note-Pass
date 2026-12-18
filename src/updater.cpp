#include "updater.h"

#include "image.h"
#include "platform.h"
#include "sha256.h"

#include <algorithm>
#include <cctype>
#include <filesystem>

#ifndef NOTEPASS_VERSION
#  define NOTEPASS_VERSION "0.0.0"
#endif
#ifndef NOTEPASS_REPOSITORY
#  define NOTEPASS_REPOSITORY ""
#endif

namespace fs = std::filesystem;

namespace np::update {
namespace {

constexpr std::size_t kMaxDownload = 256u << 20;

struct Version {
    long parts[3] = {0, 0, 0};
    bool prerelease = false;
    std::string pre;
};

// Removes the text up to the first `separator` from `rest` and returns it.
std::string cut(std::string &rest, char separator) {
    const auto at = rest.find(separator);
    std::string piece = rest.substr(0, at);
    rest.erase(0, at == std::string::npos ? at : at + 1);
    return piece;
}

std::optional<Version> parse_version(std::string s) {
    if (!s.empty() && (s[0] == 'v' || s[0] == 'V')) s.erase(0, 1);
    Version v;
    auto dash = s.find('-');
    if (dash != std::string::npos) {
        v.prerelease = true;
        v.pre = s.substr(dash + 1);
        s.resize(dash);
    }
    int i = 0;
    while (!s.empty()) {
        const std::string piece = cut(s, '.');
        if (i >= 3 || piece.empty() || piece.size() > 9 ||
            !std::all_of(piece.begin(), piece.end(), [](unsigned char c) { return std::isdigit(c); }))
            return std::nullopt;
        v.parts[i++] = std::stol(piece);
    }
    if (i == 0) return std::nullopt;
    return v;
}

bool safe_tag(const std::string &tag) {
    return !tag.empty() && tag.size() < 64 &&
           std::all_of(tag.begin(), tag.end(), [](unsigned char c) {
               return std::isalnum(c) || c == '.' || c == '-' || c == '_';
           });
}

std::vector<std::string> curl_args(int max_time) {
    // --disable must come first: curl then ignores the user's .curlrc, which
    // could make it write files (cookies, traces) or change where it connects.
    return {"--disable",    "--fail",  "--silent",      "--show-error",
            "--location",   "--proto", "=https",        "--proto-redir", "=https",
            "--max-time",   std::to_string(max_time),
            "--user-agent", std::string("NotePass/") + current_version()};
}

bool curl_get(const std::string &url, int max_time, std::string &body, std::string &error,
              const std::vector<std::string> &extra = {}) {
    auto args = curl_args(max_time);
    args.insert(args.end(), extra.begin(), extra.end());
    args.push_back(url);
    int rc = run_capture(system_tool("curl"), args, body, kMaxDownload);
    if (rc == -1) {
        error = "curl could not be started. NotePass uses the system curl to download updates.";
        return false;
    }
    if (rc == 22) {
        error = "GitHub did not deliver the file. Please try again later.";
        return false;
    }
    if (rc != 0) {
        error = "No connection to GitHub (curl error " + std::to_string(rc) + "). Check your internet connection.";
        return false;
    }
    return true;
}

struct TempDir {
    fs::path path;
    ~TempDir() {
        if (!path.empty()) {
            std::error_code ec;
            fs::remove_all(path, ec);
        }
    }
};

}  // namespace

const char *current_version() { return NOTEPASS_VERSION; }
const char *repository() { return NOTEPASS_REPOSITORY; }

const char *asset_name() {
#if defined(_WIN32) && (defined(_M_ARM64) || defined(__aarch64__))
    return "notepass-windows-arm64.exe";
#elif defined(_WIN32) && (defined(_M_X64) || defined(__x86_64__))
    return "notepass-windows-x64.exe";
#elif defined(_WIN32) && (defined(_M_IX86) || defined(__i386__))
    return "notepass-windows-x86.exe";
#elif defined(__APPLE__)
    return "notepass-macos-universal.zip";  // one download for Apple Silicon and Intel
#elif defined(__linux__) && defined(__aarch64__)
    return "notepass-linux-arm64.tar.gz";
#elif defined(__linux__) && defined(__x86_64__)
    return "notepass-linux-x64.tar.gz";
#else
    return "";
#endif
}

bool enabled() {
    return std::string(current_version()) != "0.0.0" && *repository() != '\0' && *asset_name() != '\0';
}

bool is_newer(const std::string &candidate, const std::string &current) {
    auto c = parse_version(candidate);
    auto o = parse_version(current);
    if (!c || !o) return false;
    for (int i = 0; i < 3; ++i) {
        if (c->parts[i] != o->parts[i]) return c->parts[i] > o->parts[i];
    }
    if (c->prerelease != o->prerelease) return !c->prerelease;  // 1.0.0 > 1.0.0-beta
    if (c->prerelease) return c->pre > o->pre;                   // simple ordering among betas
    return false;
}

std::optional<std::string> tag_from_url(const std::string &url) {
    static const std::string marker = "/releases/tag/";
    const auto at = url.find(marker);
    if (at == std::string::npos) return std::nullopt;
    const std::string tag = url.substr(at + marker.size());
    if (!safe_tag(tag)) return std::nullopt;
    return tag;
}

std::optional<std::string> checksum_for(std::string sums, const std::string &file) {
    while (!sums.empty()) {
        std::string name = cut(sums, '\n');  // "<hash>  <name>"
        std::string hash = cut(name, ' ');
        name.erase(0, name.find_first_not_of(' '));
        while (!name.empty() && std::isspace(static_cast<unsigned char>(name.back()))) name.pop_back();
        if (!name.empty() && name[0] == '*') name.erase(0, 1);  // binary-mode marker
        if (name != file) continue;
        std::transform(hash.begin(), hash.end(), hash.begin(),
                       [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        if (hash.size() != 64 || !std::all_of(hash.begin(), hash.end(), [](unsigned char c) {
                return std::isxdigit(c);
            }))
            return std::nullopt;
        return hash;
    }
    return std::nullopt;
}

bool looks_like_program(const std::vector<std::uint8_t> &bytes) {
    if (bytes.size() < 64 * 1024) return false;
#if defined(_WIN32)
    return bytes[0] == 'M' && bytes[1] == 'Z';
#elif defined(__APPLE__)
    const bool fat = bytes[0] == 0xCA && bytes[1] == 0xFE && bytes[2] == 0xBA && bytes[3] == 0xBE;
    const bool thin64 = bytes[0] == 0xCF && bytes[1] == 0xFA && bytes[2] == 0xED && bytes[3] == 0xFE;
    return fat || thin64;
#else
    return bytes[0] == 0x7f && bytes[1] == 'E' && bytes[2] == 'L' && bytes[3] == 'F';
#endif
}

CheckStatus check(Release &out, std::string &error) {
    if (!enabled()) {
        error = "Updates are not available in development builds.";
        return CheckStatus::Failed;
    }
    const std::string repo = repository();
#if defined(_WIN32)
    const char *nowhere = "NUL";
#else
    const char *nowhere = "/dev/null";
#endif
    std::string address;
    if (!curl_get("https://github.com/" + repo + "/releases/latest", 20, address, error,
                  {"--head", "--output", nowhere, "--write-out", "%{url_effective}"}))
        return CheckStatus::Failed;
    const auto tag = tag_from_url(address);
    if (!tag) {
        error = "No release was found.";
        return CheckStatus::Failed;
    }
    std::string version = *tag;
    if (!version.empty() && (version[0] == 'v' || version[0] == 'V')) version.erase(0, 1);
    if (!is_newer(version, current_version())) return CheckStatus::UpToDate;

    out.version = version;
    out.tag = *tag;
    const std::string base = "https://github.com/" + repo + "/releases/download/" + *tag + "/";
    out.asset_url = base + asset_name();
    out.sums_url = base + "SHA256SUMS.txt";
    return CheckStatus::Available;
}

bool download(const Release &release, std::vector<std::uint8_t> &program, std::string &error) {
    program.clear();
    std::string sums;
    if (!curl_get(release.sums_url, 60, sums, error)) return false;
    auto expected = checksum_for(sums, asset_name());
    if (!expected) {
        error = "The release has no checksum for this platform.";
        return false;
    }

    std::string asset;
    if (!curl_get(release.asset_url, 900, asset, error)) return false;
    if (sha256_hex(asset.data(), asset.size()) != *expected) {
        error = "The downloaded file failed the checksum test and was discarded.";
        return false;
    }

    std::vector<std::uint8_t> bytes;
#if defined(_WIN32)
    bytes.assign(asset.begin(), asset.end());
#else
    // Linux: a .tar.gz holding the single "notepass" file.
    // macOS: a .zip holding NotePass.app; only its executable is taken.
    TempDir tmp;
    try {
        tmp.path = make_private_temp_dir();
    } catch (const std::exception &e) {
        error = e.what();
        return false;
    }
    const fs::path archive = tmp.path / asset_name();
    {
        std::vector<std::uint8_t> data(asset.begin(), asset.end());
        auto r = replace_file_atomically(archive, data);
        if (!r.ok) {
            error = r.error;
            return false;
        }
    }
    std::string extracted;
#  if defined(__APPLE__)
    const fs::path unpacked = tmp.path / "unpacked";
    std::string ignored;
    if (run_capture(system_tool("ditto"), {"-x", "-k", archive.string(), unpacked.string()}, ignored) != 0) {
        error = "The downloaded archive could not be unpacked.";
        return false;
    }
    std::vector<std::uint8_t> program_bytes;
    if (!read_whole_file(unpacked / "NotePass.app" / "Contents" / "MacOS" / "NotePass", program_bytes,
                         nullptr)) {
        error = "The downloaded archive does not contain NotePass.app.";
        return false;
    }
    extracted.assign(program_bytes.begin(), program_bytes.end());
#  else
    int rc = run_capture(system_tool("tar"), {"-xzOf", archive.string(), "notepass"}, extracted,
                         kMaxDownload);
    if (rc != 0) {
        error = "The downloaded archive could not be unpacked.";
        return false;
    }
#  endif
    bytes.assign(extracted.begin(), extracted.end());
#endif

    if (!looks_like_program(bytes)) {
        error = "The downloaded file is not a NotePass program for this system.";
        return false;
    }
    std::vector<std::uint8_t> stub, payload;
    if (split_image(bytes, stub, payload) != SplitResult::NoPayload) {
        error = "The downloaded program has unexpected data at its end.";
        return false;
    }
    program = std::move(stub);
    return true;
}

}  // namespace np::update
