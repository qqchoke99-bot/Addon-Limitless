#include "android/SignatureScanner.h"

#include <charconv>
#include <cstdio>

namespace tacz::android {
namespace {

bool isHexDigit(char c) noexcept {
    return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
}

int hexValue(char c) noexcept {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    return c - 'A' + 10;
}

} // namespace

Pattern parsePattern(std::string_view text, std::string* error) {
    Pattern out;
    std::size_t i = 0;
    while (i < text.size()) {
        while (i < text.size() && (text[i] == ' ' || text[i] == '\t' || text[i] == '\n' || text[i] == '\r')) {
            ++i;
        }
        if (i >= text.size()) {
            break;
        }
        if (text[i] == ';') { // comment to end of line
            while (i < text.size() && text[i] != '\n') {
                ++i;
            }
            continue;
        }
        if (i + 1 >= text.size()) {
            if (error) *error = "trailing nibble";
            return {};
        }
        if (text[i] == '?' || text[i + 1] == '?') {
            if (text[i] != '?' && text[i + 1] != '?') {
                if (error) *error = "lone '?'";
                return {};
            }
            out.bytes.push_back(0);
            out.mask.push_back(false);
            i += 2;
            continue;
        }
        if (!isHexDigit(text[i]) || !isHexDigit(text[i + 1])) {
            if (error) *error = "expected two hex digits";
            return {};
        }
        out.bytes.push_back(static_cast<std::uint8_t>(hexValue(text[i]) * 16 + hexValue(text[i + 1])));
        out.mask.push_back(true);
        i += 2;
    }
    return out;
}

bool isValid(Pattern const& pattern) noexcept {
    return pattern.bytes.size() == pattern.mask.size() && !pattern.bytes.empty();
}

bool matchesAt(std::span<std::uint8_t const> data, std::size_t offset, Pattern const& pattern) noexcept {
    if (!isValid(pattern)) {
        return false;
    }
    if (offset + pattern.bytes.size() > data.size()) {
        return false;
    }
    for (std::size_t k = 0; k < pattern.bytes.size(); ++k) {
        if (pattern.mask[k] && data[offset + k] != pattern.bytes[k]) {
            return false;
        }
    }
    return true;
}

std::vector<std::size_t> scanPattern(std::span<std::uint8_t const> data, Pattern const& pattern) {
    std::vector<std::size_t> hits;
    if (!isValid(pattern) || data.empty()) {
        return hits;
    }
    // Anchor the search on the first masked byte so we do not scan byte-by-byte
    // over a 200 MB .text for patterns that start with a wildcard.
    std::size_t anchor = 0;
    while (anchor < pattern.mask.size() && !pattern.mask[anchor]) {
        ++anchor;
    }
    if (anchor == pattern.mask.size()) {
        return hits; // all-wildcard pattern: matches everywhere
    }
    const std::uint8_t want = pattern.bytes[anchor];
    for (std::size_t i = 0; i + pattern.bytes.size() <= data.size(); ++i) {
        if (data[i + anchor] != want) {
            continue;
        }
        if (matchesAt(data, i, pattern)) {
            hits.push_back(i);
        }
    }
    return hits;
}

std::size_t scanPatternOnce(std::span<std::uint8_t const> data, Pattern const& pattern) {
    auto const hits = scanPattern(data, pattern);
    return hits.empty() ? std::size_t(-1) : hits.front();
}

} // namespace tacz::android
