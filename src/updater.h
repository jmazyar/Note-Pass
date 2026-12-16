// Self-update from GitHub releases.
//
// The newest version is read from the address that GitHub's "latest release"
// page leads to. (GitHub's API would allow only 60 requests per hour for
// everyone behind the same internet connection.) The program for this platform
// is downloaded with the system's curl, checked against the release's
// SHA256SUMS.txt, and then written in place of the running program together
// with the current encrypted note (see image.h).
#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace np::update {

const char *current_version();
const char *repository();  // "owner/name"
// File name of the release download for this platform.
const char *asset_name();
// False for development builds (version 0.0.0) and unknown platforms.
bool enabled();

struct Release {
    std::string version;  // without the leading "v"
    std::string tag;
    std::string page_url;
    std::string asset_url;
    std::string sums_url;
};

enum class CheckStatus { UpToDate, Available, Failed };

// Contacts GitHub. Blocking; call from a worker thread.
CheckStatus check(Release &out, std::string &error);

// Downloads and verifies the new program; returns its bytes without any
// stored payload. Blocking; call from a worker thread.
bool download(const Release &release, std::vector<std::uint8_t> &program, std::string &error);

// Helpers, exposed for tests.
bool is_newer(const std::string &candidate, const std::string &current);
// The tag in an address like https://github.com/owner/name/releases/tag/v1.2.3
std::optional<std::string> tag_from_url(const std::string &url);
std::optional<std::string> checksum_for(const std::string &sums, const std::string &file);
bool looks_like_program(const std::vector<std::uint8_t> &bytes);

}  // namespace np::update
