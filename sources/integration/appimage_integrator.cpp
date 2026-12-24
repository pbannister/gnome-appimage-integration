#include "integration/appimage_integrator.h"

#include "integration/appdir_conformance.h"

#include "appimage/appimage_update_information.h"
#include "version/version_compare.h"

#include "appimage/appimage_reader.h"
#include "appimage/appimage_signature.h"
#include "appimage/squashfs_reader.h"
#include "appimage/iso9660_reader.h"
#include "appimage/payload_reader.h"
#include "desktop/desktop_entry_locator.h"
#include "desktop/icon_theme_locator.h"
#include "desktop/mime_association_reader.h"

#include <algorithm>
#include <cctype>
#include <cerrno>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <dlfcn.h>
#include <fcntl.h>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <sstream>
#include <string>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
#include <utility>
#include <vector>

namespace gnome_appimage::integration {

namespace {

namespace fs = std::filesystem;

using gnome_appimage::appimage::appimage_detection_e;
using gnome_appimage::appimage::appimage_detection_name;
using gnome_appimage::appimage::appimage_info_o;
using gnome_appimage::appimage::appimage_cpu_check;
using gnome_appimage::appimage::appimage_cpu_check_o;
using gnome_appimage::appimage::appimage_cpu_compatibility_e;
using gnome_appimage::appimage::appimage_reader_c;
using gnome_appimage::appimage::appimage_signature_e;
using gnome_appimage::appimage::appimage_signature_label;
using gnome_appimage::appimage::appimage_signature_result_e;
using gnome_appimage::appimage::verify_appimage_signature;
using gnome_appimage::appimage::squashfs_compression_name;
using gnome_appimage::appimage::squashfs_entry_o;
using gnome_appimage::appimage::squashfs_node_type_e;
using gnome_appimage::appimage::squashfs_node_type_name;
using gnome_appimage::appimage::squashfs_reader_c;
using gnome_appimage::appimage::squashfs_stat_o;
using gnome_appimage::appimage::iso9660_reader_c;
using gnome_appimage::appimage::payload_reader_c;
using gnome_appimage::desktop::desktop_entry_file_o;
using gnome_appimage::desktop::desktop_entry_group_o;
using gnome_appimage::desktop::desktop_entry_key_o;
using gnome_appimage::desktop::desktop_entry_reader_c;
using gnome_appimage::desktop::desktop_entry_locator_c;
using gnome_appimage::desktop::icon_theme_locator_c;
using gnome_appimage::desktop::mime_association_reader_c;
using gnome_appimage::appimage::understand_update_information;
using gnome_appimage::appimage::update_transport_e;
using gnome_appimage::appimage::update_information_o;
using gnome_appimage::version::compare_versions;

constexpr const char *VARIABLE_HOME = "HOME";
constexpr const char *VARIABLE_DATA_HOME = "XDG_DATA_HOME";
// One of the conditions the AppImage specification gives against integrating: a
// non-empty value means an integration is already in progress in this environment.
constexpr const char *VARIABLE_DESKTOP_INTEGRATION = "DESKTOPINTEGRATION";

// True when the detected image type carries a payload this project can read:
// a type 2 SquashFS payload, or a type 1 ISO 9660 payload.
bool has_readable_payload(const appimage_info_o &o_info) {
    if (appimage_detection_e::type2 == o_info.detection) {
        return o_info.has_squashfs;
    }
    return appimage_detection_e::type1 == o_info.detection;
}

// Open the payload reader for the detected image type.  Returns null, with an
// error, for a type the reader does not support or a payload it cannot open.
std::unique_ptr<payload_reader_c> open_payload_reader(const appimage_info_o &o_info,
                                                      const std::string &s_path,
                                                      std::string &s_error) {
    std::unique_ptr<payload_reader_c> p_reader;
    if (appimage_detection_e::type2 == o_info.detection) {
        p_reader = std::make_unique<squashfs_reader_c>();
    } else if (appimage_detection_e::type1 == o_info.detection) {
        p_reader = std::make_unique<iso9660_reader_c>();
    } else {
        s_error = "unsupported AppImage type";
        return nullptr;
    }
    if (!p_reader->payload_reader_open(s_path, o_info.payload_offset, s_error)) {
        return nullptr;
    }
    return p_reader;
}

bool is_space_character(char c_character) {
    return ' ' == c_character || '\t' == c_character;
}

std::string trim_spaces(const std::string &s_text) {
    std::size_t i_begin = 0;
    std::size_t i_end = s_text.size();
    while (i_begin < i_end && is_space_character(s_text[i_begin])) {
        i_begin++;
    }
    while (i_begin < i_end && is_space_character(s_text[i_end - 1])) {
        i_end--;
    }
    return s_text.substr(i_begin, i_end - i_begin);
}

// A Name= value is shown in the menu and may not contain a newline; any control
// character becomes a single separating space.
const char *startup_wm_class_explanation_text() {
    return "StartupWMClass tells the dock which running window belongs to this launcher. "
           "Under X11/XWayland it is the class half of the window's WM_CLASS pair; under Wayland "
           "the desktop matches the window application id (reported as the window class by "
           "compositors such as GNOME and Hyprland), which must equal the launcher's desktop "
           "file id. The application can set its identity (a Gtk.Application id or "
           "g_set_prgname(), Qt's setDesktopFileName() and application name, or an X11 "
           "WM_CLASS), and the AppImage author can put the value in the embedded desktop "
           "entry. This tool reads the class from the running application when possible, "
           "keeps a remembered explicit choice or an existing launcher's class, and otherwise "
           "uses the embedded value. Start the application and return to this window to see "
           "the class it reports; when the running window reports a different class, Fix "
           "window class writes it as the expected StartupWMClass.";
}

const char *appdir_conformance_explanation_text() {
    return "AppDir conformance warnings name missing or malformed items at the AppDir root. "
           "/AppRun launches the application, the root desktop entry supplies its identity "
           "and launcher metadata, and /.DirIcon supplies its icon. These findings are "
           "advisory: the AppImage can still be inspected and integrated, but one of them "
           "may stop it from starting or from showing the right icon.";
}

const char *missing_icon_explanation_text() {
    return "No icon was found inside the AppImage payload, so the launcher will show a "
           "generic dock and menu icon until an icon is added and the AppImage is rebuilt.";
}

const char *multiple_root_entries_explanation_text() {
    return "A payload with several root desktop entries is ambiguous: a desktop environment "
           "can choose a different one than this tool, and the launcher written here may "
           "carry another name, icon, MIME types, or StartupWMClass. The AppImage author "
           "should leave one root desktop entry; this tool uses the first one it finds.";
}

const char *appstream_missing_component_explanation_text() {
    return "AppStream metadata is installed under its component id, because application "
           "centres look up metadata by that id. A metadata file without an <id> element has "
           "no name to install it under, so it is left out; the AppImage author should add "
           "the component id and rebuild.";
}

const char *appstream_launchable_explanation_text() {
    return "AppStream metadata names the desktop file it launches with <launchable>. "
           "Application centres connect the catalogue entry to the launcher by that desktop "
           "file id; when it differs from the launcher this tool writes, the entry can list "
           "the application yet fail to launch it. The AppImage author should make the "
           "launchable match the embedded desktop entry's file name.";
}

void add_plan_explanation(integration_plan_o &o_plan, const char *s_explanation) {
    if (o_plan.explanations.end()
        == std::find(o_plan.explanations.begin(), o_plan.explanations.end(), s_explanation)) {
        o_plan.explanations.emplace_back(s_explanation);
    }
}

std::string sanitize_name(const std::string &s_name) {    std::string s_result;
    for (const char c_character : s_name) {
        const unsigned char u_character = static_cast<unsigned char>(c_character);
        if (0x20 > u_character || 0x7f == u_character) {
            if (!s_result.empty() && ' ' != s_result.back()) {
                s_result += ' ';
            }
            continue;
        }
        s_result += c_character;
    }
    return trim_spaces(s_result);
}

std::optional<std::string> environment_value(const std::map<std::string, std::string> &o_environment,
                                             const char *s_name) {    const auto o_found = o_environment.find(s_name);
    if (o_environment.end() == o_found || o_found->second.empty()) {
        return std::nullopt;
    }
    return o_found->second;
}

std::string join_path(const std::string &s_base, const std::string &s_child) {
    return (fs::path(s_base) / s_child).string();
}

std::uint64_t fnv1a_64(const std::string &s_text) {
    std::uint64_t u_hash = 1469598103934665603ULL;
    for (const char c_character : s_text) {
        u_hash ^= static_cast<std::uint64_t>(static_cast<unsigned char>(c_character));
        u_hash *= 1099511628211ULL;
    }
    return u_hash;
}

std::string hex16(std::uint64_t u_value) {
    char s_buffer[32];
    std::snprintf(s_buffer, sizeof(s_buffer), "%016llx",
                  static_cast<unsigned long long>(u_value));
    return s_buffer;
}

// A name the tool appends to a directory of its own must stay one component there.
bool is_single_path_component(const std::string &s_value) {
    if (s_value.empty() || "." == s_value || ".." == s_value) {
        return false;
    }
    for (const char c_character : s_value) {
        const unsigned char u_character = static_cast<unsigned char>(c_character);
        if ('/' == c_character || '\\' == c_character || 0x20 > u_character
            || 0x7f == u_character) {
            return false;
        }
    }
    return true;
}

bool write_file_bytes(const std::string &s_path, const std::string &s_data, std::string &s_error) {
    std::error_code o_error;
    const fs::path o_path(s_path);
    const fs::path o_directory = o_path.parent_path();
    if (!o_directory.empty()) {
        fs::create_directories(o_directory, o_error);
        if (o_error) {
            s_error = "cannot create the directory for " + s_path;
            return false;
        }
    }
    mode_t u_mode = S_IRUSR | S_IWUSR | S_IRGRP | S_IROTH;
    struct stat o_status = {};
    if (0 == stat(s_path.c_str(), &o_status) && S_ISREG(o_status.st_mode)) {
        u_mode = o_status.st_mode & 07777;
    }
    std::string s_template = s_path + ".tmp.XXXXXX";
    std::vector<char> o_template(s_template.begin(), s_template.end());
    o_template.push_back('\0');
    const int i_descriptor = mkstemp(o_template.data());
    if (0 > i_descriptor) {
        s_error = "cannot create a temporary file for " + s_path;
        return false;
    }
    const std::string s_temp = o_template.data();
    bool b_ok = 0 == fchmod(i_descriptor, u_mode);
    const char *p_data = s_data.data();
    std::size_t u_remaining = s_data.size();
    while (b_ok && 0 < u_remaining) {
        const ssize_t i_written = write(i_descriptor, p_data, u_remaining);
        if (0 > i_written) {
            if (EINTR == errno) {
                continue;
            }
            b_ok = false;
            break;
        }
        if (0 == i_written) {
            b_ok = false;
            break;
        }
        p_data += i_written;
        u_remaining -= static_cast<std::size_t>(i_written);
    }
    if (0 != close(i_descriptor)) {
        b_ok = false;
    }
    if (!b_ok) {
        std::error_code o_remove_error;
        fs::remove(s_temp, o_remove_error);
        s_error = "failed while writing " + s_path;
        return false;
    }
    fs::rename(s_temp, s_path, o_error);
    if (o_error) {
        std::error_code o_remove_error;
        fs::remove(s_temp, o_remove_error);
        s_error = "cannot replace " + s_path + ": " + o_error.message();
        return false;
    }
    return true;
}

bool make_executable(const std::string &s_path, std::string &s_error) {
    struct stat o_status;
    if (0 != stat(s_path.c_str(), &o_status)) {
        s_error = "cannot stat " + s_path;
        return false;
    }
    const mode_t u_mode = static_cast<mode_t>(o_status.st_mode | S_IXUSR | S_IXGRP | S_IXOTH);
    if (0 != chmod(s_path.c_str(), u_mode)) {
        s_error = "cannot make " + s_path + " executable";
        return false;
    }
    return true;
}

bool command_exists(const std::string &s_command) {
    if (s_command.empty()) {
        return false;
    }
    if (std::string::npos != s_command.find('/')) {
        return 0 == access(s_command.c_str(), X_OK);
    }
    const char *s_path = std::getenv("PATH");
    if (nullptr == s_path) {
        return false;
    }
    std::string s_remaining = s_path;
    std::size_t i_start = 0;
    while (i_start <= s_remaining.size()) {
        const std::size_t i_end = s_remaining.find(':', i_start);
        const std::string s_directory = std::string::npos == i_end
                                            ? s_remaining.substr(i_start)
                                            : s_remaining.substr(i_start, i_end - i_start);
        if (!s_directory.empty()) {
            const std::string s_candidate = join_path(s_directory, s_command);
            if (0 == access(s_candidate.c_str(), X_OK)) {
                return true;
            }
        }
        if (std::string::npos == i_end) {
            break;
        }
        i_start = i_end + 1;
    }
    return false;
}

bool run_command(const std::vector<std::string> &o_arguments, int &o_exit_code) {
    o_exit_code = -1;
    if (o_arguments.empty()) {
        return false;
    }
    std::vector<char *> o_raw;
    o_raw.reserve(o_arguments.size() + 1);
    for (const std::string &s_argument : o_arguments) {
        o_raw.push_back(const_cast<char *>(s_argument.c_str()));
    }
    o_raw.push_back(nullptr);

    // The child inherits this process's buffered output, and the freopen() below
    // flushes it to the real stdout before reopening, which would print everything
    // written so far a second time. Flush first, so only the parent writes it.
    std::cout.flush();
    std::cerr.flush();
    const pid_t i_child = fork();
    if (0 > i_child) {
        return false;
    }
    if (0 == i_child) {
        // Cache maintenance is not the caller's output; keep it out of the way.
        if (nullptr == std::freopen("/dev/null", "w", stdout)) {
            _exit(127);
        }
        if (nullptr == std::freopen("/dev/null", "w", stderr)) {
            _exit(127);
        }
        execvp(o_raw[0], o_raw.data());
        _exit(127);
    }
    int i_status = 0;
    if (i_child != waitpid(i_child, &i_status, 0)) {
        return false;
    }
    if (WIFEXITED(i_status)) {
        o_exit_code = WEXITSTATUS(i_status);
        return true;
    }
    return false;
}

// After icons change, the theme cache must be refreshed.  GTK trusts a cache
// whose mtime is not older than the theme directory, and then never rescans the
// size directories, so a stale cache hides every newly installed icon.
void refresh_icon_cache(const std::string &s_theme_directory) {
    if (s_theme_directory.empty()) {
        return;
    }
    std::error_code o_error;
    if (!fs::is_directory(s_theme_directory, o_error)) {
        return;
    }
    const char *s_tool = nullptr;
    if (command_exists("gtk4-update-icon-cache")) {
        s_tool = "gtk4-update-icon-cache";
    } else if (command_exists("gtk-update-icon-cache")) {
        s_tool = "gtk-update-icon-cache";
    }
    if (nullptr == s_tool) {
        return;
    }
    int i_exit_code = 0;
    run_command({s_tool, "-f", "-t", s_theme_directory}, i_exit_code);
}

// Rebuild the AppStream catalogue cache, which is what makes a newly installed component
// visible to application centres.  AppStream renamed the command: 1.0 spells it
// "refresh --cache" and earlier releases "refresh-cache", so both are tried and whichever
// this machine does not have fails quietly.  A cache that was not rebuilt is not a reason
// to fail an integration -- the next catalogue refresh picks the file up anyway -- so
// nothing is reported either way.
void refresh_appstream_cache() {
    if (!command_exists("appstreamcli")) {
        return;
    }
    int i_exit_code = 0;
    run_command({"appstreamcli", "refresh", "--cache"}, i_exit_code);
    if (0 != i_exit_code) {
        run_command({"appstreamcli", "refresh-cache"}, i_exit_code);
    }
}

// The standard bitmap sizes the hicolor theme lists.  GTK opens only the
// directories a theme's index.theme names, so a payload icon shipped under any
// other size -- 1024x1024 and 720x720 are the corpus cases -- is invisible when
// it is copied verbatim.  Such a size is remapped to the largest standard size
// that is no larger than it.
constexpr int STANDARD_ICON_SIZES[] = {16, 22, 24, 32, 36, 48, 64,
                                       72, 96, 128, 192, 256, 512};

bool is_standard_icon_size(const int i_size) {
    for (const int i_standard : STANDARD_ICON_SIZES) {
        if (i_standard == i_size) {
            return true;
        }
    }
    return false;
}

int nearest_standard_icon_size(const int i_size) {
    int i_result = STANDARD_ICON_SIZES[0];
    for (const int i_standard : STANDARD_ICON_SIZES) {
        if (i_standard > i_size) {
            break;
        }
        i_result = i_standard;
    }
    return i_result;
}

// The size directory a payload icon is written into.  "scalable" is kept; a
// standard bitmap size is kept; anything else is remapped to a standard size at
// or below it, so the icon lands where GTK searches for it.  A malformed or
// empty name, such as 0x0, becomes 256x256.
std::string canonical_icon_size_directory(const std::string &s_name) {
    if ("scalable" == s_name) {
        return s_name;
    }
    const int i_size = icon_theme_locator_c::icon_theme_locator_size_from_directory_name(s_name);
    if (0 >= i_size) {
        return "256x256";
    }
    if (!is_standard_icon_size(i_size)) {
        const int i_remapped = nearest_standard_icon_size(i_size);
        return std::to_string(i_remapped) + "x" + std::to_string(i_remapped);
    }
    return std::to_string(i_size) + "x" + std::to_string(i_size);
}

std::string current_timestamp() {
    const std::time_t i_now = std::time(nullptr);
    std::tm o_time{};
    gmtime_r(&i_now, &o_time);
    char s_buffer[32];
    std::strftime(s_buffer, sizeof(s_buffer), "%Y-%m-%dT%H:%M:%SZ", &o_time);
    return s_buffer;
}

// Quote one Exec argument the way the Desktop Entry Specification requires.
std::string exec_quote(const std::string &s_argument) {
    bool b_needs_quotes = s_argument.empty();
    for (const char c_character : s_argument) {
        if (is_space_character(c_character) || '"' == c_character || '\'' == c_character
            || '\\' == c_character || '>' == c_character || '<' == c_character
            || '~' == c_character || '|' == c_character || '&' == c_character
            || ';' == c_character || '$' == c_character || '*' == c_character
            || '?' == c_character || '#' == c_character || '(' == c_character
            || ')' == c_character || '`' == c_character) {
            b_needs_quotes = true;
            break;
        }
    }
    if (!b_needs_quotes) {
        return s_argument;
    }
    std::string s_result = "\"";
    for (const char c_character : s_argument) {
        if ('"' == c_character || '\\' == c_character || '$' == c_character
            || '`' == c_character) {
            s_result += '\\';
        }
        s_result += c_character;
    }
    s_result += '"';
    return s_result;
}

// Encode one logical value for the Desktop Entry file format, so backslashes,
// newlines, tabs and leading or trailing spaces round-trip instead of injecting lines.
std::string desktop_entry_escape_value(const std::string &s_value) {
    std::string s_result;
    for (std::size_t i_index = 0; i_index < s_value.size(); i_index++) {
        const char c_character = s_value[i_index];
        switch (c_character) {
            case '\\':
                s_result += "\\\\";
                break;
            case '\n':
                s_result += "\\n";
                break;
            case '\r':
                s_result += "\\r";
                break;
            case '\t':
                s_result += "\\t";
                break;
            case ' ':
                if (0 == i_index || s_value.size() - 1 == i_index) {
                    s_result += "\\s";
                } else {
                    s_result += ' ';
                }
                break;
            default:
                if (0x20 > static_cast<unsigned char>(c_character)
                    || 0x7f == static_cast<unsigned char>(c_character)) {
                    s_result += ' ';
                } else {
                    s_result += c_character;
                }
                break;
        }
    }
    return s_result;
}

std::string exec_field_code(const std::string &s_exec) {
    for (std::size_t i_index = 0; i_index + 1 < s_exec.size(); i_index++) {
        if ('%' != s_exec[i_index]) {
            continue;
        }
        const char c_code = s_exec[i_index + 1];
        if ('%' == c_code) {
            i_index++;
            continue;
        }
        if ('f' == c_code || 'F' == c_code || 'u' == c_code || 'U' == c_code) {
            return std::string("%") + c_code;
        }
        // Not a file or URL code: %i (icon), %c (name), %k (desktop path), or a
        // deprecated code.  None of those belongs in a launcher that runs an
        // AppImage, so skip it and keep looking for the file code.
        i_index++;
    }
    return "%U";
}

// The literal arguments an embedded Exec carries after its program, with field
// codes removed and "%%" kept as a literal percent.  These belong in the
// launcher: an AppImage that writes "Exec=AppRun --no-sandbox %U" needs
// --no-sandbox, because the Chromium sandbox aborts on a chrome-sandbox helper
// that is not setuid root inside the FUSE mount, and dropping every argument
// that is not a field code dropped exactly the flag that lets it start.
std::string exec_literal_arguments(const std::string &s_exec) {
    const std::string s_trimmed = trim_spaces(s_exec);
    std::size_t i_start = 0;
    if (!s_trimmed.empty() && '"' == s_trimmed[0]) {
        // Skip the quoted program token, honouring backslash escapes.
        i_start = 1;
        while (i_start < s_trimmed.size()) {
            if ('\\' == s_trimmed[i_start] && i_start + 1 < s_trimmed.size()) {
                i_start += 2;
                continue;
            }
            if ('"' == s_trimmed[i_start]) {
                i_start++;
                break;
            }
            i_start++;
        }
    } else {
        const std::size_t i_space = s_trimmed.find(' ');
        i_start = std::string::npos == i_space ? s_trimmed.size() : i_space;
    }

    std::string s_arguments;
    std::size_t i_index = i_start;
    while (i_index < s_trimmed.size()) {
        if ('%' == s_trimmed[i_index] && i_index + 1 < s_trimmed.size()) {
            if ('%' != s_trimmed[i_index + 1]) {
                // The field code is extracted separately and appended at the end.
                i_index += 2;
                continue;
            }
            s_arguments += "%%";
            i_index += 2;
            continue;
        }
        s_arguments += s_trimmed[i_index];
        i_index++;
    }
    return trim_spaces(s_arguments);
}

// Split an Exec line into arguments, honouring the Desktop Entry Specification's
// double-quote and backslash rules.
std::vector<std::string> exec_tokens(const std::string &s_exec) {
    std::vector<std::string> o_tokens;
    std::size_t i_index = 0;
    while (i_index < s_exec.size()) {
        while (i_index < s_exec.size() && is_space_character(s_exec[i_index])) {
            i_index++;
        }
        if (i_index >= s_exec.size()) {
            break;
        }
        std::string s_token;
        bool b_quoted = false;
        while (i_index < s_exec.size()) {
            const char c_character = s_exec[i_index];
            if (!b_quoted && is_space_character(c_character)) {
                break;
            }
            if ('"' == c_character) {
                b_quoted = !b_quoted;
                i_index++;
                continue;
            }
            if ('\\' == c_character && i_index + 1 < s_exec.size()) {
                i_index++;
                s_token += s_exec[i_index++];
                continue;
            }
            s_token += c_character;
            i_index++;
        }
        o_tokens.push_back(std::move(s_token));
    }
    return o_tokens;
}

// Parse the leading executable token of an Exec line, honouring double quotes.
std::string exec_program(const std::string &s_exec) {
    return integration_launcher_program(s_exec);
}

// Two spellings may name the same file, directly or through a symlink.
bool same_file_path(const std::string &s_left, const std::string &s_right) {
    if (s_left.empty() || s_right.empty()) {
        return false;
    }
    if (s_left == s_right) {
        return true;
    }
    std::error_code o_error;
    const fs::path o_left = fs::weakly_canonical(fs::path(s_left), o_error);
    if (o_error) {
        return false;
    }
    o_error.clear();
    const fs::path o_right = fs::weakly_canonical(fs::path(s_right), o_error);
    if (o_error) {
        return false;
    }
    return o_left == o_right;
}

std::string strip_extension(const std::string &s_name) {
    const std::size_t i_dot = s_name.rfind('.');
    if (std::string::npos == i_dot || 0 == i_dot) {
        return s_name;
    }
    return s_name.substr(0, i_dot);
}

// Never overwrite an earlier backup: add a numeric suffix when the name is taken.
std::string unique_backup_path(const std::string &s_directory, const std::string &s_filename) {
    std::string s_candidate = join_path(s_directory, s_filename);
    std::error_code o_error;
    if (!fs::exists(s_candidate, o_error)) {
        return s_candidate;
    }
    const std::string s_stem = strip_extension(s_filename);
    const std::string s_extension = fs::path(s_filename).extension().string();
    for (int i_suffix = 2;; i_suffix++) {
        s_candidate =
            join_path(s_directory, s_stem + "-" + std::to_string(i_suffix) + s_extension);
        o_error.clear();
        if (!fs::exists(s_candidate, o_error)) {
            return s_candidate;
        }
    }
}

// Reduce an application name to a comparison key: trim, drop a trailing " (N)",
// and lower-case, so "FreeCAD" and "FreeCAD (1)" compare equal.
std::string normalize_application_name(const std::string &s_name) {
    std::string s_result = trim_spaces(s_name);
    if (!s_result.empty() && ')' == s_result.back() && 3 < s_result.size()) {
        const std::size_t i_open = s_result.rfind(" (");
        if (std::string::npos != i_open) {
            bool b_digits = true;
            for (std::size_t i_index = i_open + 2; i_index + 1 < s_result.size(); i_index++) {
                if ('0' > s_result[i_index] || '9' < s_result[i_index]) {
                    b_digits = false;
                    break;
                }
            }
            if (b_digits) {
                s_result = trim_spaces(s_result.substr(0, i_open));
            }
        }
    }
    std::string s_lower;
    for (const char c_character : s_result) {
        s_lower += ('A' <= c_character && 'Z' >= c_character)
                       ? static_cast<char>(c_character - 'A' + 'a')
                       : c_character;
    }
    return s_lower;
}

// Find a dotted version in a filename, for example
// FreeCAD_1.1.3-Linux-x86_64.AppImage -> 1.1.3.
std::string version_from_filename(const std::string &s_filename) {
    const auto is_digit = [](const char c_character) {
        return '0' <= c_character && '9' >= c_character;
    };
    for (std::size_t i_index = 0; i_index < s_filename.size(); i_index++) {
        std::size_t i_first_digit = i_index;
        if (('v' == s_filename[i_index] || 'V' == s_filename[i_index])
            && i_index + 1 < s_filename.size() && is_digit(s_filename[i_index + 1])) {
            i_first_digit = i_index + 1;
        } else if (!is_digit(s_filename[i_index])) {
            continue;
        }
        if (0 < i_index
            && (std::isalnum(static_cast<unsigned char>(s_filename[i_index - 1]))
                || '.' == s_filename[i_index - 1])) {
            continue;
        }
        std::size_t i_end = i_first_digit;
        while (i_end < s_filename.size() && is_digit(s_filename[i_end])) {
            i_end++;
        }
        int i_segments = 0;
        while (i_end + 1 < s_filename.size() && '.' == s_filename[i_end]
               && is_digit(s_filename[i_end + 1])) {
            i_end++;
            while (i_end < s_filename.size() && is_digit(s_filename[i_end])) {
                i_end++;
            }
            i_segments++;
        }
        if (0 < i_segments) {
            return s_filename.substr(i_first_digit, i_end - i_first_digit);
        }
    }
    return {};
}

// Read the first <release version="..."> from AppStream metadata.
// The text between <tag ...> and </tag>, or empty.  These files are read with simple
// scanning rather than an XML parser, like the version above: the payload is untrusted
// and a text scan cannot be talked into expanding an entity.
std::string appstream_element_text(const std::string &s_text,
                                   const std::string &s_tag) {
    const std::string s_open = "<" + s_tag;
    std::size_t i_open = s_text.find(s_open);
    while (std::string::npos != i_open) {
        const std::size_t i_name_end = i_open + s_open.size();
        const bool b_tag_boundary =
            i_name_end < s_text.size()
            && ('>' == s_text[i_name_end] || '/' == s_text[i_name_end]
                || 0 != std::isspace(static_cast<unsigned char>(s_text[i_name_end])));
        if (b_tag_boundary) {
            const std::size_t i_tag_end = s_text.find('>', i_open);
            if (std::string::npos == i_tag_end) {
                return {};
            }
            const std::string s_close = "</" + s_tag + ">";
            const std::size_t i_close = s_text.find(s_close, i_tag_end);
            if (std::string::npos == i_close) {
                return {};
            }
            return s_text.substr(i_tag_end + 1, i_close - i_tag_end - 1);
        }
        i_open = s_text.find(s_open, i_open + 1);
    }
    return {};
}

// The AppStream component id.  This is the identity, not the file name: one payload in
// the corpus names its file subsurface.metainfo.xml and declares
// org.subsurface_divelog.Subsurface inside it.
std::string appstream_id_from_text(const std::string &s_text) {
    return appstream_element_text(s_text, "id");
}

// The desktop id an AppStream component says it launches.  Application centres use it to
// connect the component to a launcher, so a value that names a launcher nobody wrote
// leaves the application listed and unable to start.
std::string appstream_launchable_from_text(const std::string &s_text) {
    return appstream_element_text(s_text, "launchable");
}

bool text_ends_with(const std::string &s_text, const std::string &s_suffix) {
    return s_text.size() >= s_suffix.size()
           && 0 == s_text.compare(s_text.size() - s_suffix.size(), s_suffix.size(), s_suffix);
}

std::string version_from_appstream_text(const std::string &s_text) {
    std::string s_highest;
    std::size_t i_release = s_text.find("<release");
    while (std::string::npos != i_release) {
        const std::size_t i_version = s_text.find("version=\"", i_release);
        const std::size_t i_tag_end = s_text.find('>', i_release);
        if (std::string::npos != i_version
            && (std::string::npos == i_tag_end || i_version < i_tag_end)) {
            const std::size_t i_begin = i_version + 9;
            const std::size_t i_end = s_text.find('"', i_begin);
            if (std::string::npos != i_end) {
                const std::string s_version = s_text.substr(i_begin, i_end - i_begin);
                if (!s_version.empty()
                    && (s_highest.empty()
                        || 0 < compare_versions(s_version, s_highest))) {
                    s_highest = s_version;
                }
            }
        }
        i_release = s_text.find("<release", i_release + 1);
    }
    return s_highest;
}

// Extract the application version from an AppImage without running it.
// Sources are tried in order: X-AppImage-Version, AppStream, the file name.
std::string version_of_appimage(const std::string &s_path, std::string &s_source) {
    s_source.clear();
    appimage_info_o o_info;
    if (!appimage_reader_c::appimage_reader_read(s_path, o_info) || !has_readable_payload(o_info)) {
        return {};
    }
    std::string s_error;
    auto p_reader = open_payload_reader(o_info, s_path, s_error);
    if (!p_reader) {
        return {};
    }

    std::vector<squashfs_entry_o> o_desktops;
    if (p_reader->payload_reader_list_root_files_with_extension(".desktop", o_desktops, s_error)
        && !o_desktops.empty()) {
        std::string s_content;
        if (p_reader->payload_reader_read_file(o_desktops[0].path, s_content, s_error)) {
            desktop_entry_file_o o_entry;
            std::vector<gnome_appimage::desktop::desktop_entry_diagnostic_o> o_diagnostics;
            desktop_entry_reader_c::desktop_entry_reader_parse_text(s_content, o_entry, o_diagnostics);
            const std::string s_value =
                o_entry.desktop_entry_file_value("Desktop Entry", "X-AppImage-Version").value_or(std::string());
            if (!s_value.empty()) {
                s_source = "X-AppImage-Version";
                return s_value;
            }
        }
    }

    std::vector<squashfs_entry_o> o_metainfo;
    if (p_reader->payload_reader_list_directory("/usr/share/metainfo", o_metainfo, s_error)) {
        for (const squashfs_entry_o &o_file : o_metainfo) {
            if (std::string::npos == o_file.name.find(".appdata.xml")
                && std::string::npos == o_file.name.find(".metainfo.xml")) {
                continue;
            }
            std::string s_content;
            if (!p_reader->payload_reader_read_file(o_file.path, s_content, s_error)) {
                continue;
            }
            const std::string s_version = version_from_appstream_text(s_content);
            if (!s_version.empty()) {
                s_source = "AppStream";
                return s_version;
            }
        }
    }

    const std::string s_version = version_from_filename(fs::path(s_path).filename().string());
    if (!s_version.empty()) {
        s_source = "filename";
    }
    return s_version;
}

// Find launchers that already represent the application being installed.
std::vector<integration_conflict_o> detect_application_conflicts(
    const std::map<std::string, std::string> &o_environment,
    const std::string &s_new_name_key,
    const std::string &s_new_appimage_name,
    const std::string &s_new_wm_class,
    const std::string &s_new_appimage_stem,
    const std::string &s_new_appimage_path,
    const std::string &s_new_desktop_id,
    const std::string &s_new_identifier,
    const std::vector<installed_appimage_o> &o_installed,
    bool b_refresh_own_launchers, const std::string &s_replaced_appimage_path) {
    std::vector<integration_conflict_o> o_conflicts;
    const desktop_entry_locator_c o_locator(o_environment);
    for (const gnome_appimage::desktop::desktop_entry_candidate_o &o_candidate :
         o_locator.desktop_entry_locator_list()) {
        const installed_appimage_o *p_record = nullptr;
        for (const installed_appimage_o &o_entry : o_installed) {
            if (o_entry.desktop_entry_path == o_candidate.path) {
                p_record = &o_entry;
                break;
            }
        }
        const bool b_managed = nullptr != p_record;
        // Our own launcher at our own target id belongs to this AppImage while it
        // either points at this very file or was written for this same AppImage; the
        // identifier is derived from the content, so a moved AppImage keeps it. It is
        // recorded so its record can be refreshed, but it is not a conflict. A
        // different AppImage claiming the same identifier must be an explicit choice,
        // never a silent takeover.
        desktop_entry_file_o o_entry;
        std::vector<gnome_appimage::desktop::desktop_entry_diagnostic_o> o_diagnostics;
        if (!desktop_entry_reader_c::desktop_entry_reader_parse_file(o_candidate.path, o_entry, o_diagnostics)) {
            continue;
        }
        if (b_managed && o_candidate.id == s_new_desktop_id) {
            const std::string s_existing_appimage =
                exec_program(o_entry.desktop_entry_file_value("Desktop Entry", "Exec").value_or(std::string()));
            const bool b_same_file = same_file_path(s_existing_appimage, s_new_appimage_path);
            const bool b_same_appimage =
                b_same_file
                || (!s_new_identifier.empty() && p_record->identifier == s_new_identifier);
            if (b_same_appimage) {
                integration_conflict_o o_upgrade;
                o_upgrade.desktop_id = o_candidate.id;
                o_upgrade.path = o_candidate.path;
                o_upgrade.name = o_entry.desktop_entry_file_value("Desktop Entry", "Name").value_or(std::string());
                o_upgrade.appimage_path = s_existing_appimage;
                o_upgrade.icon = o_entry.desktop_entry_file_value("Desktop Entry", "Icon").value_or(std::string());
                o_upgrade.wm_class =
                    o_entry.desktop_entry_file_value("Desktop Entry", "StartupWMClass").value_or(std::string());
                o_upgrade.exec_exists =
                    !s_existing_appimage.empty() && fs::exists(s_existing_appimage);
                if (o_upgrade.exec_exists) {
                    std::string s_version_source;
                    o_upgrade.version = version_of_appimage(s_existing_appimage, s_version_source);
                }
                o_upgrade.managed = true;
                o_upgrade.upgrade = true;
                if (b_same_file) {
                    o_upgrade.origin = "this tool (upgrade)";
                } else {
                    // The AppImage was moved or copied: the launcher points somewhere
                    // else, so it needs the entry rewritten rather than replaced.
                    o_upgrade.repair = true;
                    o_upgrade.origin =
                        o_upgrade.exec_exists
                            ? "this tool (this AppImage, now at a different path)"
                            : "this tool (this AppImage, and its launcher is broken)";
                }
                o_conflicts.push_back(std::move(o_upgrade));
                continue;
            }
        }
        const std::string s_name_key = normalize_application_name(
            o_entry.desktop_entry_file_value("Desktop Entry", "Name").value_or(std::string()));
        const std::string s_appimage_name =
            o_entry.desktop_entry_file_value("Desktop Entry", "X-AppImage-Name").value_or(std::string());
        const std::string s_wm_class =
            o_entry.desktop_entry_file_value("Desktop Entry", "StartupWMClass").value_or(std::string());
        const std::string s_exec =
            exec_program(o_entry.desktop_entry_file_value("Desktop Entry", "Exec").value_or(std::string()));
        const std::string s_exec_stem = strip_extension(fs::path(s_exec).filename().string());

        const bool b_name_match =
            !s_name_key.empty() && !s_new_name_key.empty() && s_name_key == s_new_name_key;
        const bool b_appimage_name_match = !s_appimage_name.empty() && !s_new_appimage_name.empty()
                                           && s_appimage_name == s_new_appimage_name;
        const bool b_wm_match = !s_wm_class.empty() && !s_new_wm_class.empty()
                                && s_wm_class == s_new_wm_class;
        const bool b_file_match = !s_exec_stem.empty() && !s_new_appimage_stem.empty()
                                  && s_exec_stem == s_new_appimage_stem;
        if (!b_name_match && !b_appimage_name_match && !b_wm_match && !b_file_match) {
            continue;
        }
        // While refreshing a record, another launcher this tool wrote for the very
        // same AppImage is not a competing claim: it is a second launcher for one
        // file, and both are about to be rewritten.
        if (b_refresh_own_launchers && b_managed
            && (same_file_path(s_exec, s_new_appimage_path)
                || (!s_replaced_appimage_path.empty()
                    && same_file_path(s_exec, s_replaced_appimage_path)))) {
            continue;
        }

        integration_conflict_o o_conflict;
        o_conflict.desktop_id = o_candidate.id;
        o_conflict.path = o_candidate.path;
        o_conflict.name = o_entry.desktop_entry_file_value("Desktop Entry", "Name").value_or(std::string());
        o_conflict.appimage_path = s_exec;
        o_conflict.icon = o_entry.desktop_entry_file_value("Desktop Entry", "Icon").value_or(std::string());
        o_conflict.wm_class = s_wm_class;
        o_conflict.exec_exists = !s_exec.empty() && fs::exists(s_exec);
        if (o_conflict.exec_exists) {
            std::string s_version_source;
            o_conflict.version = version_of_appimage(s_exec, s_version_source);
        }
        o_conflict.managed = b_managed;
        if (b_managed) {
            // The same identifier from this tool means a different AppImage wants it.
            o_conflict.origin = o_candidate.id == s_new_desktop_id
                                    ? "this tool (a different AppImage for the same identifier)"
                                    : "this tool";
        } else if (!o_entry.desktop_entry_file_value("Desktop Entry", "X-AppImage-Identifier")
                        .value_or(std::string())
                        .empty()) {
            // This tool writes the same key, so provenance, not the key, decides.
            o_conflict.origin = !o_entry.desktop_entry_file_value("Desktop Entry", "X-Integrated-By")
                                     .value_or(std::string())
                                     .empty()
                                    ? "this tool (launcher with no record)"
                                    : "AppImageLauncher";
        } else {
            o_conflict.origin = "unknown";
        }
        o_conflicts.push_back(std::move(o_conflict));
    }
    return o_conflicts;
}

bool has_icon_extension(const std::string &s_name) {
    return std::string::npos != s_name.find(".png") || std::string::npos != s_name.find(".svg")
           || std::string::npos != s_name.find(".svgz") || std::string::npos != s_name.find(".xpm");
}

std::string manifest_get(const std::vector<std::pair<std::string, std::string>> &o_lines,
                         const std::string &s_key) {
    for (const std::pair<std::string, std::string> &o_line : o_lines) {
        if (o_line.first == s_key) {
            return o_line.second;
        }
    }
    return {};
}

std::vector<std::string> manifest_get_all(
    const std::vector<std::pair<std::string, std::string>> &o_lines, const std::string &s_key) {
    std::vector<std::string> o_values;
    for (const std::pair<std::string, std::string> &o_line : o_lines) {
        if (o_line.first == s_key) {
            o_values.push_back(o_line.second);
        }
    }
    return o_values;
}

bool remove_recorded_path(const std::string &s_path, const char *s_label,
                          std::string &s_error) {
    if (s_path.empty()) {
        return true;
    }
    std::error_code o_error;
    fs::remove(s_path, o_error);
    if (o_error) {
        s_error = "cannot remove " + std::string(s_label) + " " + s_path + ": "
                  + o_error.message();
        return false;
    }
    return true;
}

// Restore "original|backup" recorded when a conflicting launcher was replaced.
bool restore_backup_pair(const std::string &s_pair, std::string &s_error) {
    const std::size_t i_bar = s_pair.find('|');
    if (std::string::npos == i_bar) {
        s_error = "malformed restore record: " + s_pair;
        return false;
    }
    const std::string s_original = s_pair.substr(0, i_bar);
    const std::string s_backup = s_pair.substr(i_bar + 1);
    if (s_original.empty() || s_backup.empty()) {
        s_error = "malformed restore record: " + s_pair;
        return false;
    }
    std::error_code o_error;
    const bool b_backup_exists = fs::exists(s_backup, o_error);
    if (o_error) {
        s_error = "cannot inspect backup " + s_backup + ": " + o_error.message();
        return false;
    }
    if (!b_backup_exists) {
        s_error = "backup " + s_backup + " is missing";
        return false;
    }
    fs::create_directories(fs::path(s_original).parent_path(), o_error);
    if (o_error) {
        s_error = "cannot create the directory for " + s_original + ": "
                  + o_error.message();
        return false;
    }
    fs::rename(s_backup, s_original, o_error);
    if (o_error) {
        o_error.clear();
        fs::copy_file(s_backup, s_original, fs::copy_options::overwrite_existing, o_error);
        if (o_error) {
            s_error = "cannot restore " + s_original + ": " + o_error.message();
            return false;
        }
        o_error.clear();
        fs::remove(s_backup, o_error);
        if (o_error) {
            s_error = "cannot remove the restored backup " + s_backup + ": "
                      + o_error.message();
            return false;
        }
    }
    return true;
}

std::vector<std::pair<std::string, std::string>> read_manifest(const std::string &s_path) {
    std::vector<std::pair<std::string, std::string>> o_lines;
    std::ifstream o_input(s_path);
    std::string s_line;
    while (std::getline(o_input, s_line)) {
        const std::size_t i_equal = s_line.find('=');
        if (std::string::npos == i_equal) {
            continue;
        }
        o_lines.emplace_back(s_line.substr(0, i_equal), s_line.substr(i_equal + 1));
    }
    return o_lines;
}

// True when a record other than the one being removed still names this AppStream file.
// AppStream metadata is named after the component, so two integrations of one application
// -- two architectures, two copies of a file -- write the same path, and the first to be
// removed must not take it away from the other.
bool another_record_names_appstream(const std::string &s_state_directory,
                                    const std::string &s_manifest_removed,
                                    const std::string &s_path) {
    std::error_code o_error;
    const fs::path o_directory(s_state_directory);
    if (!fs::is_directory(o_directory, o_error)) {
        return false;
    }
    for (const fs::directory_entry &o_entry : fs::directory_iterator(o_directory, o_error)) {
        if (!o_entry.is_regular_file(o_error)
            || ".manifest" != o_entry.path().extension().string()
            || o_entry.path().string() == s_manifest_removed) {
            continue;
        }
        for (const std::string &s_pair : manifest_get_all(
                 read_manifest(o_entry.path().string()), "appstream_package")) {
            const std::size_t i_bar = s_pair.find('|');
            const std::string s_target =
                std::string::npos == i_bar ? s_pair : s_pair.substr(0, i_bar);
            if (s_target == s_path) {
                return true;
            }
        }
    }
    return false;
}

}  // namespace

std::string integration_launcher_program(const std::string &s_exec) {
    const std::vector<std::string> o_tokens = exec_tokens(s_exec);
    std::size_t i_index = 0;
    while (i_index < o_tokens.size()) {
        const std::string &s_token = o_tokens[i_index];
        if ("env" == s_token) {
            i_index++;
            while (i_index < o_tokens.size()) {
                const std::string &s_option = o_tokens[i_index];
                if ("--" == s_option) {
                    i_index++;
                    break;
                }
                if (!s_option.empty() && '-' == s_option[0]) {
                    const bool b_takes_value = "-u" == s_option || "--unset" == s_option
                                               || "-C" == s_option || "--chdir" == s_option;
                    i_index++;
                    if (b_takes_value && i_index < o_tokens.size()) {
                        i_index++;
                    }
                    continue;
                }
                const std::size_t i_equal = s_option.find('=');
                if (std::string::npos != i_equal && 0 < i_equal) {
                    i_index++;
                    continue;
                }
                break;
            }
            continue;
        }
        if ("firejail" == s_token) {
            i_index++;
            while (i_index < o_tokens.size()) {
                const std::string &s_option = o_tokens[i_index];
                if ("--appimage" == s_option) {
                    i_index++;
                    break;
                }
                if (!s_option.empty() && '-' == s_option[0]) {
                    i_index++;
                    continue;
                }
                break;
            }
            continue;
        }
        break;
    }
    return i_index < o_tokens.size() ? o_tokens[i_index] : std::string();
}

std::string integration_optout_sentence(const integration_optout_o &o_optout) {
    return o_optout.consequence + " (" + o_optout.condition + ")";
}

std::vector<std::string> appimage_mount_reasons(
    const appimage_mount_needs_o &o_needs,
    const std::vector<std::string> &o_missing_libraries,
    bool b_fuse_device_available,
    bool b_mount_helper_available) {
    std::vector<std::string> o_reasons;
    if (!o_needs.mounts) {
        return o_reasons;
    }
    if (!b_fuse_device_available) {
        o_reasons.emplace_back("/dev/fuse is not present");
    }
    for (const std::string &s_library : o_missing_libraries) {
        o_reasons.emplace_back(s_library + " is not installed, and the runtime loads it "
                                            "by name");
    }
    if (!b_mount_helper_available) {
        o_reasons.emplace_back("no fusermount or fusermount3 is on PATH");
    }
    return o_reasons;
}

std::string integration_version_from_filename(const std::string &s_filename) {
    return version_from_filename(s_filename);
}

std::string integration_sandbox_name(integration_sandbox_e e_sandbox) {
    switch (e_sandbox) {
        case integration_sandbox_e::firejail:
            return "firejail";
        case integration_sandbox_e::none:
            break;
    }
    return "none";
}

bool integration_sandbox_from_name(const std::string &s_name,
                                   integration_sandbox_e &e_sandbox) {
    if ("none" == s_name) {
        e_sandbox = integration_sandbox_e::none;
        return true;
    }
    if ("firejail" == s_name) {
        e_sandbox = integration_sandbox_e::firejail;
        return true;
    }
    return false;
}

bool integration_sandbox_is_available(integration_sandbox_e e_sandbox) {
    switch (e_sandbox) {
        case integration_sandbox_e::firejail:
            // firejail's --appimage mode is what makes this worth doing: it mounts for the
            // application and keeps private-bin and private-lib out of the way, which is
            // exactly what an AppImage needs.
            return command_exists("firejail");
        case integration_sandbox_e::none:
            break;
    }
    return true;
}

std::string appimage_mount_problem(const appimage_mount_needs_o &o_needs,
                                   const std::vector<std::string> &o_missing_libraries,
                                   bool b_fuse_device_available,
                                   bool b_mount_helper_available) {
    const std::vector<std::string> o_reasons =
        appimage_mount_reasons(o_needs, o_missing_libraries, b_fuse_device_available,
                               b_mount_helper_available);
    if (o_reasons.empty()) {
        return {};
    }
    std::string s_reasons;
    for (std::size_t i_index = 0; i_index < o_reasons.size(); ++i_index) {
        if (0 != i_index) {
            s_reasons += 1 + i_index == o_reasons.size() ? " and " : ", ";
        }
        s_reasons += o_reasons[i_index];
    }
    return "this AppImage mounts its payload with FUSE, and " + s_reasons
           + ", so it will not start here; the launcher is still written, and a run with "
             "APPIMAGE_EXTRACT_AND_RUN=1 extracts the payload instead of mounting it";
}

bool fuse_device_is_available() {
    // Opening it is what the runtime does; a device that is present but not usable by this
    // user fails in the same place, so it is asked the same way.
    const int i_descriptor = ::open("/dev/fuse", O_RDWR | O_CLOEXEC);
    if (0 > i_descriptor) {
        return false;
    }
    ::close(i_descriptor);
    return true;
}

bool mount_helper_is_available() {
    return command_exists("fusermount3") || command_exists("fusermount");
}

bool library_is_available(const std::string &s_library) {
    if (s_library.empty()) {
        return true;
    }
    // Loading it is exactly what the runtime will do, and it answers for the loader
    // search path and the cache without this code having to know either.
    void *p_handle = ::dlopen(s_library.c_str(), RTLD_LAZY);
    if (nullptr == p_handle) {
        return false;
    }
    ::dlclose(p_handle);
    return true;
}

std::vector<integration_optout_o> desktop_integration_optouts(
    const std::map<std::string, std::string> &o_environment,
    const std::vector<std::string> &o_sentinel_paths,
    bool b_appimaged_running) {
    std::vector<integration_optout_o> o_optouts;
    for (const std::string &s_path : o_sentinel_paths) {
        if (s_path.empty()) {
            continue;
        }
        std::error_code o_error;
        if (fs::exists(s_path, o_error)) {
            o_optouts.push_back(
                {s_path,
                 "the AppImage specification says not to integrate on a machine that "
                 "carries this file"});
        }
    }
    if (b_appimaged_running) {
        o_optouts.push_back(
            {"a process named appimaged is running",
             "another integrator is at work on this machine, so two launchers may be "
             "written for the same file"});
    }
    const std::optional<std::string> s_desktop_integration =
        environment_value(o_environment, VARIABLE_DESKTOP_INTEGRATION);
    if (s_desktop_integration.has_value() && !s_desktop_integration->empty()) {
        o_optouts.push_back(
            {"DESKTOPINTEGRATION is set to " + *s_desktop_integration,
             "an integration is already in progress in this environment"});
    }
    return o_optouts;
}

std::string integration_identifier(const std::string &s_content_probe) {
    return hex16(fnv1a_64(s_content_probe));
}

std::string integration_sanitize_token(const std::string &s_text) {
    std::string s_result;
    for (const char c_character : s_text) {
        const bool b_allowed = ('A' <= c_character && c_character <= 'Z')
                               || ('a' <= c_character && c_character <= 'z')
                               || ('0' <= c_character && c_character <= '9')
                               || '-' == c_character || '_' == c_character || '.' == c_character;
        s_result += b_allowed ? c_character : '_';
    }
    if (s_result.empty()) {
        s_result = "appimage";
    }
    return s_result;
}

appimage_integrator_c::appimage_integrator_c() {
    // DESKTOPINTEGRATION is carried too: the AppImage specification names a non-empty one
    // as a reason not to integrate, because another integration is already in progress.
    for (const char *s_name : {VARIABLE_HOME, VARIABLE_DATA_HOME, VARIABLE_DESKTOP_INTEGRATION}) {
        const char *s_value = std::getenv(s_name);
        if (nullptr != s_value) {
            o_environment_[s_name] = s_value;
        }
    }
    appimage_integrator_build();
}

appimage_integrator_c::appimage_integrator_c(
    const std::map<std::string, std::string> &o_environment)
    : o_environment_(o_environment) {
    appimage_integrator_build();
}

void appimage_integrator_c::appimage_integrator_build() {
    const std::optional<std::string> s_home_raw = environment_value(o_environment_, VARIABLE_HOME);
    const std::optional<std::string> s_home =
        s_home_raw.has_value() && fs::path(*s_home_raw).is_absolute() ? s_home_raw : std::nullopt;
    const std::optional<std::string> s_data_home_raw =
        environment_value(o_environment_, VARIABLE_DATA_HOME);
    const std::optional<std::string> s_data_home =
        s_data_home_raw.has_value() && fs::path(*s_data_home_raw).is_absolute()
            ? s_data_home_raw
            : std::nullopt;
    s_data_home_ = s_data_home.has_value() ? *s_data_home
                                           : (s_home.has_value()
                                                  ? join_path(*s_home, ".local/share")
                                                  : std::string());
    s_applications_directory_ = join_path(s_data_home_, "applications");
    s_icon_directory_ = join_path(s_data_home_, "icons/hicolor");
    s_mime_packages_directory_ = join_path(s_data_home_, "mime/packages");
    // Where AppStream keeps per-application metadata for this user.  The system-wide
    // counterpart is /usr/share/metainfo, which a user-level integration cannot write.
    s_appstream_directory_ = join_path(s_data_home_, "metainfo");
    s_state_directory_ = join_path(s_data_home_, "gnome-appimage-integration");
    s_install_directory_ = s_home.has_value() ? join_path(*s_home, "Applications")
                                              : std::string();
    o_application_directories_.push_back(s_applications_directory_);
    const desktop_entry_locator_c o_locator(o_environment_);
    for (const std::string &s_directory :
         o_locator.desktop_entry_locator_application_directories()) {
        if (s_directory != s_applications_directory_) {
            o_application_directories_.push_back(s_directory);
        }
    }
}

bool appimage_integrator_c::appimage_integrator_plan(const std::string &s_appimage_path,
                                 const integration_options_o &o_options,
                                 integration_plan_o &o_plan) const {
    o_plan = integration_plan_o{};
    try {
        if (!o_options.identifier_override.empty()
            && !is_single_path_component(o_options.identifier_override)) {
            o_plan.error = "the identifier must be a single path component: "
                           + o_options.identifier_override;
            return false;
        }
        if (!o_options.desktop_file_name.empty()
            && !is_single_path_component(o_options.desktop_file_name)) {
            o_plan.error = "the desktop file name must be a single path component: "
                           + o_options.desktop_file_name;
            return false;
        }
        if (!o_options.icon_name_override.empty()
            && !is_single_path_component(o_options.icon_name_override)) {
            o_plan.error = "the icon name must be a single path component: "
                           + o_options.icon_name_override;
            return false;
        }
        if (s_data_home_.empty() || !fs::path(s_data_home_).is_absolute()) {
            o_plan.error = "HOME or XDG_DATA_HOME must name an absolute directory";
            return false;
        }
        if (!o_options.install_directory.empty()
            && !fs::path(o_options.install_directory).is_absolute()) {
            o_plan.error = "the install directory must be an absolute path: "
                           + o_options.install_directory;
            return false;
        }
        if (o_options.install_directory.empty()
            && (s_install_directory_.empty()
                || !fs::path(s_install_directory_).is_absolute())) {
            o_plan.error = "HOME must name an absolute directory, or pass --install-dir";
            return false;
        }
        std::error_code o_error;
        const std::string s_absolute =
            fs::absolute(s_appimage_path, o_error).lexically_normal().string();
        o_plan.appimage_path = o_error ? s_appimage_path : s_absolute;

        appimage_info_o o_info;
        if (!appimage_reader_c::appimage_reader_read(o_plan.appimage_path, o_info)) {
            o_plan.error = o_info.error;
            return false;
        }
        if (!has_readable_payload(o_info)) {
            o_plan.error = "only type 1 and type 2 AppImages can be integrated";
            return false;
        }

        // An AppImage built for another machine integrates -- integration is only files --
        // but it cannot run here, and taking the wrong asset is an easy download mistake.
        // The file's own ELF header is the only place that says which machine it is for,
        // so say it rather than let the launcher fail silently later.
        const appimage_cpu_check_o o_cpu = appimage_cpu_check(o_info.elf);
        o_plan.run_problem = o_cpu.problem;
        o_plan.can_run = appimage_cpu_compatibility_e::incompatible != o_cpu.compatibility;
        if (appimage_cpu_compatibility_e::compatible_with_compat == o_cpu.compatibility) {
            o_plan.notes.push_back(o_cpu.note);
        } else if (appimage_cpu_compatibility_e::incompatible == o_cpu.compatibility) {
            o_plan.warnings.push_back(
                o_cpu.problem + "; the launcher will be written, but the AppImage cannot run here");
        }

        // The AppImage specification's conditions against integrating on this machine.
        // They are reported, never obeyed: an integration started by a person clicking
        // Integrate is the explicit permission the same section of the specification
        // asks for, so the person is told what the file says and decides.
        const std::vector<std::string> o_sentinel_paths = {
            join_path(s_data_home_, "appimagekit/no_desktopintegration"),
            "/usr/share/appimagekit/no_desktopintegration",
            "/etc/appimagekit/no_desktopintegration",
        };
        o_plan.optouts =
            desktop_integration_optouts(o_environment_, o_sentinel_paths,
                                        o_options.appimaged_running);
        for (const integration_optout_o &o_optout : o_plan.optouts) {
            o_plan.warnings.push_back("desktop integration: "
                                      + integration_optout_sentence(o_optout));
        }

        // Whether the file can start here: a runtime mounts its payload with FUSE, and an
        // older one loads the library by name.  Integration writes files and works either
        // way, so this is a warning about the click rather than a reason to refuse.
        o_plan.mounts_with_fuse =
            appimage_detection_e::type2 == o_info.detection && o_info.has_squashfs;
        o_plan.fuse_libraries = o_info.fuse_libraries;
        if (o_plan.mounts_with_fuse) {
            std::vector<std::string> o_missing_libraries;
            for (const std::string &s_library : o_plan.fuse_libraries) {
                if (!library_is_available(s_library)) {
                    o_missing_libraries.push_back(s_library);
                }
            }
            appimage_mount_needs_o o_needs;
            o_needs.mounts = true;
            o_needs.libraries = o_plan.fuse_libraries;
            const std::string s_problem =
                appimage_mount_problem(o_needs, o_missing_libraries,
                                       fuse_device_is_available(),
                                       mount_helper_is_available());
            if (!s_problem.empty()) {
                o_plan.warnings.push_back(s_problem);
            }
        }

        std::string s_error;
        auto p_reader = open_payload_reader(o_info, o_plan.appimage_path, s_error);
        if (!p_reader) {
            o_plan.error = s_error;
            return false;
        }

        // AppDir conformance is advisory: a readable AppImage is still planned and
        // installed when a top-level item is missing or malformed, but the plan says
        // what an AppDir consumer would find wrong.
        std::vector<appdir_conformance_finding_o> o_conformance;
        std::string s_conformance_error;
        if (!appdir_conformance_check(*p_reader, o_conformance, s_conformance_error)) {
            o_plan.warnings.push_back("AppDir conformance could not be checked: "
                                      + s_conformance_error);
        } else {
            for (const appdir_conformance_finding_o &o_finding : o_conformance) {
                o_plan.warnings.push_back(
                    "AppDir conformance: " + appdir_conformance_finding_sentence(o_finding));
            }
            if (!o_conformance.empty()) {
                o_plan.explanations.push_back(appdir_conformance_explanation_text());
            }
        }

        std::vector<squashfs_entry_o> o_desktop_entries;
        if (!p_reader->payload_reader_list_root_files_with_extension(".desktop", o_desktop_entries, s_error)) {
            o_plan.error = s_error;
            return false;
        }
        if (o_desktop_entries.empty()) {
            o_plan.error = "the AppImage has no root desktop entry";
            return false;
        }
        if (1 < o_desktop_entries.size()) {
            o_plan.warnings.push_back("the AppImage has several root desktop entries; using "
                                      + o_desktop_entries[0].name);
            add_plan_explanation(o_plan, multiple_root_entries_explanation_text());
        }
        o_plan.embedded_desktop_path = o_desktop_entries[0].path;

        std::string s_embedded_text;
        if (!p_reader->payload_reader_read_file(o_plan.embedded_desktop_path, s_embedded_text, s_error)) {
            o_plan.error = s_error;
            return false;
        }
        desktop_entry_file_o o_entry;
        std::vector<gnome_appimage::desktop::desktop_entry_diagnostic_o> o_diagnostics;
        desktop_entry_reader_c::desktop_entry_reader_parse_text(s_embedded_text, o_entry, o_diagnostics);
        const desktop_entry_group_o *p_group = o_entry.desktop_entry_file_group();
        if (nullptr == p_group) {
            o_plan.error = "the embedded desktop entry has no [Desktop Entry] group";
            return false;
        }

        std::string s_probe = s_embedded_text;
        s_probe += "|";
        s_probe += std::to_string(o_info.file_size);
        s_probe += "|";
        s_probe += std::to_string(o_info.payload_offset);
        o_plan.identifier = o_options.identifier_override.empty()
                                ? integration_identifier(s_probe)
                                : o_options.identifier_override;

        o_plan.name = o_entry.desktop_entry_file_value("Desktop Entry", "Name").value_or(std::string());
        if (!o_options.name_override.empty()) {
            // A launcher may be renamed so several of them can be told apart; the
            // embedded name still drives conflict detection.
            o_plan.name = sanitize_name(o_options.name_override);
            if (o_plan.name.empty()) {
                o_plan.warnings.push_back(
                    "the requested name has no printable characters; the name from the "
                    "embedded entry is used instead");
                o_plan.name = o_entry.desktop_entry_file_value("Desktop Entry", "Name").value_or(std::string());
            } else if (o_plan.name != o_options.name_override) {
                o_plan.notes.push_back("launcher name: " + o_plan.name);
            }
        }
        o_plan.generic_name = o_entry.desktop_entry_file_value("Desktop Entry", "GenericName").value_or(std::string());
        o_plan.comment = o_entry.desktop_entry_file_value("Desktop Entry", "Comment").value_or(std::string());
        o_plan.detection_name = appimage_detection_name(o_info.detection);
        o_plan.file_size = o_info.file_size;
        o_plan.payload_size = o_info.payload_size;
        o_plan.payload_offset = o_info.payload_offset;
        // Check the signature when the section holds something to check.  This hashes
        // the file, which is why only a file that carries a digest or a signature pays
        // for it; a definite mismatch is reported here and refused by install().
        if (appimage_signature_e::hex_digest == o_info.signature
            || appimage_signature_e::pgp_signature == o_info.signature) {
            std::string s_signature_error;
            if (!verify_appimage_signature(o_plan.appimage_path, o_info, s_signature_error)) {
                o_plan.warnings.push_back("the signature could not be checked: "
                                          + s_signature_error);
            }
        }
        o_plan.signature = appimage_signature_label(o_info);
        o_plan.signature_stored = o_info.signature_digest;
        o_plan.signature_computed = o_info.computed_digest;
        o_plan.signature_mismatch =
            appimage_signature_result_e::mismatch == o_info.signature_result;
        o_plan.signature_ignored = o_options.ignore_signature;
        if (o_plan.signature_mismatch && o_plan.signature_ignored) {
            o_plan.notes.push_back("the signature mismatch is ignored on request");
        }
        if (o_plan.signature_mismatch) {
            o_plan.warnings.push_back(
                "the payload does not match the digest recorded in .sha256_sig: stored "
                + o_plan.signature_stored + ", computed " + o_plan.signature_computed
                + "; integrate it anyway with --ignore-signature");
        }
        if (o_info.has_squashfs) {
            o_plan.compression_name = squashfs_compression_name(o_info.squashfs.compression);
        }
        if (o_info.update_information_section.present) {
            o_plan.update_information = o_info.update_information;
        }
        o_plan.version = version_of_appimage(o_plan.appimage_path, o_plan.version_source);

        const std::string s_stem = strip_extension(o_desktop_entries[0].name);
        o_plan.desktop_id = o_options.desktop_file_name.empty()
                                ? integration_sanitize_token(s_stem) + ".desktop"
                                : o_options.desktop_file_name;

        const std::string s_icon_value =
            o_entry.desktop_entry_file_value("Desktop Entry", "Icon").value_or(std::string());
        const std::string s_icon_base = integration_sanitize_token(
            0 != s_icon_value.find('/') && has_icon_extension(s_icon_value)
                ? strip_extension(s_icon_value)
                : (s_icon_value.empty() ? s_stem : s_icon_value));
        o_plan.icon_name = o_options.icon_name_override.empty()
                               ? "appimage_" + o_plan.identifier.substr(0, 8) + "_" + s_icon_base
                               : o_options.icon_name_override;

        const std::string s_install_directory = o_options.install_directory.empty()
                                                    ? s_install_directory_
                                                    : o_options.install_directory;
        o_plan.installed_path =
            join_path(s_install_directory, fs::path(o_plan.appimage_path).filename().string());

        const std::string s_embedded_exec =
            o_entry.desktop_entry_file_value("Desktop Entry", "Exec").value_or(std::string());
        o_plan.field_code = exec_field_code(s_embedded_exec);
        o_plan.extra_exec_arguments = o_options.extra_exec_arguments;
        o_plan.sandbox = o_options.sandbox;
        o_plan.extract_and_run = o_options.extract_and_run;
        // The embedded Exec's own arguments ride along.  An AppImage that says
        // "AppRun --no-sandbox %U" needs --no-sandbox, or the Chromium sandbox
        // aborts on a chrome-sandbox helper that is not setuid root in the mount.
        const std::string s_embedded_arguments = exec_literal_arguments(s_embedded_exec);

        // A sandbox that is not installed is refused rather than quietly dropped: the
        // person asked to run this application under it, and a launcher that silently did
        // something else would be worse than one that was never written.
        if (integration_sandbox_e::none != o_plan.sandbox
            && !integration_sandbox_is_available(o_plan.sandbox)) {
            o_plan.error = integration_sandbox_name(o_plan.sandbox)
                           + " is not installed, so --sandbox "
                           + integration_sandbox_name(o_plan.sandbox)
                           + " cannot be honoured; install it, or install without --sandbox";
            return false;
        }

        o_plan.exec_command = exec_quote(o_plan.installed_path);
        if (integration_sandbox_e::firejail == o_plan.sandbox) {
            // firejail [OPTIONS] --appimage [OPTIONS] [appimage-file and arguments]: the
            // file and its arguments stay after --appimage, and firejail takes care of the
            // FUSE mount the runtime would otherwise do itself.
            o_plan.exec_command = "firejail --appimage " + o_plan.exec_command;
        }
        if (o_plan.extract_and_run) {
            // The desktop entry Exec has no shell to read a bare assignment, so env sets
            // the runtime's documented extract-and-run variable for the launcher.
            o_plan.exec_command = "env APPIMAGE_EXTRACT_AND_RUN=1 " + o_plan.exec_command;
        }
        if (!s_embedded_arguments.empty()) {
            o_plan.exec_command += " " + s_embedded_arguments;
        }
        if (!o_plan.extra_exec_arguments.empty()) {
            o_plan.exec_command += " " + o_plan.extra_exec_arguments;
        }
        o_plan.exec_command += " " + o_plan.field_code;

        // A class set by an earlier install of this same AppImage is remembered; one
        // that was set with --wm-class outranks the embedded entry, because the
        // embedded value may be a class the dock does not match (the OrcaSlicer case:
        // it says "OrcaSlicer" where the running window's id is "orca-slicer").
        const std::vector<std::pair<std::string, std::string>> o_installed_lines =
            read_manifest(join_path(s_state_directory_, o_plan.identifier + ".manifest"));
        const std::string s_remembered_wm_class =
            manifest_get(o_installed_lines, "startup_wm_class");
        const bool b_remembered_explicit =
            "override" == manifest_get(o_installed_lines, "startup_wm_class_source");

        // Whether the class below is still only the AppImage author's guess.  The
        // warning at the end of this block turns on it: a class this tool did not
        // choose and cannot check is exactly the OrcaSlicer case, where the entry
        // says OrcaSlicer and the window reports orca-slicer.
        bool b_class_from_embedded_entry = false;

        if (!o_options.startup_wm_class_override.empty()) {
            o_plan.startup_wm_class = o_options.startup_wm_class_override;
            o_plan.startup_wm_class_is_explicit = true;
        } else if (b_remembered_explicit && !s_remembered_wm_class.empty()) {
            o_plan.startup_wm_class = s_remembered_wm_class;
            o_plan.startup_wm_class_is_explicit = true;
            o_plan.notes.push_back("kept StartupWMClass=" + s_remembered_wm_class
                                   + ", which an earlier install set explicitly");
        } else {
            o_plan.startup_wm_class =
                o_entry.desktop_entry_file_value("Desktop Entry", "StartupWMClass").value_or(std::string());
            b_class_from_embedded_entry = !o_plan.startup_wm_class.empty();
        }
        if (o_plan.startup_wm_class.empty()) {
            o_plan.startup_wm_class = s_remembered_wm_class;
        }
        if (o_plan.startup_wm_class.empty()) {
            // Repair path: a launcher this tool displaced may carry the class.
            const std::string s_backup_directory = join_path(s_state_directory_, "backup");
            std::error_code o_backup_error;
            if (fs::is_directory(s_backup_directory, o_backup_error)) {
                std::vector<std::string> o_backups;
                for (const fs::directory_entry &o_item :
                     fs::directory_iterator(s_backup_directory, o_backup_error)) {
                    if (".desktop" == o_item.path().extension().string()) {
                        o_backups.push_back(o_item.path().string());
                    }
                }
                std::sort(o_backups.begin(), o_backups.end());
                const std::string s_name_key = normalize_application_name(
                    o_entry.desktop_entry_file_value("Desktop Entry", "Name").value_or(std::string()));
                for (const std::string &s_backup : o_backups) {
                    desktop_entry_file_o o_backup_entry;
                    std::vector<gnome_appimage::desktop::desktop_entry_diagnostic_o>
                        o_backup_diagnostics;
                    if (!desktop_entry_reader_c::desktop_entry_reader_parse_file(s_backup, o_backup_entry,
                                                            o_backup_diagnostics)) {
                        continue;
                    }
                    if (normalize_application_name(o_backup_entry
                                                       .desktop_entry_file_value("Desktop Entry", "Name")
                                                       .value_or(std::string()))
                        != s_name_key) {
                        continue;
                    }
                    const std::string s_class =
                        o_backup_entry.desktop_entry_file_value("Desktop Entry", "StartupWMClass")
                            .value_or(std::string());
                    if (!s_class.empty()) {
                        o_plan.startup_wm_class = s_class;
                        b_class_from_embedded_entry = false;
                        o_plan.notes.push_back("adopted StartupWMClass=" + s_class
                                               + " from the backed-up launcher " + s_backup);
                        break;
                    }
                }
            }
        }
        // Launchers that already represent this application.  The class takes part in
        // that decision, so the detection is a lambda: adopting a class below can change
        // which launchers match, and then it has to be asked again.
        const std::vector<installed_appimage_o> o_installed = appimage_integrator_list_installed();
        const auto o_detect_conflicts = [&]() {
            return detect_application_conflicts(
                o_environment_,
                normalize_application_name(
                    o_entry.desktop_entry_file_value("Desktop Entry", "Name").value_or(std::string())),
                o_entry.desktop_entry_file_value("Desktop Entry", "X-AppImage-Name").value_or(std::string()),
                o_plan.startup_wm_class,
                strip_extension(fs::path(o_plan.appimage_path).filename().string()),
                o_plan.appimage_path, o_plan.desktop_id, o_plan.identifier, o_installed,
                o_options.refresh_own_launchers, o_options.replaced_appimage_path);
        };
        o_plan.conflicts = o_detect_conflicts();

        // A class in the embedded entry is the AppImage author's guess, and it can be
        // wrong: OrcaSlicer's says OrcaSlicer while the window's id is orca-slicer.  A
        // launcher this tool already installed is better evidence, because its class was
        // chosen by hand or read from the running window; keeping it is also what stops a
        // re-integration from quietly losing a class that works.
        if (!o_plan.startup_wm_class_is_explicit) {
            for (const integration_conflict_o &o_conflict : o_plan.conflicts) {
                if (o_conflict.wm_class.empty()
                    || o_conflict.wm_class == o_plan.startup_wm_class) {
                    continue;
                }
                if (0 != o_conflict.origin.find("this tool")) {
                    // A launcher from another tool is not evidence about this application.
                    continue;
                }
                o_plan.notes.push_back(
                    "kept StartupWMClass=" + o_conflict.wm_class + " from " + o_conflict.path
                    + ", which this tool installed; the embedded entry says "
                    + (o_plan.startup_wm_class.empty() ? "(none)" : o_plan.startup_wm_class));
                o_plan.startup_wm_class = o_conflict.wm_class;
                o_plan.startup_wm_class_is_explicit = true;
                b_class_from_embedded_entry = false;
                o_plan.conflicts = o_detect_conflicts();
                break;
            }
        }
        if (o_plan.startup_wm_class.empty()) {
            // Borrow the class from a launcher that already represents this application:
            // it is the class the dock already matches on for this application.
            for (const integration_conflict_o &o_conflict : o_plan.conflicts) {
                if (!o_conflict.wm_class.empty()) {
                    o_plan.startup_wm_class = o_conflict.wm_class;
                    b_class_from_embedded_entry = false;
                    o_plan.notes.push_back("adopted StartupWMClass=" + o_conflict.wm_class
                                           + " from " + o_conflict.path);
                    o_plan.conflicts = o_detect_conflicts();
                    break;
                }
            }
        }
        if (o_plan.startup_wm_class.empty()) {
            o_plan.warnings.push_back(
                "the embedded entry has no StartupWMClass and no earlier launcher supplied one, "
                "so the dock may show a generic icon; start the application and integrate again "
                "(the running window's class is read automatically), or set --wm-class CLASS "
                "(or --wm-class-from-window; appimage-integrate windows lists what is running)");
            o_plan.explanations.push_back(startup_wm_class_explanation_text());
        } else if (b_class_from_embedded_entry && !o_plan.startup_wm_class_is_explicit) {
            // The embedded value is the AppImage author's guess and nothing here can
            // check it, so say so rather than let a wrong class fail silently at the
            // dock.  OrcaSlicer is the case that cost us: its window reports
            // orca-slicer, and what the entry offers need not match it -- OrcaSlicer's
            // own V2.4.2 entry names no class at all, which the warning above covers.
            o_plan.warnings.push_back(
                "StartupWMClass=" + o_plan.startup_wm_class
                + " is the value in the AppImage's own desktop entry, which can name a class "
                  "the window does not report; if the dock shows a generic icon, start the "
                  "application and integrate again (the running window's class is read "
                  "automatically), or set --wm-class CLASS (or --wm-class-from-window; "
                  "appimage-integrate windows lists what is running)");
            o_plan.explanations.push_back(startup_wm_class_explanation_text());
        }

        // How this file's version compares with what is already installed.  The
        // newest installed version is the one that matters: it is what the owner
        // would give up by integrating an older build.
        for (const integration_conflict_o &o_conflict : o_plan.conflicts) {
            if (o_conflict.version.empty()) {
                continue;
            }
            if (o_plan.installed_version.empty()
                || 0 < compare_versions(o_conflict.version, o_plan.installed_version)) {
                o_plan.installed_version = o_conflict.version;
            }
        }
        if (o_plan.version.empty() || o_plan.installed_version.empty()) {
            o_plan.version_relation = "unknown";
        } else {
            const int i_relation = compare_versions(o_plan.version, o_plan.installed_version);
            o_plan.version_relation =
                0 == i_relation ? "same" : (0 < i_relation ? "newer" : "older");
        }

        bool b_has_real_conflict = false;
        for (const integration_conflict_o &o_conflict : o_plan.conflicts) {
            if (!o_conflict.upgrade) {
                b_has_real_conflict = true;
                break;
            }
        }
        if (!o_plan.conflicts.empty()
            && integration_conflict_policy_e::add == o_options.conflict_policy) {
            const std::string s_stem_id = strip_extension(o_plan.desktop_id);
            const std::string s_plain_identifier = o_plan.identifier;
            const std::string s_plain_icon_name = o_plan.icon_name;
            std::string s_candidate = o_plan.desktop_id;
            const auto o_taken = [&](const std::string &s_id) {
                std::error_code o_check_error;
                if (fs::exists(join_path(s_applications_directory_, s_id), o_check_error)) {
                    return true;
                }
                for (const integration_conflict_o &o_conflict : o_plan.conflicts) {
                    if (o_conflict.desktop_id == s_id) {
                        return true;
                    }
                }
                return false;
            };
            // The record that still describes a launcher being kept must keep its name
            // as well, so the new record is suffixed in step with the new launcher.
            const auto o_manifest_taken = [&](int i_index) {
                std::error_code o_check_error;
                return fs::exists(join_path(s_state_directory_,
                                            s_plain_identifier + "-" + std::to_string(i_index)
                                                + ".manifest"),
                                  o_check_error);
            };
            // An existing launcher wins the plain identifier, so start suffixed.
            int i_suffix = 2;
            s_candidate = s_stem_id + "-" + std::to_string(i_suffix) + ".desktop";
            while (o_taken(s_candidate) || o_manifest_taken(i_suffix)) {
                i_suffix++;
                s_candidate = s_stem_id + "-" + std::to_string(i_suffix) + ".desktop";
            }
            o_plan.desktop_id = s_candidate;
            o_plan.identifier = s_plain_identifier + "-" + std::to_string(i_suffix);
            if (o_options.icon_name_override.empty()) {
                o_plan.icon_name = s_plain_icon_name + "-" + std::to_string(i_suffix);
            }
            o_plan.notes.push_back("installed alongside "
                                   + std::to_string(o_plan.conflicts.size())
                                   + " existing launcher(s) as " + o_plan.desktop_id
                                   + " (record " + o_plan.identifier + ")");
            o_plan.mode = "add alongside as " + o_plan.desktop_id;
            o_plan.mode_kind = "add_alongside";
        } else if (b_has_real_conflict
                   && integration_conflict_policy_e::replace == o_options.conflict_policy) {
            o_plan.replace_conflicts = true;
            o_plan.notes.push_back("replaces " + std::to_string(o_plan.conflicts.size())
                                   + " existing launcher(s); they are backed up and restored "
                                     "on uninstall");
            o_plan.mode = "replace an existing launcher";
            o_plan.mode_kind = "replace";
        } else if (b_has_real_conflict) {
            std::ostringstream o_error;
            int i_count = 0;
            for (const integration_conflict_o &o_conflict : o_plan.conflicts) {
                if (!o_conflict.upgrade) {
                    i_count++;
                }
            }
            o_error << i_count << " existing launcher(s) already represent this application:\n";
            for (const integration_conflict_o &o_conflict : o_plan.conflicts) {
                if (o_conflict.upgrade) {
                    continue;
                }
                o_error << "  " << o_conflict.path << "  (" << o_conflict.origin << ")\n";
            }
            o_error << "choose --replace to back them up and install this version in their "
                       "place, or --add to install alongside them";
            o_plan.error = o_error.str();
            o_plan.mode = "another launcher already represents this application";
            o_plan.mode_kind = "conflict";
            return false;
        } else if (!o_plan.conflicts.empty()) {
            bool b_repair = false;
            for (const integration_conflict_o &o_conflict : o_plan.conflicts) {
                if (o_conflict.repair) {
                    b_repair = true;
                    break;
                }
            }
            if (b_repair) {
                o_plan.notes.push_back(
                    "repairs this tool's existing launcher: it points at "
                    + o_plan.conflicts.front().appimage_path
                    + ", and this run rewrites it to the AppImage's managed path");
                o_plan.mode = "repair the launcher (the AppImage is not where it was)";
                o_plan.mode_kind = "repair";
            } else {
                // Reaching here means a record exists for this launcher, so the only
                // question left is whether the AppImage is already where the launcher
                // runs it from: then nothing is missing, and saying so is more useful
                // than reporting work that would only rewrite the same files.
                if (same_file_path(o_plan.appimage_path, o_plan.installed_path)) {
                    o_plan.notes.push_back(
                        "already integrated: the launcher runs this file, the file is at its "
                        "managed path, and the record exists");
                    o_plan.mode = "properly integrated";
                    o_plan.mode_kind = "integrated";
                } else {
                    o_plan.notes.push_back(
                        "upgrades this tool's existing launcher in place, and places the "
                        "AppImage in the managed directory");
                    o_plan.mode = "update the launcher in place";
                    o_plan.mode_kind = "update_in_place";
                }
            }
        } else {
            o_plan.mode = "new integration";
            o_plan.mode_kind = "new";
        }

        // Icons from the payload. Themed icons take preference over root icons.
        o_plan.move_appimage = o_options.move_appimage;
        if (o_options.write_icons) {
            std::set<std::string> o_installed_slots;

            std::vector<squashfs_entry_o> o_size_entries;
            if (p_reader->payload_reader_list_directory("/usr/share/icons/hicolor", o_size_entries, s_error)) {
                for (const squashfs_entry_o &o_size_entry : o_size_entries) {
                    if (squashfs_node_type_e::directory != o_size_entry.type) {
                        continue;
                    }
                    std::vector<squashfs_entry_o> o_apps_entries;
                    if (!p_reader->payload_reader_list_directory(o_size_entry.path + "/apps", o_apps_entries,
                                                 s_error)) {
                        continue;
                    }
                    for (const squashfs_entry_o &o_icon_entry : o_apps_entries) {
                        if (0 != o_icon_entry.name.compare(0, s_icon_base.size(), s_icon_base)) {
                            continue;
                        }
                        const std::string s_extension =
                            fs::path(o_icon_entry.name).extension().string();
                        if (".png" != s_extension && ".svg" != s_extension
                            && ".svgz" != s_extension && ".xpm" != s_extension) {
                            continue;
                        }
                        const std::string s_size_directory =
                            canonical_icon_size_directory(o_size_entry.name);
                        const std::string s_slot = s_size_directory + "|" + s_extension;
                        if (0 != o_installed_slots.count(s_slot)) {
                            continue;
                        }
                        std::string s_data;
                        if (!p_reader->payload_reader_read_file(o_icon_entry.path, s_data, s_error)) {
                            continue;
                        }
                        integration_icon_o o_icon;
                        o_icon.source_in_payload = o_icon_entry.path;
                        o_icon.installed_name = o_plan.icon_name;
                        o_icon.size_directory = s_size_directory;
                        o_icon.extension = s_extension.empty() ? std::string(".png") : s_extension;
                        o_icon.content = s_data;
                        o_icon.pixel_size = std::max(
                            0, icon_theme_locator_c::icon_theme_locator_size_from_directory_name(s_size_directory));
                        o_installed_slots.insert(s_slot);
                        o_plan.icons.push_back(std::move(o_icon));
                    }
                }
            }

            std::vector<squashfs_entry_o> o_root_entries;
            if (p_reader->payload_reader_list_root(o_root_entries, s_error)) {
                for (const squashfs_entry_o &o_root_entry : o_root_entries) {
                    if (squashfs_node_type_e::directory == o_root_entry.type) {
                        continue;
                    }
                    const bool b_matches =
                        o_root_entry.name == ".DirIcon" || o_root_entry.name == s_icon_value
                        || 0 == o_root_entry.name.compare(0, s_icon_base.size(), s_icon_base);
                    if (!b_matches) {
                        continue;
                    }
                    // Only real image files are icons; a root .desktop file also
                    // starts with the application name and must not be copied.
                    const std::string s_candidate_extension =
                        fs::path(o_root_entry.name).extension().string();
                    const bool b_is_icon_extension =
                        ".png" == s_candidate_extension || ".svg" == s_candidate_extension
                        || ".svgz" == s_candidate_extension || ".xpm" == s_candidate_extension;
                    if (".DirIcon" != o_root_entry.name && !b_is_icon_extension) {
                        continue;
                    }
                    std::string s_data;
                    if (!p_reader->payload_reader_read_file(o_root_entry.path, s_data, s_error)) {
                        continue;
                    }
                    integration_icon_o o_icon;
                    o_icon.source_in_payload = o_root_entry.path;
                    o_icon.installed_name = o_plan.icon_name;
                    o_icon.extension = fs::path(o_root_entry.name).extension().string();
                    if (o_icon.extension.empty() || ".DirIcon" == o_root_entry.name) {
                        o_icon.extension = ".png";
                    }
                    o_icon.content = s_data;
                    int i_width = 0;
                    int i_height = 0;
                    if (read_png_size(s_data, i_width, i_height)) {
                        o_icon.pixel_size = std::max(i_width, i_height);
                        o_icon.size_directory = canonical_icon_size_directory(
                            std::to_string(i_width) + "x" + std::to_string(i_height));
                    } else if (std::string::npos != o_root_entry.name.find(".svg")) {
                        o_icon.pixel_size = 0;
                        o_icon.size_directory = "scalable";
                    } else {
                        o_icon.pixel_size = 256;
                        o_icon.size_directory = "256x256";
                    }
                    const std::string s_slot = o_icon.size_directory + "|" + o_icon.extension;
                    if (0 != o_installed_slots.count(s_slot)) {
                        continue;
                    }
                    o_installed_slots.insert(s_slot);
                    o_plan.icons.push_back(std::move(o_icon));
                }
            }
        }
        if (o_plan.icons.empty() && o_options.write_icons) {
            o_plan.warnings.push_back("no icon was found in the payload");
            o_plan.explanations.push_back(missing_icon_explanation_text());
        }

        // MIME definition files shipped by the AppImage.
        std::vector<squashfs_entry_o> o_mime_entries;
        if (p_reader->payload_reader_list_directory("/usr/share/mime/packages", o_mime_entries, s_error)) {
            for (const squashfs_entry_o &o_mime_entry : o_mime_entries) {
                if (".xml" != fs::path(o_mime_entry.name).extension().string()) {
                    continue;
                }
                std::string s_data;
                if (!p_reader->payload_reader_read_file(o_mime_entry.path, s_data, s_error)) {
                    continue;
                }
                integration_mime_package_o o_package;
                o_package.source_in_payload = o_mime_entry.path;
                o_package.installed_name = o_plan.identifier + "_" + o_mime_entry.name;
                o_package.content = s_data;
                o_plan.mime_package_files.push_back(std::move(o_package));
            }
        }
        o_plan.mime_types = o_entry.desktop_entry_file_list_value("Desktop Entry", "MimeType");

        // AppStream metadata shipped by the AppImage.  AppStream requires the file to be
        // named after the component id, so unlike a MIME definition the name cannot be
        // made unique per integration: two architectures of one application write the
        // same file, which is why uninstall checks who else still claims it.
        //
        // A payload may ship one component twice, as .appdata.xml and .metainfo.xml, and
        // one in the corpus has a .gitkeep in the directory as well.  The modern suffix
        // wins, one file per component id is taken, and anything that is not metadata or
        // names no component is left where it is.
        std::vector<squashfs_entry_o> o_metainfo_entries;
        if (p_reader->payload_reader_list_directory("/usr/share/metainfo", o_metainfo_entries, s_error)) {
            std::set<std::string> o_components_taken;
            for (int i_pass = 0; i_pass < 2; ++i_pass) {
                const bool b_modern_pass = 0 == i_pass;
                for (const squashfs_entry_o &o_file : o_metainfo_entries) {
                    const bool b_modern = text_ends_with(o_file.name, ".metainfo.xml");
                    const bool b_legacy = text_ends_with(o_file.name, ".appdata.xml");
                    if (!b_modern && !b_legacy) {
                        continue;
                    }
                    if (b_modern != b_modern_pass) {
                        continue;
                    }
                    std::string s_data;
                    if (!p_reader->payload_reader_read_file(o_file.path, s_data, s_error)) {
                        continue;
                    }
                    const std::string s_id = appstream_id_from_text(s_data);
                    if (s_id.empty()) {
                        o_plan.warnings.push_back("AppStream metadata names no component, so "
                                                  "it is not installed: "
                                                  + o_file.name);
                        add_plan_explanation(o_plan,
                                             appstream_missing_component_explanation_text());
                        continue;
                    }
                    if (0 != o_components_taken.count(s_id)) {
                        continue;
                    }
                    o_components_taken.insert(s_id);
                    integration_appstream_package_o o_package;
                    o_package.source_in_payload = o_file.path;
                    o_package.component_id = s_id;
                    o_package.installed_name = integration_sanitize_token(s_id) + ".xml";
                    o_package.content = s_data;
                    o_plan.appstream_package_files.push_back(std::move(o_package));
                }
            }
            for (const integration_appstream_package_o &o_package :
                 o_plan.appstream_package_files) {
                const std::string s_launchable =
                    appstream_launchable_from_text(o_package.content);
                if (!s_launchable.empty() && s_launchable != o_plan.desktop_id) {
                    o_plan.warnings.push_back(
                        "the AppStream metadata says it launches " + s_launchable
                        + ", but the launcher written here is " + o_plan.desktop_id
                        + "; application centres connect the two by that name");
                    add_plan_explanation(o_plan, appstream_launchable_explanation_text());
                }
            }
        }

        o_plan.desktop_entry_path = join_path(s_applications_directory_, o_plan.desktop_id);
        o_plan.manifest_path = join_path(s_state_directory_, o_plan.identifier + ".manifest");

        const std::string s_exec_in_embedded =
            o_entry.desktop_entry_file_value("Desktop Entry", "Exec").value_or(std::string());
        if (!s_exec_in_embedded.empty() && 0 == s_exec_in_embedded.find("AppRun")) {
            o_plan.notes.push_back(
                "the embedded Exec names AppRun, which only exists inside the payload; the "
                "launcher will run the AppImage instead");
        }

        // Build the desktop entry text.
        std::ostringstream o_text;
        o_text << "[Desktop Entry]\n";
        std::map<std::string, std::string> o_replacements;        o_replacements["Icon"] = o_plan.icon_name;
        o_replacements["Name"] = o_plan.name;
        o_replacements["Exec"] = o_plan.exec_command;
        o_replacements["TryExec"] = o_plan.installed_path;
        o_replacements["StartupNotify"] = "true";
        // The context menu offers Update only when the AppImage says where updates come
        // from: without that, the item could only report that it cannot do anything.
        const update_information_o o_update_information =
            understand_update_information(o_info.update_information);
        const bool b_update_action = o_update_information.usable;
        o_replacements["Actions"] = b_update_action
                                        ? "AppImage-Activator;Update-AppImage;Remove-AppImage;"
                                        : "AppImage-Activator;Remove-AppImage;";
        o_replacements["X-AppImage-Identifier"] = o_plan.identifier;
        o_replacements["X-AppImage-Source-Path"] = o_plan.appimage_path;
        o_replacements["X-Integrated-By"] = "gnome-appimage-integration";
        o_replacements["X-Integrated-At"] = current_timestamp();
        if (!o_plan.startup_wm_class.empty()) {
            o_replacements["StartupWMClass"] = o_plan.startup_wm_class;
        }
        // Keys that would defeat an explicit integration, or that only make
        // sense for an entry installed by a package manager.  Path names the
        // payload's internal working directory; DBusActivatable would make the
        // desktop activate over D-Bus instead of running the AppImage's Exec;
        // NoDisplay, Hidden, OnlyShowIn and NotShowIn would hide a launcher the
        // owner just asked to appear.
        const std::set<std::string> o_skipped = {"Path", "X-AppImage-Old-Icon",
                                                 "X-AppImageLauncher-Version",
                                                 "X-AppImage-Integrate",
                                                 "DBusActivatable", "NoDisplay", "Hidden",
                                                 "OnlyShowIn", "NotShowIn"};
        std::set<std::string> o_emitted;
        for (const desktop_entry_key_o &o_key : p_group->keys) {
            if (o_skipped.end() != o_skipped.find(o_key.name)) {
                continue;
            }
            if (!o_key.locale.empty()) {
                o_text << o_key.name << '[' << o_key.locale << "]="
                       << desktop_entry_escape_value(o_key.value) << '\n';
                continue;
            }
            const auto o_replacement = o_replacements.find(o_key.name);
            if (o_replacements.end() != o_replacement) {
                if (0 == o_emitted.count(o_key.name)) {
                    o_text << o_key.name << '='
                           << desktop_entry_escape_value(o_replacement->second) << '\n';
                    o_emitted.insert(o_key.name);
                }
                continue;
            }
            o_text << o_key.name << '=' << desktop_entry_escape_value(o_key.value) << '\n';
        }
        for (const std::pair<const std::string, std::string> &o_replacement : o_replacements) {
            if (0 == o_emitted.count(o_replacement.first)) {
                o_text << o_replacement.first << '='
                       << desktop_entry_escape_value(o_replacement.second) << '\n';
                o_emitted.insert(o_replacement.first);
            }
        }
        const std::string s_tool = o_options.tool_path.empty() ? s_tool_path_ : o_options.tool_path;
        // The launcher's context menu in the shell is built from these actions, so the
        // first one opens the activator for this AppImage: the launcher is a download,
        // and the shell's own "App Details" offers the distribution's package instead.
        const std::string s_tool_argument =
            exec_quote(s_tool.empty() ? "appimage-integrate" : s_tool);
        o_text << "\n[Desktop Action AppImage-Activator]\n"
               << "Name=AppImage Activator\n"
               << "Exec="
               << desktop_entry_escape_value(s_tool_argument + " handle "
                                             + exec_quote(o_plan.installed_path))
               << "\n";
        if (b_update_action) {
            // The menu item opens the activator on the file as if its Update button had
            // been clicked, so there is one update path rather than two.
            o_text << "\n[Desktop Action Update-AppImage]\n"
                   << "Name=Update\n"
                   << "Exec="
                   << desktop_entry_escape_value(s_tool_argument + " handle --update "
                                                 + exec_quote(o_plan.installed_path))
                   << "\n";
        }
        o_text << "\n[Desktop Action Remove-AppImage]\n"
               << "Name=Remove this AppImage\n"
               << "Exec="
               << desktop_entry_escape_value(s_tool_argument + " uninstall --identifier "
                                             + desktop_entry_escape_value(o_plan.identifier))
               << "\n";
        o_plan.desktop_entry_text = o_text.str();
        if (!o_options.name_override.empty()) {
            for (const desktop_entry_key_o &o_key : p_group->keys) {
                if ("Name" == o_key.name && !o_key.locale.empty()) {
                    o_plan.notes.push_back(
                        "the embedded entry's localised Name lines are kept as written; only "
                        "the plain Name was renamed");
                    break;
                }
            }
        }

        // Actions list.
        integration_action_o o_move;
        o_move.kind = o_options.move_appimage ? integration_action_o::kind_e::move_appimage
                                              : integration_action_o::kind_e::copy_appimage;
        o_move.source_path = o_plan.appimage_path;
        o_move.target_path = o_plan.installed_path;
        o_move.description = "place the AppImage at its managed location";
        o_plan.actions.push_back(o_move);
        for (const integration_icon_o &o_icon : o_plan.icons) {
            integration_action_o o_action;
            o_action.kind = integration_action_o::kind_e::install_icon;
            o_action.source_path = o_icon.source_in_payload;
            o_action.target_path = join_path(
                join_path(s_icon_directory_, o_icon.size_directory + "/apps"),
                o_plan.icon_name + o_icon.extension);
            o_action.description = "install the icon into the hicolor theme";
            o_plan.actions.push_back(o_action);
        }
        integration_action_o o_entry_action;
        o_entry_action.kind = integration_action_o::kind_e::write_desktop_entry;
        o_entry_action.target_path = o_plan.desktop_entry_path;
        o_entry_action.description = "write the launcher";
        o_plan.actions.push_back(o_entry_action);
        integration_action_o o_manifest_action;
        o_manifest_action.kind = integration_action_o::kind_e::write_manifest;
        o_manifest_action.target_path = o_plan.manifest_path;
        o_manifest_action.description = "record what was written so it can be reversed";
        o_plan.actions.push_back(o_manifest_action);

        o_plan.valid = true;
        return true;
    } catch (const std::exception &o_exception) {
        o_plan.valid = false;
        o_plan.error = o_exception.what();
        return false;
    }
}

bool appimage_integrator_c::appimage_integrator_install(const integration_plan_o &o_plan,
                                    std::string &s_error) const {
    try {
        if (!o_plan.valid) {
            s_error = "the plan is not valid";
            return false;
        }
        if (o_plan.signature_mismatch && !o_plan.signature_ignored) {
            s_error = "the payload does not match the digest recorded in .sha256_sig: stored "
                      + o_plan.signature_stored + ", computed " + o_plan.signature_computed
                      + "; pass --ignore-signature to integrate it anyway";
            return false;
        }
        std::error_code o_error;
        const bool b_manifest_exists = fs::exists(o_plan.manifest_path, o_error);
        // The write is allowed when the launcher at the target path is one this plan
        // is already taking responsibility for: an in-place upgrade, or a launcher
        // that --replace displaces.
        bool b_target_is_ours = false;
        for (const integration_conflict_o &o_conflict : o_plan.conflicts) {
            if (o_conflict.path != o_plan.desktop_entry_path) {
                continue;
            }
            if (o_conflict.upgrade
                || (o_plan.replace_conflicts && !o_conflict.upgrade)) {
                b_target_is_ours = true;
                break;
            }
        }
        if (!b_manifest_exists && !b_target_is_ours
            && fs::exists(o_plan.desktop_entry_path, o_error)) {
            s_error = "a desktop entry already exists at " + o_plan.desktop_entry_path
                      + "; choose --replace to back it up, or uninstall it first";
            return false;
        }

        // Retire the manifest of a launcher this tool is upgrading, and back up
        // every launcher that --replace displaces.
        std::vector<std::pair<std::string, std::string>> o_removed_conflicts;
        std::vector<std::pair<std::string, std::string>> o_removed_manifests;
        if (!o_plan.conflicts.empty()) {
            const std::string s_backup_directory = join_path(s_state_directory_, "backup");
            o_error.clear();
            fs::create_directories(s_backup_directory, o_error);
            if (o_error) {
                s_error = "cannot create the backup directory " + s_backup_directory
                          + ": " + o_error.message();
                return false;
            }
            for (const integration_conflict_o &o_conflict : o_plan.conflicts) {
                const bool b_remove_launcher = !o_conflict.upgrade && o_plan.replace_conflicts;
                // Retire a manifest only when this launcher really loses its place: it is
                // being replaced, or it sits at the identifier being upgraded in place.
                // --add leaves every existing launcher and its record untouched.
                const bool b_retire_manifest =
                    o_conflict.managed
                    && (b_remove_launcher
                        || (o_conflict.upgrade
                            && o_conflict.path == o_plan.desktop_entry_path));
                if (!b_remove_launcher && !b_retire_manifest) {
                    continue;
                }
                if (b_remove_launcher) {
                    std::error_code o_move_error;
                    const std::string s_backup = unique_backup_path(
                        s_backup_directory, fs::path(o_conflict.path).filename().string());
                    fs::rename(o_conflict.path, s_backup, o_move_error);
                    if (o_move_error) {
                        o_move_error.clear();
                        fs::copy_file(o_conflict.path, s_backup,
                                      fs::copy_options::overwrite_existing, o_move_error);
                        if (o_move_error) {
                            s_error = "cannot back up the existing launcher " + o_conflict.path
                                      + ": " + o_move_error.message();
                            return false;
                        }
                        o_move_error.clear();
                        fs::remove(o_conflict.path, o_move_error);
                        if (o_move_error) {
                            s_error = "cannot remove the replaced launcher " + o_conflict.path
                                      + " after backing it up: " + o_move_error.message();
                            return false;
                        }
                    }
                    o_removed_conflicts.emplace_back(o_conflict.path, s_backup);
                }
                if (b_retire_manifest) {
                    for (const installed_appimage_o &o_entry : appimage_integrator_list_installed()) {
                        if (o_entry.desktop_entry_path != o_conflict.path) {
                            continue;
                        }
                        const std::string s_manifest_backup = unique_backup_path(
                            s_backup_directory, o_entry.identifier + ".manifest");
                        std::error_code o_manifest_error;
                        fs::rename(o_entry.manifest_path, s_manifest_backup, o_manifest_error);
                        if (o_manifest_error) {
                            o_manifest_error.clear();
                            fs::copy_file(o_entry.manifest_path, s_manifest_backup,
                                          fs::copy_options::overwrite_existing,
                                          o_manifest_error);
                            if (o_manifest_error) {
                                s_error = "cannot back up the existing record "
                                          + o_entry.manifest_path + ": "
                                          + o_manifest_error.message();
                                return false;
                            }
                            o_manifest_error.clear();
                            fs::remove(o_entry.manifest_path, o_manifest_error);
                            if (o_manifest_error) {
                                s_error = "cannot remove the retired record "
                                          + o_entry.manifest_path + ": "
                                          + o_manifest_error.message();
                                return false;
                            }
                        }
                        o_removed_manifests.emplace_back(o_entry.manifest_path,
                                                         s_manifest_backup);
                        break;
                    }
                }
            }
        }

        // Place the AppImage.
        if (o_plan.appimage_path != o_plan.installed_path) {
            const bool b_source_exists = fs::exists(o_plan.appimage_path, o_error);
            const bool b_target_exists = fs::exists(o_plan.installed_path, o_error);
            if (!b_source_exists && b_target_exists) {
                // A retry after a previous run already placed the file.
            } else if (!b_source_exists) {
                s_error = "the AppImage is no longer at " + o_plan.appimage_path
                          + " and it is not at " + o_plan.installed_path + " either";
                return false;
            } else {
                fs::create_directories(fs::path(o_plan.installed_path).parent_path(), o_error);
                bool b_placed = false;
                if (o_plan.move_appimage) {
                    fs::rename(o_plan.appimage_path, o_plan.installed_path, o_error);
                    b_placed = !o_error;
                }
                if (!b_placed) {
                    o_error.clear();
                    fs::copy_file(o_plan.appimage_path, o_plan.installed_path,
                                  fs::copy_options::overwrite_existing, o_error);
                    if (o_error) {
                        s_error = "cannot place the AppImage at " + o_plan.installed_path + ": "
                                  + o_error.message();
                        return false;
                    }
                    if (o_plan.move_appimage) {
                        fs::remove(o_plan.appimage_path, o_error);
                    }
                }
            }
        }
        if (!make_executable(o_plan.installed_path, s_error)) {
            return false;
        }

        // Install icons.
        std::vector<std::string> o_written_icons;
        for (const integration_icon_o &o_icon : o_plan.icons) {
            const std::string s_target =
                join_path(join_path(s_icon_directory_, o_icon.size_directory + "/apps"),
                          o_plan.icon_name + o_icon.extension);
            if (!write_file_bytes(s_target, o_icon.content, s_error)) {
                return false;
            }
            o_written_icons.push_back(s_target);
        }

        // Install MIME packages.
        std::vector<std::string> o_written_mime;
        for (const integration_mime_package_o &o_package : o_plan.mime_package_files) {
            const std::string s_target =
                join_path(s_mime_packages_directory_, o_package.installed_name);
            if (!write_file_bytes(s_target, o_package.content, s_error)) {
                return false;
            }
            o_written_mime.push_back(s_target);
        }

        // AppStream metadata.  A file already there is not necessarily ours: the payload
        // may name a component the distribution also ships, or another AppImage may have
        // put it there.  It is copied aside first, the way a MIME definition this tool
        // rewrites is, so uninstall can put it back rather than delete someone else's.
        // Each target travels with its own backup path (empty when there was nothing to
        // keep), because only some of them need one.
        std::vector<std::pair<std::string, std::string>> o_written_appstream;
        for (const integration_appstream_package_o &o_package :
             o_plan.appstream_package_files) {
            const std::string s_target =
                join_path(s_appstream_directory_, o_package.installed_name);
            std::string s_backup;
            std::error_code o_exists_error;
            const bool b_target_exists = fs::exists(s_target, o_exists_error);
            if (o_exists_error) {
                s_error = "cannot inspect AppStream metadata " + s_target + ": "
                          + o_exists_error.message();
                return false;
            }
            if (b_target_exists) {
                // A file another record already names belongs to that integration: ours to
                // overwrite, but not ours to keep a copy of, because that record puts its
                // own file back when it goes.  A file no record names is someone else's --
                // the distribution's, or a leftover -- so it is kept and restored rather
                // than deleted on uninstall.
                s_backup = join_path(join_path(s_state_directory_, "backup"),
                                     "appstream-" + o_package.installed_name);
                std::error_code o_directory_error;
                fs::create_directories(fs::path(s_backup).parent_path(), o_directory_error);
                if (o_directory_error) {
                    s_error = "cannot back up the existing AppStream metadata " + s_target
                              + ": cannot create " + fs::path(s_backup).parent_path().string()
                              + ": " + o_directory_error.message();
                    return false;
                }
                std::error_code o_backup_error;
                const bool b_backup_exists = fs::exists(s_backup, o_backup_error);
                if (o_backup_error) {
                    s_error = "cannot inspect the AppStream backup " + s_backup + ": "
                              + o_backup_error.message();
                    return false;
                }
                if (b_backup_exists) {
                    // Already kept from an earlier install of this same integration.
                } else if (another_record_names_appstream(s_state_directory_,
                                                          o_plan.manifest_path, s_target)) {
                    s_backup.clear();
                } else if (!fs::copy_file(s_target, s_backup,
                                          fs::copy_options::overwrite_existing,
                                          o_backup_error)
                           || o_backup_error) {
                    s_error = "cannot back up the existing AppStream metadata " + s_target
                              + " to " + s_backup + ": " + o_backup_error.message();
                    return false;
                }
            }
            if (!write_file_bytes(s_target, o_package.content, s_error)) {
                return false;
            }
            o_written_appstream.emplace_back(s_target, s_backup);
        }

        // Write the desktop entry.
        if (!write_file_bytes(o_plan.desktop_entry_path, o_plan.desktop_entry_text, s_error)) {
            return false;
        }

        // Write the manifest.
        std::ostringstream o_manifest;
        o_manifest << "identifier=" << o_plan.identifier << '\n'
                   << "appimage_path=" << o_plan.installed_path << '\n'
                   << "source_path=" << o_plan.appimage_path << '\n'
                   << "desktop_id=" << o_plan.desktop_id << '\n'
                   << "desktop_entry=" << o_plan.desktop_entry_path << '\n'
                   << "icon_name=" << o_plan.icon_name << '\n';
        if (!o_plan.version.empty()) {
            o_manifest << "version=" << o_plan.version << '\n';
        }
        if (!o_plan.version_source.empty()) {
            o_manifest << "version_source=" << o_plan.version_source << '\n';
        }
        if (!o_plan.update_information.empty()) {
            o_manifest << "update_information=" << o_plan.update_information << '\n';
        }
        if (!o_plan.previous_appimage_path.empty()) {
            o_manifest << "previous_appimage_path=" << o_plan.previous_appimage_path << '\n';
        }
        {
            const std::time_t o_now = std::time(nullptr);
            std::tm o_utc{};
            if (nullptr != gmtime_r(&o_now, &o_utc)) {
                char a_time[32] = {};
                if (0 < std::strftime(a_time, sizeof(a_time), "%Y-%m-%dT%H:%M:%SZ", &o_utc)) {
                    o_manifest << "integrated_at=" << a_time << '\n';
                }
            }
        }
        if (integration_sandbox_e::none != o_plan.sandbox) {
            o_manifest << "sandbox=" << integration_sandbox_name(o_plan.sandbox) << '\n';
        }
        if (o_plan.extract_and_run) {
            o_manifest << "extract_and_run=true\n";
        }
        if (!o_plan.startup_wm_class.empty()) {
            o_manifest << "startup_wm_class=" << o_plan.startup_wm_class << '\n'
                       << "startup_wm_class_source="
                       << (o_plan.startup_wm_class_is_explicit ? "override" : "embedded") << '\n';
        }
        for (const std::string &s_path : o_written_icons) {
            o_manifest << "icon=" << s_path << '\n';
        }
        for (const std::string &s_path : o_written_mime) {
            o_manifest << "mime_package=" << s_path << '\n';
        }
        for (const std::pair<std::string, std::string> &o_pair : o_written_appstream) {
            // target|backup, the same shape removed_conflict and removed_manifest use, so
            // an empty backup is written as an empty second field rather than left out.
            o_manifest << "appstream_package=" << o_pair.first << '|' << o_pair.second
                       << '\n';
        }
        for (const std::pair<std::string, std::string> &o_pair : o_removed_conflicts) {
            o_manifest << "removed_conflict=" << o_pair.first << '|' << o_pair.second << '\n';
        }
        for (const std::pair<std::string, std::string> &o_pair : o_removed_manifests) {
            o_manifest << "removed_manifest=" << o_pair.first << '|' << o_pair.second << '\n';
        }
        if (!write_file_bytes(o_plan.manifest_path, o_manifest.str(), s_error)) {
            return false;
        }

        if (command_exists("update-desktop-database")) {
            int i_exit_code = 0;
            run_command({"update-desktop-database", s_applications_directory_}, i_exit_code);
        }
        if (!o_written_icons.empty()) {
            refresh_icon_cache(s_icon_directory_);
        }
        if (!o_written_mime.empty() && command_exists("update-mime-database")) {
            int i_exit_code = 0;
            run_command({"update-mime-database", join_path(s_data_home_, "mime")}, i_exit_code);
        }
        // The AppStream catalogue cache is the counterpart of the icon theme cache: a
        // software centre reads a cache that is not older than the metadata and then does
        // not rescan it, so a component installed without this stays invisible.
        if (!o_written_appstream.empty()) {
            refresh_appstream_cache();
        }
        return true;
    } catch (const std::exception &o_exception) {
        s_error = o_exception.what();
        return false;
    }
}

bool appimage_integrator_c::appimage_integrator_uninstall(const std::string &s_identifier,
                                      bool b_remove_appimage,
                                      std::string &s_error) const {
    try {
        if (!is_single_path_component(s_identifier)) {
            s_error = "the identifier must be a single path component: " + s_identifier;
            return false;
        }
        const std::string s_manifest = join_path(s_state_directory_, s_identifier + ".manifest");
        std::error_code o_error;
        if (!fs::exists(s_manifest, o_error)) {
            s_error = "no manifest for identifier " + s_identifier;
            return false;
        }
        const std::vector<std::pair<std::string, std::string>> o_lines = read_manifest(s_manifest);
        const std::string s_appimage = manifest_get(o_lines, "appimage_path");
        if (!remove_recorded_path(manifest_get(o_lines, "desktop_entry"), "launcher", s_error)) {
            return false;
        }
        for (const std::string &s_path : manifest_get_all(o_lines, "icon")) {
            if (!remove_recorded_path(s_path, "icon", s_error)) {
                return false;
            }
        }
        refresh_icon_cache(s_icon_directory_);
        for (const std::string &s_path : manifest_get_all(o_lines, "mime_package")) {
            if (!remove_recorded_path(s_path, "MIME definition", s_error)) {
                return false;
            }
        }
        // AppStream metadata: put back whatever was there before, or remove it -- but only
        // when no other record still names it, because the file is named after the
        // component and two integrations can share it.
        bool b_appstream_changed = false;
        for (const std::string &s_pair : manifest_get_all(o_lines, "appstream_package")) {
            const std::size_t i_bar = s_pair.find('|');
            const std::string s_target =
                std::string::npos == i_bar ? s_pair : s_pair.substr(0, i_bar);
            const std::string s_backup =
                std::string::npos == i_bar ? std::string() : s_pair.substr(i_bar + 1);
            if (s_target.empty()) {
                continue;
            }
            if (!s_backup.empty()) {
                std::string s_restore_error;
                if (!restore_backup_pair(s_target + "|" + s_backup, s_restore_error)) {
                    s_error = "cannot restore AppStream metadata " + s_target + ": "
                              + s_restore_error;
                    return false;
                }
                b_appstream_changed = true;
                continue;
            }
            if (another_record_names_appstream(s_state_directory_, s_manifest, s_target)) {
                continue;
            }
            o_error.clear();
            if (fs::remove(s_target, o_error)) {
                b_appstream_changed = true;
            }
            if (o_error) {
                s_error = "cannot remove AppStream metadata " + s_target + ": "
                          + o_error.message();
                return false;
            }
        }
        for (const std::string &s_pair : manifest_get_all(o_lines, "removed_conflict")) {
            std::string s_restore_error;
            if (!restore_backup_pair(s_pair, s_restore_error)) {
                s_error = "cannot restore a displaced launcher from " + s_pair + ": "
                          + s_restore_error;
                return false;
            }
        }
        for (const std::string &s_pair : manifest_get_all(o_lines, "removed_manifest")) {
            std::string s_restore_error;
            if (!restore_backup_pair(s_pair, s_restore_error)) {
                s_error = "cannot restore a retired record from " + s_pair + ": "
                          + s_restore_error;
                return false;
            }
        }
        if (b_remove_appimage
            && !remove_recorded_path(s_appimage, "AppImage", s_error)) {
            return false;
        }
        if (!remove_recorded_path(s_manifest, "record", s_error)) {
            return false;
        }

        if (command_exists("update-desktop-database")) {
            int i_exit_code = 0;
            run_command({"update-desktop-database", s_applications_directory_}, i_exit_code);
        }
        if (b_appstream_changed) {
            refresh_appstream_cache();
        }
        return true;
    } catch (const std::exception &o_exception) {
        s_error = o_exception.what();
        return false;
    }
}

std::string appimage_integrator_c::appimage_integrator_appimage_version(const std::string &s_appimage_path,
                                                    std::string &s_source) const {
    return version_of_appimage(s_appimage_path, s_source);
}

std::vector<installed_appimage_o> appimage_integrator_c::appimage_integrator_list_installed() const {
    std::vector<installed_appimage_o> o_results;
    try {
        std::error_code o_error;
        if (!fs::is_directory(s_state_directory_, o_error)) {
            return o_results;
        }
        std::vector<std::string> o_manifests;
        for (const fs::directory_entry &o_entry :
             fs::directory_iterator(s_state_directory_, o_error)) {
            if (o_entry.is_regular_file(o_error)
                && ".manifest" == o_entry.path().extension().string()) {
                o_manifests.push_back(o_entry.path().string());
            }
        }
        std::sort(o_manifests.begin(), o_manifests.end());
        for (const std::string &s_manifest : o_manifests) {
            const std::vector<std::pair<std::string, std::string>> o_lines =
                read_manifest(s_manifest);
            installed_appimage_o o_installed;
            o_installed.identifier = manifest_get(o_lines, "identifier");
            // The handler keeps its own record in this directory, and it has no
            // identifier: it is not an installed AppImage.
            if (o_installed.identifier.empty()) {
                continue;
            }
            o_installed.appimage_path = manifest_get(o_lines, "appimage_path");
            o_installed.desktop_entry_path = manifest_get(o_lines, "desktop_entry");
            o_installed.desktop_id = manifest_get(o_lines, "desktop_id");
            o_installed.icon_name = manifest_get(o_lines, "icon_name");
            o_installed.version = manifest_get(o_lines, "version");
            o_installed.version_source = manifest_get(o_lines, "version_source");
            o_installed.update_information = manifest_get(o_lines, "update_information");
            o_installed.integrated_at = manifest_get(o_lines, "integrated_at");
            o_installed.previous_appimage_path =
                manifest_get(o_lines, "previous_appimage_path");
            o_installed.manifest_path = s_manifest;
            o_installed.sandbox = integration_sandbox_e::none;
            integration_sandbox_e e_recorded_sandbox = integration_sandbox_e::none;
            if (integration_sandbox_from_name(manifest_get(o_lines, "sandbox"),
                                              e_recorded_sandbox)) {
                o_installed.sandbox = e_recorded_sandbox;
            }
            const std::string s_extract_and_run = manifest_get(o_lines, "extract_and_run");
            o_installed.extract_and_run =
                "true" == s_extract_and_run || "1" == s_extract_and_run;
            o_installed.startup_wm_class = manifest_get(o_lines, "startup_wm_class");
            o_installed.startup_wm_class_is_explicit =
                "override" == manifest_get(o_lines, "startup_wm_class_source");
            o_results.push_back(std::move(o_installed));
        }
    } catch (const std::exception &) {
        return o_results;
    }
    return o_results;
}

std::string appimage_integrator_c::appimage_integrator_describe(const std::string &s_appimage_path,
                                            const integration_options_o &o_options) const {
    std::ostringstream o_out;
    try {
        appimage_info_o o_info;
        if (!appimage_reader_c::appimage_reader_read(s_appimage_path, o_info)) {
            o_out << "Cannot read " << s_appimage_path << "\n" << o_info.error << "\n";
            return o_out.str();
        }
        o_out << "AppImage: " << s_appimage_path << "\n"
              << "detection: " << appimage_detection_name(o_info.detection) << "\n"
              << "size: " << o_info.file_size << " bytes\n"
              << "payload: offset " << o_info.payload_offset << ", size " << o_info.payload_size
              << "\n";
        std::string s_version_source;
        const std::string s_version = version_of_appimage(s_appimage_path, s_version_source);
        if (!s_version.empty()) {
            o_out << "version: " << s_version << "  (from " << s_version_source << ")\n";
        }
        if (o_info.has_squashfs) {
            o_out << "compression: " << squashfs_compression_name(o_info.squashfs.compression)
                  << "\n";
        }
        if (o_info.update_information_section.present) {
            const update_information_o o_update =
                understand_update_information(o_info.update_information);
            o_out << "update information: " << o_info.update_information << "\n";
            if (!o_update.description.empty()) {
                o_out << "update source: " << o_update.description << "\n";
            }
            if (!o_update.usable) {
                o_out << "update check: cannot be made: " << o_update.problem << "\n";
            }
        }
        // Inspect is a deliberate command, so it pays for the hash when the section
        // holds something to check.
        if (appimage_signature_e::hex_digest == o_info.signature
            || appimage_signature_e::pgp_signature == o_info.signature) {
            std::string s_signature_error;
            static_cast<void>(verify_appimage_signature(s_appimage_path, o_info,
                                                        s_signature_error));
        }
        o_out << "signature: "
              << (o_info.signature_section.present ? appimage_signature_label(o_info)
                                                   : "(absent)")
              << "\n";

        if (has_readable_payload(o_info)) {
            std::string s_error;
            auto p_reader = open_payload_reader(o_info, s_appimage_path, s_error);
            if (p_reader) {
                std::vector<squashfs_entry_o> o_desktop_entries;
                if (p_reader->payload_reader_list_root_files_with_extension(".desktop", o_desktop_entries, s_error)
                    && !o_desktop_entries.empty()) {
                    std::string s_content;
                    if (p_reader->payload_reader_read_file(o_desktop_entries[0].path, s_content, s_error)) {
                        o_out << "\nembedded desktop entry: " << o_desktop_entries[0].path << "\n"
                              << s_content;
                        if (s_content.empty() || '\n' != s_content.back()) {
                            o_out << "\n";
                        }
                    } else {
                        o_out << "\nembedded desktop entry: cannot read: " << s_error << "\n";
                    }
                } else {
                    o_out << "\nembedded desktop entry: (none)\n";
                }
                std::vector<squashfs_entry_o> o_root_entries;
                if (p_reader->payload_reader_list_root(o_root_entries, s_error)) {
                    o_out << "\npayload root:\n";
                    for (const squashfs_entry_o &o_entry : o_root_entries) {
                        std::uint64_t u_size = o_entry.size;
                        squashfs_stat_o o_stat;
                        if (p_reader->payload_reader_stat(o_entry.path, o_stat, s_error)) {
                            u_size = o_stat.size;
                        }
                        o_out << "  " << squashfs_node_type_name(o_entry.type) << "\t" << u_size
                              << "\t" << o_entry.path << "\n";
                    }
                }
            } else {
                o_out << "\npayload: " << s_error << "\n";
            }
        }

        integration_plan_o o_plan;
        if (appimage_integrator_plan(s_appimage_path, o_options, o_plan)) {
            o_out << "\n" << appimage_integrator_describe_plan(o_plan);
        } else {
            o_out << "\ninstall preview unavailable: " << o_plan.error << "\n";
            for (const integration_conflict_o &o_conflict : o_plan.conflicts) {
                o_out << "  existing launcher: " << o_conflict.path << "  (" << o_conflict.origin
                      << ")\n";
            }
        }
    } catch (const std::exception &o_exception) {
        o_out << "error: " << o_exception.what() << "\n";
    }
    return o_out.str();
}

std::string appimage_integrator_c::appimage_integrator_describe_plan(const integration_plan_o &o_plan) const {
    std::ostringstream o_out;
    if (!o_plan.valid) {
        o_out << o_plan.error << "\n";
        return o_out.str();
    }
    o_out << "this run:     " << (o_plan.mode.empty() ? "(unknown)" : o_plan.mode) << "\n"
          << "desktop id:   " << o_plan.desktop_id << "\n"
          << "launcher:     " << o_plan.desktop_entry_path << "\n"
          << "appimage:     " << o_plan.installed_path << "\n"
          << "exec:         " << o_plan.exec_command << "\n"
          << "icon:         " << o_plan.icon_name << "\n"
          << "manifest:     " << o_plan.manifest_path << "\n";
    if (!o_plan.version.empty()) {
        o_out << "version:      " << o_plan.version << "  (from " << o_plan.version_source << ")\n";
    }
    if (!o_plan.signature.empty()) {
        o_out << "signature:    " << o_plan.signature << "\n";
    }
    if (!o_plan.startup_wm_class.empty()) {
        o_out << "wm class:     " << o_plan.startup_wm_class << "\n";
    }
    if (o_plan.extract_and_run) {
        o_out << "extract-and-run: yes\n";
    }
    if (!o_plan.conflicts.empty()) {
        o_out << "\nexisting launchers for this application:\n";
        for (const integration_conflict_o &o_conflict : o_plan.conflicts) {
            o_out << "  " << o_conflict.path << "  (" << o_conflict.origin << ")\n";
        }
    }
    if (!o_plan.icons.empty()) {
        o_out << "\nicons:\n";
        for (const integration_icon_o &o_icon : o_plan.icons) {
            o_out << "  " << o_icon.size_directory << " " << o_icon.extension << "  "
                  << o_icon.source_in_payload << "\n";
        }
    }
    if (o_plan.mounts_with_fuse) {
        std::string s_needs;
        for (const std::string &s_library : o_plan.fuse_libraries) {
            s_needs += s_needs.empty() ? s_library : ", " + s_library;
        }
        o_out << "runtime mount: FUSE"
              << (s_needs.empty() ? " (the runtime links it itself)"
                                  : " (needs " + s_needs + ")")
              << "\n";
    }
    if (!o_plan.appstream_package_files.empty()) {
        o_out << "\nAppStream metadata:\n";
        for (const integration_appstream_package_o &o_package :
             o_plan.appstream_package_files) {
            o_out << "  " << o_package.source_in_payload << " -> "
                  << o_package.installed_name << "  (" << o_package.component_id << ")\n";
        }
    }
    o_out << "\nlauncher contents:\n" << o_plan.desktop_entry_text;
    if (!o_plan.desktop_entry_text.empty() && '\n' != o_plan.desktop_entry_text.back()) {
        o_out << '\n';
    }
    if (!o_plan.warnings.empty() || !o_plan.notes.empty()) {
        o_out << "\n";
        for (const std::string &s_warning : o_plan.warnings) {
            o_out << "warning: " << s_warning << "\n";
        }
        for (const std::string &s_note : o_plan.notes) {
            o_out << "note: " << s_note << "\n";
        }
    }
    return o_out.str();
}

std::vector<audit_finding_o> appimage_integrator_c::appimage_integrator_audit() const {
    std::vector<audit_finding_o> o_findings;
    try {
        const desktop_entry_locator_c o_locator(o_environment_);
        const icon_theme_locator_c o_icon_locator(o_environment_);
        const std::vector<std::string> o_common_themes = {"Yaru", "Adwaita", "gnome",
                                                          "Humanity", "HighContrast"};
        const std::vector<gnome_appimage::desktop::desktop_entry_candidate_o> o_candidates =
            o_locator.desktop_entry_locator_list();
        const std::vector<installed_appimage_o> o_installed = appimage_integrator_list_installed();

        std::map<std::string, std::vector<std::string>> o_groups;
        for (const gnome_appimage::desktop::desktop_entry_candidate_o &o_candidate :
             o_candidates) {
            desktop_entry_file_o o_entry;
            std::vector<gnome_appimage::desktop::desktop_entry_diagnostic_o> o_diagnostics;
            if (!desktop_entry_reader_c::desktop_entry_reader_parse_file(o_candidate.path, o_entry, o_diagnostics)) {
                o_findings.push_back({audit_finding_o::severity_e::error, o_candidate.id,
                                      "the desktop entry cannot be parsed",
                                      "run: desktop-inspect " + o_candidate.path});
                continue;
            }
            const std::string s_exec = o_entry.desktop_entry_file_value("Desktop Entry", "Exec").value_or("");
            const std::string s_program = exec_program(s_exec);
            if (!s_program.empty()) {
                if (0 == s_program.find('/')) {
                    if (!fs::exists(s_program)) {
                        o_findings.push_back({audit_finding_o::severity_e::error, o_candidate.id,
                                              "Exec target is missing: " + s_program,
                                              "remove this launcher or restore the file"});
                    }
                } else if (!command_exists(s_program)) {
                    o_findings.push_back({audit_finding_o::severity_e::warning, o_candidate.id,
                                          "Exec program is not on PATH: " + s_program,
                                          "reinstall or edit the entry"});
                }
            }
            const std::string s_try_exec =
                o_entry.desktop_entry_file_value("Desktop Entry", "TryExec").value_or("");
            if (!s_try_exec.empty() && !fs::exists(s_try_exec)) {
                o_findings.push_back({audit_finding_o::severity_e::error, o_candidate.id,
                                      "TryExec target is missing: " + s_try_exec,
                                      "remove this launcher or restore the file"});
            }
            for (const desktop_entry_group_o &o_group : o_entry.groups) {
                const std::string s_action_prefix = "Desktop Action ";
                if (0 != o_group.name.compare(0, s_action_prefix.size(), s_action_prefix)) {
                    continue;
                }
                const desktop_entry_key_o *p_action_exec = o_group.desktop_entry_group_find_key("Exec");
                if (nullptr == p_action_exec) {
                    continue;
                }
                const std::string s_action_program = exec_program(p_action_exec->value);
                if (!s_action_program.empty() && 0 == s_action_program.find('/')
                    && !fs::exists(s_action_program)) {
                    o_findings.push_back(
                        {audit_finding_o::severity_e::warning, o_candidate.id,
                         "context action \"" + o_group.name + "\" runs a missing program: "
                             + s_action_program,
                         "re-integrate the AppImage to replace the action"});
                }
            }
            if (!o_entry.desktop_entry_file_value("Desktop Entry", "X-AppImage-Identifier").value_or("").empty()) {
                // This tool writes X-AppImage-Identifier too, so match it against the
                // records before blaming AppImageLauncher.
                std::vector<const installed_appimage_o *> o_records;
                for (const installed_appimage_o &o_installed : o_installed) {
                    if (o_installed.desktop_entry_path == o_candidate.path) {
                        o_records.push_back(&o_installed);
                    }
                }
                if (o_records.empty()) {
                    const bool b_written_by_this_tool =
                        !o_entry.desktop_entry_file_value("Desktop Entry", "X-Integrated-By").value_or("").empty();
                    o_findings.push_back(
                        {audit_finding_o::severity_e::info, o_candidate.id,
                         b_written_by_this_tool
                             ? "this tool wrote this launcher but has no record of it"
                             : "entry was written by AppImageLauncher (X-AppImage-Identifier "
                               "present)",
                         "re-integrate with: appimage-integrate install <AppImage>"});
                }
                for (const installed_appimage_o *p_record : o_records) {
                    // A record and its launcher disagree when a second AppImage took the
                    // identifier over, leaving the record pointing somewhere else.
                    if (!p_record->appimage_path.empty() && !s_program.empty()
                        && !same_file_path(s_program, p_record->appimage_path)) {
                        o_findings.push_back(
                            {audit_finding_o::severity_e::warning, o_candidate.id,
                             "the record " + p_record->identifier + " says "
                                 + p_record->appimage_path + " but the launcher runs "
                                 + s_program,
                             "re-integrate whichever AppImage should own this launcher"});
                    }
                }
                if (1 < o_records.size()) {
                    std::string s_identifiers;
                    for (const installed_appimage_o *p_record : o_records) {
                        s_identifiers += (s_identifiers.empty() ? "" : ", ") + p_record->identifier;
                    }
                    o_findings.push_back(
                        {audit_finding_o::severity_e::warning, o_candidate.id,
                         std::to_string(o_records.size()) + " records claim this launcher: "
                             + s_identifiers,
                         "uninstall the record that should not own this launcher"});
                }
            }
            const std::string s_icon = o_entry.desktop_entry_file_value("Desktop Entry", "Icon").value_or("");
            if (!s_icon.empty() && 0 == s_icon.find('/')) {
                o_findings.push_back({audit_finding_o::severity_e::warning, o_candidate.id,
                                      "Icon is an absolute path, so themes and scaling do not "
                                      "apply: " + s_icon,
                                      "install the icon under hicolor and use a name"});
            } else if (!s_icon.empty()) {
                bool b_resolved = o_icon_locator.icon_theme_locator_lookup(s_icon).found;
                for (const std::string &s_theme : o_common_themes) {
                    if (b_resolved) {
                        break;
                    }
                    b_resolved = o_icon_locator.icon_theme_locator_lookup(s_icon, s_theme).found;
                }
                if (!b_resolved) {
                    o_findings.push_back({audit_finding_o::severity_e::warning, o_candidate.id,
                                          "Icon does not resolve in any known theme: " + s_icon,
                                          "run: desktop-inspect --icon " + s_icon + " --why"});
                }
            }

            // The remaining checks concern AppImage launchers, which are this
            // project's subject; ordinary desktop files are left alone.
            const bool b_appimage_launcher =
                std::string::npos != s_exec.find(".AppImage")
                || std::string::npos != s_try_exec.find(".AppImage");
            if (b_appimage_launcher) {
                if (o_entry.desktop_entry_file_value("Desktop Entry", "StartupWMClass").value_or("").empty()) {
                    o_findings.push_back(
                        {audit_finding_o::severity_e::warning, o_candidate.id,
                         "AppImage launcher has no StartupWMClass, so the dock may not match the "
                         "window to it",
                         "start the application and integrate it again to read the class "
                         "automatically, or run: appimage-integrate windows while it runs, then "
                         "reinstall with --wm-class (or --wm-class-from-window)"});
                }
                std::string s_key = o_entry.desktop_entry_file_value("Desktop Entry", "Name").value_or("");
                const std::size_t i_suffix = s_key.rfind(" (");
                if (std::string::npos != i_suffix && ')' == s_key.back()) {
                    s_key = s_key.substr(0, i_suffix);
                }
                if (s_key.empty()) {
                    s_key = fs::path(s_program).filename().string();
                }
                if (!s_key.empty()) {
                    o_groups[s_key].push_back(o_candidate.id);
                }
            }
        }

        // Each recorded AppImage's own update information: whether one exists, and
        // whether anything can be done with it.  Reading the section is cheap, so this
        // is always part of the audit; asking the transport is `audit --check`.
        std::set<std::string> o_update_checked_paths;
        for (const installed_appimage_o &o_entry : o_installed) {
            std::error_code o_image_error;
            if (!fs::exists(o_entry.appimage_path, o_image_error)) {
                continue;
            }
            // Several records can describe launchers for one file; report it once.
            if (!o_update_checked_paths.insert(o_entry.appimage_path).second) {
                continue;
            }
            appimage_info_o o_info;
            if (!appimage_reader_c::appimage_reader_read(o_entry.appimage_path, o_info)) {
                continue;
            }
            const std::string s_subject = fs::path(o_entry.appimage_path).filename().string();
            if (has_readable_payload(o_info)) {
                std::string s_payload_error;
                auto p_reader = open_payload_reader(o_info, o_entry.appimage_path,
                                                    s_payload_error);
                if (!p_reader) {
                    o_findings.push_back(
                        {audit_finding_o::severity_e::warning, s_subject,
                         "cannot open the payload to check AppDir conformance: "
                             + s_payload_error,
                         "re-download or repair the AppImage"});
                } else {
                    std::vector<appdir_conformance_finding_o> o_conformance;
                    std::string s_conformance_error;
                    if (!appdir_conformance_check(*p_reader, o_conformance,
                                                  s_conformance_error)) {
                        o_findings.push_back(
                            {audit_finding_o::severity_e::warning, s_subject,
                             "cannot check AppDir conformance: " + s_conformance_error,
                             "re-download or repair the AppImage"});
                    }
                    for (const appdir_conformance_finding_o &o_finding : o_conformance) {
                        o_findings.push_back(
                            {audit_finding_o::severity_e::warning, s_subject,
                             "AppDir conformance: "
                                 + appdir_conformance_finding_sentence(o_finding),
                             "repair the AppImage payload or use a build that includes its "
                             "required top-level items"});
                    }
                }
            }
            const update_information_o o_update =
                understand_update_information(o_info.update_information);
            if (update_transport_e::absent == o_update.transport) {
                o_findings.push_back(
                    {audit_finding_o::severity_e::warning, s_subject,
                     "the AppImage has no update information, so it cannot be updated in place",
                     "update it by hand, or use a build that embeds update information"});
            } else if (!o_update.usable) {
                o_findings.push_back(
                    {audit_finding_o::severity_e::warning, s_subject,
                     "the update information cannot be used: " + o_update.problem,
                     "run: appimage-inspect --update-url " + o_entry.appimage_path});
            }
            if (!o_entry.version.empty()) {
                std::string s_actual_source;
                const std::string s_actual =
                    version_of_appimage(o_entry.appimage_path, s_actual_source);
                if (!s_actual.empty() && s_actual != o_entry.version) {
                    o_findings.push_back(
                        {audit_finding_o::severity_e::warning, s_subject,
                         "the record says version " + o_entry.version
                             + " but the file states " + s_actual,
                         "re-integrate the AppImage to refresh its record"});
                }
            }
        }

        // A launcher whose Exec runs through a sandbox that is no longer installed cannot
        // start, and the failure would look like the application's rather than this tool's.
        for (const installed_appimage_o &o_entry : o_installed) {
            if (integration_sandbox_e::none == o_entry.sandbox
                || integration_sandbox_is_available(o_entry.sandbox)) {
                continue;
            }
            o_findings.push_back(
                {audit_finding_o::severity_e::warning, o_entry.desktop_id,
                 "this launcher runs the application under "
                     + integration_sandbox_name(o_entry.sandbox)
                     + ", which is not installed, so it will not start",
                 "install " + integration_sandbox_name(o_entry.sandbox)
                     + ", or re-integrate with --sandbox none"});
        }

        for (const std::pair<const std::string, std::vector<std::string>> &o_group : o_groups) {
            if (1 < o_group.second.size()) {
                std::string s_ids;
                for (const std::string &s_id : o_group.second) {
                    s_ids += (s_ids.empty() ? "" : ", ") + s_id;
                }
                o_findings.push_back(
                    {audit_finding_o::severity_e::warning, o_group.first,
                     "several launchers claim the same application: " + s_ids,
                     "keep one and remove the others"});
            }
        }

        // Icon size directories that no theme lookup will find.
        std::error_code o_error;
        if (fs::is_directory(s_icon_directory_, o_error)) {
            for (const fs::directory_entry &o_entry :
                 fs::directory_iterator(s_icon_directory_, o_error)) {
                if (!o_entry.is_directory(o_error)) {
                    continue;
                }
                const std::string s_name = o_entry.path().filename().string();
                const auto is_positive_size = [](const std::string &s_text) {
                    if (s_text.empty() || 9 < s_text.size()) {
                        return false;
                    }
                    bool b_nonzero = false;
                    for (const char c_character : s_text) {
                        if ('0' > c_character || '9' < c_character) {
                            return false;
                        }
                        if ('0' != c_character) {
                            b_nonzero = true;
                        }
                    }
                    return b_nonzero;
                };
                bool b_valid_size = "scalable" == s_name;
                if (!b_valid_size) {
                    const std::size_t i_cross = s_name.find('x');
                    if (std::string::npos != i_cross) {
                        const std::string s_width = s_name.substr(0, i_cross);
                        const std::string s_height = s_name.substr(i_cross + 1);
                        b_valid_size = is_positive_size(s_width) && is_positive_size(s_height);
                    }
                }
                if (!b_valid_size) {
                    o_findings.push_back(
                        {audit_finding_o::severity_e::warning,
                         o_entry.path().string(),
                         "icon size directory is not a valid theme size: " + s_name,
                         "move the icons into an <N>x<N> or scalable directory"});
                }
            }
        }

        // Clutter in the applications directory.
        if (fs::is_directory(s_applications_directory_, o_error)) {
            for (const fs::directory_entry &o_entry :
                 fs::directory_iterator(s_applications_directory_, o_error)) {
                const std::string s_name = o_entry.path().filename().string();
                if (std::string::npos != s_name.find(".desktop.")) {
                    o_findings.push_back({audit_finding_o::severity_e::info,
                                          o_entry.path().string(),
                                          "backup file in the applications directory",
                                          "delete it if it is no longer needed"});
                }
            }
        }

        // The current AppImage MIME defaults.
        const mime_association_reader_c o_mime(o_environment_);
        for (const char *s_type : {"application/vnd.appimage", "application/x-appimage",
                                   "application/x-iso9660-appimage"}) {
            const gnome_appimage::desktop::mime_lookup_o o_lookup = o_mime.mime_association_reader_lookup(s_type);
            if (o_lookup.found) {
                o_findings.push_back(
                    {audit_finding_o::severity_e::info, s_type,
                     "default handler is " + o_lookup.default_application.desktop_id + " from "
                         + o_lookup.default_application.source_file,
                     "change it with: appimage-integrate handler install"});
            } else {
                o_findings.push_back({audit_finding_o::severity_e::info, s_type,
                                      "no default handler is recorded",
                                      "run: appimage-integrate handler install"});
            }
        }
    } catch (const std::exception &) {
        return o_findings;
    }
    return o_findings;
}

}  // namespace gnome_appimage::integration
