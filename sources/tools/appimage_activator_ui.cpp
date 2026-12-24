//
//	appimage_activator_ui.cpp: the graphical AppImage activator.
//
//	Invoked as:  appimage-activator --tool <appimage-integrate> <AppImage>
//
//	The right-click "Open With" item for an AppImage is named AppImage Activator.
//	This is a single-window GTK4 program, sized like a dialog: it shows what the
//	AppImage is, a row of actions, and one large text area that Inspect and
//	Integrate write into.  Every window remembers its size, and its position where
//	the platform allows it.  All real work is delegated to the appimage-integrate
//	command line, so this program only presents information and choices.
//
//	Options exist only so the test can drive the window without a person:
//	--activate runs actions as if their buttons had been clicked, --set-name
//	types into the Name field, and --cancel-download cancels once a download
//	starts.  None is used by the desktop entry.
//
#include <gtk/gtk.h>

#include <fcntl.h>
#include <gdk/gdkkeysyms.h>

#include <gio/gio.h>

#include <algorithm>
#include <cerrno>
#include <cmath>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cctype>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <limits>
#include <map>
#include <optional>
#include <poll.h>
#include <sstream>
#include <string>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
#include <utility>
#include <vector>

#if defined(GDK_WINDOWING_X11)
#include <gdk/x11/gdkx.h>
#endif

#include "json/json_reader.h"
#include "version/version.h"

namespace {

namespace fs = std::filesystem;
using gnome_appimage::json::value_c;

constexpr int MINIMUM_WIDTH = 420;
constexpr int MINIMUM_HEIGHT = 320;
constexpr int DEFAULT_WIDTH = 660;
constexpr int DEFAULT_HEIGHT = 720;
constexpr int MAXIMUM_REMEMBERED_SIZE = 16384;
// Autosave, so a size is never lost when the close path does not run.
constexpr unsigned int AUTOSAVE_SECONDS = 2;
// The running-state probe asks the tool which is quick; a hung child is stopped
// rather than leaving the probe slot busy forever.  The override exists for tests.
constexpr unsigned int DEFAULT_RUNNING_PROBE_TIMEOUT_SECONDS = 5;
constexpr std::size_t MAX_TOOL_OUTPUT_BYTES = 16U << 20;
// A readable column measure for prose paragraphs: at most 66 characters per line.
// A narrow window still wraps sooner; a wide one stops at this measure.
constexpr std::size_t PROSE_MEASURE_CHARS = 66;

// The window's own styling.  The theme still supplies every colour; these rules
// add grouping and emphasis so the header, details, warnings, and logs read as
// separate blocks instead of one long column of labels.
constexpr const char *ACTIVATOR_STYLES =
    ".activator-header { padding-bottom: 6px; }\n"
    ".activator-details { padding: 10px; border-radius: 8px; "
    "background-color: alpha(@theme_fg_color, 0.05); }\n"
    ".activator-warning { padding: 10px; border-radius: 8px; "
    "background-color: rgba(246, 211, 45, 0.16); }\n"
    ".activator-tabs { margin-top: 2px; }\n"
    ".activator-progress { margin-top: 2px; }\n"
    ".copy-button { padding: 3px 10px; }\n";

std::string environment_value(const char *s_name) {
    const char *s_value = std::getenv(s_name);
    return nullptr == s_value ? std::string() : std::string(s_value);
}

unsigned int running_probe_timeout_seconds() {
    const std::string s_value = environment_value("APPIMAGE_ACTIVATOR_PROBE_TIMEOUT_SECONDS");
    if (s_value.empty()) {
        return DEFAULT_RUNNING_PROBE_TIMEOUT_SECONDS;
    }
    char *p_end = nullptr;
    const unsigned long u_value = std::strtoul(s_value.c_str(), &p_end, 10);
    if (nullptr == p_end || '\0' != *p_end || 0 == u_value || 60 < u_value) {
        return DEFAULT_RUNNING_PROBE_TIMEOUT_SECONDS;
    }
    return static_cast<unsigned int>(u_value);
}

// Wrap a prose paragraph between words at a readable character measure, keeping
// explicit paragraph breaks.  GtkLabel wraps at its allocated width; pre-wrapping
// caps a wide window at the measure, while the label's own wrap handles a narrower one.
std::string wrap_prose_paragraph(const std::string &s_text, std::size_t u_measure) {
    if (0 == u_measure) {
        return s_text;
    }
    std::ostringstream o_output;
    std::istringstream o_paragraphs(s_text);
    std::string s_paragraph;
    bool b_first_paragraph = true;
    while (std::getline(o_paragraphs, s_paragraph)) {
        if (!s_paragraph.empty() && '\r' == s_paragraph.back()) {
            s_paragraph.pop_back();
        }
        if (!b_first_paragraph) {
            o_output << '\n';
        }
        b_first_paragraph = false;
        std::istringstream o_words(s_paragraph);
        std::string s_word;
        std::string s_line;
        while (o_words >> s_word) {
            if (u_measure < s_word.size()) {
                if (!s_line.empty()) {
                    o_output << s_line << '\n';
                    s_line.clear();
                }
                std::size_t i_begin = 0;
                while (u_measure < s_word.size() - i_begin) {
                    o_output << s_word.substr(i_begin, u_measure) << '\n';
                    i_begin += u_measure;
                }
                s_line = s_word.substr(i_begin);
                continue;
            }
            if (s_line.empty()) {
                s_line = s_word;
            } else if (s_line.size() + 1 + s_word.size() <= u_measure) {
                s_line += ' ';
                s_line += s_word;
            } else {
                o_output << s_line << '\n';
                s_line = s_word;
            }
        }
        o_output << s_line;
    }
    return o_output.str();
}

std::string join_path(const std::string &s_directory, const std::string &s_name) {
    if (s_directory.empty()) {
        return s_name;
    }
    if ('/' == s_directory.back()) {
        return s_directory + s_name;
    }
    return s_directory + "/" + s_name;
}

// Where the activator keeps its own state, beside the tool's records.
std::string state_directory() {
    std::string s_data_home = environment_value("XDG_DATA_HOME");
    if (s_data_home.empty() || !fs::path(s_data_home).is_absolute()) {
        const std::string s_home = environment_value("HOME");
        if (s_home.empty() || !fs::path(s_home).is_absolute()) {
            return {};
        }
        s_data_home = join_path(s_home, ".local/share");
    }
    const std::string s_directory = join_path(s_data_home, "gnome-appimage-integration");
    std::error_code o_error;
    fs::create_directories(s_directory, o_error);
    return s_directory;
}

std::string read_text_file(const std::string &s_path) {
    std::ifstream o_input(s_path);
    if (!o_input) {
        return {};
    }
    std::ostringstream o_buffer;
    o_buffer << o_input.rdbuf();
    return o_buffer.str();
}

bool write_text_file(const std::string &s_path, const std::string &s_text) {
    std::error_code o_error;
    const fs::path o_path(s_path);
    const fs::path o_directory = o_path.parent_path();
    if (!o_directory.empty()) {
        fs::create_directories(o_directory, o_error);
        if (o_error) {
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
        return false;
    }
    const std::string s_temp = o_template.data();
    bool b_ok = 0 == fchmod(i_descriptor, u_mode);
    const char *p_data = s_text.data();
    std::size_t u_remaining = s_text.size();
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
        return false;
    }
    fs::rename(s_temp, s_path, o_error);
    if (o_error) {
        std::error_code o_remove_error;
        fs::remove(s_temp, o_remove_error);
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
    while (!s_remaining.empty()) {
        const std::size_t i_separator = s_remaining.find(':');
        const std::string s_directory = std::string::npos == i_separator
                                            ? s_remaining
                                            : s_remaining.substr(0, i_separator);
        const std::string s_candidate =
            join_path(s_directory.empty() ? "." : s_directory, s_command);
        if (0 == access(s_candidate.c_str(), X_OK)) {
            return true;
        }
        if (std::string::npos == i_separator) {
            break;
        }
        s_remaining = s_remaining.substr(i_separator + 1);
    }
    return false;
}

std::string trim_spaces(const std::string &s_text) {
    std::size_t i_begin = 0;
    std::size_t i_end = s_text.size();
    while (i_begin < i_end && ' ' == s_text[i_begin]) {
        i_begin++;
    }
    while (i_begin < i_end && ' ' == s_text[i_end - 1]) {
        i_end--;
    }
    return s_text.substr(i_begin, i_end - i_begin);
}

// The result of running the command-line tool.
struct process_result_o {
    int exit_code = -1;
    std::string out;
    std::string err;
};

// Run a program without a shell, capturing stdout and stderr separately.  Both
// pipes are drained together, so a large report on one stream cannot deadlock the
// other.
process_result_o run_tool(const std::string &s_tool, const std::vector<std::string> &o_arguments) {
    process_result_o o_result;
    int i_out_pipe[2] = {-1, -1};
    int i_err_pipe[2] = {-1, -1};
    if (0 != pipe(i_out_pipe) || 0 != pipe(i_err_pipe)) {
        o_result.err = std::strerror(errno);
        return o_result;
    }
    const pid_t i_child = fork();
    if (0 > i_child) {
        o_result.err = std::strerror(errno);
        close(i_out_pipe[0]);
        close(i_out_pipe[1]);
        close(i_err_pipe[0]);
        close(i_err_pipe[1]);
        return o_result;
    }
    if (0 == i_child) {
        dup2(i_out_pipe[1], STDOUT_FILENO);
        dup2(i_err_pipe[1], STDERR_FILENO);
        close(i_out_pipe[0]);
        close(i_out_pipe[1]);
        close(i_err_pipe[0]);
        close(i_err_pipe[1]);
        std::vector<char *> o_raw;
        o_raw.reserve(o_arguments.size() + 2);
        o_raw.push_back(const_cast<char *>(s_tool.c_str()));
        for (const std::string &s_argument : o_arguments) {
            o_raw.push_back(const_cast<char *>(s_argument.c_str()));
        }
        o_raw.push_back(nullptr);
        execvp(o_raw[0], o_raw.data());
        _exit(127);
    }
    close(i_out_pipe[1]);
    close(i_err_pipe[1]);
    struct pollfd o_poll[2];
    o_poll[0].fd = i_out_pipe[0];
    o_poll[0].events = POLLIN;
    o_poll[1].fd = i_err_pipe[0];
    o_poll[1].events = POLLIN;
    bool b_out_open = true;
    bool b_err_open = true;
    bool b_too_large = false;
    std::size_t u_total = 0;
    char s_buffer[4096];
    while (b_out_open || b_err_open) {
        o_poll[0].revents = 0;
        o_poll[1].revents = 0;
        if (0 > poll(o_poll, 2, -1)) {
            if (EINTR == errno) {
                continue;
            }
            break;
        }
        for (int i_index = 0; i_index < 2; i_index++) {
            const bool b_is_out = 0 == i_index;
            if ((b_is_out ? !b_out_open : !b_err_open) || 0 == o_poll[i_index].revents) {
                continue;
            }
            if (0 != (o_poll[i_index].revents & (POLLIN | POLLHUP))) {
                const ssize_t i_count = read(o_poll[i_index].fd, s_buffer, sizeof(s_buffer));
                if (0 < i_count) {
                    const std::size_t u_count = static_cast<std::size_t>(i_count);
                    if (MAX_TOOL_OUTPUT_BYTES < u_total
                        || MAX_TOOL_OUTPUT_BYTES - u_total < u_count) {
                        b_too_large = true;
                        break;
                    }
                    u_total += u_count;
                    (b_is_out ? o_result.out : o_result.err).append(s_buffer, u_count);
                    continue;
                }
                close(o_poll[i_index].fd);
                o_poll[i_index].fd = -1;
                (b_is_out ? b_out_open : b_err_open) = false;
            }
        }
        if (b_too_large) {
            break;
        }
    }
    if (b_too_large) {
        // A child may trap SIGTERM; stop it outright after the output bound.
        kill(i_child, SIGKILL);
    }
    if (b_out_open && 0 <= o_poll[0].fd) {
        close(o_poll[0].fd);
    }
    if (b_err_open && 0 <= o_poll[1].fd) {
        close(o_poll[1].fd);
    }
    int i_status = 0;
    while (0 > waitpid(i_child, &i_status, 0) && EINTR == errno) {
    }
    if (b_too_large) {
        o_result.out.clear();
        o_result.err = "the tool produced too much output";
        return o_result;
    }
    if (WIFEXITED(i_status)) {
        o_result.exit_code = WEXITSTATUS(i_status);
    } else if (WIFSIGNALED(i_status)) {
        o_result.exit_code = 128 + WTERMSIG(i_status);
    }
    return o_result;
}

std::string combined_output(const process_result_o &o_result) {
    const std::string s_out = trim_spaces(o_result.out);
    const std::string s_err = trim_spaces(o_result.err);
    std::string s_combined;
    if (!s_out.empty()) {
        s_combined = s_out;
    }
    if (!s_err.empty()) {
        if (!s_combined.empty()) {
            s_combined += "\n\n";
        }
        s_combined += "--- error output ---\n" + s_err;
    }
    return s_combined.empty() ? "(no output)" : s_combined;
}

// Give the child its own session so cancelling an update can stop the whole
// process group it spawned (the tool and any download client it runs), rather
// than leaving a child holding the pipes open.
void child_setup_new_session(gpointer p_data) {
    static_cast<void>(p_data);
    setsid();
}

std::string human_size(double d_byte_count) {
    static const char *const s_units[] = {"B", "KiB", "MiB", "GiB"};
    double d_value = 0 > d_byte_count ? 0 : d_byte_count;
    for (int i_unit = 0; i_unit < 4; i_unit++) {
        if (1024.0 > d_value || 3 == i_unit) {
            char s_buffer[64];
            std::snprintf(s_buffer, sizeof(s_buffer), "%.1f %s", d_value, s_units[i_unit]);
            return s_buffer;
        }
        d_value /= 1024.0;
    }
    return "0.0 B";
}

// Give a control an explicit accessible name and, where it helps, a description.
void accessible_set(GtkWidget *p_widget, const std::string &s_label,
                    const std::string &s_description) {
    if (s_description.empty()) {
        gtk_accessible_update_property(GTK_ACCESSIBLE(p_widget), GTK_ACCESSIBLE_PROPERTY_LABEL,
                                       s_label.c_str(), -1);
        return;
    }
    gtk_accessible_update_property(GTK_ACCESSIBLE(p_widget), GTK_ACCESSIBLE_PROPERTY_LABEL,
                                   s_label.c_str(), GTK_ACCESSIBLE_PROPERTY_DESCRIPTION,
                                   s_description.c_str(), -1);
}

// A compact description of what accessibility metadata a widget carries, for the
// driven report.
std::string accessible_state(GtkWidget *p_widget) {
    if (nullptr == p_widget) {
        return "(none)";
    }
    std::string s_state;
    const auto add = [&s_state](const char *s_part) {
        if (!s_state.empty()) {
            s_state += ",";
        }
        s_state += s_part;
    };
    if (gtk_test_accessible_has_property(GTK_ACCESSIBLE(p_widget),
                                         GTK_ACCESSIBLE_PROPERTY_LABEL)) {
        add("label");
    }
    if (gtk_test_accessible_has_property(GTK_ACCESSIBLE(p_widget),
                                         GTK_ACCESSIBLE_PROPERTY_DESCRIPTION)) {
        add("description");
    }
    if (gtk_test_accessible_has_relation(GTK_ACCESSIBLE(p_widget),
                                         GTK_ACCESSIBLE_RELATION_LABELLED_BY)) {
        add("labelled-by");
    }
    return s_state.empty() ? "(none)" : s_state;
}

// A label's markup may not contain raw &, <, or >.
std::string escape_markup(const std::string &s_text) {
    std::string s_result;
    for (const char c_character : s_text) {
        switch (c_character) {
            case '&':
                s_result += "&amp;";
                break;
            case '<':
                s_result += "&lt;";
                break;
            case '>':
                s_result += "&gt;";
                break;
            default:
                s_result += c_character;
                break;
        }
    }
    return s_result;
}

// A relation token rendered as a sentence a person can read: the raw token is
// for the JSON report, not for the Status.
std::string relation_sentence(const std::string &s_relation) {
    if ("same" == s_relation || "same-file" == s_relation) {
        return "the installed version is the newest the transport names";
    }
    if ("older" == s_relation) {
        return "the offered release is older than the installed version";
    }
    if ("newer" == s_relation) {
        return "a newer release exists but the transport named no file to take";
    }
    if ("other-file" == s_relation) {
        return "a different file is offered but the transport named no URL";
    }
    if ("unknown" == s_relation) {
        return "the versions cannot be compared";
    }
    return s_relation.empty() ? "the check named no next step" : s_relation;
}

// The first u_max_lines of a release body, each indented, with a marker when
// the rest was left out.
std::string release_notes_preview(const std::string &s_notes, std::size_t u_max_lines) {
    std::vector<std::string> o_lines;
    std::istringstream o_stream(s_notes);
    std::string s_line;
    while (std::getline(o_stream, s_line)) {
        o_lines.push_back(s_line);
    }
    std::string s_result;
    const std::size_t u_count = std::min(o_lines.size(), u_max_lines);
    for (std::size_t i_index = 0; i_index < u_count; i_index++) {
        s_result += (s_result.empty() ? std::string() : "\n") + "  " + o_lines[i_index];
    }
    if (u_max_lines < o_lines.size()) {
        s_result += "\n  ... (truncated)";
    }
    return s_result;
}

// The fields in the Discovered log that decide what happens: what the run would do,
// and what stopped it.  The same two fields are named "This run" and "Error" in the
// composed facts and "this run:" and "install preview unavailable:" in the raw
// report, so the match is case-insensitive and by prefix.
bool is_significant_line(const std::string &s_line) {
    static const char *const s_prefixes[] = {"this run", "error", "install preview unavailable",
                                             "cannot read"};
    const std::string s_trimmed = trim_spaces(s_line);
    for (const char *s_prefix : s_prefixes) {
        const std::size_t u_length = std::strlen(s_prefix);
        if (s_trimmed.size() < u_length) {
            continue;
        }
        bool b_matches = true;
        for (std::size_t i_index = 0; i_index < u_length; i_index++) {
            if (std::tolower(static_cast<unsigned char>(s_trimmed[i_index]))
                != std::tolower(static_cast<unsigned char>(s_prefix[i_index]))) {
                b_matches = false;
                break;
            }
        }
        if (b_matches) {
            return true;
        }
    }
    return false;
}

std::string describe_conflict(int i_index, const value_c &o_conflict) {
    std::ostringstream o_text;
    o_text << "Existing launcher " << i_index << '\n';
    const std::string s_id = o_conflict.value_string_or("desktop_id");
    const std::string s_name = o_conflict.value_string_or("name");
    const std::string s_origin = o_conflict.value_string_or("origin");
    o_text << "  id:        " << (s_id.empty() ? "(unknown)" : s_id) << '\n';
    o_text << "  name:      " << (s_name.empty() ? "(unknown)" : s_name) << '\n';
    o_text << "  origin:    " << (s_origin.empty() ? "unknown" : s_origin) << '\n';
    if (o_conflict.value_boolean_or("repair", false)) {
        o_text << "  state:     the same AppImage, not where this launcher expects it\n";
    } else if (o_conflict.value_boolean_or("upgrade", false)) {
        o_text << "  state:     the same AppImage, already integrated here\n";
    } else {
        o_text << "  state:     a different AppImage for this application\n";
    }
    const std::string s_version = o_conflict.value_string_or("version");
    if (!s_version.empty()) {
        o_text << "  version:   " << s_version << '\n';
    }
    const std::string s_appimage = o_conflict.value_string_or("appimage");
    if (!s_appimage.empty()) {
        o_text << "  appimage:  " << s_appimage
               << (o_conflict.value_boolean_or("exec_exists", false) ? "  [present]" : "  [MISSING]")
               << '\n';
    }
    const std::string s_icon = o_conflict.value_string_or("icon");
    if (!s_icon.empty()) {
        o_text << "  icon:      " << s_icon << '\n';
    }
    const std::string s_wm_class = o_conflict.value_string_or("wm_class");
    if (!s_wm_class.empty()) {
        o_text << "  wm class:  " << s_wm_class << '\n';
    }
    const std::string s_path = o_conflict.value_string_or("path");
    o_text << "  file:      " << (s_path.empty() ? "(unknown)" : s_path) << '\n';
    return o_text.str();
}

// The tool's mode for an AppImage that is already where it belongs, with a record
// whose launcher runs it.  It mirrors integration_plan_o::mode.
constexpr const char *MODE_INTEGRATED = "properly integrated";

// The union of the monitor work areas, or no value when the platform does not
// report a usable area, in which case the caller must not clamp anything.
std::optional<GdkRectangle> work_area() {
    GdkDisplay *p_display = gdk_display_get_default();
    if (nullptr == p_display) {
        return std::nullopt;
    }
    GListModel *p_monitors = gdk_display_get_monitors(p_display);
    const guint u_count = nullptr == p_monitors ? 0 : g_list_model_get_n_items(p_monitors);
    if (0 == u_count) {
        return std::nullopt;
    }
    GdkRectangle o_union{};
    for (guint u_index = 0; u_index < u_count; u_index++) {
        GdkMonitor *p_monitor =
            static_cast<GdkMonitor *>(g_list_model_get_item(p_monitors, u_index));
        if (nullptr == p_monitor) {
            continue;
        }
        GdkRectangle o_area{};
        gdk_monitor_get_geometry(p_monitor, &o_area);
        if (0 == u_index) {
            o_union = o_area;
        } else {
            const int i_left = std::min(o_union.x, o_area.x);
            const int i_top = std::min(o_union.y, o_area.y);
            const int i_right = std::max(o_union.x + o_union.width, o_area.x + o_area.width);
            const int i_bottom = std::max(o_union.y + o_union.height, o_area.y + o_area.height);
            o_union.x = i_left;
            o_union.y = i_top;
            o_union.width = i_right - i_left;
            o_union.height = i_bottom - i_top;
        }
        g_object_unref(p_monitor);
    }
    return o_union;
}

// The X11 window id, or 0 outside X11.
unsigned long x11_window_id(GtkWindow *p_window) {
#if defined(GDK_WINDOWING_X11)
    if (nullptr == p_window || !gtk_widget_get_realized(GTK_WIDGET(p_window))) {
        return 0;
    }
    GdkSurface *p_surface = gtk_native_get_surface(GTK_NATIVE(p_window));
    if (nullptr == p_surface || !GDK_IS_X11_SURFACE(p_surface)) {
        return 0;
    }
    // GTK 4.18 deprecates gdk_x11_surface_get_xid and offers nothing in its place,
    // while the id it returns is still exactly what an external tool needs to place the
    // window -- the reason this function exists (see records/05 and records/07).  The
    // deprecation is silenced for this call alone rather than for the file or the
    // target, so any future deprecation in this file still fails the build.
    G_GNUC_BEGIN_IGNORE_DEPRECATIONS
    return gdk_x11_surface_get_xid(p_surface);
    G_GNUC_END_IGNORE_DEPRECATIONS
#else
    static_cast<void>(p_window);
    return 0;
#endif
}

// Run xdotool directly, without a shell: its arguments are numbers this window
// derived, and a direct exec needs no /bin/sh and cannot be shaped by any of
// them.  Output is captured when p_output is given; stderr is discarded, as the
// shell form discarded it.
bool xdotool_run(const std::vector<std::string> &o_arguments, std::string *p_output,
                 int &i_status) {
    i_status = -1;
    if (nullptr != p_output) {
        p_output->clear();
    }
    int i_pipe[2] = {-1, -1};
    if (nullptr != p_output && 0 != pipe(i_pipe)) {
        return false;
    }
    const pid_t i_child = fork();
    if (0 > i_child) {
        if (nullptr != p_output) {
            close(i_pipe[0]);
            close(i_pipe[1]);
        }
        return false;
    }
    if (0 == i_child) {
        if (nullptr != p_output) {
            dup2(i_pipe[1], STDOUT_FILENO);
            close(i_pipe[0]);
            close(i_pipe[1]);
        }
        const int i_null = open("/dev/null", O_WRONLY);
        if (0 <= i_null) {
            dup2(i_null, STDERR_FILENO);
            close(i_null);
        }
        std::vector<char *> o_argv;
        o_argv.reserve(o_arguments.size() + 1);
        for (const std::string &s_argument : o_arguments) {
            o_argv.push_back(const_cast<char *>(s_argument.c_str()));
        }
        o_argv.push_back(nullptr);
        execvp(o_argv[0], o_argv.data());
        _exit(127);
    }
    if (nullptr != p_output) {
        close(i_pipe[1]);
        char s_buffer[512];
        ssize_t i_count = 0;
        while (true) {
            i_count = read(i_pipe[0], s_buffer, sizeof(s_buffer));
            if (0 < i_count) {
                p_output->append(s_buffer, static_cast<std::size_t>(i_count));
            } else if (0 == i_count || EINTR != errno) {
                break;
            }
        }
        close(i_pipe[0]);
    }
    int i_wait_status = 0;
    while (0 > waitpid(i_child, &i_wait_status, 0)) {
        if (EINTR != errno) {
            return false;
        }
    }
    i_status = WIFEXITED(i_wait_status) ? WEXITSTATUS(i_wait_status) : -1;
    return true;
}

std::optional<std::pair<int, int>> x11_position(GtkWindow *p_window) {
    const unsigned long u_window_id = x11_window_id(p_window);
    if (0 == u_window_id || !command_exists("xdotool")) {
        return std::nullopt;
    }
    std::string s_output;
    int i_status = -1;
    if (!xdotool_run({"xdotool", "getwindowgeometry", "--shell",
                      std::to_string(u_window_id)}, &s_output, i_status)
        || 0 != i_status) {
        return std::nullopt;
    }
    std::map<std::string, std::string> o_values;
    std::istringstream o_lines(s_output);
    std::string s_line;
    while (std::getline(o_lines, s_line)) {
        while (!s_line.empty() && ('\n' == s_line.back() || '\r' == s_line.back())) {
            s_line.pop_back();
        }
        const std::size_t i_equals = s_line.find('=');
        if (std::string::npos == i_equals) {
            continue;
        }
        o_values[trim_spaces(s_line.substr(0, i_equals))] =
            trim_spaces(s_line.substr(i_equals + 1));
    }
    const auto o_x = o_values.find("X");
    const auto o_y = o_values.find("Y");
    if (o_values.end() == o_x || o_values.end() == o_y) {
        return std::nullopt;
    }
    return std::make_pair(std::atoi(o_x->second.c_str()), std::atoi(o_y->second.c_str()));
}

bool x11_move(GtkWindow *p_window, int i_x, int i_y) {
    const unsigned long u_window_id = x11_window_id(p_window);
    if (0 == u_window_id || !command_exists("xdotool")) {
        return false;
    }
    int i_status = -1;
    return xdotool_run({"xdotool", "windowmove", std::to_string(u_window_id),
                        std::to_string(i_x), std::to_string(i_y)},
                       nullptr, i_status)
           && 0 == i_status;
}

// Centre the window where the platform allows it.  Wayland does not let a client
// choose its position, so there the compositor places the window.
bool center_window(GtkWindow *p_window) {
    if (!command_exists("xdotool") || 0 == x11_window_id(p_window)) {
        return false;
    }
    const std::optional<GdkRectangle> o_area = work_area();
    if (!o_area.has_value()) {
        return false;
    }
    const int i_width = 0 < gtk_widget_get_width(GTK_WIDGET(p_window))
                            ? gtk_widget_get_width(GTK_WIDGET(p_window))
                            : DEFAULT_WIDTH;
    const int i_height = 0 < gtk_widget_get_height(GTK_WIDGET(p_window))
                             ? gtk_widget_get_height(GTK_WIDGET(p_window))
                             : DEFAULT_HEIGHT;
    const int i_x = o_area->x + std::max(0, (o_area->width - i_width) / 2);
    const int i_y = o_area->y + std::max(0, (o_area->height - i_height) / 2);
    return x11_move(p_window, i_x, i_y);
}

int geometry_number_to_int(double d_value) {
    if (!std::isfinite(d_value)) {
        return 0;
    }
    if (static_cast<double>(std::numeric_limits<int>::min()) >= d_value) {
        return std::numeric_limits<int>::min();
    }
    if (static_cast<double>(std::numeric_limits<int>::max()) <= d_value) {
        return std::numeric_limits<int>::max();
    }
    return static_cast<int>(d_value);
}

// Remembers the window's size, and its position where the platform allows it.
class geometry_c {
public:
    geometry_c() {
        const std::string s_directory = state_directory();
        if (s_directory.empty()) {
            return;
        }
        s_path_ = join_path(s_directory, "ui.json");
        std::string s_error;
        o_data_ = value_c::value_parse(read_text_file(s_path_), s_error);
        if (!s_error.empty() || !o_data_.value_is_object()) {
            o_data_ = value_c::value_make_object();
        }
        // Migrate the first format, which stored one size at the top level.
        const value_c *p_width = o_data_.value_member("width");
        if (nullptr != p_width && nullptr == o_data_.value_member("main")) {
            value_c o_entry = value_c::value_make_object();
            const value_c *p_height = o_data_.value_member("height");
            o_entry.value_set("width", value_c::value_make_number(p_width->value_as_number()));
            o_entry.value_set("height",
                        value_c::value_make_number(nullptr == p_height ? 0 : p_height->value_as_number()));
            value_c o_migrated = value_c::value_make_object();
            o_migrated.value_set("main", o_entry);
            o_data_ = o_migrated;
            geometry_store();
        }
    }

    value_c geometry_entry(const std::string &s_key) const {
        const value_c *p_entry = o_data_.value_member(s_key);
        return nullptr != p_entry && p_entry->value_is_object() ? *p_entry : value_c::value_make_object();
    }

    void geometry_save(const std::string &s_key, GtkWindow *p_window) {
        value_c o_entry = geometry_entry(s_key);
        const int i_width = gtk_widget_get_width(GTK_WIDGET(p_window));
        const int i_height = gtk_widget_get_height(GTK_WIDGET(p_window));
        if (MINIMUM_WIDTH <= i_width && MINIMUM_HEIGHT <= i_height) {
            o_entry.value_set("width", value_c::value_make_number(i_width));
            o_entry.value_set("height", value_c::value_make_number(i_height));
        }
        const std::optional<std::pair<int, int>> o_position = x11_position(p_window);
        if (o_position.has_value()) {
            o_entry.value_set("x", value_c::value_make_number(o_position->first));
            o_entry.value_set("y", value_c::value_make_number(o_position->second));
        }
        geometry_set_entry(s_key, o_entry);
    }

    void geometry_apply(const std::string &s_key, GtkWindow *p_window) {
        value_c o_entry = geometry_entry(s_key);
        int i_width = geometry_number_to_int(o_entry.value_number_or("width", 0));
        int i_height = geometry_number_to_int(o_entry.value_number_or("height", 0));
        if (0 >= i_width) {
            i_width = DEFAULT_WIDTH;
        }
        if (0 >= i_height) {
            i_height = DEFAULT_HEIGHT;
        }
        // The remembered size is honoured; only a corrupt value is bounded.
        i_width = std::max(MINIMUM_WIDTH, std::min(i_width, MAXIMUM_REMEMBERED_SIZE));
        i_height = std::max(MINIMUM_HEIGHT, std::min(i_height, MAXIMUM_REMEMBERED_SIZE));
        o_entry.value_set("width", value_c::value_make_number(i_width));
        o_entry.value_set("height", value_c::value_make_number(i_height));
        gtk_window_set_default_size(p_window, i_width, i_height);

        const std::optional<GdkRectangle> o_area = work_area();
        if (o_area.has_value()) {
            // Record what the platform reported, so the clamp is never a mystery.
            value_c o_screen = value_c::value_make_object();
            o_screen.value_set("x", value_c::value_make_number(o_area->x));
            o_screen.value_set("y", value_c::value_make_number(o_area->y));
            o_screen.value_set("width", value_c::value_make_number(o_area->width));
            o_screen.value_set("height", value_c::value_make_number(o_area->height));
            o_entry.value_set("screen", o_screen);
        }

        const value_c *p_x = o_entry.value_member("x");
        const value_c *p_y = o_entry.value_member("y");
        bool b_has_position = false;
        int i_x = 0;
        int i_y = 0;
        if (o_area.has_value() && nullptr != p_x && p_x->value_is_number() && nullptr != p_y
            && p_y->value_is_number()) {
            // Keep the whole window on the screen.
            i_x = std::max(o_area->x,
                           std::min(geometry_number_to_int(p_x->value_as_number()),
                                    o_area->x + o_area->width - i_width));
            i_y = std::max(o_area->y,
                           std::min(geometry_number_to_int(p_y->value_as_number()),
                                    o_area->y + o_area->height - i_height));
            o_entry.value_set("x", value_c::value_make_number(i_x));
            o_entry.value_set("y", value_c::value_make_number(i_y));
            b_has_position = true;
        }
        geometry_set_entry(s_key, o_entry);

        if (b_has_position) {
            move_request_o *p_request = new move_request_o();
            p_request->p_window = GTK_WINDOW(g_object_ref(p_window));
            p_request->i_x = i_x;
            p_request->i_y = i_y;
            g_idle_add(&geometry_move_window_idle, p_request);
        } else {
            // No usable position: behave like a dialog and ask to be centred.
            g_idle_add_full(G_PRIORITY_DEFAULT_IDLE, &geometry_centre_window_idle,
                            g_object_ref(p_window), geometry_unref_window);
        }
    }

private:
    struct move_request_o {
        GtkWindow *p_window = nullptr;
        int i_x = 0;
        int i_y = 0;
    };

    static gboolean geometry_move_window_idle(gpointer p_data) {
        move_request_o *p_request = static_cast<move_request_o *>(p_data);
        x11_move(p_request->p_window, p_request->i_x, p_request->i_y);
        g_object_unref(p_request->p_window);
        delete p_request;
        return G_SOURCE_REMOVE;
    }

    static void geometry_unref_window(gpointer p_data) {
        g_object_unref(p_data);
    }

    static gboolean geometry_centre_window_idle(gpointer p_data) {
        center_window(GTK_WINDOW(p_data));
        return G_SOURCE_REMOVE;
    }

    void geometry_set_entry(const std::string &s_key, value_c o_entry) {
        const value_c *p_current = o_data_.value_member(s_key);
        if (nullptr != p_current && p_current->value_to_text() == o_entry.value_to_text()) {
            return;
        }
        o_data_.value_set(s_key, std::move(o_entry));
        geometry_store();
    }

    void geometry_store() const {
        if (s_path_.empty()) {
            return;
        }
        write_text_file(s_path_, o_data_.value_to_text());
    }

    std::string s_path_;
    value_c o_data_ = value_c::value_make_object();
};

enum class action_e {
    run_once,
    integrate,
    inspect,
    update,
    close,
    back,
    add_alongside,
    replace_existing,
    run_now,
    cancel,
    press_escape,
    fix_window_class,
    probe_running,
    refresh_running,
    report,
};

std::string action_description(action_e e_action) {
    switch (e_action) {
        case action_e::run_once:
            return "Run this AppImage once without integrating it.";
        case action_e::integrate:
            return "Integrate this AppImage and create a desktop launcher.";
        case action_e::inspect:
            return "Show the AppImage's embedded desktop entry and details in the Discovered log.";
        case action_e::update:
            return "Check for an update and download the offered AppImage.";
        case action_e::close:
            return "Close the window.";
        case action_e::back:
            return "Return to the previous view.";
        case action_e::add_alongside:
            return "Keep the existing launchers and add this version alongside them.";
        case action_e::replace_existing:
            return "Replace the existing launcher with this version.";
        case action_e::run_now:
            return "Run the integrated AppImage now.";
        case action_e::cancel:
            return "Stop the running update check or download.";
        case action_e::press_escape:
            return "Do what the Escape key does: leave the conflict prompt, or take the guarded close.";
        case action_e::fix_window_class:
            return "Write the running application's window class as StartupWMClass.";
        case action_e::probe_running:
            return "Check which window class the running application reports (test hook).";
        case action_e::refresh_running:
            return "Reload the running state after a file path change (test hook).";
        case action_e::report:
            return "Print the current window state (test hook).";
    }
    return {};
}

std::optional<action_e> action_from_name(const std::string &s_name) {
    if ("run-once" == s_name) {
        return action_e::run_once;
    }
    if ("integrate" == s_name) {
        return action_e::integrate;
    }
    if ("inspect" == s_name) {
        return action_e::inspect;
    }
    if ("update" == s_name) {
        return action_e::update;
    }
    if ("close" == s_name) {
        return action_e::close;
    }
    if ("back" == s_name) {
        return action_e::back;
    }
    if ("add-alongside" == s_name) {
        return action_e::add_alongside;
    }
    if ("replace-existing" == s_name) {
        return action_e::replace_existing;
    }
    if ("run-now" == s_name) {
        return action_e::run_now;
    }
    if ("cancel" == s_name) {
        return action_e::cancel;
    }
    if ("press-escape" == s_name) {
        return action_e::press_escape;
    }
    if ("fix-window-class" == s_name) {
        return action_e::fix_window_class;
    }
    if ("probe-running" == s_name) {
        return action_e::probe_running;
    }
    if ("refresh-running" == s_name) {
        return action_e::refresh_running;
    }
    if ("report" == s_name) {
        return action_e::report;
    }
    return std::nullopt;
}

// What the running-application query found for this AppImage.
struct running_application_o {
    bool b_running = false;
    std::string s_class;
    std::string s_source;
    std::vector<std::pair<std::string, std::string>> o_candidates;
};

// The window: its widgets, the description it renders, and every action a button
// can take.
class activator_c {
public:
    // The three logs, in notebook order.
    enum class tab_e { status = 0, discovered = 1, actions = 2, about = 3 };

    activator_c(GtkApplication *p_application, std::string s_tool, std::string s_path)
        : p_application_(p_application), s_tool_(std::move(s_tool)), s_path_(std::move(s_path)) {
        activator_load_description();
        p_window_ = gtk_application_window_new(p_application_);
        activator_install_styles();
        gtk_window_set_title(GTK_WINDOW(p_window_), "AppImage Activator");
        accessible_set(GTK_WIDGET(p_window_), "AppImage Activator",
                       "Inspect, integrate, update, or run an AppImage.");
        activator_build_content();
        activator_watch_geometry();
        g_signal_connect(p_window_, "notify::is-active",
                         G_CALLBACK(activator_on_is_active), this);
        // Escape and Ctrl+Q take the same guarded close the Close button takes, so
        // the keyboard reaches every decision the mouse does.
        GtkEventController *p_key_controller = gtk_event_controller_key_new();
        g_signal_connect(p_key_controller, "key-pressed",
                         G_CALLBACK(activator_on_key_pressed), this);
        gtk_widget_add_controller(p_window_, p_key_controller);
        g_signal_connect(p_window_, "destroy", G_CALLBACK(activator_on_destroy), this);
        activator_show_initial_buttons();
        activator_refresh_status();
        activator_refresh_discovered();
        activator_refresh_about();
        activator_set_tab(tab_e::actions, "No action has changed the system yet.\n");
        activator_start_running_probe();
    }

    void activator_present() {
        gtk_window_present(GTK_WINDOW(p_window_));
    }

    // Test hooks: act as if a button had been clicked, and type into Name.
    void activator_perform(action_e e_action) {
        switch (e_action) {
            case action_e::run_once:
                activator_on_run_once();
                return;
            case action_e::integrate:
                activator_on_integrate();
                return;
            case action_e::inspect:
                activator_on_inspect();
                return;
            case action_e::update:
                activator_on_update();
                return;
            case action_e::close:
                activator_on_close();
                return;
            case action_e::back:
                activator_on_back();
                return;
            case action_e::add_alongside:
                activator_run_install({"--add"});
                return;
            case action_e::replace_existing:
                activator_run_install({"--replace"});
                return;
            case action_e::run_now:
                activator_on_run_now();
                return;
            case action_e::cancel:
                activator_on_cancel();
                return;
            case action_e::press_escape:
                activator_press_escape();
                return;
            case action_e::fix_window_class:
                activator_on_fix_window_class();
                return;
            case action_e::probe_running:
                activator_start_running_probe();
                return;
            case action_e::refresh_running:
                activator_refresh_after_path_change();
                activator_refresh_status();
                return;
            case action_e::report:
                // Test hook: print the live window state while work is in flight.
                activator_print_tabs(std::cout);
                std::cout.flush();
                return;
        }
    }

    // The other driven-run hook: the checkbox is offered only when firejail is present,
    // so a test ticks it the way a person would.
    void activator_set_sandbox_requested() {
        if (nullptr != p_sandbox_check_) {
            gtk_check_button_set_active(GTK_CHECK_BUTTON(p_sandbox_check_), TRUE);
        }
    }

    void activator_set_name_text(const std::string &s_text) {
        gtk_editable_set_text(GTK_EDITABLE(p_name_entry_), s_text.c_str());
    }

    // A driven run chooses one of the reported window classes, as a person would
    // choose from the list beside Fix window class.
    void activator_set_window_class_choice(const std::string &s_class) {
        if (nullptr == p_status_class_drop_) {
            return;
        }
        const auto o_found = std::find(o_status_class_choices_.begin(),
                                       o_status_class_choices_.end(), s_class);
        if (o_status_class_choices_.end() != o_found) {
            gtk_drop_down_set_selected(
                GTK_DROP_DOWN(p_status_class_drop_),
                static_cast<guint>(o_found - o_status_class_choices_.begin()));
        }
    }

    // The inspector that belongs to the tool this window drives.  Both are installed into
    // the same directory -- bin/ in a release, dataflow.out/build in a build tree -- so a
    // sibling is the only place it lives.  The window and the tool can be different
    // builds, and the inspector is the build whose version a person can act on.
    static std::string activator_inspector_program(const std::string &s_tool) {
        const fs::path o_candidate = fs::path(s_tool).parent_path() / "appimage-inspect";
        std::error_code o_error;
        if (fs::is_regular_file(o_candidate, o_error)) {
            return o_candidate.string();
        }
        return {};
    }

    // What the program is, and where it comes from.  The version is the one the inspector
    // reports when it is asked, rather than a string compiled into this window: the two
    // are separate builds, and the one a person can run is the one worth showing.
    std::string activator_inspector_version() const {
        const std::string s_inspector = activator_inspector_program(s_tool_);
        if (s_inspector.empty()) {
            return "appimage-inspect --version: not found beside " + s_tool_;
        }
        const process_result_o o_result = run_tool(s_inspector, {"--version"});
        std::string s_text = trim_spaces(o_result.out);
        if (s_text.empty()) {
            s_text = trim_spaces(o_result.err);
        }
        if (s_text.empty()) {
            return "appimage-inspect --version: no output";
        }
        // A panel row is one line, and the command ends its answer with a newline: fold any
        // run of whitespace, or the row carries a line break and everything after it -- the
        // repository link -- is pushed onto a line of its own.
        std::string s_line;
        bool b_pending_space = false;
        for (const char c_character : s_text) {
            if (' ' == c_character || '\t' == c_character || '\n' == c_character
                || '\r' == c_character) {
                b_pending_space = !s_line.empty();
                continue;
            }
            if (b_pending_space) {
                s_line += ' ';
                b_pending_space = false;
            }
            s_line += c_character;
        }
        return s_line;
    }

    static std::string activator_about_name() {
        return "AppImage Activator";
    }

    static std::string activator_about_project() {
        return "desktop-appimage-integration";
    }

    static std::string activator_about_url() {
        return "https://github.com/pbannister/desktop-appimage-integration";
    }

    // What the window holds, for a driven run: the test reads the logs rather than
    // the screen.
    void activator_print_tabs(std::ostream &o_out) const {
        // Which page is up says what the window decided to show after an action.
        o_out << "=== showing: " << activator_tab_name(static_cast<tab_e>(
                                         gtk_notebook_get_current_page(GTK_NOTEBOOK(p_notebook_))))
              << " ===\n";
        // The pages there are, in order, so a test can see a panel was added rather than
        // only that something wrote its text into the report.
        o_out << "=== tabs:";
        for (int i_page = 0; i_page < gtk_notebook_get_n_pages(GTK_NOTEBOOK(p_notebook_));
             ++i_page) {
            GtkWidget *p_page_label =
                gtk_notebook_get_tab_label(GTK_NOTEBOOK(p_notebook_),
                                           gtk_notebook_get_nth_page(GTK_NOTEBOOK(p_notebook_),
                                                                     i_page));
            const char *s_label =
                nullptr == p_page_label ? nullptr : gtk_label_get_text(GTK_LABEL(p_page_label));
            o_out << ' ' << (nullptr == s_label ? "?" : s_label);
        }
        o_out << " ===\n";
        // The row as built, with * on the suggested action.
        o_out << "=== buttons:";
        for (GtkWidget *p_child = gtk_widget_get_first_child(p_button_box_);
             nullptr != p_child; p_child = gtk_widget_get_next_sibling(p_child)) {
            const char *s_label = gtk_button_get_label(GTK_BUTTON(p_child));
            o_out << ' ' << (nullptr == s_label ? "?" : s_label)
                  << (gtk_widget_has_css_class(p_child, "suggested-action") ? "*" : "");
        }
        o_out << " ===\n";
        // Which control holds the keyboard focus, so a test can read that it
        // followed the suggested action.
        o_out << "=== focus: " << activator_focused_label() << " ===\n";
        // The progress shown while a check or download is in flight, and whether
        // it is actually visible rather than merely known.
        const bool b_progress_visible =
            nullptr != p_progress_bar_ && gtk_widget_get_visible(p_progress_bar_);
        const char *s_progress_text =
            nullptr == p_progress_bar_
                ? nullptr
                : gtk_progress_bar_get_text(GTK_PROGRESS_BAR(p_progress_bar_));
        o_out << "=== progress: "
              << (b_progress_visible
                      ? (nullptr == s_progress_text || '\0' == s_progress_text[0]
                             ? "(running)"
                             : s_progress_text)
                      : "(none)")
              << (b_progress_visible ? " shown" : " hidden") << " ===\n";
        // Whether an Inspect report is on its way, so a test can read that the
        // window stayed responsive while the tool worked.
        o_out << "=== inspect: " << (b_inspect_running_ ? "running" : "idle") << " ===\n";
        o_out << "=== status fix: "
              << (nullptr != p_status_fix_button_ && gtk_widget_get_visible(p_status_fix_button_)
                      ? "shown"
                      : "hidden")
              << " ===\n";
        o_out << "=== status class choices:";
        for (const std::string &s_choice : o_status_class_choices_) {
            o_out << ' ' << s_choice;
        }
        o_out << " selected: " << activator_selected_window_class() << " "
              << (nullptr != p_status_class_drop_
                          && gtk_widget_get_visible(p_status_class_drop_)
                      ? "shown"
                      : "hidden")
              << " ===\n";
        o_out << "=== accessible status class: "
              << accessible_state(p_status_class_drop_) << " ===\n";
        o_out << "=== running probe: " << (b_running_probe_running_ ? "running" : "idle")
              << " ===\n";
        bool b_details_ellipsized = !o_detail_value_labels_.empty();
        for (GtkWidget *p_value : o_detail_value_labels_) {
            if (PANGO_ELLIPSIZE_MIDDLE != gtk_label_get_ellipsize(GTK_LABEL(p_value))
                || 72 != gtk_label_get_max_width_chars(GTK_LABEL(p_value))) {
                b_details_ellipsized = false;
                break;
            }
        }
        o_out << "=== detail ellipsize: "
              << (b_details_ellipsized ? "middle 72" : "plain") << " ===\n";
        o_out << "=== header icon: " << p_header_icon_name_ << " ===\n";
        o_out << "=== log copy buttons: Status Discovered Actions ===\n";
        int i_max_detail_width = 0;
        for (GtkWidget *p_value : o_detail_value_labels_) {
            int i_min_width = 0;
            int i_natural_width = 0;
            gtk_widget_measure(p_value, GTK_ORIENTATION_HORIZONTAL, -1, &i_min_width,
                               &i_natural_width, nullptr, nullptr);
            i_max_detail_width = std::max(i_max_detail_width, i_natural_width);
        }
        o_out << "=== detail max width: " << i_max_detail_width << " ===\n";
        // What assistive technology gets: a stable window title and explicit
        // accessible names/descriptions and associations for the controls.
        const char *s_window_title = gtk_window_get_title(GTK_WINDOW(p_window_));
        o_out << "=== window title: "
              << (nullptr == s_window_title ? "(none)" : s_window_title) << " ===\n";
        o_out << "=== accessible window: " << accessible_state(GTK_WIDGET(p_window_))
              << " ===\n";
        o_out << "=== accessible name label: "
              << (nullptr != p_name_label_ && nullptr != p_name_entry_
                          && gtk_label_get_mnemonic_widget(GTK_LABEL(p_name_label_))
                                 == p_name_entry_
                      ? "linked"
                      : "unlinked")
              << " entry: " << accessible_state(p_name_entry_) << " ===\n";
        o_out << "=== accessible sandbox: " << accessible_state(p_sandbox_check_) << " ===\n";
        o_out << "=== accessible progress: " << accessible_state(p_progress_bar_) << " ===\n";
        o_out << "=== accessible link: " << accessible_state(p_link_) << " ===\n";
        o_out << "=== accessible about: " << accessible_state(p_about_page_) << " ===\n";
        o_out << "=== accessible logs: Status[" << accessible_state(p_status_view_)
              << "] Discovered[" << accessible_state(p_discovered_view_) << "] Actions["
              << accessible_state(p_actions_view_) << "] ===\n";
        o_out << "=== accessible buttons:";
        for (GtkWidget *p_child = gtk_widget_get_first_child(p_button_box_);
             nullptr != p_child; p_child = gtk_widget_get_next_sibling(p_child)) {
            const char *s_label = gtk_button_get_label(GTK_BUTTON(p_child));
            o_out << ' ' << (nullptr == s_label ? "?" : s_label) << '['
                  << accessible_state(p_child) << ']';
        }
        o_out << " ===\n";
        // The specification's reasons for not integrating here, so a test can read both
        // that the block is up and what it says.  It is a warning, never a gate, so the
        // buttons above it are unchanged by it.
        // Whether the offer is *shown*, not merely known: a test that read the JSON field
        // would pass while the checkbox stayed hidden, which is the whole failure mode.
        o_out << "=== sandbox offer: "
              << (activator_firejail_offered() ? "firejail" : "(none)")
              << (nullptr != p_sandbox_box_ && gtk_widget_get_visible(p_sandbox_box_)
                      ? " shown"
                      : " hidden")
              << (activator_sandbox_requested() ? " requested" : "")
              << " ===\n";
        const std::vector<std::string> o_optouts = activator_optout_sentences();
        o_out << "=== desktop integration warning: "
              << (o_optouts.empty() ? "(none)" : std::to_string(o_optouts.size()))
              << (nullptr != p_optout_box_ && gtk_widget_get_visible(p_optout_box_)
                      ? " shown"
                      : " hidden")
              << " ===\n";
        for (const std::string &s_sentence : o_optouts) {
            o_out << "  opt-out: " << s_sentence << "\n";
        }
        // The tool's own advisories, so a test can read that the window shows them
        // and what they say.  They are warnings, never gates.
        const std::vector<std::string> o_tool_warnings = activator_tool_warnings();
        o_out << "=== tool warnings: "
              << (o_tool_warnings.empty() ? std::string("(none)")
                                          : std::to_string(o_tool_warnings.size()))
              << " ===\n";
        for (const std::string &s_warning : o_tool_warnings) {
            o_out << "  warning: " << s_warning << "\n";
        }
        // The run mode the launcher will carry, so a test can read what the window
        // shows before Integrate is clicked.
        const std::string s_run_sandbox = o_data_.value_string_or("sandbox");
        o_out << "=== run mode: "
              << (s_run_sandbox.empty() || "none" == s_run_sandbox ? "direct" : s_run_sandbox)
              << (o_data_.value_boolean_or("extract_and_run", false) ? " extract-and-run"
                                                                     : " mounted")
              << " ===\n";
        // The Name field, so a test can read what an action prefilled.
        o_out << "=== name field: "
              << (gtk_widget_get_visible(p_name_box_)
                      ? gtk_editable_get_text(GTK_EDITABLE(p_name_entry_))
                      : "(hidden)")
              << " ===\n";
        o_out << "=== highlighted ===";
        if (nullptr != p_significant_tag_) {
            GtkTextIter o_iter;
            gtk_text_buffer_get_start_iter(p_discovered_buffer_, &o_iter);
            while (!gtk_text_iter_is_end(&o_iter)) {
                GtkTextIter o_line_end = o_iter;
                gtk_text_iter_forward_line(&o_line_end);
                if (gtk_text_iter_has_tag(&o_iter, p_significant_tag_)) {
                    char *s_line =
                        gtk_text_buffer_get_text(p_discovered_buffer_, &o_iter, &o_line_end, FALSE);
                    if (nullptr != s_line) {
                        std::string s_text(s_line);
                        while (!s_text.empty()
                               && ('\n' == s_text.back() || '\r' == s_text.back())) {
                            s_text.pop_back();
                        }
                        o_out << "\n" << s_text;
                        g_free(s_line);
                    }
                }
                o_iter = o_line_end;
            }
        }
        o_out << "\n=== status in bold ===";
        if (nullptr != p_notice_tag_) {
            GtkTextIter o_iter;
            gtk_text_buffer_get_start_iter(p_status_buffer_, &o_iter);
            while (!gtk_text_iter_is_end(&o_iter)) {
                GtkTextIter o_line_end = o_iter;
                gtk_text_iter_forward_line(&o_line_end);
                if (gtk_text_iter_has_tag(&o_iter, p_notice_tag_)) {
                    char *s_line = gtk_text_buffer_get_text(p_status_buffer_, &o_iter,
                                                            &o_line_end, FALSE);
                    if (nullptr != s_line) {
                        std::string s_text(s_line);
                        while (!s_text.empty() && '\n' == s_text.back()) {
                            s_text.pop_back();
                        }
                        o_out << "\n" << s_text;
                        g_free(s_line);
                    }
                }
                o_iter = o_line_end;
            }
        }
        o_out << "\n=== disabled ===";
        for (GtkWidget *p_child = gtk_widget_get_first_child(p_button_box_);
             nullptr != p_child; p_child = gtk_widget_get_next_sibling(p_child)) {
            if (!gtk_widget_get_sensitive(p_child)) {
                const char *s_label = gtk_button_get_label(GTK_BUTTON(p_child));
                o_out << ' ' << (nullptr == s_label ? "?" : s_label);
            }
        }
        o_out << "\n";
        o_out << "\n=== Status ===\n" << activator_tab_text(tab_e::status);
        o_out << "=== Discovered ===\n" << activator_tab_text(tab_e::discovered);
        o_out << "=== Actions ===\n" << activator_tab_text(tab_e::actions);
        o_out << "\n=== About ===\n" << activator_about_name() << "\n" << activator_about_project() << "\n"
              << activator_inspector_version() << "\n" << activator_about_url() << "\n\n";
        const std::vector<std::string> o_explanations = activator_explanations();
        o_out << "=== about explanations: "
              << (o_explanations.empty() ? std::string("(none)")
                                         : std::to_string(o_explanations.size()))
              << " ===\n";
        for (const std::string &s_explanation : o_explanations) {
            std::istringstream o_lines(
                wrap_prose_paragraph(s_explanation, PROSE_MEASURE_CHARS));
            std::string s_line;
            bool b_first = true;
            while (std::getline(o_lines, s_line)) {
                if (b_first) {
                    o_out << "  explanation: ";
                    b_first = false;
                } else {
                    o_out << "               ";
                }
                o_out << s_line << "\n";
            }
        }
    }

    static const char *activator_tab_name(tab_e e_tab) {
        switch (e_tab) {
            case tab_e::status:
                return "Status";
            case tab_e::discovered:
                return "Discovered";
            case tab_e::actions:
                return "Actions";
            case tab_e::about:
                return "About";
        }
        return "unknown";
    }

    // The focused control as a test can read it: a button's label, "Name" for the
    // Name field or anything inside it, or the widget's type name.
    std::string activator_focused_label() const {
        if (nullptr == p_window_) {
            return "(none)";
        }
        GtkWidget *p_focus = gtk_window_get_focus(GTK_WINDOW(p_window_));
        if (nullptr == p_focus) {
            return "(none)";
        }
        if (GTK_IS_BUTTON(p_focus)) {
            const char *s_label = gtk_button_get_label(GTK_BUTTON(p_focus));
            return nullptr == s_label ? "?" : std::string(s_label);
        }
        // Focus can sit inside the Name field: the entry may carry a text widget
        // that takes the focus, so walk up to the field itself.
        for (GtkWidget *p_ancestor = p_focus; nullptr != p_ancestor;
             p_ancestor = gtk_widget_get_parent(p_ancestor)) {
            if (p_ancestor == p_name_entry_) {
                return "Name";
            }
        }
        return G_OBJECT_TYPE_NAME(p_focus);
    }

private:
    // -- data ---------------------------------------------------------------
    void activator_load_description() {
        const process_result_o o_result = run_tool(s_tool_, {"explain", "--json", s_path_});
        std::string s_error;
        if (!trim_spaces(o_result.out).empty()) {
            o_data_ = value_c::value_parse(o_result.out, s_error);
        }
        if (!s_error.empty() || !o_data_.value_is_object()) {
            o_data_ = value_c::value_make_object();
        }
        if (o_data_.value_members().empty()) {
            // Say something useful when the tool could not describe the file.
            const std::string s_message =
                trim_spaces(o_result.err).empty() ? "cannot read this AppImage"
                                                  : trim_spaces(o_result.err);
            o_data_.value_set("path", value_c::value_make_string(s_path_));
            o_data_.value_set("name", value_c::value_make_string(fs::path(s_path_).filename().string()));
            o_data_.value_set("error", value_c::value_make_string(s_message));
            o_data_.value_set("conflicts", value_c::value_make_array());
            o_data_.value_set("valid", value_c::value_make_boolean(false));
        }
    }

    std::vector<value_c> activator_conflicts() const {
        return o_data_.value_array_or_empty("conflicts");
    }

    static bool activator_paths_match(const std::string &s_left, const std::string &s_right) {
        std::error_code o_error;
        const fs::path o_left = fs::weakly_canonical(fs::path(s_left), o_error);
        const fs::path o_left_path = o_error ? fs::path(s_left) : o_left;
        o_error.clear();
        const fs::path o_right = fs::weakly_canonical(fs::path(s_right), o_error);
        const fs::path o_right_path = o_error ? fs::path(s_right) : o_right;
        return o_left_path == o_right_path;
    }

    // The running application and the class its window reports, asked of the tool.
    bool activator_parse_running(const std::string &s_output) {
        running_application_o o_found;
        std::string s_error;
        const value_c o_parsed = value_c::value_parse(trim_spaces(s_output), s_error);
        if (!s_error.empty() || !o_parsed.value_is_array()) {
            return false;
        }
        std::vector<std::pair<std::string, std::string>> o_window_classes;
        std::vector<std::pair<std::string, std::string>> o_process_classes;
        for (const value_c &o_entry : o_parsed.value_items()) {
            if (!o_entry.value_is_object()) {
                continue;
            }
            const std::string s_appimage = o_entry.value_string_or("appimage");
            if (s_appimage.empty() || !activator_paths_match(s_appimage, s_path_)) {
                continue;
            }
            o_found.b_running = true;
            const std::string s_window_class = o_entry.value_string_or("wm_class");
            const std::string s_window_id = o_entry.value_string_or("window_id");
            const std::string s_window_instance = o_entry.value_string_or("wm_instance");
            if (!s_window_class.empty()) {
                const std::string s_source =
                    "window " + (s_window_id.empty() ? std::string("(unknown)") : s_window_id)
                    + (s_window_instance.empty() ? std::string()
                                                 : " (" + s_window_instance + "/" + s_window_class
                                                       + ")");
                o_window_classes.emplace_back(s_window_class, s_source);
                continue;
            }
            const std::string s_process = o_entry.value_string_or("process");
            if (!s_process.empty()) {
                const std::string s_executable = o_entry.value_string_or("executable");
                o_process_classes.emplace_back(
                    s_process, "program name" + (s_executable.empty() ? std::string()
                                                                     : " of " + s_executable));
            }
        }
        std::vector<std::pair<std::string, std::string>> o_candidates = o_window_classes;
        o_candidates.insert(o_candidates.end(), o_process_classes.begin(), o_process_classes.end());
        for (const std::pair<std::string, std::string> &o_candidate : o_candidates) {
            o_found.o_candidates.push_back(o_candidate);
            if (o_found.s_class.empty()) {
                o_found.s_class = o_candidate.first;
                o_found.s_source = o_candidate.second;
            }
        }
        o_running_ = std::move(o_found);
        b_running_probe_failed_ = false;
        return true;
    }

    void activator_start_running_probe() {
        if (b_running_probe_running_ || b_window_destroyed_) {
            return;
        }
        b_running_probe_running_ = true;
        u_running_probe_generation_ = u_running_generation_;
        std::string s_error;
        if (!activator_spawn_tool_process({"windows", "--json"},
                                          activator_on_running_probe_finished,
                                          p_running_process_, s_error)) {
            b_running_probe_running_ = false;
            b_running_probe_checked_ = true;
            b_running_probe_failed_ = true;
            activator_refresh_status();
            activator_refresh_about();
            return;
        }
        if (0 != u_running_probe_timeout_) {
            g_source_remove(u_running_probe_timeout_);
        }
        u_running_probe_timeout_ = g_timeout_add_seconds(
            running_probe_timeout_seconds(), activator_on_running_probe_timeout, this);
    }

    static gboolean activator_on_running_probe_timeout(gpointer p_data) {
        activator_c *p_activator = static_cast<activator_c *>(p_data);
        p_activator->u_running_probe_timeout_ = 0;
        if (!p_activator->b_running_probe_running_
            || nullptr == p_activator->p_running_process_) {
            return G_SOURCE_REMOVE;
        }
        // Invalidate the in-flight result before stopping it; the callback will see
        // the new generation and leave the failed state in place.
        ++p_activator->u_running_generation_;
        p_activator->b_running_probe_checked_ = true;
        p_activator->b_running_probe_failed_ = true;
        g_subprocess_force_exit(p_activator->p_running_process_);
        p_activator->activator_refresh_status();
        p_activator->activator_refresh_about();
        return G_SOURCE_REMOVE;
    }

    static void activator_on_running_probe_finished(GObject *p_source, GAsyncResult *p_result,
                                                    gpointer p_data) {
        activator_c *p_activator = static_cast<activator_c *>(p_data);
        if (0 != p_activator->u_running_probe_timeout_) {
            g_source_remove(p_activator->u_running_probe_timeout_);
            p_activator->u_running_probe_timeout_ = 0;
        }
        std::string s_out;
        std::string s_err;
        std::string s_finish_error;
        bool b_succeeded = false;
        const unsigned long u_generation = p_activator->u_running_probe_generation_;
        p_activator->activator_finish_process(G_SUBPROCESS(p_source), p_result,
                                              p_activator->p_running_process_, s_out, s_err,
                                              s_finish_error, &b_succeeded);
        p_activator->b_running_probe_running_ = false;
        if (u_generation == p_activator->u_running_generation_) {
            p_activator->b_running_probe_checked_ = true;
            if (s_finish_error.empty() && b_succeeded) {
                if (!p_activator->activator_parse_running(s_out)) {
                    p_activator->b_running_probe_failed_ = true;
                }
            } else {
                p_activator->b_running_probe_failed_ = true;
            }
            p_activator->activator_refresh_status();
            p_activator->activator_refresh_about();
        }
        if (p_activator->b_running_probe_restart_) {
            p_activator->b_running_probe_restart_ = false;
            p_activator->activator_start_running_probe();
        }
    }

    // What the launcher currently expects.  A launcher already installed for this
    // AppImage carries its StartupWMClass in the conflict's wm_class; otherwise the
    // plan's value is what integration would write.
    std::string activator_expected_window_class() const {
        const std::vector<value_c> o_conflicts = activator_conflicts();
        for (const value_c &o_conflict : o_conflicts) {
            if (o_conflict.value_boolean_or("upgrade", false)) {
                return o_conflict.value_string_or("wm_class");
            }
        }
        return o_data_.value_string_or("startup_wm_class");
    }

    bool activator_running_class_matches() const {
        if (!o_running_.b_running || o_running_.s_class.empty()) {
            return false;
        }
        const std::string s_expected = activator_expected_window_class();
        if (s_expected.empty()) {
            return false;
        }
        return std::any_of(o_running_.o_candidates.begin(), o_running_.o_candidates.end(),
                           [&s_expected](const std::pair<std::string, std::string> &o_candidate) {
                               return o_candidate.first == s_expected;
                           });
    }

    bool activator_fix_window_class_offered() const {
        return b_running_probe_checked_ && !b_running_probe_failed_ && o_running_.b_running
               && !o_running_.s_class.empty() && !activator_running_class_matches();
    }

    std::vector<std::string> activator_window_class_choices() const {
        std::vector<std::string> o_choices;
        for (const std::pair<std::string, std::string> &o_candidate : o_running_.o_candidates) {
            if (o_candidate.first.empty()
                || o_choices.end()
                       != std::find(o_choices.begin(), o_choices.end(), o_candidate.first)) {
                continue;
            }
            o_choices.push_back(o_candidate.first);
        }
        return o_choices;
    }

    std::string activator_selected_window_class() const {
        if (nullptr != p_status_class_drop_
            && gtk_widget_get_visible(p_status_class_drop_)) {
            const guint u_selected =
                gtk_drop_down_get_selected(GTK_DROP_DOWN(p_status_class_drop_));
            if (u_selected < o_status_class_choices_.size()) {
                return o_status_class_choices_[u_selected];
            }
        }
        return o_running_.s_class;
    }

    bool activator_fix_will_replace() const {
        if (!activator_fix_window_class_offered()) {
            return false;
        }
        for (const value_c &o_conflict : activator_conflicts()) {
            if (!o_conflict.value_boolean_or("upgrade", false)) {
                return true;
            }
        }
        return false;
    }

    std::string activator_running_status_sentence() const {
        const std::string s_expected = activator_expected_window_class();
        if (!b_running_probe_checked_) {
            return "Checking whether the application is running.";
        }
        if (b_running_probe_failed_) {
            return "Could not check whether the application is running; the last known state is "
                   "shown.";
        }
        if (!o_running_.b_running) {
            if (s_expected.empty()) {
                return "The application is not running; no window class is expected yet.";
            }
            return "The application is not running; the expected window class \"" + s_expected
                   + "\" is not present yet.";
        }
        if (o_running_.s_class.empty()) {
            return "The application is running, but no window class has been reported yet.";
        }
        if (s_expected.empty()) {
            return "The application is running and reports window class \"" + o_running_.s_class
                   + "\"; no StartupWMClass is expected yet. Use Fix window class.";
        }
        if (activator_running_class_matches()) {
            return "The application is running and the expected window class \"" + s_expected
                   + "\" is present.";
        }
        return "The application is running and reports window class \"" + o_running_.s_class
               + "\"; the expected window class \"" + s_expected
               + "\" is not present. Use Fix window class.";
    }

    std::string activator_window_status_text() const {
        std::ostringstream o_text;
        if (!b_running_probe_checked_) {
            o_text << "Application running: (checking)";
            return o_text.str();
        }
        if (b_running_probe_failed_) {
            o_text << "Running-state check: failed; showing the last known state\n";
        }
        o_text << "Application running: " << (o_running_.b_running ? "yes" : "no") << '\n';
        if (o_running_.s_class.empty()) {
            o_text << "Window class present: (none)\n";
        } else {
            bool b_first = true;
            for (const std::pair<std::string, std::string> &o_candidate : o_running_.o_candidates) {
                if (b_first) {
                    o_text << "Window class present: " << o_candidate.first;
                } else {
                    o_text << "  also present: " << o_candidate.first;
                }
                if (!o_candidate.second.empty()) {
                    o_text << "  (" << o_candidate.second << ')';
                }
                o_text << '\n';
                b_first = false;
            }
        }
        const std::string s_expected = activator_expected_window_class();
        o_text << "Expected window class: "
               << (s_expected.empty() ? "(none)" : s_expected) << '\n';
        std::string s_match = "(application not running)";
        if (o_running_.b_running) {
            if (o_running_.s_class.empty()) {
                s_match = "(no window class present)";
            } else {
                s_match = activator_running_class_matches() ? "yes" : "no";
            }
        }
        o_text << "Window class match: " << s_match;
        return o_text.str();
    }

    std::vector<std::string> activator_explanations() const {
        std::vector<std::string> o_explanations;
        for (const value_c &o_explanation : o_data_.value_array_or_empty("explanations")) {
            if (o_explanation.value_is_string()) {
                o_explanations.push_back(o_explanation.value_as_string());
            }
        }
        return o_explanations;
    }

    // The advisories the tool reported about this file: the AppDir conformance
    // findings and the like.  They are warnings, so they never gate a button.
    std::vector<std::string> activator_tool_warnings() const {
        std::vector<std::string> o_warnings;
        for (const value_c &o_warning : o_data_.value_array_or_empty("warnings")) {
            if (o_warning.value_is_string()) {
                o_warnings.push_back(o_warning.value_as_string());
            }
        }
        return o_warnings;
    }

    bool activator_is_missing() const {
        std::error_code o_error;
        return !fs::exists(s_path_, o_error);
    }

    // The tool compares the AppImage's ELF machine with this one; the window asks it
    // rather than guessing, so Run is offered only where the tool would allow it.
    bool activator_can_run_here() const {
        return o_data_.value_boolean_or("can_run", true);
    }

    std::string activator_run_problem() const {
        return o_data_.value_string_or("run_problem");
    }

    bool activator_is_complete_integration() const {
        return MODE_INTEGRATED == o_data_.value_string_or("mode");
    }

    // How this file's version compares with what is already installed.
    std::string activator_version_relation() const {
        return o_data_.value_string_or("version_relation");
    }

    bool activator_is_older() const {
        return "older" == activator_version_relation();
    }

    std::string activator_version_relation_text() const {
        const std::string s_relation = activator_version_relation();
        if ("older" == s_relation) {
            return "older than the installed version";
        }
        if ("newer" == s_relation) {
            return "newer than the installed version";
        }
        if ("same" == s_relation || "same-file" == s_relation) {
            return "the same version as the installed one";
        }
        if (!s_relation.empty() && "unknown" != s_relation) {
            return s_relation;
        }
        return "version comparison unknown";
    }

    // Close is the likely action when there is nothing to do, or when integrating
    // would put an older build in place of a newer one.
    bool activator_close_is_suggested() const {
        return activator_is_complete_integration() || activator_is_older();
    }

    std::string activator_display_name() const {
        const std::string s_name = o_data_.value_string_or("name");
        return s_name.empty() ? fs::path(s_path_).filename().string() : s_name;
    }

    // -- widgets ------------------------------------------------------------
    static void activator_install_styles() {
        GdkDisplay *p_display = gdk_display_get_default();
        if (nullptr == p_display) {
            return;
        }
        GtkCssProvider *p_provider = gtk_css_provider_new();
#if GTK_CHECK_VERSION(4, 12, 0)
        gtk_css_provider_load_from_string(p_provider, ACTIVATOR_STYLES);
#else
        gtk_css_provider_load_from_data(p_provider, ACTIVATOR_STYLES, -1);
#endif
        gtk_style_context_add_provider_for_display(
            p_display, GTK_STYLE_PROVIDER(p_provider),
            GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
        g_object_unref(p_provider);
    }

    static GtkWidget *activator_make_label(const std::string &s_text, bool b_wrap) {
        GtkWidget *p_label = gtk_label_new(nullptr);
        gtk_label_set_text(GTK_LABEL(p_label), s_text.c_str());
        gtk_label_set_xalign(GTK_LABEL(p_label), 0.0F);
        gtk_label_set_wrap(GTK_LABEL(p_label), b_wrap ? TRUE : FALSE);
        return p_label;
    }

    std::string activator_load_header_icon() {
        const std::string s_configured = o_data_.value_string_or("icon_name");
        if (!s_configured.empty()
            && std::string::npos != s_configured.find('/')) {
            std::error_code o_error;
            if (fs::is_regular_file(s_configured, o_error)) {
                gtk_image_set_from_file(GTK_IMAGE(p_header_icon_), s_configured.c_str());
                return fs::path(s_configured).filename().string();
            }
        }
        std::string s_name = "application-x-executable";
        if (!s_configured.empty()
            && std::string::npos == s_configured.find('/')) {
            GdkDisplay *p_display = gdk_display_get_default();
            GtkIconTheme *p_theme =
                nullptr == p_display ? nullptr : gtk_icon_theme_get_for_display(p_display);
            if (nullptr == p_theme || gtk_icon_theme_has_icon(p_theme, s_configured.c_str())) {
                s_name = s_configured;
            }
        }
        gtk_image_set_from_icon_name(GTK_IMAGE(p_header_icon_), s_name.c_str());
        return s_name;
    }

    void activator_build_content() {
        GtkWidget *p_box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 10);
        gtk_widget_add_css_class(p_box, "activator-root");
        gtk_widget_set_margin_top(p_box, 16);
        gtk_widget_set_margin_bottom(p_box, 16);
        gtk_widget_set_margin_start(p_box, 16);
        gtk_widget_set_margin_end(p_box, 16);

        GtkWidget *p_header = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 14);
        gtk_widget_add_css_class(p_header, "activator-header");
        p_header_icon_ = gtk_image_new();
        gtk_image_set_pixel_size(GTK_IMAGE(p_header_icon_), 64);
        gtk_widget_set_valign(p_header_icon_, GTK_ALIGN_START);
        accessible_set(p_header_icon_, "Application icon",
                       "Icon for the application this AppImage carries.");
        GtkWidget *p_header_text = gtk_box_new(GTK_ORIENTATION_VERTICAL, 4);
        gtk_widget_set_hexpand(p_header_text, TRUE);
        gtk_box_append(GTK_BOX(p_header), p_header_icon_);
        gtk_box_append(GTK_BOX(p_header), p_header_text);

        GtkWidget *p_title = gtk_label_new(nullptr);
        const std::string s_markup =
            "<span size='x-large' weight='bold'>" + escape_markup(activator_display_name()) + "</span>";
        gtk_label_set_markup(GTK_LABEL(p_title), s_markup.c_str());
        gtk_label_set_xalign(GTK_LABEL(p_title), 0.0F);
        gtk_label_set_wrap(GTK_LABEL(p_title), TRUE);
        gtk_box_append(GTK_BOX(p_header_text), p_title);

        std::string s_subtitle;
        const std::string s_version = o_data_.value_string_or("version");
        if (!s_version.empty()) {
            std::string s_source = o_data_.value_string_or("version_source");
            if (s_source.empty()) {
                s_source = "?";
            }
            s_subtitle = "Version " + s_version + "  (" + s_source + ")";
        }
        const std::string s_generic_name = o_data_.value_string_or("generic_name");
        if (!s_generic_name.empty()) {
            if (!s_subtitle.empty()) {
                s_subtitle += "\n";
            }
            s_subtitle += s_generic_name;
        }
        if (!s_subtitle.empty()) {
            GtkWidget *p_subtitle = activator_make_label(s_subtitle, true);
            gtk_widget_add_css_class(p_subtitle, "dim-label");
            gtk_box_append(GTK_BOX(p_header_text), p_subtitle);
        }

        const std::string s_comment = o_data_.value_string_or("comment");
        if (!s_comment.empty()) {
            gtk_box_append(GTK_BOX(p_header_text), activator_make_label(s_comment, true));
        }
        p_header_icon_name_ = activator_load_header_icon();
        gtk_box_append(GTK_BOX(p_box), p_header);

        gtk_box_append(GTK_BOX(p_box), gtk_separator_new(GTK_ORIENTATION_HORIZONTAL));

        // What the AppImage specification says about integrating on this machine.  It is
        // a warning and not a gate: the button that did the asking still works, and the
        // person is told what the machine and its neighbours say.  Styled the way the HIG
        // marks a warning, and it carries an icon as well as the colour, because colour
        // alone is not a message.
        p_optout_box_ = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
        gtk_widget_add_css_class(p_optout_box_, "warning");
        gtk_widget_add_css_class(p_optout_box_, "activator-warning");
        gtk_widget_set_margin_start(p_optout_box_, 6);
        gtk_widget_set_margin_end(p_optout_box_, 6);
        gtk_widget_set_margin_top(p_optout_box_, 6);
        gtk_widget_set_margin_bottom(p_optout_box_, 6);
        GtkWidget *p_optout_icon = gtk_image_new_from_icon_name("dialog-warning-symbolic");
        gtk_widget_set_valign(p_optout_icon, GTK_ALIGN_START);
        gtk_box_append(GTK_BOX(p_optout_box_), p_optout_icon);
        p_optout_label_ = activator_make_label("", true);
        gtk_label_set_wrap(GTK_LABEL(p_optout_label_), TRUE);
        gtk_label_set_xalign(GTK_LABEL(p_optout_label_), 0.0F);
        gtk_box_append(GTK_BOX(p_optout_box_), p_optout_label_);
        gtk_widget_set_visible(p_optout_box_, FALSE);
        gtk_box_append(GTK_BOX(p_box), p_optout_box_);

        p_details_container_ = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
        gtk_widget_add_css_class(p_details_container_, "activator-details");
        gtk_box_append(GTK_BOX(p_box), p_details_container_);
        activator_update_details();

        // The tool's own report, and the already-installed notice, are the Status
        // tab's business, not separate labels above the buttons.
        // The name the launcher will carry sits to the left of the buttons, and is
        // only shown when a choice is offered, because it only matters when another
        // launcher for the same application already exists.
        // The sandbox is offered only where it can be honoured: a checkbox that asked for
        // something absent would be a button that fails.  It sits with the name field,
        // which is the other thing that changes what Integrate writes.
        p_sandbox_box_ = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
        p_sandbox_check_ = gtk_check_button_new_with_label("Run in firejail");
        gtk_widget_set_tooltip_text(
            p_sandbox_check_,
            "start the application under firejail, if firejail is installed");
        accessible_set(p_sandbox_check_, "Run in firejail",
                       "Start the application under firejail, if firejail is installed.");
        gtk_box_append(GTK_BOX(p_sandbox_box_), p_sandbox_check_);
        // The details above were built before this widget existed, so their pass over the
        // offer found nothing to show.  Ask again now that there is something to show it
        // on: the tool's answer was already loaded by the time the window was built.
        activator_update_sandbox_offer();

        p_name_box_ = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
        p_name_label_ = gtk_label_new("Name:");
        p_name_entry_ = gtk_entry_new();
        gtk_editable_set_width_chars(GTK_EDITABLE(p_name_entry_), 28);
        gtk_label_set_mnemonic_widget(GTK_LABEL(p_name_label_), p_name_entry_);
        gtk_accessible_update_relation(GTK_ACCESSIBLE(p_name_entry_),
                                       GTK_ACCESSIBLE_RELATION_LABELLED_BY,
                                       GTK_ACCESSIBLE(p_name_label_), NULL, -1);
        accessible_set(p_name_entry_, "Name",
                       "Name shown in the application menu for the launcher this integration writes.");
        gtk_box_append(GTK_BOX(p_name_box_), p_name_label_);
        gtk_box_append(GTK_BOX(p_name_box_), p_name_entry_);
        gtk_widget_set_visible(p_name_box_, FALSE);

        p_button_box_ = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
        gtk_widget_set_halign(p_button_box_, GTK_ALIGN_END);

        GtkWidget *p_spacer = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
        gtk_widget_set_hexpand(p_spacer, TRUE);
        GtkWidget *p_action_row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
        gtk_box_append(GTK_BOX(p_action_row), p_sandbox_box_);
        gtk_box_append(GTK_BOX(p_action_row), p_name_box_);
        gtk_box_append(GTK_BOX(p_action_row), p_spacer);
        gtk_box_append(GTK_BOX(p_action_row), p_button_box_);
        gtk_box_append(GTK_BOX(p_box), p_action_row);

        p_progress_bar_ = gtk_progress_bar_new();
        gtk_widget_add_css_class(p_progress_bar_, "activator-progress");
        gtk_progress_bar_set_show_text(GTK_PROGRESS_BAR(p_progress_bar_), TRUE);
        accessible_set(p_progress_bar_, "Update progress", "No update is running.");
        gtk_widget_set_visible(p_progress_bar_, FALSE);
        gtk_box_append(GTK_BOX(p_box), p_progress_bar_);

        // Three tabs of plain text: what the current state is, what was discovered
        // to deduce it, and what has been done to the system.  Status is the page
        // shown when the window opens.
        p_notebook_ = gtk_notebook_new();
        gtk_widget_add_css_class(p_notebook_, "activator-tabs");
        gtk_widget_set_vexpand(p_notebook_, TRUE);
        gtk_widget_set_hexpand(p_notebook_, TRUE);
        gtk_widget_set_size_request(p_notebook_, -1, MINIMUM_HEIGHT);
        activator_add_text_page("Status", &p_status_view_, &p_status_buffer_);
        activator_add_text_page("Discovered", &p_discovered_view_, &p_discovered_buffer_);
        activator_add_text_page("Actions", &p_actions_view_, &p_actions_buffer_);
        activator_add_about_page();
        p_significant_tag_ = gtk_text_buffer_create_tag(p_discovered_buffer_, "significant",
                                                       "weight", PANGO_WEIGHT_BOLD, nullptr);
        p_notice_tag_ = gtk_text_buffer_create_tag(p_status_buffer_, "notice",
                                                   "weight", PANGO_WEIGHT_BOLD, nullptr);
        gtk_notebook_set_current_page(GTK_NOTEBOOK(p_notebook_), 0);
        gtk_box_append(GTK_BOX(p_box), p_notebook_);

        gtk_window_set_child(GTK_WINDOW(p_window_), p_box);
    }

    // The About page: what this program is, which build of it is running, and where its
    // source lives.  It is widgets rather than a log, so the link is a button that opens
    // the browser rather than text a person has to copy out.
    void activator_add_about_page() {
        GtkWidget *p_page = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
        p_about_page_ = p_page;
        accessible_set(p_page, "About AppImage Activator",
                       "Program name, project, inspector version, and source link.");
        gtk_widget_set_margin_top(p_page, 18);
        gtk_widget_set_margin_bottom(p_page, 18);
        gtk_widget_set_margin_start(p_page, 18);
        gtk_widget_set_margin_end(p_page, 18);

        GtkWidget *p_name = gtk_label_new(nullptr);
        gtk_label_set_markup(GTK_LABEL(p_name),
                             ("<span size='x-large' weight='bold'>"
                              + escape_markup(activator_about_name()) + "</span>")
                                 .c_str());
        gtk_label_set_xalign(GTK_LABEL(p_name), 0.0F);
        gtk_box_append(GTK_BOX(p_page), p_name);

        GtkWidget *p_project = activator_make_label(activator_about_project(), false);
        gtk_widget_add_css_class(p_project, "dim-label");
        gtk_box_append(GTK_BOX(p_page), p_project);

        gtk_box_append(GTK_BOX(p_page), activator_make_label(activator_inspector_version(), false));

        p_link_ = gtk_link_button_new_with_label(activator_about_url().c_str(), activator_about_url().c_str());
        gtk_widget_set_halign(p_link_, GTK_ALIGN_START);
        gtk_widget_set_margin_top(p_link_, 6);
        accessible_set(p_link_, "Project website",
                       "Open the desktop-appimage-integration repository on GitHub.");
        gtk_box_append(GTK_BOX(p_page), p_link_);

        p_about_explanations_box_ = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
        gtk_box_append(GTK_BOX(p_page), p_about_explanations_box_);

        GtkWidget *p_scroller = gtk_scrolled_window_new();
        gtk_widget_set_vexpand(p_scroller, TRUE);
        gtk_widget_set_hexpand(p_scroller, TRUE);
        gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(p_scroller), p_page);

        GtkWidget *p_tab_label = gtk_label_new("About");
        gtk_accessible_update_relation(GTK_ACCESSIBLE(p_page),
                                       GTK_ACCESSIBLE_RELATION_LABELLED_BY,
                                       GTK_ACCESSIBLE(p_tab_label), NULL, -1);
        gtk_notebook_append_page(GTK_NOTEBOOK(p_notebook_), p_scroller, p_tab_label);
    }

    void activator_add_text_page(const char *s_title, GtkWidget **p_view, GtkTextBuffer **p_buffer) {
        GtkWidget *p_page = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
        GtkWidget *p_scroller = gtk_scrolled_window_new();
        gtk_widget_set_vexpand(p_scroller, TRUE);
        gtk_widget_set_hexpand(p_scroller, TRUE);
        *p_view = gtk_text_view_new();
        gtk_text_view_set_editable(GTK_TEXT_VIEW(*p_view), FALSE);
        gtk_text_view_set_monospace(GTK_TEXT_VIEW(*p_view), TRUE);
        gtk_text_view_set_wrap_mode(GTK_TEXT_VIEW(*p_view), GTK_WRAP_WORD_CHAR);
        gtk_text_view_set_top_margin(GTK_TEXT_VIEW(*p_view), 6);
        gtk_text_view_set_left_margin(GTK_TEXT_VIEW(*p_view), 6);
        gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(p_scroller), *p_view);
        gtk_box_append(GTK_BOX(p_page), p_scroller);
        GtkWidget *p_copy_footer = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
        GtkWidget *p_copy_button = gtk_button_new_with_label("Copy log");
        gtk_widget_add_css_class(p_copy_button, "copy-button");
        gtk_widget_set_halign(p_copy_button, GTK_ALIGN_END);
        gtk_widget_set_tooltip_text(p_copy_button, "Copy this log to the clipboard.");
        accessible_set(p_copy_button, std::string("Copy ") + s_title + " log",
                       std::string("Copy the ") + s_title + " log to the clipboard.");
        g_signal_connect(p_copy_button, "clicked", G_CALLBACK(activator_on_copy_log), *p_view);
        gtk_box_append(GTK_BOX(p_copy_footer), p_copy_button);
        gtk_box_append(GTK_BOX(p_page), p_copy_footer);
        *p_buffer = gtk_text_view_get_buffer(GTK_TEXT_VIEW(*p_view));
        const std::string s_name = s_title;
        std::string s_description = "Log written by the activator.";
        if ("Status" == s_name) {
            s_description = "Current state of this AppImage, update progress, and results.";
            p_status_fix_box_ = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
            gtk_widget_set_halign(p_status_fix_box_, GTK_ALIGN_START);
            gtk_widget_set_margin_start(p_status_fix_box_, 6);
            gtk_widget_set_margin_bottom(p_status_fix_box_, 6);
            p_status_class_model_ = gtk_string_list_new(nullptr);
            p_status_class_drop_ =
                gtk_drop_down_new(G_LIST_MODEL(p_status_class_model_), nullptr);
            accessible_set(p_status_class_drop_, "Window class",
                           "Choose the reported window class to write as StartupWMClass.");
            gtk_box_append(GTK_BOX(p_status_fix_box_), p_status_class_drop_);
            p_status_fix_button_ = gtk_button_new_with_label("Fix window class");
            accessible_set(p_status_fix_button_, "Fix window class",
                           action_description(action_e::fix_window_class));
            g_signal_connect(p_status_fix_button_, "clicked",
                             G_CALLBACK(activator_on_status_fix_clicked), this);
            gtk_box_append(GTK_BOX(p_status_fix_box_), p_status_fix_button_);
            gtk_widget_set_visible(p_status_fix_box_, FALSE);
            gtk_widget_set_visible(p_status_class_drop_, FALSE);
            gtk_widget_set_visible(p_status_fix_button_, FALSE);
            gtk_box_append(GTK_BOX(p_page), p_status_fix_box_);
        } else if ("Discovered" == s_name) {
            s_description = "Facts read from this AppImage and the existing integrations.";
        } else if ("Actions" == s_name) {
            s_description = "Commands that changed the system and their output.";
        }
        GtkWidget *p_tab_label = gtk_label_new(s_title);
        accessible_set(*p_view, s_name + " log", s_description);
        gtk_accessible_update_relation(GTK_ACCESSIBLE(*p_view),
                                       GTK_ACCESSIBLE_RELATION_LABELLED_BY,
                                       GTK_ACCESSIBLE(p_tab_label), NULL, -1);
        gtk_notebook_append_page(GTK_NOTEBOOK(p_notebook_), p_page, p_tab_label);
    }

    void activator_clear_container(GtkWidget *p_container) {
        if (nullptr != p_container) {
            GtkWidget *p_child = gtk_widget_get_first_child(p_container);
            while (nullptr != p_child) {
                GtkWidget *p_following = gtk_widget_get_next_sibling(p_child);
                gtk_box_remove(GTK_BOX(p_container), p_child);
                p_child = p_following;
            }
        }
        if (p_container == p_details_container_) {
            o_detail_value_labels_.clear();
        }
    }

    std::vector<std::pair<std::string, std::string>> activator_detail_rows() const {
        std::vector<std::pair<std::string, std::string>> o_rows;
        o_rows.emplace_back("File", s_path_);
        o_rows.emplace_back("Size", human_size(o_data_.value_number_or("file_size", 0)));
        if (!activator_can_run_here()) {
            o_rows.emplace_back("Integrate/Run", activator_run_problem().empty()
                                                    ? "disabled: this AppImage cannot run on this machine"
                                                    : "disabled: " + activator_run_problem());
        }
        const std::string s_installed_version = o_data_.value_string_or("installed_version");
        const std::string s_relation = activator_version_relation();
        if (!s_installed_version.empty()) {
            std::string s_value = s_installed_version;
            if (!s_relation.empty() && "unknown" != s_relation) {
                s_value += "  (this file is " + s_relation + ")";
            }
            o_rows.emplace_back("Installed version", s_value);
        }
        // What Integrate would do with this file, in the tool's own words.
        const std::string s_mode = o_data_.value_string_or("mode");
        if (!s_mode.empty()) {
            o_rows.emplace_back("Integrate will", s_mode);
        }
        const std::string s_desktop_id = o_data_.value_string_or("desktop_id");
        if (!s_desktop_id.empty()) {
            o_rows.emplace_back("Will install as", s_desktop_id);
        }
        if (activator_is_missing()) {
            o_rows.emplace_back("Note", "this file is no longer at that path");
        }
        return o_rows;
    }

    // What the AppImage specification says about integrating on this machine, as
    // sentences.  Empty when nothing holds, which is the usual case.
    std::vector<std::string> activator_optout_sentences() const {
        std::vector<std::string> o_sentences;
        for (const value_c &o_item : o_data_.value_array_or_empty("desktop_integration_optout")) {
            const std::string s_consequence = o_item.value_string_or("consequence");
            const std::string s_condition = o_item.value_string_or("condition");
            if (s_consequence.empty() && s_condition.empty()) {
                continue;
            }
            o_sentences.push_back(s_condition.empty()
                                      ? s_consequence
                                      : s_consequence + " (" + s_condition + ")");
        }
        return o_sentences;
    }

    // The warning above the details: shown only when there is something to say, and it
    // never disables a button.  The person asked; the specification is a comment.
    void activator_update_optout_warning() {
        if (nullptr == p_optout_box_ || nullptr == p_optout_label_) {
            return;
        }
        const std::vector<std::string> o_sentences = activator_optout_sentences();
        if (o_sentences.empty()) {
            gtk_widget_set_visible(p_optout_box_, FALSE);
            return;
        }
        std::string s_text = "The AppImage specification gives a reason not to integrate "
                             "on this machine. Integrating anyway is your call.";
        for (const std::string &s_sentence : o_sentences) {
            s_text += "\n\u2022 " + s_sentence;
        }
        gtk_label_set_text(GTK_LABEL(p_optout_label_), s_text.c_str());
        gtk_widget_set_visible(p_optout_box_, TRUE);
    }

    // Whether the tool said firejail is installed.  It is the tool's answer, not the
    // window's guess, so the offer and the install agree.
    bool activator_firejail_offered() const {
        const value_c *p_available = o_data_.value_member("firejail_available");
        return nullptr != p_available && p_available->value_is_boolean() && p_available->value_as_boolean();
    }

    void activator_update_sandbox_offer() {
        if (nullptr == p_sandbox_box_) {
            return;
        }
        gtk_widget_set_visible(p_sandbox_box_, activator_firejail_offered() ? TRUE : FALSE);
    }

    void activator_update_details() {
        activator_clear_container(p_details_container_);
        activator_update_optout_warning();
        activator_update_sandbox_offer();
        GtkWidget *p_grid = gtk_grid_new();        gtk_grid_set_column_spacing(GTK_GRID(p_grid), 12);
        gtk_grid_set_row_spacing(GTK_GRID(p_grid), 4);
        int i_row = 0;
        for (const std::pair<std::string, std::string> &o_row : activator_detail_rows()) {
            GtkWidget *p_key = activator_make_label(o_row.first, false);
            gtk_widget_add_css_class(p_key, "dim-label");
            GtkWidget *p_value = activator_make_label(o_row.second, false);
            gtk_label_set_selectable(GTK_LABEL(p_value), TRUE);
            gtk_label_set_ellipsize(GTK_LABEL(p_value), PANGO_ELLIPSIZE_MIDDLE);
            gtk_label_set_max_width_chars(GTK_LABEL(p_value), 72);
            gtk_widget_set_hexpand(p_value, TRUE);
            gtk_widget_set_tooltip_text(p_value, o_row.second.c_str());
            o_detail_value_labels_.push_back(p_value);
            gtk_grid_attach(GTK_GRID(p_grid), p_key, 0, i_row, 1, 1);
            gtk_grid_attach(GTK_GRID(p_grid), p_value, 1, i_row, 1, 1);
            i_row++;
        }
        gtk_box_append(GTK_BOX(p_details_container_), p_grid);
    }

    // One button: its label, what it does, and whether it is the suggested action.
    // The buttons are ordered by how likely the owner is to use them, and the GNOME
    // HIG's suggested-action style marks the next step in the process; it allows
    // only one per view.
    struct button_spec_o {
        std::string s_label;
        action_e e_action;
        bool b_suggested = false;
        bool b_sensitive = true;
    };

    void activator_set_buttons(const std::vector<button_spec_o> &o_specs) {
        activator_clear_container(p_button_box_);
        for (const button_spec_o &o_spec : o_specs) {
            GtkWidget *p_button = gtk_button_new_with_label(o_spec.s_label.c_str());
            accessible_set(p_button, o_spec.s_label, action_description(o_spec.e_action));
            g_signal_connect(p_button, "clicked", G_CALLBACK(activator_on_button_clicked), this);
            g_object_set_data(G_OBJECT(p_button), "activator-action",
                              GINT_TO_POINTER(static_cast<int>(o_spec.e_action)));
            if (o_spec.b_suggested) {
                gtk_widget_add_css_class(p_button, "suggested-action");
            }
            gtk_widget_set_sensitive(p_button, o_spec.b_sensitive ? TRUE : FALSE);
            gtk_box_append(GTK_BOX(p_button_box_), p_button);
        }
        // Keyboard focus follows the suggested action, so Enter or Space takes the
        // next step without a mouse; with nothing suggested it goes to the first
        // enabled button, the one action that is left.
        for (GtkWidget *p_child = gtk_widget_get_first_child(p_button_box_);
             nullptr != p_child; p_child = gtk_widget_get_next_sibling(p_child)) {
            if (gtk_widget_has_css_class(p_child, "suggested-action")) {
                gtk_widget_grab_focus(p_child);
                return;
            }
        }
        for (GtkWidget *p_child = gtk_widget_get_first_child(p_button_box_);
             nullptr != p_child; p_child = gtk_widget_get_next_sibling(p_child)) {
            if (gtk_widget_get_sensitive(p_child)) {
                gtk_widget_grab_focus(p_child);
                return;
            }
        }
    }

    static void activator_on_button_clicked(GtkButton *p_button, gpointer p_data) {
        activator_c *p_activator = static_cast<activator_c *>(p_data);
        const int i_action =
            GPOINTER_TO_INT(g_object_get_data(G_OBJECT(p_button), "activator-action"));
        p_activator->activator_perform(static_cast<action_e>(i_action));
    }

    // Whether this AppImage says where its updates come from.  Without that the window
    // has no Update button and the launcher's context menu has no Update item.
    bool activator_update_is_offered() const {
        return o_data_.value_boolean_or("update_usable", false);
    }

    void activator_show_initial_buttons() {
        if (b_update_running_) {
            // While work is in flight the one action that makes sense is Cancel;
            // Close is disabled as well as guarded by close-request.
            activator_set_buttons({{"Cancel", action_e::cancel, false, true},
                                   {"Close", action_e::close, false, false}});
            return;
        }
        const bool b_can_run = activator_can_run_here();
        const bool b_close = activator_close_is_suggested() || !b_can_run;
        std::vector<button_spec_o> o_specs = {{"Integrate", action_e::integrate,
                                               !b_close && b_can_run, b_can_run},
                                              {"Run once", action_e::run_once, false,
                                               b_can_run},
                                              {"Inspect", action_e::inspect, false}};
        if (activator_update_is_offered()) {
            o_specs.push_back({b_update_retry_ ? "Retry" : "Update", action_e::update, false,
                               !activator_is_missing() && !b_update_disabled_});
        }
        o_specs.push_back({"Close", action_e::close, b_close});
        activator_set_buttons(o_specs);
    }

    // -- the three logs -----------------------------------------------------
    GtkTextBuffer *activator_buffer_for(tab_e e_tab) const {
        switch (e_tab) {
            case tab_e::status:
                return p_status_buffer_;
            case tab_e::discovered:
                return p_discovered_buffer_;
            case tab_e::actions:
                return p_actions_buffer_;
            case tab_e::about:
                // The About page holds widgets rather than a log.
                return nullptr;
        }
        return nullptr;
    }

    GtkWidget *activator_view_for(tab_e e_tab) const {
        switch (e_tab) {
            case tab_e::status:
                return p_status_view_;
            case tab_e::discovered:
                return p_discovered_view_;
            case tab_e::actions:
                return p_actions_view_;
            case tab_e::about:
                // The About page holds widgets rather than a log.
                return nullptr;
        }
        return nullptr;
    }

    std::string activator_tab_text(tab_e e_tab) const {
        GtkTextBuffer *p_buffer = activator_buffer_for(e_tab);
        if (nullptr == p_buffer) {
            return {};
        }
        GtkTextIter o_start;
        GtkTextIter o_end;
        gtk_text_buffer_get_bounds(p_buffer, &o_start, &o_end);
        char *s_text = gtk_text_buffer_get_text(p_buffer, &o_start, &o_end, FALSE);
        const std::string s_result = nullptr == s_text ? std::string() : std::string(s_text);
        g_free(s_text);
        return s_result;
    }

    void activator_set_tab(tab_e e_tab, const std::string &s_text) {
        GtkTextBuffer *p_buffer = activator_buffer_for(e_tab);
        if (nullptr == p_buffer) {
            return;
        }
        gtk_text_buffer_set_text(p_buffer, s_text.c_str(), -1);
        activator_highlight_significant_lines(e_tab);
    }

    // Emphasise the lines that carry the two fields the owner acts on.  Replacing or
    // appending text drops the previous tag applications, so this runs again after
    // every change rather than being applied once.
    void activator_highlight_significant_lines(tab_e e_tab) {
        if (tab_e::status == e_tab) {
            activator_highlight_status_notice();
            return;
        }
        if (tab_e::discovered != e_tab || nullptr == p_significant_tag_) {
            return;
        }
        GtkTextBuffer *p_buffer = p_discovered_buffer_;
        GtkTextIter o_iter;
        gtk_text_buffer_get_start_iter(p_buffer, &o_iter);
        while (!gtk_text_iter_is_end(&o_iter)) {
            GtkTextIter o_line_end = o_iter;
            gtk_text_iter_forward_line(&o_line_end);
            char *s_line = gtk_text_buffer_get_text(p_buffer, &o_iter, &o_line_end, FALSE);
            const bool b_significant =
                nullptr != s_line && is_significant_line(std::string(s_line));
            g_free(s_line);
            if (b_significant) {
                gtk_text_buffer_apply_tag(p_buffer, p_significant_tag_, &o_iter, &o_line_end);
            }
            o_iter = o_line_end;
        }
    }

    // Emphasise the one line an Update click produced, so the answer stands out.
    void activator_highlight_status_notice() {
        if (nullptr == p_status_buffer_ || nullptr == p_notice_tag_
            || s_status_notice_line_.empty()) {
            return;
        }
        GtkTextIter o_iter;
        gtk_text_buffer_get_start_iter(p_status_buffer_, &o_iter);
        while (!gtk_text_iter_is_end(&o_iter)) {
            GtkTextIter o_line_end = o_iter;
            gtk_text_iter_forward_line(&o_line_end);
            char *s_line = gtk_text_buffer_get_text(p_status_buffer_, &o_iter, &o_line_end, FALSE);
            const bool b_match =
                nullptr != s_line && 0 == std::string(s_line).rfind(s_status_notice_line_, 0);
            g_free(s_line);
            if (b_match) {
                gtk_text_buffer_apply_tag(p_status_buffer_, p_notice_tag_, &o_iter, &o_line_end);
                return;
            }
            o_iter = o_line_end;
        }
    }

    void activator_append_tab(tab_e e_tab, const std::string &s_text) {
        GtkTextBuffer *p_buffer = activator_buffer_for(e_tab);
        GtkWidget *p_view = activator_view_for(e_tab);
        if (nullptr == p_buffer) {
            return;
        }
        GtkTextIter o_end;
        gtk_text_buffer_get_end_iter(p_buffer, &o_end);
        gtk_text_buffer_insert(p_buffer, &o_end, s_text.c_str(), -1);
        activator_highlight_significant_lines(e_tab);
        if (nullptr != p_view) {
            // Keep the newest line in view.
            gtk_text_buffer_get_end_iter(p_buffer, &o_end);
            gtk_text_view_scroll_to_iter(GTK_TEXT_VIEW(p_view), &o_end, 0.0, FALSE, 0.0, 1.0);
        }
    }

    static void activator_on_copy_log(GtkButton *p_button, gpointer p_data) {
        static_cast<void>(p_button);
        GtkWidget *p_view = GTK_WIDGET(p_data);
        if (nullptr == p_view) {
            return;
        }
        GtkTextBuffer *p_buffer = gtk_text_view_get_buffer(GTK_TEXT_VIEW(p_view));
        GtkTextIter o_start;
        GtkTextIter o_end;
        gtk_text_buffer_get_bounds(p_buffer, &o_start, &o_end);
        char *s_text = gtk_text_buffer_get_text(p_buffer, &o_start, &o_end, FALSE);
        GdkDisplay *p_display = gtk_widget_get_display(p_view);
        if (nullptr != p_display) {
            gdk_clipboard_set_text(gdk_display_get_clipboard(p_display),
                                   nullptr == s_text ? "" : s_text);
        }
        g_free(s_text);
    }

    void activator_show_tab(tab_e e_tab) {
        gtk_notebook_set_current_page(GTK_NOTEBOOK(p_notebook_), static_cast<int>(e_tab));
    }

    void activator_show_name_field(bool b_with_version) {
        std::string s_name = activator_display_name();
        const std::string s_version = o_data_.value_string_or("version");
        // A version in the name is what tells two launchers for one application
        // apart, so it is added whenever the new launcher must live alongside one.
        if (b_with_version && !s_version.empty()
            && std::string::npos == s_name.find(s_version)) {
            s_name += " " + s_version;
        }
        gtk_editable_set_text(GTK_EDITABLE(p_name_entry_), s_name.c_str());
        gtk_widget_set_visible(p_name_box_, TRUE);
    }

    void activator_hide_name_field() {
        gtk_widget_set_visible(p_name_box_, FALSE);
    }

    // The checkbox is offered only when firejail is present, so a driven run sets it the
    // way it sets the name: the window decides whether the offer exists at all.
    bool activator_sandbox_requested() const {
        return nullptr != p_sandbox_check_
               && gtk_check_button_get_active(GTK_CHECK_BUTTON(p_sandbox_check_));
    }

    std::string activator_typed_name() const {
        if (!gtk_widget_get_visible(p_name_box_)) {
            return {};
        }
        return trim_spaces(gtk_editable_get_text(GTK_EDITABLE(p_name_entry_)));
    }

    // -- geometry -----------------------------------------------------------
    void activator_watch_geometry() {
        o_geometry_.geometry_apply("main", GTK_WINDOW(p_window_));
        for (const char *s_parameter :
             {"notify::default-width", "notify::default-height", "notify::maximized"}) {
            g_signal_connect(p_window_, s_parameter, G_CALLBACK(activator_on_geometry_changed), this);
        }
        g_signal_connect(p_window_, "close-request", G_CALLBACK(activator_on_close_request), this);
        u_autosave_timer_ = g_timeout_add_seconds(AUTOSAVE_SECONDS, &activator_on_autosave, this);
    }

    static void activator_on_geometry_changed(GObject *p_object, GParamSpec *p_spec, gpointer p_data) {
        static_cast<void>(p_object);
        static_cast<void>(p_spec);
        activator_c *p_activator = static_cast<activator_c *>(p_data);
        if (p_activator->b_window_destroyed_ || nullptr == p_activator->p_window_) {
            return;
        }
        p_activator->o_geometry_.geometry_save("main", GTK_WINDOW(p_activator->p_window_));
    }

    static gboolean activator_on_close_request(GtkWindow *p_window, gpointer p_data) {
        activator_c *p_activator = static_cast<activator_c *>(p_data);
        p_activator->o_geometry_.geometry_save("main", p_window);
        if (p_activator->b_update_running_) {
            p_activator->s_status_note_ =
                "An update is still running. Cancel it before closing the window.";
            p_activator->activator_refresh_status();
            p_activator->activator_show_tab(tab_e::status);
            return TRUE;
        }
        return FALSE;
    }

    static gboolean activator_on_autosave(gpointer p_data) {
        activator_c *p_activator = static_cast<activator_c *>(p_data);
        p_activator->o_geometry_.geometry_save("main", GTK_WINDOW(p_activator->p_window_));
        return G_SOURCE_CONTINUE;
    }

    // -- the logs -----------------------------------------------------------
    static std::string activator_timestamp_now() {
        const std::time_t i_now = std::time(nullptr);
        std::tm o_local{};
        localtime_r(&i_now, &o_local);
        char s_buffer[32];
        std::strftime(s_buffer, sizeof(s_buffer), "%H:%M:%S", &o_local);
        return s_buffer;
    }

    // What the current state is, in the tool's own words where it has them.
    std::string activator_compose_status() const {
        std::ostringstream o_text;
        if (!s_update_notice_.empty()) {
            o_text << s_update_notice_ << "\n\n";
        }
        if (!s_update_detail_.empty()) {
            o_text << s_update_detail_ << "\n\n";
        }
        if (!s_status_note_.empty()) {
            o_text << s_status_note_ << "\n\n";
        }
        o_text << activator_status_summary() << '\n';
        const std::string s_mode = o_data_.value_string_or("mode");
        const std::string s_desktop_id = o_data_.value_string_or("desktop_id");
        o_text << "State:     " << (s_mode.empty() ? "unknown" : s_mode) << '\n';
        o_text << "Launcher:  " << (s_desktop_id.empty() ? "(none yet)" : s_desktop_id) << '\n';
        o_text << "File:      " << s_path_ << (activator_is_missing() ? "  [MISSING]" : "") << '\n';
        // What the launcher will carry: the sandbox and the extract-and-run mode
        // decide how the application starts, so they are stated before Integrate
        // is clicked, not after.
        const std::string s_run_sandbox = o_data_.value_string_or("sandbox");
        if (!s_run_sandbox.empty() && "none" != s_run_sandbox) {
            o_text << "The launcher will run the AppImage under " << s_run_sandbox << ".\n";
        }
        if (o_data_.value_boolean_or("extract_and_run", false)) {
            o_text << "The launcher will extract and run (APPIMAGE_EXTRACT_AND_RUN=1).\n";
        }
        if (!activator_can_run_here()) {
            o_text << "\nIntegrate and Run are unavailable: "
                   << (activator_run_problem().empty() ? "this AppImage cannot run on this machine"
                                             : activator_run_problem())
                   << '\n';
        }

        const std::string s_installed_version = o_data_.value_string_or("installed_version");
        const std::string s_relation = activator_version_relation();
        if (!s_installed_version.empty() && ("older" == s_relation || "newer" == s_relation)) {
            o_text << "\nThis AppImage is " << s_relation << " than the installed version.\n"
                   << "  this file:  "
                   << (o_data_.value_string_or("version").empty() ? "(unknown)"
                                                           : o_data_.value_string_or("version"))
                   << '\n'
                   << "  installed:  " << s_installed_version << '\n';
            if ("older" == s_relation) {
                o_text << "Close is suggested: the installed version is newer.\n";
            }
        }

        // A payload that does not match its recorded digest is a refusal, not a note.
        if (o_data_.value_boolean_or("signature_mismatch", false)) {
            o_text << "\nThe payload does not match the digest recorded in .sha256_sig.\n"
                   << "  stored:   "
                   << o_data_.value_string_or("signature_stored", "(unknown)") << '\n'
                   << "  computed: "
                   << o_data_.value_string_or("signature_computed", "(unknown)") << '\n'
                   << "Integrate is refused unless --ignore-signature is given.\n";
        }

        const std::vector<value_c> o_conflicts = activator_conflicts();
        if (MODE_INTEGRATED == s_mode) {
            // Nothing is wrong and nothing is left to do; do not offer to replace
            // what is already correct.
            o_text << "\nThis AppImage is properly integrated.\n"
                      "Nothing more to do: the launcher and its record already match it.\n";
        } else if (!o_conflicts.empty()) {
            o_text << "\nThis application is already installed.\n"
                      "Integrate will show details, then offer to replace or add alongside.\n";
        }
        // Whatever the tool reported about this file, in its own words: the state it
        // could not reach, or why it stopped.
        const std::string s_error = o_data_.value_string_or("error");
        if (!s_error.empty()) {
            o_text << "\n" << s_error << '\n';
        }
        // The tool's advisories about this file, in its own words: the conformance
        // findings and the like.  They warn; they never gate a button.
        const std::vector<std::string> o_tool_warnings = activator_tool_warnings();
        if (!o_tool_warnings.empty()) {
            o_text << "\nWarnings from the tool:\n";
            for (const std::string &s_warning : o_tool_warnings) {
                o_text << "  " << s_warning << '\n';
            }
        }
        if (!o_conflicts.empty()) {
            if (b_prompt_active_) {
                o_text << '\n';
                bool b_all_upgrade = true;
                bool b_any_repair = false;
                for (std::size_t i_index = 0; i_index < o_conflicts.size(); i_index++) {
                    o_text << describe_conflict(static_cast<int>(i_index) + 1, o_conflicts[i_index])
                           << '\n';
                    if (!o_conflicts[i_index].value_boolean_or("upgrade", false)) {
                        b_all_upgrade = false;
                    }
                    if (o_conflicts[i_index].value_boolean_or("repair", false)) {
                        b_any_repair = true;
                    }
                }
                const std::string s_version = o_data_.value_string_or("version");
                if (!s_version.empty()) {
                    o_text << "This AppImage is version " << s_version << ".\n\n";
                }
                if (b_suggest_add_alongside_) {
                    o_text << "Add alongside is suggested";
                    if (o_conflicts.size() > 1) {
                        o_text << ": " << o_conflicts.size() << " launchers already exist";
                    } else {
                        o_text << ": this AppImage is older than the installed version";
                    }
                    o_text << ".\n";
                }
                if (b_all_upgrade) {
                    if (b_any_repair) {
                        o_text << "Replace existing repairs that launcher: the AppImage is not "
                                  "where the launcher expects it, so its Exec and TryExec are "
                                  "rewritten.\n";
                    } else if (MODE_INTEGRATED == s_mode) {
                        o_text << "Replace existing rewrites that launcher and its record in "
                                  "place; nothing is missing.\n";
                    } else {
                        o_text << "Replace existing updates that launcher in place.\n";
                    }
                    o_text << "Add alongside keeps it and installs this version under a new "
                              "identifier.\n";
                } else {
                    o_text << "Replace existing backs those launchers up and installs this "
                              "version in their place.\n";
                    o_text << "Add alongside keeps them and installs this version under a new "
                              "identifier.\n";
                }
            }
        }
        const std::string s_installed = o_data_.value_string_or("installed");
        if (!s_installed.empty() && s_installed != s_path_) {
            o_text << "\nThe managed copy lives at:\n  " << s_installed << '\n';
        }
        o_text << '\n' << activator_running_status_sentence() << '\n';
        o_text << activator_window_status_text() << '\n';
        return o_text.str();
    }

    // The plain-language summary at the top of Status: what the window is about to
    // do, what the AppImage supplies, and whether the window class can be checked.
    std::string activator_status_summary() const {
        std::ostringstream o_text;
        const std::string s_name = activator_display_name();
        const std::string s_mode = o_data_.value_string_or("mode");
        const std::string s_kind = o_data_.value_string_or("mode_kind");
        const std::vector<value_c> o_conflicts = activator_conflicts();
        const std::string s_installed = o_data_.value_string_or("installed_version");
        const std::string s_this = o_data_.value_string_or("version");
        const std::string s_relation = activator_version_relation();
        const bool b_same_version = "same" == s_relation || "same-file" == s_relation;
        if (activator_is_missing()) {
            o_text << "* " << s_name << " is no longer at this path.\n";
        } else if (b_prompt_active_ && !o_conflicts.empty()) {
            if (s_installed.empty()) {
                o_text << "* " << s_name << " is already installed here.\n";
            } else if (b_same_version) {
                o_text << "* This version of " << s_name << " is already installed here.\n"
                       << "   * Installed version: " << s_installed << '\n'
                       << "   * This file:         "
                       << (s_this.empty() ? "(unknown)" : s_this) << "  ("
                       << activator_version_relation_text() << ")\n";
            } else {
                o_text << "* Another version of " << s_name << " is already installed here.\n"
                       << "   * Installed version: " << s_installed << '\n'
                       << "   * This file:         "
                       << (s_this.empty() ? "(unknown)" : s_this) << "  ("
                       << activator_version_relation_text() << ")\n";
            }
            o_text << "   * Choose \"Replace existing\" to replace the existing launcher, or "
                      "\"Add alongside\" to keep it and install this version separately.\n";
        } else if (MODE_INTEGRATED == s_mode || "integrated" == s_kind) {
            o_text << "* " << s_name << " is properly installed and integrated here.\n"
                   << "   * Nothing more to do.\n";
        } else if ("conflict" == s_kind
                   || (s_kind.empty()
                       && "another launcher already represents this application" == s_mode)) {
            if (s_installed.empty()) {
                o_text << "* Another launcher already represents " << s_name << " here.\n"
                       << "   * Select \"Integrate\" to replace that launcher with this file, "
                          "or install this version alongside it.\n";
            } else if (b_same_version) {
                o_text << "* This version of " << s_name << " is already installed here.\n"
                       << "   * Installed version: " << s_installed << '\n'
                       << "   * This file:         "
                       << (s_this.empty() ? "(unknown)" : s_this) << "  ("
                       << activator_version_relation_text() << ")\n"
                       << "   * Select \"Integrate\" to reinstall this version over the existing "
                          "launcher, or install it alongside with another name.\n";
            } else {
                o_text << "* Another version of " << s_name << " is already installed here.\n"
                       << "   * Installed version: " << s_installed << '\n'
                       << "   * This file:         "
                       << (s_this.empty() ? "(unknown)" : s_this) << "  ("
                       << activator_version_relation_text() << ")\n"
                       << "   * Select \"Integrate\" to replace the installed version with this "
                          "file, or install this version alongside it.\n";
            }
        } else if ("add_alongside" == s_kind
                   || (s_kind.empty() && 0 == s_mode.rfind("add alongside as ", 0))) {
            std::string s_target = o_data_.value_string_or("desktop_id");
            if (s_target.empty() && 0 == s_mode.rfind("add alongside as ", 0)) {
                s_target = s_mode.substr(std::string("add alongside as ").size());
            }
            o_text << "* " << s_name << " is already installed here.\n"
                   << "   * Select \"Integrate\" to add this version alongside as "
                   << (s_target.empty() ? std::string("another launcher") : s_target) << ".\n";
        } else if ("replace" == s_kind
                   || (s_kind.empty() && "replace an existing launcher" == s_mode)) {
            o_text << "* " << s_name << " will replace an existing launcher here.\n"
                   << "   * Select \"Integrate\" to back up the existing launcher and install "
                      "this version.\n";
        } else if ("repair" == s_kind
                   || (s_kind.empty()
                       && "repair the launcher (the AppImage is not where it was)" == s_mode)) {
            o_text << "* " << s_name
                   << " is already installed, but its launcher points somewhere else.\n"
                   << "   * Select \"Integrate\" to repair the launcher for this file.\n";
        } else if ("update_in_place" == s_kind
                   || (s_kind.empty() && "update the launcher in place" == s_mode)) {
            o_text << "* " << s_name << " is already installed here.\n"
                   << "   * Select \"Integrate\" to update the existing launcher in place.\n";
        } else if ("new" == s_kind
                   || (s_kind.empty() && ("new integration" == s_mode || s_mode.empty()))) {
            o_text << "* " << s_name << " is not yet installed here.\n"
                   << "   * Select \"Integrate\" to install this application.\n";
        } else {
            o_text << "* " << s_name << ": " << s_mode << ".\n";
        }

        const std::string s_icon = o_data_.value_string_or("icon_name");
        const bool b_provides_icon = o_data_.value_boolean_or("provides_icon", !s_icon.empty());
        const std::string s_class = activator_expected_window_class();
        o_text << '\n';
        if (b_provides_icon && !s_icon.empty()) {
            o_text << "* The " << s_name << " installer provides a desktop icon.\n"
                   << "   * Icon file name:  " << s_icon << '\n';
        } else {
            o_text << "* The " << s_name << " installer does not provide a desktop icon.\n";
        }
        o_text << "   * Startup window class: "
               << (s_class.empty() ? "(none)" : s_class) << '\n';

        o_text << "* ";
        if (!b_running_probe_checked_) {
            o_text << "Checking whether the application is running.\n";
        } else if (b_running_probe_failed_) {
            o_text << "Could not check whether the application is running; the last known state "
                      "is shown.\n";
        } else if (o_running_.b_running && !o_running_.s_class.empty()) {
            if (activator_running_class_matches()) {
                o_text << "The application is running and the expected window class \""
                       << s_class << "\" is present.\n";
            } else if (s_class.empty()) {
                o_text << "The application is running and reports window class \""
                       << o_running_.s_class << "\"; use Fix window class to set it.\n";
            } else {
                o_text << "The application is running and reports window class \""
                       << o_running_.s_class << "\"; the expected window class \"" << s_class
                       << "\" is not present. Use Fix window class.\n";
            }
        } else if (s_class.empty()) {
            o_text << "We can read the window class once the application is running, and set it "
                      "if needed.\n";
        } else {
            o_text << "We can verify this information once the application is running (and "
                      "correct it if needed).\n";
        }
        if (activator_fix_will_replace()) {
            o_text << "* Fix window class will back up the existing launcher before replacing "
                      "it.\n";
        }
        return o_text.str();
    }

    // What was discovered, and which command discovered it.
    std::string activator_compose_discovered() const {
        std::ostringstream o_text;
        o_text << "appimage-integrate explain --json " << s_path_ << "\n\n";
        const auto add_fact = [&o_text](const std::string &s_label, const std::string &s_value) {
            o_text << "  " << s_label;
            for (std::size_t i_index = s_label.size(); i_index < 18; i_index++) {
                o_text << ' ';
            }
            o_text << s_value << '\n';
        };
        const auto number_text = [](const value_c &o_value) {
            std::ostringstream o_number;
            o_number << static_cast<long long>(o_value.value_as_number());
            return o_number.str();
        };
        add_fact("AppImage", s_path_);
        add_fact("Detection", o_data_.value_string_or("detection", "(unknown)"));
        const value_c *p_size = o_data_.value_member("file_size");
        if (nullptr != p_size && p_size->value_is_number()) {
            add_fact("Size", human_size(p_size->value_as_number()) + "  (" + number_text(*p_size)
                                 + " bytes)");
        }
        const value_c *p_payload = o_data_.value_member("payload_size");
        const value_c *p_offset = o_data_.value_member("payload_offset");
        if (nullptr != p_payload && p_payload->value_is_number()) {
            std::string s_payload = number_text(*p_payload) + " bytes";
            if (nullptr != p_offset && p_offset->value_is_number()) {
                s_payload = "offset " + number_text(*p_offset) + " bytes, size " + s_payload;
            }
            add_fact("Payload", s_payload);
        }
        const std::string s_compression = o_data_.value_string_or("compression");
        if (!s_compression.empty()) {
            add_fact("Compression", s_compression);
        }
        const std::string s_version = o_data_.value_string_or("version");
        if (!s_version.empty()) {
            add_fact("Version", s_version + "  (from " + o_data_.value_string_or("version_source", "?")
                                     + ")");
        }
        const std::string s_signature = o_data_.value_string_or("signature");
        add_fact("Signature", s_signature.empty() ? "(absent)" : s_signature);
        const std::string s_update = o_data_.value_string_or("update_information");
        if (!s_update.empty()) {
            // The raw value is a transport string; say what it means, or why nothing can
            // be done with it, rather than printing the pipe-separated form alone.
            if (o_data_.value_boolean_or("update_usable", false)) {
                const std::string s_description = o_data_.value_string_or("update_description");
                add_fact("Update info",
                         s_description.empty() ? s_update : s_description);
            } else {
                add_fact("Update info",
                         s_update + "  (cannot be used: "
                             + o_data_.value_string_or("update_problem", "unknown reason") + ")");
            }
        }
        add_fact("Identifier", o_data_.value_string_or("identifier", "(unknown)"));
        add_fact("Embedded entry", o_data_.value_string_or("embedded_desktop", "(unknown)"));
        add_fact("Desktop id", o_data_.value_string_or("desktop_id", "(unknown)"));
        add_fact("Installed path", o_data_.value_string_or("installed", "(unknown)"));
        add_fact("Icon", o_data_.value_string_or("icon_name", "(none)"));
        add_fact("Exec", o_data_.value_string_or("exec", "(none)"));
        add_fact("Window class", o_data_.value_string_or("startup_wm_class", "(none)"));
        const std::string s_mode = o_data_.value_string_or("mode");
        if (!s_mode.empty()) {
            add_fact("This run", s_mode);
        }
        const std::string s_error = o_data_.value_string_or("error");
        if (!s_error.empty()) {
            add_fact("Error", s_error);
        }

        const std::string s_entry = o_data_.value_string_or("desktop_entry");
        if (!s_entry.empty()) {
            o_text << "\nEmbedded desktop entry:\n";
            std::istringstream o_lines(s_entry);
            std::string s_line;
            while (std::getline(o_lines, s_line)) {
                o_text << "  " << s_line << '\n';
            }
        }

        const std::vector<value_c> o_conflicts = activator_conflicts();
        o_text << "\nExisting launchers for this application:\n";
        if (o_conflicts.empty()) {
            o_text << "  (none found)\n";
        }
        for (std::size_t i_index = 0; i_index < o_conflicts.size(); i_index++) {
            std::istringstream o_lines(
                describe_conflict(static_cast<int>(i_index) + 1, o_conflicts[i_index]));
            std::string s_line;
            while (std::getline(o_lines, s_line)) {
                o_text << "  " << s_line << '\n';
            }
        }
        return o_text.str();
    }

    void activator_refresh_status() {
        s_status_notice_line_ = s_update_notice_;
        activator_set_tab(tab_e::status, activator_compose_status());
        const bool b_fix_offered = activator_fix_window_class_offered();
        if (nullptr != p_status_class_model_) {
            const std::vector<std::string> o_choices = activator_window_class_choices();
            if (o_choices != o_status_class_choices_) {
                const guint u_previous = gtk_drop_down_get_selected(
                    GTK_DROP_DOWN(p_status_class_drop_));
                const guint u_old_count =
                    g_list_model_get_n_items(G_LIST_MODEL(p_status_class_model_));
                for (guint u_index = 0; u_index < u_old_count; ++u_index) {
                    gtk_string_list_remove(p_status_class_model_, 0);
                }
                for (const std::string &s_choice : o_choices) {
                    gtk_string_list_append(p_status_class_model_, s_choice.c_str());
                }
                o_status_class_choices_ = o_choices;
                if (!o_choices.empty() && u_previous >= o_choices.size()) {
                    gtk_drop_down_set_selected(GTK_DROP_DOWN(p_status_class_drop_), 0);
                }
            }
        }
        if (nullptr != p_status_fix_button_) {
            gtk_widget_set_visible(p_status_fix_button_, b_fix_offered ? TRUE : FALSE);
        }
        if (nullptr != p_status_fix_box_) {
            gtk_widget_set_visible(p_status_fix_box_, b_fix_offered ? TRUE : FALSE);
        }
        if (nullptr != p_status_class_drop_) {
            gtk_widget_set_visible(
                p_status_class_drop_,
                b_fix_offered && 1 < o_status_class_choices_.size() ? TRUE : FALSE);
        }
    }

    void activator_refresh_discovered() {
        activator_set_tab(tab_e::discovered, activator_compose_discovered());
    }

    void activator_refresh_about() {
        if (nullptr == p_about_explanations_box_) {
            return;
        }
        activator_clear_container(p_about_explanations_box_);
        const std::vector<std::string> o_explanations = activator_explanations();
        if (o_explanations.empty()) {
            return;
        }
        gtk_box_append(GTK_BOX(p_about_explanations_box_),
                       gtk_separator_new(GTK_ORIENTATION_HORIZONTAL));
        GtkWidget *p_heading = gtk_label_new(nullptr);
        gtk_label_set_markup(GTK_LABEL(p_heading), "<span weight='bold'>Explanations</span>");
        gtk_label_set_xalign(GTK_LABEL(p_heading), 0.0F);
        gtk_box_append(GTK_BOX(p_about_explanations_box_), p_heading);
        for (const std::string &s_explanation : o_explanations) {
            const std::string s_wrapped =
                wrap_prose_paragraph(s_explanation, PROSE_MEASURE_CHARS);
            GtkWidget *p_explanation = activator_make_label(s_wrapped, true);
            gtk_label_set_selectable(GTK_LABEL(p_explanation), TRUE);
            gtk_label_set_max_width_chars(GTK_LABEL(p_explanation),
                                          static_cast<int>(PROSE_MEASURE_CHARS));
            gtk_widget_set_halign(p_explanation, GTK_ALIGN_START);
            gtk_widget_set_hexpand(p_explanation, FALSE);
            gtk_box_append(GTK_BOX(p_about_explanations_box_), p_explanation);
        }
    }

    // Refresh the running state after an action moved the window to another file.
    void activator_refresh_after_path_change() {
        ++u_running_generation_;
        o_running_ = running_application_o{};
        b_running_probe_checked_ = false;
        b_running_probe_failed_ = false;
        if (b_running_probe_running_) {
            b_running_probe_restart_ = true;
        } else {
            activator_start_running_probe();
        }
    }

    void activator_schedule_running_refresh() {
        if (0 != u_running_timer_) {
            g_source_remove(u_running_timer_);
        }
        u_running_timer_ = g_timeout_add_seconds(2, activator_on_running_timer, this);
    }

    static void activator_on_is_active(GObject *p_object, GParamSpec *p_spec, gpointer p_data) {
        static_cast<void>(p_object);
        static_cast<void>(p_spec);
        activator_c *p_activator = static_cast<activator_c *>(p_data);
        if (p_activator->b_window_destroyed_) {
            return;
        }
        if (!gtk_window_is_active(GTK_WINDOW(p_activator->p_window_))) {
            return;
        }
        p_activator->activator_start_running_probe();
    }

    static gboolean activator_on_running_timer(gpointer p_data) {
        activator_c *p_activator = static_cast<activator_c *>(p_data);
        p_activator->u_running_timer_ = 0;
        if (!p_activator->b_window_destroyed_) {
            p_activator->activator_start_running_probe();
        }
        return G_SOURCE_REMOVE;
    }

    static void activator_on_status_fix_clicked(GtkButton *p_button, gpointer p_data) {
        static_cast<void>(p_button);
        static_cast<activator_c *>(p_data)->activator_on_fix_window_class();
    }

    // A JSON document in an action's output is shown formatted for reading (two
    // spaces per level, fields kept in the tool's order); other text is unchanged.
    static std::string activator_format_json_output(const std::string &s_output) {
        const std::string s_trimmed = trim_spaces(s_output);
        if (s_trimmed.empty()) {
            return s_output;
        }
        const std::string s_marker = "\n\n--- error output ---\n";
        const std::size_t i_marker = s_trimmed.find(s_marker);
        const std::string s_body =
            std::string::npos == i_marker ? s_trimmed : s_trimmed.substr(0, i_marker);
        const std::string s_rest =
            std::string::npos == i_marker ? std::string() : s_trimmed.substr(i_marker);
        std::string s_error;
        const value_c o_parsed = value_c::value_parse(s_body, s_error);
        if (s_error.empty() && (o_parsed.value_is_object() || o_parsed.value_is_array())) {
            std::string s_pretty = o_parsed.value_to_readable_text();
            while (!s_pretty.empty() && '\n' == s_pretty.back()) {
                s_pretty.pop_back();
            }
            return s_pretty + s_rest;
        }
        return s_output;
    }

    // Every entry in the Actions tab is a command that changed the system.
    void activator_log_action(const std::string &s_command, const std::string &s_output) {
        if (b_actions_empty_) {
            activator_set_tab(tab_e::actions, "");
            b_actions_empty_ = false;
        }
        std::ostringstream o_entry;
        o_entry << activator_timestamp_now() << "  " << s_command << '\n';
        const std::string s_trimmed = trim_spaces(activator_format_json_output(s_output));
        if (!s_trimmed.empty()) {
            std::istringstream o_lines(s_trimmed);
            std::string s_line;
            while (std::getline(o_lines, s_line)) {
                o_entry << "  " << s_line << '\n';
            }
        }
        o_entry << '\n';
        activator_append_tab(tab_e::actions, o_entry.str());
        activator_show_tab(tab_e::actions);
    }

    static std::string activator_command_line(const std::string &s_tool,
                                    const std::vector<std::string> &o_arguments) {
        std::string s_result = s_tool;
        for (const std::string &s_argument : o_arguments) {
            s_result += ' ';
            if (std::string::npos != s_argument.find(' ')) {
                s_result += '"' + s_argument + '"';
            } else {
                s_result += s_argument;
            }
        }
        return s_result;
    }

    // -- actions ------------------------------------------------------------
    void activator_on_close() {
        o_geometry_.geometry_save("main", GTK_WINDOW(p_window_));
        gtk_window_close(GTK_WINDOW(p_window_));
    }

    // Escape follows what the window is waiting for: during the conflict prompt it
    // goes Back to the first view, and otherwise it takes the guarded close, the
    // same path the Close button takes.  Ctrl+Q is always the close.
    void activator_press_escape() {
        if (b_prompt_active_) {
            activator_on_back();
            return;
        }
        activator_on_close();
    }

    // Escape and Ctrl+Q: the keyboard paths into the same decisions.
    static gboolean activator_on_key_pressed(GtkEventControllerKey *p_controller, guint i_keyval,
                                             guint i_keycode, GdkModifierType i_state,
                                             gpointer p_data) {
        static_cast<void>(p_controller);
        static_cast<void>(i_keycode);
        activator_c *p_activator = static_cast<activator_c *>(p_data);
        if (GDK_KEY_Escape == i_keyval) {
            p_activator->activator_press_escape();
            return TRUE;
        }
        if (GDK_KEY_q == i_keyval && 0 != (GDK_CONTROL_MASK & i_state)) {
            p_activator->activator_on_close();
            return TRUE;
        }
        return FALSE;
    }

    static void activator_on_destroy(GtkWidget *p_widget, gpointer p_data) {
        static_cast<void>(p_widget);
        activator_c *p_activator = static_cast<activator_c *>(p_data);
        p_activator->b_window_destroyed_ = true;
        p_activator->p_window_ = nullptr;
        if (0 != p_activator->u_autosave_timer_) {
            g_source_remove(p_activator->u_autosave_timer_);
            p_activator->u_autosave_timer_ = 0;
        }
        if (0 != p_activator->u_running_timer_) {
            g_source_remove(p_activator->u_running_timer_);
            p_activator->u_running_timer_ = 0;
        }
        if (0 != p_activator->u_running_probe_timeout_) {
            g_source_remove(p_activator->u_running_probe_timeout_);
            p_activator->u_running_probe_timeout_ = 0;
        }
        if (nullptr != p_activator->p_running_process_) {
            g_subprocess_force_exit(p_activator->p_running_process_);
        }
    }

    std::string activator_start_appimage() {
        return combined_output(run_tool(s_tool_, {"run", "--detached", s_path_}));
    }

    std::string activator_missing_message() const {
        return "This AppImage is no longer at\n  " + s_path_
               + "\nIt has probably been integrated already.\nLook for \"" + activator_display_name()
               + "\" in the application menu.";
    }

    void activator_show_missing_status() {
        s_status_note_ = activator_missing_message();
        activator_refresh_status();
        activator_show_tab(tab_e::status);
    }

    void activator_run_the_appimage() {
        const std::vector<std::string> o_arguments = {"run", "--detached", s_path_};
        if (!activator_can_run_here()) {
            const std::string s_problem =
                activator_run_problem().empty() ? "this AppImage cannot run on this machine"
                                      : activator_run_problem();
            activator_log_action(activator_command_line("appimage-integrate", o_arguments),
                       s_problem + "\nNot running it.");
            activator_show_tab(tab_e::actions);
            return;
        }
        const std::string s_report = combined_output(run_tool(s_tool_, o_arguments));
        activator_log_action(activator_command_line("appimage-integrate", o_arguments), s_report);
        // The application takes a few seconds to map its first window.  Look once
        // more shortly after starting; returning focus to this window checks again.
        activator_schedule_running_refresh();
    }

    void activator_on_run_once() {
        if (activator_is_missing()) {
            activator_show_missing_status();
            return;
        }
        activator_run_the_appimage();
    }

    void activator_on_run_now() {
        activator_run_the_appimage();
    }

    void activator_on_inspect() {
        if (b_inspect_running_) {
            // One Inspect at a time: a second click while the report is on its
            // way would only append the same evidence twice.
            return;
        }
        const std::vector<std::string> o_arguments = {"explain", s_path_};
        b_inspect_running_ = true;
        std::string s_spawn_error;
        if (!activator_spawn_tool_process(o_arguments, activator_on_inspect_finished,
                                          p_inspect_process_, s_spawn_error)) {
            b_inspect_running_ = false;
            s_status_note_ = "The Inspect report could not be started: " + s_spawn_error;
            activator_refresh_status();
            activator_show_tab(tab_e::status);
            return;
        }
    }

    static void activator_on_inspect_finished(GObject *p_source, GAsyncResult *p_result,
                                              gpointer p_data) {
        activator_c *p_activator = static_cast<activator_c *>(p_data);
        std::string s_out;
        std::string s_err;
        std::string s_finish_error;
        p_activator->activator_finish_process(G_SUBPROCESS(p_source), p_result,
                                              p_activator->p_inspect_process_, s_out, s_err,
                                              s_finish_error);
        p_activator->b_inspect_running_ = false;
        process_result_o o_result;
        o_result.out = s_out;
        o_result.err = s_err;
        if (!s_finish_error.empty()) {
            o_result.err += (o_result.err.empty() ? "" : "\n") + s_finish_error;
        }
        const std::vector<std::string> o_arguments = {"explain", p_activator->s_path_};
        const std::string s_report = combined_output(o_result);
        p_activator->activator_append_tab(
            tab_e::discovered,
            "\n" + activator_timestamp_now() + "  "
                + activator_command_line("appimage-integrate", o_arguments) + "\n\n" + s_report
                + "\n");
        p_activator->activator_start_running_probe();
        p_activator->activator_show_tab(tab_e::discovered);
    }

    // One line of output has no carriage returns: curl's progress bar uses them.
    static std::string activator_without_carriage_returns(const std::string &s_text) {
        std::string s_result = s_text;
        for (char &c_character : s_result) {
            if ('\r' == c_character) {
                c_character = '\n';
            }
        }
        return s_result;
    }

    // What an update check found, and whether anything failed.
    struct update_offer_o {
        std::string s_url;
        std::string s_latest_version;
        std::string s_relation;
        std::string s_installed_version;
        std::string s_notes;
        std::string s_warning;
        std::string s_note;
        bool b_needs_force = false;
        bool b_failed = false;
    };

    // Read the check's JSON report and decide what Update should do next.
    update_offer_o activator_parse_update_check(const std::string &s_out,
                                                const std::string &s_err) const {
        update_offer_o o_offer;
        std::string s_error;
        const value_c o_parsed = value_c::value_parse(s_out, s_error);
        const value_c *p_checks = o_parsed.value_member("checks");
        if (nullptr == p_checks || !p_checks->value_is_array()
            || p_checks->value_items().empty()) {
            o_offer.s_note = "The update information could not be read:\n"
                             + trim_spaces(s_error.empty() ? s_err : s_error);
            o_offer.b_failed = true;
            return o_offer;
        }
        const value_c &o_check = p_checks->value_items().front();
        const std::string s_problem = o_check.value_string_or("problem");
        if (!s_problem.empty()) {
            o_offer.s_note = "This AppImage cannot be updated: " + s_problem;
            o_offer.b_failed = true;
            return o_offer;
        }
        o_offer.s_latest_version = o_check.value_string_or("latest_version");
        o_offer.s_relation = o_check.value_string_or("relation");
        o_offer.s_installed_version = o_check.value_string_or("installed_version");
        o_offer.s_notes = o_check.value_string_or("latest_release_notes");
        o_offer.s_warning = o_check.value_string_or("warning");
        const std::string s_url = o_check.value_string_or("download_url");
        if (o_check.value_boolean_or("update_available", false)) {
            o_offer.s_url = s_url;
            return o_offer;
        }
        // A zsync file names no version, so the check can only say that a different file
        // is offered.  Taking it is what --force is for, and the owner asked for it by
        // clicking Update.
        if ("other-file" == o_check.value_string_or("relation") && !s_url.empty()) {
            o_offer.b_needs_force = true;
            o_offer.s_latest_version = o_check.value_string_or("appimage_asset");
            o_offer.s_url = s_url;
            return o_offer;
        }
        // The release names a version, but the installed file carries none to compare
        // it with.  Taking the offered release is what --force is for; the owner asked
        // for it by clicking Update.
        if ("unknown" == o_check.value_string_or("relation") && !s_url.empty()) {
            o_offer.b_needs_force = true;
            o_offer.s_url = s_url;
            return o_offer;
        }
        o_offer.s_note =
            "There is nothing to update: " + relation_sentence(o_check.value_string_or("relation"));
        return o_offer;
    }

    // Show or hide the progress bar and keep it pulsing while work is in flight.
    void activator_update_progress() {
        if (nullptr == p_progress_bar_) {
            return;
        }
        const bool b_visible = b_update_running_ && !s_update_phase_text_.empty();
        if (b_visible) {
            gtk_progress_bar_set_text(GTK_PROGRESS_BAR(p_progress_bar_),
                                      s_update_phase_text_.c_str());
            accessible_set(p_progress_bar_, "Update progress", s_update_phase_text_);
            gtk_widget_set_visible(p_progress_bar_, TRUE);
            if (0 == u_progress_timer_) {
                u_progress_timer_ = g_timeout_add(120, &activator_on_progress_tick, this);
            }
            return;
        }
        gtk_progress_bar_set_text(GTK_PROGRESS_BAR(p_progress_bar_), "");
        accessible_set(p_progress_bar_, "Update progress", "No update is running.");
        gtk_widget_set_visible(p_progress_bar_, FALSE);
        if (0 != u_progress_timer_) {
            g_source_remove(u_progress_timer_);
            u_progress_timer_ = 0;
        }
    }

    static gboolean activator_on_progress_tick(gpointer p_data) {
        activator_c *p_activator = static_cast<activator_c *>(p_data);
        if (nullptr != p_activator->p_progress_bar_) {
            gtk_progress_bar_pulse(GTK_PROGRESS_BAR(p_activator->p_progress_bar_));
        }
        return G_SOURCE_CONTINUE;
    }

    // Start the tool in its own process group so a cancel can stop the whole
    // download, not just the tool process while a client still holds the pipes.
    // The process pointer goes to the caller's slot, so an update and an Inspect
    // can be in flight at once without stepping on each other.
    bool activator_spawn_tool_process(const std::vector<std::string> &o_arguments,
                                      GAsyncReadyCallback p_callback, GSubprocess *&p_process_slot,
                                      std::string &s_error) {
        std::vector<const gchar *> o_raw;
        o_raw.reserve(o_arguments.size() + 2);
        o_raw.push_back(s_tool_.c_str());
        for (const std::string &s_argument : o_arguments) {
            o_raw.push_back(s_argument.c_str());
        }
        o_raw.push_back(nullptr);
        GSubprocessLauncher *p_launcher =
            g_subprocess_launcher_new(static_cast<GSubprocessFlags>(
                G_SUBPROCESS_FLAGS_STDOUT_PIPE | G_SUBPROCESS_FLAGS_STDERR_PIPE));
        g_subprocess_launcher_set_child_setup(p_launcher, child_setup_new_session, nullptr,
                                              nullptr);
        GError *p_error = nullptr;
        GSubprocess *p_process =
            g_subprocess_launcher_spawnv(p_launcher, o_raw.data(), &p_error);
        g_object_unref(p_launcher);
        if (nullptr == p_process) {
            s_error = nullptr == p_error ? "unknown error" : p_error->message;
            if (nullptr != p_error) {
                g_error_free(p_error);
            }
            return false;
        }
        if (nullptr != p_error) {
            g_error_free(p_error);
        }
        p_process_slot = p_process;
        g_subprocess_communicate_utf8_async(p_process, nullptr, nullptr, p_callback, this);
        return true;
    }

    // Finish one asynchronous tool process and release it, clearing its slot.
    void activator_finish_process(GSubprocess *p_process, GAsyncResult *p_result,
                                  GSubprocess *&p_process_slot, std::string &s_out,
                                  std::string &s_err, std::string &s_finish_error,
                                  bool *p_succeeded = nullptr) {
        GError *p_error = nullptr;
        char *p_out_data = nullptr;
        char *p_err_data = nullptr;
        g_subprocess_communicate_utf8_finish(p_process, p_result, &p_out_data, &p_err_data,
                                             &p_error);
        if (nullptr != p_out_data) {
            s_out = p_out_data;
            g_free(p_out_data);
        }
        if (nullptr != p_err_data) {
            s_err = p_err_data;
            g_free(p_err_data);
        }
        if (nullptr != p_error) {
            s_finish_error = p_error->message;
            g_error_free(p_error);
        }
        if (nullptr != p_succeeded) {
            *p_succeeded = g_subprocess_get_if_exited(p_process)
                           && 0 == g_subprocess_get_exit_status(p_process);
        }
        g_object_unref(p_process);
        p_process_slot = nullptr;
    }

    void activator_finish_update_cancelled() {
        const std::string s_phase =
            s_update_phase_label_.empty() ? "running" : s_update_phase_label_;
        b_update_running_ = false;
        e_update_phase_ = update_phase_e::idle;
        b_update_retry_ = true;
        b_update_cancelled_ = false;
        b_cancel_download_requested_ = false;
        s_update_phase_text_.clear();
        s_update_phase_label_.clear();
        s_update_latest_version_.clear();
        s_update_detail_.clear();
        s_update_notice_.clear();
        b_update_disabled_ = false;
        s_status_note_ = "The update was cancelled while " + s_phase + ".";
        activator_update_progress();
        activator_refresh_status();
        activator_show_initial_buttons();
        activator_show_tab(tab_e::status);
    }

    void activator_finish_update_failure(const std::string &s_note,
                                         const std::vector<std::string> &o_attempt = {}) {
        b_update_running_ = false;
        e_update_phase_ = update_phase_e::idle;
        b_update_retry_ = true;
        b_update_cancelled_ = false;
        b_cancel_download_requested_ = false;
        s_update_phase_text_.clear();
        s_update_phase_label_.clear();
        s_update_latest_version_.clear();
        s_update_detail_.clear();
        s_update_notice_.clear();
        b_update_disabled_ = false;
        s_status_note_ = s_note;
        if (!o_attempt.empty()) {
            s_status_note_ += "\n\nWhat was tried:";
            for (const std::string &s_step : o_attempt) {
                s_status_note_ += "\n  " + s_step;
            }
        }
        activator_update_progress();
        activator_refresh_status();
        activator_show_initial_buttons();
        activator_show_tab(tab_e::status);
    }

    void activator_start_update_download(const update_offer_o &o_offer) {
        s_update_latest_version_ = o_offer.s_latest_version;
        b_update_cancelled_ = false;
        e_update_phase_ = update_phase_e::downloading;
        o_update_arguments_ = {"update", "--yes", "--json"};
        if (o_offer.b_needs_force) {
            o_update_arguments_.push_back("--force");
        }
        o_update_arguments_.push_back(s_path_);

        s_update_phase_text_ = "Downloading " + s_update_latest_version_ + "...";
        s_update_phase_label_ = "downloading " + s_update_latest_version_;
        std::string s_force_reason = " (the transport names no version)";
        if ("unknown" == o_offer.s_relation) {
            s_force_reason = " (the installed version is unknown)";
        }
        s_status_note_ = "Downloading " + s_update_latest_version_
                         + (o_offer.b_needs_force ? s_force_reason : "")
                         + ".\nThe window stays open; the download can take a while.";
        s_update_detail_ = o_offer.s_warning.empty()
                               ? std::string()
                               : "Warning: " + o_offer.s_warning;
        if (!o_offer.s_warning.empty()) {
            activator_log_action("update check warning", o_offer.s_warning);
        }
        activator_update_progress();
        activator_refresh_status();
        activator_show_tab(tab_e::status);
        activator_show_initial_buttons();

        std::string s_error;
        if (!activator_spawn_tool_process(o_update_arguments_, activator_on_update_finished,
                                          p_update_process_, s_error)) {
            activator_log_action(activator_command_line("appimage-integrate", o_update_arguments_),
                                 "could not start: " + s_error);
            activator_finish_update_failure("The update could not be started: " + s_error);
            return;
        }
        if (b_cancel_download_requested_) {
            b_cancel_download_requested_ = false;
            activator_on_cancel();
        }
    }

    void activator_on_update() {
        if (activator_is_missing()) {
            activator_show_missing_status();
            return;
        }
        if (b_update_running_) {
            return;
        }
        s_update_notice_.clear();
        s_update_detail_.clear();
        s_status_note_.clear();
        b_update_retry_ = false;
        b_update_cancelled_ = false;
        b_update_disabled_ = false;
        e_update_phase_ = update_phase_e::checking;
        b_update_running_ = true;
        s_update_phase_label_ = "checking for updates";
        s_update_phase_text_ = "Checking for updates...";
        s_status_note_ = s_update_phase_text_;
        o_update_check_arguments_ = {"update", "--check", "--json", s_path_};
        activator_update_progress();
        activator_refresh_status();
        activator_show_tab(tab_e::status);
        activator_show_initial_buttons();

        std::string s_error;
        if (!activator_spawn_tool_process(o_update_check_arguments_,
                                          activator_on_check_finished, p_update_process_,
                                          s_error)) {
            activator_log_action(
                activator_command_line("appimage-integrate", o_update_check_arguments_),
                "could not start: " + s_error);
            activator_finish_update_failure("The update check could not be started: " + s_error);
        }
    }

    void activator_on_cancel() {
        if (!b_update_running_ || b_update_cancelled_) {
            return;
        }
        b_update_cancelled_ = true;
        if (nullptr != p_update_process_) {
            const gchar *s_identifier = g_subprocess_get_identifier(p_update_process_);
            if (nullptr != s_identifier) {
                const pid_t i_process = static_cast<pid_t>(std::atoi(s_identifier));
                if (0 < i_process) {
                    kill(-i_process, SIGTERM);
                }
            }
            g_subprocess_force_exit(p_update_process_);
        }
        s_status_note_ = "Cancelling the update...";
        activator_refresh_status();
        activator_show_tab(tab_e::status);
    }

    static void activator_on_check_finished(GObject *p_source, GAsyncResult *p_result,
                                            gpointer p_data) {
        static_cast<activator_c *>(p_data)->activator_finish_update_check(
            G_SUBPROCESS(p_source), p_result);
    }

    void activator_finish_update_check(GSubprocess *p_process, GAsyncResult *p_result) {
        std::string s_out;
        std::string s_err;
        std::string s_finish_error;
        activator_finish_process(p_process, p_result, p_update_process_, s_out, s_err,
                                 s_finish_error);
        if (b_update_cancelled_) {
            activator_log_action(
                activator_command_line("appimage-integrate", o_update_check_arguments_),
                "cancelled by the user");
            activator_finish_update_cancelled();
            return;
        }
        process_result_o o_result;
        o_result.out = s_out;
        o_result.err = s_err;
        if (!s_finish_error.empty()) {
            o_result.err += (o_result.err.empty() ? "" : "\n") + s_finish_error;
        }
        activator_log_action(activator_command_line("appimage-integrate", o_update_check_arguments_),
                             combined_output(o_result));
        const update_offer_o o_offer = activator_parse_update_check(s_out, o_result.err);
        if (!o_offer.s_url.empty()) {
            activator_start_update_download(o_offer);
            return;
        }
        b_update_running_ = false;
        e_update_phase_ = update_phase_e::idle;
        b_update_retry_ = o_offer.b_failed;
        b_cancel_download_requested_ = false;
        s_update_phase_text_.clear();
        s_update_phase_label_.clear();
        s_update_latest_version_.clear();
        // The evidence under the notice: both versions, and the release notes when
        // the transport supplied them.  A person deciding whether to take an update
        // wants to see what it is and what it says.
        s_update_detail_.clear();
        if (!o_offer.s_installed_version.empty() || !o_offer.s_latest_version.empty()) {
            s_update_detail_ = "  installed: "
                               + (o_offer.s_installed_version.empty() ? std::string("(unknown)")
                                                                      : o_offer.s_installed_version)
                               + "\n  latest:    "
                               + (o_offer.s_latest_version.empty() ? std::string("(unknown)")
                                                                   : o_offer.s_latest_version);
        }
        if (!o_offer.s_warning.empty()) {
            if (!s_update_detail_.empty()) {
                s_update_detail_ += "\n\n";
            }
            s_update_detail_ += "Warning: " + o_offer.s_warning;
        }
        if (!o_offer.s_notes.empty()) {
            if (!s_update_detail_.empty()) {
                s_update_detail_ += "\n\n";
            }
            s_update_detail_ += "Release notes:\n" + release_notes_preview(o_offer.s_notes, 12);
        }
        s_status_note_ = o_offer.s_note;
        s_update_notice_.clear();
        b_update_disabled_ = false;
        if ("same" == o_offer.s_relation || "same-file" == o_offer.s_relation) {
            // Nothing newer to take: say so plainly, and stop offering to look again.
            // The notice says it better than the note, so the note goes.
            s_update_notice_ = "You already are using the latest version.";
            s_status_note_.clear();
            b_update_disabled_ = true;
        } else if ("older" == o_offer.s_relation) {
            s_update_notice_ = "The release is older than the version you are using.";
            s_status_note_.clear();
            b_update_disabled_ = true;
        }
        activator_update_progress();
        activator_refresh_status();
        activator_show_initial_buttons();
        activator_show_tab(tab_e::status);
    }

    static void activator_on_update_finished(GObject *p_source, GAsyncResult *p_result,
                                             gpointer p_data) {
        activator_c *p_activator = static_cast<activator_c *>(p_data);
        p_activator->activator_finish_update(G_SUBPROCESS(p_source), p_result);
    }

    void activator_finish_update(GSubprocess *p_process, GAsyncResult *p_result) {
        std::string s_out;
        std::string s_err;
        std::string s_finish_error;
        activator_finish_process(p_process, p_result, p_update_process_, s_out, s_err,
                                 s_finish_error);
        if (b_update_cancelled_) {
            activator_log_action(activator_command_line("appimage-integrate", o_update_arguments_),
                                 "cancelled by the user");
            activator_finish_update_cancelled();
            return;
        }

        std::string s_error;
        const value_c o_parsed = value_c::value_parse(s_out, s_error);
        std::string s_new_path;
        std::string s_detail;
        std::string s_problem;
        std::vector<std::string> o_attempt;
        const value_c *p_updates = o_parsed.value_member("updates");
        if (nullptr != p_updates && p_updates->value_is_array() && !p_updates->value_items().empty()) {
            const value_c &o_update = p_updates->value_items().front();
            s_new_path = o_update.value_string_or("installed");
            s_detail = o_update.value_string_or("detail");
            s_problem = o_update.value_string_or("problem");
            const value_c *p_attempt = o_update.value_member("attempt");
            if (nullptr != p_attempt && p_attempt->value_is_array()) {
                for (const value_c &o_step : p_attempt->value_items()) {
                    if (o_step.value_is_string()) {
                        o_attempt.push_back(o_step.value_as_string());
                    }
                }
            }
        } else if (!s_finish_error.empty()) {
            s_problem = s_finish_error;
        }
        std::string s_log = activator_without_carriage_returns(trim_spaces(s_err));
        if (!s_new_path.empty()) {
            s_log += (s_log.empty() ? "" : "\n") + std::string("installed: ") + s_new_path;
        }
        if (!s_detail.empty()) {
            s_log += (s_log.empty() ? "" : "\n") + std::string("detail: ") + s_detail;
        }
        if (!o_attempt.empty()) {
            s_log += (s_log.empty() ? "" : "\n") + std::string("what was done:");
            for (const std::string &s_step : o_attempt) {
                s_log += "\n  " + s_step;
            }
        }
        activator_log_action(activator_command_line("appimage-integrate", o_update_arguments_), s_log);

        std::error_code o_exists_error;
        if (s_problem.empty() && !s_new_path.empty() && fs::exists(s_new_path, o_exists_error)) {
            b_update_running_ = false;
            e_update_phase_ = update_phase_e::idle;
            b_update_retry_ = false;
            b_update_cancelled_ = false;
            b_cancel_download_requested_ = false;
            s_update_phase_text_.clear();
            s_update_phase_label_.clear();
            s_update_latest_version_.clear();
            // Switch to the file that was downloaded: the window is about that one now.
            s_path_ = s_new_path;
            activator_load_description();
            activator_refresh_after_path_change();
            s_update_notice_.clear();
            s_update_detail_.clear();
            b_update_disabled_ = false;
            s_status_note_ = "Updated to " + activator_display_name() + "\n  " + s_path_
                             + "\nThe Actions tab has the log of the download.";
            activator_update_progress();
            activator_refresh_status();
            activator_refresh_discovered();
            activator_refresh_about();
            activator_update_details();
            activator_show_initial_buttons();
            activator_show_tab(tab_e::status);
            return;
        }
        activator_finish_update_failure(
            "The update did not complete: "
                + (s_problem.empty() ? std::string("no file was installed") : s_problem),
            o_attempt);
    }

public:
    // Driven runs wait for an update or an Inspect report, so the report they
    // print is the finished state.
    void activator_wait_for_update() {
        while (b_update_running_ || b_inspect_running_ || b_running_probe_running_) {
            g_main_context_iteration(nullptr, TRUE);
        }
    }

    // Driven runs need the initial running check before their actions read it.
    void activator_wait_for_running_probe() {
        while (b_running_probe_running_) {
            g_main_context_iteration(nullptr, TRUE);
        }
    }

    // Whether the window is gone, so a driven run knows there is nothing to report.
    bool activator_window_is_destroyed() const {
        return b_window_destroyed_;
    }

    // Test hook: cancel once the download phase starts, rather than the check.
    void activator_request_download_cancel() {
        b_cancel_download_requested_ = true;
        if (update_phase_e::downloading == e_update_phase_) {
            b_cancel_download_requested_ = false;
            activator_on_cancel();
        }
    }

private:
    // Integrating is only files, so the tool allows it; the window does not offer it for
    // a file this machine cannot run, because the launcher would be a dead end.
    bool activator_refuse_integration_if_unrunnable() {
        if (activator_can_run_here()) {
            return false;
        }
        const std::string s_problem =
            activator_run_problem().empty() ? "this AppImage cannot run on this machine"
                                  : activator_run_problem();
        activator_log_action(activator_command_line("appimage-integrate",
                                {"install", "--yes", s_path_}),
                   s_problem + "\nNot integrating it.");
        activator_show_tab(tab_e::actions);
        return true;
    }

    void activator_on_integrate() {
        if (activator_refuse_integration_if_unrunnable()) {
            return;
        }
        if (activator_is_missing()) {
            activator_show_missing_status();
            return;
        }
        if (activator_conflicts().empty()) {
            activator_run_install({});
            return;
        }
        const std::vector<value_c> o_conflicts = activator_conflicts();
        // The choice, and what each choice does, is status: it is what the window is
        // waiting for.  Add alongside is the likely choice when this build is older
        // than what is installed, or when there is more than one launcher to keep.
        const bool b_add_alongside = activator_is_older() || o_conflicts.size() > 1;
        b_prompt_active_ = true;
        b_suggest_add_alongside_ = b_add_alongside;
        s_status_note_.clear();
        activator_refresh_status();
        activator_show_tab(tab_e::status);
        activator_show_name_field(b_add_alongside);
        // Ordered by likely use like the first view, with the likely choice
        // suggested.  Status explains both before either is clicked.
        activator_set_buttons({{"Replace existing", action_e::replace_existing, !b_add_alongside},
                     {"Add alongside", action_e::add_alongside, b_add_alongside},
                     {"Back", action_e::back, false}});
        // The Name field is the one control the prompt asks a person to fill, so
        // it takes the keyboard focus after the buttons are built.
        gtk_widget_grab_focus(p_name_entry_);
    }

    void activator_on_back() {
        b_prompt_active_ = false;
        activator_hide_name_field();
        activator_refresh_status();
        activator_show_initial_buttons();
        activator_show_tab(tab_e::status);
    }

    bool activator_run_install(const std::vector<std::string> &o_policy) {
        if (activator_refuse_integration_if_unrunnable()) {
            return false;
        }
        // The typed name decides Name= in the launcher, so two launchers for one
        // application can be told apart in the menu.
        std::vector<std::string> o_arguments = {"install", "--yes"};
        o_arguments.insert(o_arguments.end(), o_policy.begin(), o_policy.end());
        const std::string s_typed = activator_typed_name();
        if (!s_typed.empty()) {
            o_arguments.push_back("--name");
            o_arguments.push_back(s_typed);
        }
        if (activator_sandbox_requested()) {
            o_arguments.push_back("--sandbox");
            o_arguments.push_back("firejail");
        }
        o_arguments.push_back(s_path_);
        activator_hide_name_field();
        const process_result_o o_result = run_tool(s_tool_, o_arguments);
        const std::string s_report = combined_output(o_result);
        activator_log_action(activator_command_line("appimage-integrate", o_arguments), s_report);
        // The log stays in Actions; what the owner needs next is the resulting state.
        activator_show_tab(tab_e::status);
        if (0 == o_result.exit_code) {
            // Integrate moves the AppImage; follow it so Run now and Inspect work.
            const std::string s_installed = o_data_.value_string_or("installed");
            activator_load_description();
            std::error_code o_error;
            if (!s_installed.empty() && fs::exists(s_installed, o_error)) {
                s_path_ = s_installed;
                activator_load_description();
            }
            activator_refresh_after_path_change();
            b_prompt_active_ = false;
            s_status_note_.clear();
            activator_refresh_status();
            activator_refresh_discovered();
            activator_refresh_about();
            activator_update_details();
            activator_set_buttons({{"Run now", action_e::run_now, true, activator_can_run_here()},
                         {"Inspect", action_e::inspect, false},
                         {"Close", action_e::close, false}});
            return true;
        }
        s_status_note_ = "The integration did not complete.";
        activator_refresh_status();
        activator_show_initial_buttons();
        return false;
    }

    void activator_on_fix_window_class() {
        if (!activator_fix_window_class_offered()) {
            return;
        }
        const std::string s_class = activator_selected_window_class();
        if (s_class.empty()) {
            return;
        }
        std::vector<std::string> o_policy;
        if (activator_fix_will_replace()) {
            o_policy.push_back("--replace");
        }
        o_policy.push_back("--wm-class");
        o_policy.push_back(s_class);
        if (activator_run_install(o_policy)) {
            s_status_note_ =
                "Set StartupWMClass=" + s_class + " from the running application.";
            activator_refresh_status();
        }
    }

    GtkApplication *p_application_ = nullptr;
    std::string s_tool_;
    std::string s_path_;
    value_c o_data_ = value_c::value_make_object();
    geometry_c o_geometry_;
    GtkWidget *p_window_ = nullptr;
    GtkWidget *p_header_icon_ = nullptr;
    std::string p_header_icon_name_;
    GtkWidget *p_details_container_ = nullptr;
    std::vector<GtkWidget *> o_detail_value_labels_;
    GtkWidget *p_sandbox_box_ = nullptr;
    GtkWidget *p_sandbox_check_ = nullptr;
    GtkWidget *p_optout_box_ = nullptr;
    GtkWidget *p_optout_label_ = nullptr;
    GtkWidget *p_name_box_ = nullptr;
    GtkWidget *p_name_label_ = nullptr;
    GtkWidget *p_name_entry_ = nullptr;
    GtkWidget *p_link_ = nullptr;
    GtkWidget *p_about_page_ = nullptr;
    GtkWidget *p_about_explanations_box_ = nullptr;
    GtkWidget *p_status_fix_box_ = nullptr;
    GtkWidget *p_status_class_drop_ = nullptr;
    GtkStringList *p_status_class_model_ = nullptr;
    std::vector<std::string> o_status_class_choices_;
    GtkWidget *p_status_fix_button_ = nullptr;
    running_application_o o_running_;
    GtkWidget *p_button_box_ = nullptr;
    GtkWidget *p_notebook_ = nullptr;
    GtkWidget *p_status_view_ = nullptr;
    GtkWidget *p_discovered_view_ = nullptr;
    GtkWidget *p_actions_view_ = nullptr;
    GtkTextBuffer *p_status_buffer_ = nullptr;
    GtkTextBuffer *p_discovered_buffer_ = nullptr;
    GtkTextBuffer *p_actions_buffer_ = nullptr;
    GtkTextTag *p_significant_tag_ = nullptr;
    // The one Status line that is emphasised: the answer to an Update click.
    GtkTextTag *p_notice_tag_ = nullptr;
    std::string s_status_notice_line_;
    // Whether the conflict choice is on screen, and whether anything has been done
    // yet; both decide what the Status and Actions tabs say.
    bool b_prompt_active_ = false;
    bool b_suggest_add_alongside_ = false;
    // The window is gone: a driven run has nothing left to report, and the
    // application is quitting by itself.
    bool b_window_destroyed_ = false;
    bool b_actions_empty_ = true;
    std::string s_status_note_;
    // An update check or download runs asynchronously: the main loop keeps running,
    // progress is shown, and the window stays honest about what it is doing.
    enum class update_phase_e { idle, checking, downloading };
    update_phase_e e_update_phase_ = update_phase_e::idle;
    bool b_update_running_ = false;
    bool b_update_cancelled_ = false;
    bool b_update_retry_ = false;
    bool b_cancel_download_requested_ = false;
    // Set when Update found nothing newer to take: the line Status emphasises, the
    // evidence under it (both versions and the release notes, when the check
    // supplied them), and whether the Update button is therefore disabled.
    std::string s_update_notice_;
    std::string s_update_detail_;
    bool b_update_disabled_ = false;
    std::string s_update_phase_text_;
    std::string s_update_phase_label_;
    std::string s_update_latest_version_;
    GtkWidget *p_progress_bar_ = nullptr;
    guint u_progress_timer_ = 0;
    GSubprocess *p_update_process_ = nullptr;
    // An Inspect report runs asynchronously like an update check, in its own
    // process slot, so the window keeps answering while the tool works.
    GSubprocess *p_inspect_process_ = nullptr;
    bool b_inspect_running_ = false;
    // One running-state probe at a time, in its own process slot; focus and the
    // post-Run timer request it without blocking the window.
    GSubprocess *p_running_process_ = nullptr;
    bool b_running_probe_running_ = false;
    bool b_running_probe_restart_ = false;
    bool b_running_probe_checked_ = false;
    bool b_running_probe_failed_ = false;
    unsigned long u_running_generation_ = 0;
    unsigned long u_running_probe_generation_ = 0;
    guint u_autosave_timer_ = 0;
    guint u_running_timer_ = 0;
    guint u_running_probe_timeout_ = 0;
    std::vector<std::string> o_update_check_arguments_;
    std::vector<std::string> o_update_arguments_;
};

// What the activate handler needs to build the window, and what the test hooks
// need to drive it.
struct context_o {
    GtkApplication *p_application = nullptr;
    std::string s_tool;
    std::string s_path;
    std::string s_set_name;
    std::string s_set_window_class;
    bool b_set_sandbox = false;
    bool b_cancel_download = false;
    std::vector<action_e> o_actions;
    // Actions to perform as the window opens, leaving it open for the person who asked;
    // --activate is the driven form, which reports and quits.
    std::vector<action_e> o_start_actions;
    activator_c *p_activator = nullptr;
};

void on_activate(GtkApplication *p_application, gpointer p_data) {
    context_o *p_context = static_cast<context_o *>(p_data);
    p_context->p_activator = new activator_c(p_application, p_context->s_tool, p_context->s_path);
    p_context->p_activator->activator_present();
    for (const action_e e_action : p_context->o_start_actions) {
        p_context->p_activator->activator_perform(e_action);
    }
    if (!p_context->o_actions.empty()) {
        p_context->p_activator->activator_wait_for_running_probe();
    }
    // A driven run types the name after each action, because the action is what
    // reveals the field: Integrate shows it prefilled, --set-name then replaces the
    // prefill with the value a person would have typed, and the next action uses it.
    for (const action_e e_action : p_context->o_actions) {
        p_context->p_activator->activator_perform(e_action);
        if (p_context->p_activator->activator_window_is_destroyed()) {
            // The window is gone: there is nothing left to report, and the
            // application is quitting by itself.
            return;
        }
        if (!p_context->s_set_name.empty()) {
            p_context->p_activator->activator_set_name_text(p_context->s_set_name);
        }
        if (!p_context->s_set_window_class.empty()) {
            p_context->p_activator->activator_set_window_class_choice(
                p_context->s_set_window_class);
        }
        if (p_context->b_set_sandbox) {
            p_context->p_activator->activator_set_sandbox_requested();
        }
    }
    if (p_context->b_cancel_download) {
        p_context->p_activator->activator_request_download_cancel();
    }
    if (!p_context->o_actions.empty()) {
        // A driven run is a test: report what the window holds, then quit rather than
        // wait for a person to close it.  An update downloads in the background, so
        // wait for it before reporting.
        p_context->p_activator->activator_wait_for_update();
        p_context->p_activator->activator_print_tabs(std::cout);
        g_application_quit(G_APPLICATION(p_application));
    }
}

void print_usage(std::ostream &o_out) {
    o_out << "usage: appimage-activator [--set-name TEXT] [--set-window-class CLASS]\n"
          << "                           [--set-sandbox]\n"
          << "                           [--activate ACTION[,ACTION...]]\n"
          << "                           [--start ACTION[,ACTION...]]\n"
          << "                           [--cancel-download]\n"
          << "                           --tool <appimage-integrate> <AppImage>\n"
          << "\n"
          << "actions: run-once, integrate, inspect, close, back, add-alongside,\n"
          << "         replace-existing, run-now, cancel, press-escape, fix-window-class,\n"
          << "         probe-running, refresh-running, report\n";
}

}  // namespace

int main(int i_argument_count, char **p_arguments) {
    std::string s_tool;
    std::string s_path;
    std::string s_set_name;
    std::string s_set_window_class;
    bool b_set_sandbox = false;
    bool b_cancel_download = false;
    std::string s_activate;
    std::string s_start;
    for (int i_index = 1; i_index < i_argument_count; i_index++) {
        const std::string s_argument = p_arguments[i_index];
        if ("--tool" == s_argument && i_argument_count > i_index + 1) {
            s_tool = p_arguments[++i_index];
            continue;
        }
        if ("--set-name" == s_argument && i_argument_count > i_index + 1) {
            s_set_name = p_arguments[++i_index];
            continue;
        }
        if ("--set-window-class" == s_argument && i_argument_count > i_index + 1) {
            s_set_window_class = p_arguments[++i_index];
            continue;
        }
        if ("--set-sandbox" == s_argument) {
            b_set_sandbox = true;
            continue;
        }
        if ("--cancel-download" == s_argument) {
            b_cancel_download = true;
            continue;
        }
        if ("--activate" == s_argument && i_argument_count > i_index + 1) {
            s_activate = p_arguments[++i_index];
            continue;
        }
        if ("--start" == s_argument && i_argument_count > i_index + 1) {
            s_start = p_arguments[++i_index];
            continue;
        }
        if ("--help" == s_argument || "-h" == s_argument) {
            print_usage(std::cout);
            return 0;
        }
        s_path = s_argument;
    }
    if (s_tool.empty() || s_path.empty()) {
        print_usage(std::cerr);
        return 2;
    }

    // The window's Wayland application id is this program name, because no
    // Gtk.Application id is set: GTK uses the application id when there is one and
    // g_get_prgname() otherwise (gtk 4.14, gdk/wayland/gdktoplevel-wayland.c:874).
    // It must equal the desktop entry's file name, or the desktop cannot match the window
    // to its launcher and the dock shows a generic icon.
    g_set_prgname("appimage-activator");
    g_set_application_name("AppImage Activator");

    context_o o_context;
    o_context.s_tool = s_tool;
    o_context.s_path = s_path;
    o_context.s_set_name = s_set_name;
    o_context.s_set_window_class = s_set_window_class;
    o_context.b_set_sandbox = b_set_sandbox;
    o_context.b_cancel_download = b_cancel_download;
    // A list of actions, comma-separated, in the form the buttons use.
    const auto parse_actions = [](const std::string &s_list,
                                  std::vector<action_e> &o_actions) -> bool {
        std::size_t i_begin = 0;
        while (i_begin <= s_list.size() && !s_list.empty()) {
            const std::size_t i_comma = s_list.find(',', i_begin);
            const std::string s_name = s_list.substr(
                i_begin, std::string::npos == i_comma ? std::string::npos : i_comma - i_begin);
            if (!s_name.empty()) {
                const std::optional<action_e> e_action = action_from_name(s_name);
                if (!e_action.has_value()) {
                    std::cerr << "error: unknown action: " << s_name << '\n';
                    return false;
                }
                o_actions.push_back(*e_action);
            }
            if (std::string::npos == i_comma) {
                break;
            }
            i_begin = i_comma + 1;
        }
        return true;
    };
    if (!parse_actions(s_activate, o_context.o_actions)
        || !parse_actions(s_start, o_context.o_start_actions)) {
        print_usage(std::cerr);
        return 2;
    }

    // NON_UNIQUE: a second launch opens its own window for its own AppImage,
    // instead of activating the already-running instance with the first path.
    // No application id: a dotted id here would become the window's Wayland app id
    // and would no longer match appimage-activator.desktop.
    GtkApplication *p_application = gtk_application_new(nullptr, G_APPLICATION_NON_UNIQUE);
    o_context.p_application = p_application;
    g_signal_connect(p_application, "activate", G_CALLBACK(on_activate), &o_context);
    char *p_argv[] = {p_arguments[0], nullptr};
    const int i_status = g_application_run(G_APPLICATION(p_application), 1, p_argv);
    delete o_context.p_activator;
    g_object_unref(p_application);
    return i_status;
}
