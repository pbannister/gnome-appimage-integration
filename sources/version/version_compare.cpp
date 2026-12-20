#include "version/version_compare.h"

#include <algorithm>
#include <cctype>
#include <vector>

namespace gnome_appimage::version {

namespace {

// A version string, split into the runs a person reads: digits stay together and
// compare as numbers, letters stay together and compare case-insensitively, and
// separators are not tokens.  So 1.1.3 < 1.1.10, and 26.3.0 > 5.13.0.
std::vector<std::string> version_tokens(const std::string &s_version) {
    std::vector<std::string> o_tokens;
    std::string s_current;
    bool b_current_is_digits = false;
    const auto flush = [&o_tokens, &s_current, &b_current_is_digits]() {
        if (!s_current.empty()) {
            o_tokens.push_back(s_current);
            s_current.clear();
        }
        b_current_is_digits = false;
    };
    for (const char c_character : s_version) {
        const unsigned char u_character = static_cast<unsigned char>(c_character);
        const bool b_digits = 0 != std::isdigit(u_character);
        const bool b_letters = 0 != std::isalpha(u_character);
        if (!b_digits && !b_letters) {
            flush();
            continue;
        }
        if (!s_current.empty() && b_digits != b_current_is_digits) {
            flush();
        }
        if (s_current.empty()) {
            b_current_is_digits = b_digits;
        }
        s_current += static_cast<char>(b_digits ? c_character
                                                : static_cast<char>(std::tolower(u_character)));
    }
    flush();
    return o_tokens;
}

bool is_digit_token(const std::string &s_token) {
    for (const char c_character : s_token) {
        if (0 == std::isdigit(static_cast<unsigned char>(c_character))) {
            return false;
        }
    }
    return !s_token.empty();
}

// A leading v or V in front of a digit is how people tag and name versions, and
// it is not part of the version: v2.4.2 and 2.4.2 are the same version.
std::string strip_version_prefix(const std::string &s_version) {
    if (2 <= s_version.size() && ('v' == s_version[0] || 'V' == s_version[0])
        && 0 != std::isdigit(static_cast<unsigned char>(s_version[1]))) {
        return s_version.substr(1);
    }
    return s_version;
}

// Compare two digit runs as numbers, without converting them.
int compare_digit_tokens(const std::string &s_left, const std::string &s_right) {
    std::size_t i_left = s_left.find_first_not_of('0');
    std::size_t i_right = s_right.find_first_not_of('0');
    const std::string s_left_trimmed =
        std::string::npos == i_left ? std::string() : s_left.substr(i_left);
    const std::string s_right_trimmed =
        std::string::npos == i_right ? std::string() : s_right.substr(i_right);
    if (s_left_trimmed.size() != s_right_trimmed.size()) {
        return s_left_trimmed.size() < s_right_trimmed.size() ? -1 : 1;
    }
    if (s_left_trimmed == s_right_trimmed) {
        return 0;
    }
    return s_left_trimmed < s_right_trimmed ? -1 : 1;
}

}  // namespace

namespace {

// A version in the SemVer shape: numeric dotted core, optional '-' prerelease, no
// build metadata (stripped before parsing).  A leading v is not part of it.
struct semver_o {
    std::vector<std::string> o_core;
    std::vector<std::string> o_prerelease;
    bool b_valid = false;
};

std::vector<std::string> split_on(const std::string &s_text, const char c_separator) {
    std::vector<std::string> o_parts;
    std::size_t i_start = 0;
    while (i_start <= s_text.size()) {
        const std::size_t i_end = s_text.find(c_separator, i_start);
        o_parts.push_back(std::string::npos == i_end
                              ? s_text.substr(i_start)
                              : s_text.substr(i_start, i_end - i_start));
        if (std::string::npos == i_end) {
            break;
        }
        i_start = i_end + 1;
    }
    return o_parts;
}

bool parse_semver(const std::string &s_version, semver_o &o_version) {
    o_version = semver_o{};
    if (s_version.empty()) {
        return false;
    }
    const std::size_t i_dash = s_version.find('-');
    const std::string s_core =
        std::string::npos == i_dash ? s_version : s_version.substr(0, i_dash);
    o_version.o_core = split_on(s_core, '.');
    if (o_version.o_core.empty() || 3 < o_version.o_core.size()) {
        return false;
    }
    for (const std::string &s_part : o_version.o_core) {
        if (!is_digit_token(s_part)) {
            return false;
        }
    }
    if (std::string::npos != i_dash) {
        const std::string s_pre = s_version.substr(i_dash + 1);
        if (s_pre.empty()) {
            return false;
        }
        o_version.o_prerelease = split_on(s_pre, '.');
        for (const std::string &s_identifier : o_version.o_prerelease) {
            if (s_identifier.empty()) {
                return false;
            }
            for (const char c_character : s_identifier) {
                const unsigned char u_character = static_cast<unsigned char>(c_character);
                if (!std::isalnum(u_character) && '-' != c_character) {
                    return false;
                }
            }
        }
    }
    o_version.b_valid = true;
    return true;
}

std::string lowercase(const std::string &s_text) {
    std::string s_result;
    s_result.reserve(s_text.size());
    for (const char c_character : s_text) {
        s_result += static_cast<char>(
            std::tolower(static_cast<unsigned char>(c_character)));
    }
    return s_result;
}

int compare_semver(const semver_o &o_left, const semver_o &o_right) {
    const std::size_t u_core = std::max(o_left.o_core.size(), o_right.o_core.size());
    for (std::size_t i_index = 0; i_index < u_core; i_index++) {
        const std::string s_left = i_index < o_left.o_core.size() ? o_left.o_core[i_index] : "0";
        const std::string s_right = i_index < o_right.o_core.size() ? o_right.o_core[i_index] : "0";
        const int i_compare = compare_digit_tokens(s_left, s_right);
        if (0 != i_compare) {
            return i_compare;
        }
    }
    const bool b_left_pre = !o_left.o_prerelease.empty();
    const bool b_right_pre = !o_right.o_prerelease.empty();
    if (b_left_pre != b_right_pre) {
        return b_left_pre ? -1 : 1;
    }
    const std::size_t u_pre = std::max(o_left.o_prerelease.size(), o_right.o_prerelease.size());
    for (std::size_t i_index = 0; i_index < u_pre; i_index++) {
        if (i_index >= o_left.o_prerelease.size()) {
            return -1;
        }
        if (i_index >= o_right.o_prerelease.size()) {
            return 1;
        }
        const std::string &s_left = o_left.o_prerelease[i_index];
        const std::string &s_right = o_right.o_prerelease[i_index];
        const bool b_left_digits = is_digit_token(s_left);
        const bool b_right_digits = is_digit_token(s_right);
        if (b_left_digits && b_right_digits) {
            const int i_compare = compare_digit_tokens(s_left, s_right);
            if (0 != i_compare) {
                return i_compare;
            }
            continue;
        }
        if (b_left_digits != b_right_digits) {
            // Numeric identifiers always have lower precedence than non-numeric.
            return b_left_digits ? -1 : 1;
        }
        const std::string s_left_lower = lowercase(s_left);
        const std::string s_right_lower = lowercase(s_right);
        if (s_left_lower != s_right_lower) {
            return s_left_lower < s_right_lower ? -1 : 1;
        }
    }
    return 0;
}

}  // namespace

int compare_versions(const std::string &s_left_raw, const std::string &s_right_raw) {
    // Build metadata is ignored by SemVer, and an extra '+' run is not a version.
    // The leading v or V is stripped here, so no caller has to do it.
    const std::string s_left =
        strip_version_prefix(s_left_raw.substr(0, s_left_raw.find('+')));
    const std::string s_right =
        strip_version_prefix(s_right_raw.substr(0, s_right_raw.find('+')));
    semver_o o_left;
    semver_o o_right;
    if (parse_semver(s_left, o_left) && parse_semver(s_right, o_right)) {
        return compare_semver(o_left, o_right);
    }
    const std::vector<std::string> o_left_tokens = version_tokens(s_left);
    const std::vector<std::string> o_right_tokens = version_tokens(s_right);
    const std::size_t u_count = std::max(o_left_tokens.size(), o_right_tokens.size());
    for (std::size_t i_index = 0; i_index < u_count; i_index++) {
        const bool b_left_present = i_index < o_left_tokens.size();
        const bool b_right_present = i_index < o_right_tokens.size();
        const std::string s_left_token = b_left_present ? o_left_tokens[i_index] : std::string();
        const std::string s_right_token = b_right_present ? o_right_tokens[i_index] : std::string();
        if (!b_left_present && !b_right_present) {
            return 0;
        }
        const bool b_left_digits = b_left_present && is_digit_token(s_left_token);
        const bool b_right_digits = b_right_present && is_digit_token(s_right_token);
        if (b_left_present != b_right_present) {
            // The missing side is a release: it beats letters and loses to a number.
            const bool b_present_is_digits = b_left_present ? b_left_digits : b_right_digits;
            if (b_present_is_digits) {
                const std::string &s_number = b_left_present ? s_left_token : s_right_token;
                // The comparison is zero-against-number, so it is the answer for the
                // side that is missing; when that side is the right one, flip it.
                const int i_compare = compare_digit_tokens("0", s_number);
                if (0 != i_compare) {
                    return b_left_present ? -i_compare : i_compare;
                }
                continue;
            }
            return b_left_present ? -1 : 1;
        }
        if (b_left_digits && b_right_digits) {
            const int i_compare = compare_digit_tokens(s_left_token, s_right_token);
            if (0 != i_compare) {
                return i_compare;
            }
            continue;
        }
        if (b_left_digits != b_right_digits) {
            return b_left_digits ? 1 : -1;
        }
        if (s_left_token != s_right_token) {
            return s_left_token < s_right_token ? -1 : 1;
        }
    }
    return 0;
}
}  // namespace gnome_appimage::version
