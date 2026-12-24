// appimage-integrate: plan, install, uninstall, audit, and run AppImages,
// and manage the *.AppImage double-click handler.
#include "appimage/appimage_reader.h"
#include "appimage/appimage_signature.h"
#include "appimage/appimage_update_information.h"
#include "appimage/squashfs_reader.h"
#include "desktop/desktop_entry_locator.h"
#include "desktop/desktop_entry_reader.h"
#include "desktop/desktop_entry_locator.h"
#include "integration/appimage_integrator.h"
#include "crypto/sha256.h"
#include "json/json_reader.h"
#include "tools/desktop_entry_output.h"
#include "version/version.h"
#include "version/version_compare.h"

#include <algorithm>
#include <cctype>
#include <cerrno>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <fcntl.h>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <limits>
#include <map>
#include <set>
#include <signal.h>
#include <sstream>
#include <string>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
#include <vector>

namespace {

namespace fs = std::filesystem;

using gnome_appimage::integration::appimage_integrator_c;
using gnome_appimage::integration::audit_finding_o;
using gnome_appimage::integration::installed_appimage_o;
using gnome_appimage::integration::integration_action_o;
using gnome_appimage::integration::integration_conflict_o;
using gnome_appimage::integration::integration_conflict_policy_e;
using gnome_appimage::integration::integration_sandbox_e;
using gnome_appimage::integration::integration_sandbox_from_name;
using gnome_appimage::integration::integration_sandbox_is_available;
using gnome_appimage::integration::integration_sandbox_name;
using gnome_appimage::integration::integration_launcher_program;
using gnome_appimage::integration::integration_version_from_filename;
using gnome_appimage::integration::integration_icon_o;
using gnome_appimage::appimage::understand_update_information;
using gnome_appimage::integration::appimage_mount_needs_o;
using gnome_appimage::integration::appimage_mount_reasons;
using gnome_appimage::integration::library_is_available;
using gnome_appimage::integration::integration_appstream_package_o;
using gnome_appimage::integration::integration_mime_package_o;
using gnome_appimage::integration::integration_options_o;
using gnome_appimage::integration::integration_optout_o;
using gnome_appimage::integration::integration_plan_o;

constexpr int EXIT_OK = 0;
constexpr int EXIT_ERROR = 1;
constexpr int EXIT_USAGE = 2;
// The handler is the right-click "Open With" item, so its name is user-visible:
// "AppImage Activator". "AppImage Handler" is another project's name.
constexpr const char *HANDLER_NAME = "AppImage Activator";
constexpr const char *HANDLER_DESKTOP_ID = "appimage-activator.desktop";
constexpr const char *HANDLER_MANIFEST = "appimage-activator.manifest";
constexpr const char *HANDLER_ICON_NAME = "appimage-activator";
// Names this handler used before it was renamed; install migrates them away.
constexpr const char *HANDLER_LEGACY_NAME = "AppImage Handler";
constexpr const char *HANDLER_LEGACY_DESKTOP_ID = "appimage-handler.desktop";
constexpr const char *HANDLER_LEGACY_MANIFEST = "appimage-handler.manifest";
constexpr const char *HANDLER_LEGACY_ICON_NAME = "appimage-handler";
// The AppImage file-type definition installed when the machine has none.  Most
// systems carry application/vnd.appimage and application/x-iso9660-appimage in
// shared-mime-info, but nothing there points their generic icon at this tool -- and
// on a system whose shared-mime-info predates the AppImage types, nothing defines
// them at all.  Installing this is what makes the handler reachable on a machine
// that never had a definition of its own; the generic-icon here helps only where
// the system definition is absent, because on a modern system shared-mime-info's
// own generic-icon wins the merge.  The file icon is therefore also installed by
// name in the icon theme (see command_handler_install), not only here.
std::string handler_mime_definition() {
    const std::string s_icon_name = HANDLER_ICON_NAME;
    return "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
           "\n"
           "<mime-info xmlns=\"http://www.freedesktop.org/standards/shared-mime-info\">\n"
           "\n"
           "  <mime-type type=\"application/x-iso9660-appimage\">\n"
           "    <comment>AppImage application bundle (Type 1)</comment>\n"
           "    <sub-class-of type=\"application/x-executable\"/>\n"
           "    <sub-class-of type=\"application/x-iso9660-image\"/>\n"
           "    <generic-icon name=\"" + s_icon_name + "\"/>\n"
           "    <magic priority=\"100\">\n"
           "      <match value=\"ELF\" type=\"string\" offset=\"1\">\n"
           "        <match value=\"0x41\" type=\"byte\" offset=\"8\">\n"
           "          <match value=\"0x49\" type=\"byte\" offset=\"9\">\n"
           "            <match value=\"0x01\" type=\"byte\" offset=\"10\"/>\n"
           "          </match>\n"
           "        </match>\n"
           "      </match>\n"
           "    </magic>\n"
           "    <glob pattern=\"*.appimage\"/>\n"
           "    <glob pattern=\"*.AppImage\"/>\n"
           "  </mime-type>\n"
           "\n"
           "  <mime-type type=\"application/vnd.appimage\">\n"
           "    <comment>AppImage application bundle (Type 2)</comment>\n"
           "    <sub-class-of type=\"application/x-executable\"/>\n"
           "    <sub-class-of type=\"application/vnd.squashfs\"/>\n"
           "    <generic-icon name=\"" + s_icon_name + "\"/>\n"
           "    <magic priority=\"100\">\n"
           "      <match value=\"ELF\" type=\"string\" offset=\"1\">\n"
           "        <match value=\"0x41\" type=\"byte\" offset=\"8\">\n"
           "          <match value=\"0x49\" type=\"byte\" offset=\"9\">\n"
           "            <match value=\"0x02\" type=\"byte\" offset=\"10\"/>\n"
           "          </match>\n"
           "        </match>\n"
           "      </match>\n"
           "    </magic>\n"
           "    <glob pattern=\"*.appimage\"/>\n"
           "    <glob pattern=\"*.AppImage\"/>\n"
           "  </mime-type>\n"
           "\n"
           "</mime-info>\n";
}
// The length of ".AppImage", used to recognise an AppImage path in a command line.
constexpr std::size_t APPIMAGE_SUFFIX_LENGTH = 9;
constexpr std::size_t MAX_COMMAND_OUTPUT_BYTES = 1024U * 1024U;

void print_usage(std::ostream &o_out) {
    o_out << "usage: appimage-integrate <command> [options]\n"
          << "\n"
          << "commands:\n"
          << "  explain <AppImage>        show what this AppImage is and what install would write\n"
          << "  plan <AppImage>           print the install plan; change nothing\n"
          << "  install <AppImage>        integrate the AppImage into the desktop\n"
          << "  uninstall --identifier ID [--remove-appimage]\n"
          << "  list                      list AppImages integrated by this tool\n"
          << "  refresh                   rewrite every recorded launcher from its embedded entry\n"
          << "  migrate <launcher>        adopt a launcher another tool wrote for an AppImage\n"
          << "  update [--check|--rollback] ask the update information, and with --yes\n"
          << "                            replace the file with what the transport offers\n"
          << "  windows                   list running AppImages and their window classes\n"
          << "  run <AppImage> [args...]  run once, without integrating\n"
          << "  audit [--check]           report desktop integration inconsistencies\n"
          << "  handler status            show the current *.AppImage handler\n"
          << "  handler install           make this tool the *.AppImage handler\n"
          << "  handler uninstall         restore the previous *.AppImage handler\n"
          << "  handle [--update] <AppImage>\n"
          << "                            the handler entry point (double-click); --update\n"
          << "                            opens the activator as if Update was selected\n"
          << "\n"
          << "options:\n"
          << "  --install-dir DIR         where the AppImage is placed (default ~/Applications)\n"
          << "  --desktop-file-name NAME  override the desktop file name (the ID)\n"
          << "  --exec-args ARGUMENTS     extra arguments inserted into Exec\n"
          << "  --wm-class CLASS          set StartupWMClass (refresh: for every launcher)\n"
          << "  --wm-class-from-window    read StartupWMClass from the running application\n"
          << "  --icon-name NAME          override the installed icon name\n"
          << "  --name NAME               set Name= in the launcher, for example to carry a version\n"
          << "  --ignore-signature        integrate although .sha256_sig does not match\n"
          << "  --no-move                 copy instead of move\n"
          << "  --no-icons                do not install icons\n"
          << "  --sandbox firejail        start it under firejail, if firejail is installed\n"
          << "  --replace                 replace an existing launcher for this application\n"
          << "  --add                     install alongside an existing launcher\n"
          << "  --extract-and-run         for run: force APPIMAGE_EXTRACT_AND_RUN=1; for\n"
          << "                            install: persist it in the launcher\n"
          << "  --detached                for run: start in a new session and report the pid\n"
          << "  --json                    machine-readable output where supported\n"
          << "  --yes                     do not ask before writing\n"
          << "  --dry-run                 for refresh and update: show the work, write nothing\n"
          << "  --check                   for update and audit: ask the transport, change nothing\n"
          << "  --all                     for update: every AppImage this tool integrated\n"
          << "  --notify                  for update: show the result in a desktop notification\n"
          << "  --no-backup               for update: remove the previous file instead of\n"
          << "                            keeping it as <name>.previous\n"
          << "  --force                   for update: take the offered file although the check\n"
          << "                            cannot show that it is newer\n"
          << "  --rollback                for update: put the previous file, launcher, and\n"
          << "                            record back\n"
          << "  --version                 print the build-time version\n";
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
        if (!s_directory.empty()
            && 0 == access((s_directory + "/" + s_command).c_str(), X_OK)) {
            return true;
        }
        if (std::string::npos == i_end) {
            break;
        }
        i_start = i_end + 1;
    }
    return false;
}

// Run a command for its exit status only, with its output discarded.
// Locate the graphical activator next to the tool, or in the build tree. The
// pre-conversion names are still accepted, so an older install keeps working.
std::string handler_ui_program(const std::string &s_tool) {
    const fs::path o_tool(s_tool);
    const fs::path o_repository = o_tool.parent_path().parent_path().parent_path();
    const std::vector<fs::path> o_candidates = {
        o_tool.parent_path() / "appimage-activator",
        o_tool.parent_path().parent_path() / "appimage-activator",
        o_repository / "dataflow.out/build/appimage-activator",
        // The earlier Python dialog, if it is the only one installed.
        o_tool.parent_path() / "appimage_activator_ui.py",
        o_tool.parent_path() / "appimage_handler_ui.py",
    };
    for (const fs::path &o_candidate : o_candidates) {
        std::error_code o_error;
        if (fs::exists(o_candidate, o_error)) {
            return o_candidate.string();
        }
    }
    return {};
}

// Run a command directly (no shell), capturing stdout while discarding stderr.
bool capture_command_stdout(const std::vector<std::string> &o_arguments, std::string &o_output,
                            int &i_status) {
    o_output.clear();
    i_status = -1;
    if (o_arguments.empty()) {
        return false;
    }
    int i_pipe[2];
    if (0 != pipe(i_pipe)) {
        return false;
    }
    const pid_t i_child = fork();
    if (0 > i_child) {
        close(i_pipe[0]);
        close(i_pipe[1]);
        return false;
    }
    if (0 == i_child) {
        dup2(i_pipe[1], STDOUT_FILENO);
        const int i_null = open("/dev/null", O_WRONLY);
        if (0 <= i_null) {
            dup2(i_null, STDERR_FILENO);
            close(i_null);
        }
        close(i_pipe[0]);
        close(i_pipe[1]);
        std::vector<char *> o_argv;
        o_argv.reserve(o_arguments.size() + 1);
        for (const std::string &s_argument : o_arguments) {
            o_argv.push_back(const_cast<char *>(s_argument.c_str()));
        }
        o_argv.push_back(nullptr);
        execvp(o_argv[0], o_argv.data());
        _exit(127);
    }
    close(i_pipe[1]);
    char s_buffer[512];
    bool b_too_large = false;
    while (true) {
        const ssize_t i_count = read(i_pipe[0], s_buffer, sizeof(s_buffer));
        if (0 < i_count) {
            const std::size_t u_count = static_cast<std::size_t>(i_count);
            if (MAX_COMMAND_OUTPUT_BYTES < o_output.size()
                || MAX_COMMAND_OUTPUT_BYTES - o_output.size() < u_count) {
                b_too_large = true;
                break;
            }
            o_output.append(s_buffer, u_count);
        } else if (0 == i_count) {
            break;
        } else if (EINTR != errno) {
            break;
        }
    }
    close(i_pipe[0]);
    if (b_too_large) {
        kill(i_child, SIGKILL);
    }
    int i_wait_status = 0;
    while (0 > waitpid(i_child, &i_wait_status, 0)) {
        if (EINTR != errno) {
            return false;
        }
    }
    if (b_too_large) {
        o_output.clear();
        i_status = -1;
        return false;
    }
    i_status = WIFEXITED(i_wait_status) ? WEXITSTATUS(i_wait_status) : -1;
    return true;
}

std::string capture_command(const std::vector<std::string> &o_arguments) {
    std::string s_result;
    int i_status = 0;
    if (!capture_command_stdout(o_arguments, s_result, i_status)) {
        return {};
    }
    while (!s_result.empty() && ('\n' == s_result.back() || '\r' == s_result.back())) {
        s_result.pop_back();
    }
    return s_result;
}

// Refresh the icon theme cache after an icon is installed or removed; GTK keeps
// using a stale cache and then never sees the new icon.
void refresh_icon_cache(const std::string &s_theme_directory) {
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
    const std::string s_result = capture_command({s_tool, "-f", "-t", s_theme_directory});
    static_cast<void>(s_result);
}

std::string tool_path(const appimage_integrator_c &o_integrator) {
    const char *p_home = std::getenv("HOME");
    if (nullptr != p_home && '\0' != p_home[0] && fs::path(p_home).is_absolute()) {
        const std::string s_installed =
            (fs::path(p_home) / ".local/bin/appimage-integrate").string();
        std::error_code o_installed_error;
        if (fs::is_regular_file(s_installed, o_installed_error) && !o_installed_error
            && 0 == access(s_installed.c_str(), X_OK)) {
            return s_installed;
        }
    }
    std::error_code o_error;
    const fs::path o_self = fs::read_symlink("/proc/self/exe", o_error);
    if (!o_error) {
        return o_self.string();
    }
    static_cast<void>(o_integrator);
    return "appimage-integrate";
}

std::string embedded_name(const std::string &s_appimage_path) {
    using gnome_appimage::appimage::appimage_detection_e;
    using gnome_appimage::appimage::appimage_info_o;
    using gnome_appimage::appimage::appimage_reader_c;
    using gnome_appimage::appimage::squashfs_reader_c;
    using gnome_appimage::desktop::desktop_entry_file_o;
    using gnome_appimage::desktop::desktop_entry_reader_c;

    appimage_info_o o_info;
    if (!appimage_reader_c::appimage_reader_read(s_appimage_path, o_info)
        || appimage_detection_e::type2 != o_info.detection || !o_info.has_squashfs) {
        return {};
    }
    squashfs_reader_c o_reader;
    std::string s_error;
    if (!o_reader.payload_reader_open(s_appimage_path, o_info.payload_offset, s_error)) {
        return {};
    }
    std::vector<gnome_appimage::appimage::squashfs_entry_o> o_desktop_entries;
    if (!o_reader.payload_reader_list_root_files_with_extension(".desktop", o_desktop_entries, s_error)
        || o_desktop_entries.empty()) {
        return {};
    }
    std::string s_content;
    if (!o_reader.payload_reader_read_file(o_desktop_entries[0].path, s_content, s_error)) {
        return {};
    }
    desktop_entry_file_o o_entry;
    std::vector<gnome_appimage::desktop::desktop_entry_diagnostic_o> o_diagnostics;
    desktop_entry_reader_c::desktop_entry_reader_parse_text(s_content, o_entry, o_diagnostics);
    return o_entry.desktop_entry_file_value("Desktop Entry", "Name").value_or(std::string());
}

bool output_supports_emphasis() {
    if (nullptr != std::getenv("NO_COLOR")) {
        return false;
    }
    const char *p_force = std::getenv("CLICOLOR_FORCE");
    if (nullptr != p_force && '\0' != p_force[0] && '0' != p_force[0]) {
        return true;
    }
    if (0 == isatty(STDOUT_FILENO)) {
        return false;
    }
    const char *p_term = std::getenv("TERM");
    return nullptr != p_term && 0 != std::strcmp(p_term, "dumb");
}

void print_advisory_line(const char *s_prefix, const char *s_style,
                         const std::string &s_text) {
    if (output_supports_emphasis()) {
        std::cout << "\033[" << s_style << 'm' << s_prefix << "\033[0m ";
    } else {
        std::cout << s_prefix << ' ';
    }
    std::cout << s_text << '\n';
}

void print_plan_advisories(const integration_plan_o &o_plan) {
    if (o_plan.warnings.empty() && o_plan.notes.empty()) {
        return;
    }
    std::cout << '\n';
    for (const std::string &s_warning : o_plan.warnings) {
        print_advisory_line("warning:", "1;33", s_warning);
    }
    for (const std::string &s_note : o_plan.notes) {
        print_advisory_line("note:", "1", s_note);
    }
}

void print_plan_text(const integration_plan_o &o_plan) {
    std::cout << "this-run: " << (o_plan.mode.empty() ? "(unknown)" : o_plan.mode) << '\n'
              << "appimage: " << o_plan.appimage_path << '\n'
              << "installed: " << o_plan.installed_path << '\n'
              << "identifier: " << o_plan.identifier << '\n'
              << "desktop-id: " << o_plan.desktop_id << '\n'
              << "desktop-entry: " << o_plan.desktop_entry_path << '\n'
              << "manifest: " << o_plan.manifest_path << '\n'
              << "icon-name: " << o_plan.icon_name << '\n'
              << "exec: " << o_plan.exec_command << '\n'
              << "field-code: " << o_plan.field_code << '\n'
              << "embedded-desktop: " << o_plan.embedded_desktop_path << '\n'
              << "startup-wm-class: "
              << (o_plan.startup_wm_class.empty() ? "(none)" : o_plan.startup_wm_class)
              << (o_plan.startup_wm_class_is_explicit ? "  (set explicitly, kept over the embedded entry)" : "")
              << '\n';
    std::cout << "signature: " << (o_plan.signature.empty() ? "(absent)" : o_plan.signature)
              << '\n';
    std::cout << "can-run: " << (o_plan.can_run ? "yes" : "no");
    if (!o_plan.can_run) {
        std::cout << " (" << o_plan.run_problem << ")";
    }
    std::cout << '\n';
    if (integration_sandbox_e::none != o_plan.sandbox) {
        std::cout << "sandbox: " << integration_sandbox_name(o_plan.sandbox) << '\n';
    }
    if (o_plan.extract_and_run) {
        std::cout << "extract-and-run: yes\n";
    }
    // How the runtime starts, which is what decides whether the click works on a machine
    // that has no FUSE device or no libfuse2.
    if (o_plan.mounts_with_fuse) {
        std::string s_needs;
        for (const std::string &s_library : o_plan.fuse_libraries) {
            s_needs += s_needs.empty() ? s_library : ", " + s_library;
        }
        std::cout << "runtime-mount: FUSE"
                  << (s_needs.empty() ? " (the runtime links it itself)"
                                      : " (needs " + s_needs + ")")
                  << '\n';
    }
    std::cout << "mime-types:";
    for (const std::string &s_type : o_plan.mime_types) {
        std::cout << ' ' << s_type;
    }
    std::cout << '\n';
    if (!o_plan.icons.empty()) {
        std::cout << "icons:\n";
        for (const integration_icon_o &o_icon : o_plan.icons) {
            std::cout << "  " << o_icon.size_directory << " " << o_icon.extension << "  "
                      << o_icon.source_in_payload << " -> " << o_icon.installed_name
                      << o_icon.extension << '\n';
        }
    }
    if (!o_plan.mime_package_files.empty()) {
        std::cout << "mime-packages:\n";
        for (const auto &o_package : o_plan.mime_package_files) {
            std::cout << "  " << o_package.source_in_payload << " -> "
                      << o_package.installed_name << '\n';
        }
    }
    if (!o_plan.appstream_package_files.empty()) {
        std::cout << "appstream:\n";
        for (const auto &o_package : o_plan.appstream_package_files) {
            std::cout << "  " << o_package.source_in_payload << " -> "
                      << o_package.installed_name << "  (" << o_package.component_id << ")\n";
        }
    }
    std::cout << "actions:\n";
    for (const auto &o_action : o_plan.actions) {
        std::cout << "  " << o_action.description << ": "
                  << (o_action.target_path.empty() ? o_action.source_path : o_action.target_path)
                  << '\n';
    }
}

void print_plan_json(const integration_plan_o &o_plan) {
    using gnome_appimage::tools::json_escape;
    std::cout << "{\"appimage\":\"" << json_escape(o_plan.appimage_path) << "\",\"installed\":\""
              << json_escape(o_plan.installed_path) << "\",\"mode\":\""
              << json_escape(o_plan.mode) << "\",\"identifier\":\""
              << json_escape(o_plan.identifier) << "\",\"desktop_id\":\""
              << json_escape(o_plan.desktop_id) << "\",\"desktop_entry\":\""
              << json_escape(o_plan.desktop_entry_path) << "\",\"icon_name\":\""
              << json_escape(o_plan.icon_name) << "\",\"exec\":\""
              << json_escape(o_plan.exec_command) << "\",\"extract_and_run\":"
              << (o_plan.extract_and_run ? "true" : "false")
              << ",\"startup_wm_class\":\""
              << json_escape(o_plan.startup_wm_class) << "\",\"startup_wm_class_source\":\""
              << (o_plan.startup_wm_class_is_explicit ? "explicit" : "embedded")
              << "\",\"can_run\":" << (o_plan.can_run ? "true" : "false")
              << ",\"run_problem\":\"" << json_escape(o_plan.run_problem)
              << "\",\"icons\":[";
    bool b_first = true;
    for (const integration_icon_o &o_icon : o_plan.icons) {
        if (!b_first) {
            std::cout << ',';
        }
        b_first = false;
        std::cout << "{\"size\":\"" << json_escape(o_icon.size_directory) << "\",\"extension\":\""
                  << json_escape(o_icon.extension) << "\",\"source\":\""
                  << json_escape(o_icon.source_in_payload) << "\"}";
    }
    std::cout << "],\"warnings\":[";
    b_first = true;
    for (const std::string &s_warning : o_plan.warnings) {
        if (!b_first) {
            std::cout << ',';
        }
        b_first = false;
        std::cout << '"' << json_escape(s_warning) << '"';
    }
    std::cout << "]}\n";
}

bool appimaged_is_running();
std::vector<std::string> mount_reasons_for_file(const std::string &s_path);
std::string window_class_for_appimage(const std::string &s_path, std::string &s_source,
                                      std::string &s_error);

integration_options_o options_from(const std::string &s_install_dir,
                                  const std::string &s_desktop_file_name,
                                  const std::string &s_exec_args,
                                  const std::string &s_wm_class,
                                  const std::string &s_icon_name,
                                  const std::string &s_name,
                                  bool b_ignore_signature,
                                  bool b_move,
                                  bool b_icons,
                                  integration_conflict_policy_e e_policy,
                                  integration_sandbox_e e_sandbox
                                  = integration_sandbox_e::none,
                                  bool b_extract_and_run = false) {
    integration_options_o o_options;
    o_options.install_directory = s_install_dir;
    o_options.desktop_file_name = s_desktop_file_name;
    o_options.extra_exec_arguments = s_exec_args;
    o_options.startup_wm_class_override = s_wm_class;
    o_options.icon_name_override = s_icon_name;
    o_options.name_override = s_name;
    o_options.ignore_signature = b_ignore_signature;
    o_options.move_appimage = b_move;
    o_options.write_icons = b_icons;
    o_options.conflict_policy = e_policy;
    o_options.sandbox = e_sandbox;
    o_options.extract_and_run = b_extract_and_run;
    o_options.appimaged_running = appimaged_is_running();
    return o_options;
}

bool plan_with_running_class(const appimage_integrator_c &o_integrator,
                             const std::string &s_path,
                             integration_options_o &o_options,
                             integration_plan_o &o_plan) {
    const bool b_valid = o_integrator.appimage_integrator_plan(s_path, o_options, o_plan);
    if (!b_valid || !o_options.startup_wm_class_override.empty()
        || o_plan.startup_wm_class_is_explicit) {
        return b_valid;
    }
    std::string s_source;
    std::string s_error;
    const std::string s_class = window_class_for_appimage(s_path, s_source, s_error);
    if (s_class.empty()) {
        if (std::string::npos != s_error.find("more than one window class")) {
            o_plan.notes.push_back(
                "more than one window class is running; pass --wm-class CLASS to choose one");
        }
        return true;
    }
    integration_options_o o_with_class = o_options;
    o_with_class.startup_wm_class_override = s_class;
    integration_plan_o o_replanned;
    if (!o_integrator.appimage_integrator_plan(s_path, o_with_class, o_replanned)) {
        return true;
    }
    o_replanned.notes.push_back("read StartupWMClass=" + s_class + " from " + s_source
                                + " because the application is running");
    o_options = std::move(o_with_class);
    o_plan = std::move(o_replanned);
    return true;
}

int command_plan_or_explain(const std::string &s_path,
                            const integration_options_o &o_options,
                            bool b_json) {
    const appimage_integrator_c o_integrator;
    integration_options_o o_effective = o_options;
    if (o_effective.tool_path.empty()) {
        o_effective.tool_path = tool_path(o_integrator);
    }
    integration_plan_o o_plan;
    if (!plan_with_running_class(o_integrator, s_path, o_effective, o_plan)) {
        std::cerr << "error: " << o_plan.error << '\n';
        return EXIT_ERROR;
    }
    if (b_json) {
        print_plan_json(o_plan);
    } else {
        print_plan_text(o_plan);
        std::cout << "desktop-entry-contents:\n" << o_plan.desktop_entry_text;
        if (!o_plan.desktop_entry_text.empty() && '\n' != o_plan.desktop_entry_text.back()) {
            std::cout << '\n';
        }
        print_plan_advisories(o_plan);
    }
    return EXIT_OK;
}

// Machine-readable description, used by the graphical handler.
int command_explain_json(const std::string &s_path, const integration_options_o &o_options) {
    using gnome_appimage::appimage::update_information_o;
    using gnome_appimage::tools::json_escape;
    const appimage_integrator_c o_integrator;
    integration_options_o o_effective = o_options;
    if (o_effective.tool_path.empty()) {
        o_effective.tool_path = tool_path(o_integrator);
    }
    integration_plan_o o_plan;
    const bool b_valid = plan_with_running_class(o_integrator, s_path, o_effective, o_plan);
    const update_information_o o_update =
        understand_update_information(o_plan.update_information);
    std::cout << "{\"path\":\"" << json_escape(s_path) << "\""
              << ",\"name\":\"" << json_escape(o_plan.name) << "\""
              << ",\"generic_name\":\"" << json_escape(o_plan.generic_name) << "\""
              << ",\"comment\":\"" << json_escape(o_plan.comment) << "\""
              << ",\"version\":\"" << json_escape(o_plan.version) << "\""
              << ",\"version_source\":\"" << json_escape(o_plan.version_source) << "\""
              << ",\"installed_version\":\"" << json_escape(o_plan.installed_version) << "\""
              << ",\"version_relation\":\"" << json_escape(o_plan.version_relation) << "\""
              << ",\"detection\":\"" << json_escape(o_plan.detection_name) << "\""
              << ",\"file_size\":" << o_plan.file_size
              << ",\"payload_size\":" << o_plan.payload_size
              << ",\"payload_offset\":" << o_plan.payload_offset
              << ",\"signature\":\"" << json_escape(o_plan.signature) << "\""
              << ",\"signature_stored\":\"" << json_escape(o_plan.signature_stored) << "\""
              << ",\"signature_computed\":\"" << json_escape(o_plan.signature_computed) << "\""
              << ",\"signature_mismatch\":" << (o_plan.signature_mismatch ? "true" : "false")
              << ",\"sandbox\":\"" << json_escape(integration_sandbox_name(o_plan.sandbox)) << "\""
              << ",\"sandbox_available\":" << (integration_sandbox_is_available(o_plan.sandbox) ? "true" : "false")
              << ",\"extract_and_run\":" << (o_plan.extract_and_run ? "true" : "false")
              << ",\"firejail_available\":" << (command_exists("firejail") ? "true" : "false")
              << ",\"mounts_with_fuse\":" << (o_plan.mounts_with_fuse ? "true" : "false")
              << ",\"fuse_libraries\":[";
    {
        bool b_first_library = true;
        for (const std::string &s_library : o_plan.fuse_libraries) {
            if (!b_first_library) {
                std::cout << ',';
            }
            b_first_library = false;
            std::cout << '"' << json_escape(s_library) << '"';
        }
    }
    std::cout << "]" 
              << ",\"compression\":\"" << json_escape(o_plan.compression_name) << "\""
              << ",\"update_information\":\"" << json_escape(o_plan.update_information) << "\""
              << ",\"update_usable\":" << (o_update.usable ? "true" : "false")
              << ",\"update_description\":\"" << json_escape(o_update.description)
              << "\",\"update_problem\":\"" << json_escape(o_update.problem) << "\""
              << ",\"identifier\":\"" << json_escape(o_plan.identifier) << "\""
              << ",\"desktop_id\":\"" << json_escape(o_plan.desktop_id) << "\""
              << ",\"installed\":\"" << json_escape(o_plan.installed_path) << "\""
              << ",\"icon_name\":\"" << json_escape(o_plan.icon_name) << "\""
              << ",\"provides_icon\":" << (o_plan.icons.empty() ? "false" : "true")
              << ",\"exec\":\"" << json_escape(o_plan.exec_command) << "\""
              << ",\"startup_wm_class\":\"" << json_escape(o_plan.startup_wm_class) << "\""
              << ",\"embedded_desktop\":\"" << json_escape(o_plan.embedded_desktop_path) << "\""
              << ",\"desktop_entry\":\"" << json_escape(o_plan.desktop_entry_text) << "\""
              << ",\"mode\":\"" << json_escape(o_plan.mode) << "\""
              << ",\"mode_kind\":\"" << json_escape(o_plan.mode_kind) << "\""
              << ",\"valid\":" << (b_valid ? "true" : "false")
              << ",\"can_run\":" << (o_plan.can_run ? "true" : "false")
              << ",\"run_problem\":\"" << json_escape(o_plan.run_problem) << "\""
              << ",\"error\":\"" << json_escape(o_plan.error) << "\""
              << ",\"conflicts\":[";
    bool b_first = true;
    for (const integration_conflict_o &o_conflict : o_plan.conflicts) {
        if (!b_first) {
            std::cout << ',';
        }
        b_first = false;
        std::cout << "{\"desktop_id\":\"" << json_escape(o_conflict.desktop_id)
                  << "\",\"path\":\"" << json_escape(o_conflict.path)
                  << "\",\"name\":\"" << json_escape(o_conflict.name)
                  << "\",\"appimage\":\"" << json_escape(o_conflict.appimage_path)
                  << "\",\"icon\":\"" << json_escape(o_conflict.icon)
                  << "\",\"wm_class\":\"" << json_escape(o_conflict.wm_class)
                  << "\",\"version\":\"" << json_escape(o_conflict.version)
                  << "\",\"origin\":\"" << json_escape(o_conflict.origin)
                  << "\",\"managed\":" << (o_conflict.managed ? "true" : "false")
                  << ",\"upgrade\":" << (o_conflict.upgrade ? "true" : "false")
                  << ",\"repair\":" << (o_conflict.repair ? "true" : "false")
                  << ",\"exec_exists\":" << (o_conflict.exec_exists ? "true" : "false") << '}';
    }
    std::cout << "],\"warnings\":[";
    b_first = true;
    for (const std::string &s_warning : o_plan.warnings) {
        if (!b_first) {
            std::cout << ',';
        }
        b_first = false;
        std::cout << '"' << json_escape(s_warning) << '"';
    }
    std::cout << "],\"explanations\":[";
    b_first = true;
    for (const std::string &s_explanation : o_plan.explanations) {
        if (!b_first) {
            std::cout << ',';
        }
        b_first = false;
        std::cout << '"' << json_escape(s_explanation) << '"';
    }
    std::cout << "],\"desktop_integration_optout\":[";
    b_first = true;
    for (const integration_optout_o &o_optout : o_plan.optouts) {
        if (!b_first) {
            std::cout << ',';
        }
        b_first = false;
        std::cout << "{\"condition\":\"" << json_escape(o_optout.condition)
                  << "\",\"consequence\":\"" << json_escape(o_optout.consequence) << "\"}";
    }
    std::cout << "],\"appstream_components\":[";
    b_first = true;
    for (const integration_appstream_package_o &o_package : o_plan.appstream_package_files) {
        if (!b_first) {
            std::cout << ',';
        }
        b_first = false;
        std::cout << "{\"id\":\"" << json_escape(o_package.component_id)
                  << "\",\"source\":\"" << json_escape(o_package.source_in_payload)
                  << "\",\"installed\":\"" << json_escape(o_package.installed_name) << "\"}";
    }
    std::cout << "]}\n";
    return b_valid ? EXIT_OK : EXIT_ERROR;
}

int command_explain(const std::string &s_path, const integration_options_o &o_options) {
    const appimage_integrator_c o_integrator;
    integration_options_o o_effective = o_options;
    integration_plan_o o_plan;
    const bool b_valid = plan_with_running_class(o_integrator, s_path, o_effective, o_plan);
    std::cout << o_integrator.appimage_integrator_describe(s_path, o_effective);
    return b_valid ? EXIT_OK : EXIT_ERROR;
}

int command_install(const std::string &s_path,
                    const integration_options_o &o_options,
                    bool b_assume_yes) {
    const appimage_integrator_c o_integrator;
    integration_options_o o_effective = o_options;
    if (o_effective.tool_path.empty()) {
        o_effective.tool_path = tool_path(o_integrator);
    }
    integration_plan_o o_plan;
    if (!plan_with_running_class(o_integrator, s_path, o_effective, o_plan)) {
        std::cerr << "error: " << o_plan.error << '\n';
        return EXIT_ERROR;
    }
    print_plan_text(o_plan);
    std::cout << "desktop-entry-contents:\n" << o_plan.desktop_entry_text;
    if (!o_plan.desktop_entry_text.empty() && '\n' != o_plan.desktop_entry_text.back()) {
        std::cout << '\n';
    }
    bool b_advisories_printed = false;
    if (!b_assume_yes) {
        if (0 == isatty(STDIN_FILENO)) {
            print_plan_advisories(o_plan);
            std::cerr << "error: refusing to write without --yes on a non-interactive input\n";
            return EXIT_ERROR;
        }
        print_plan_advisories(o_plan);
        b_advisories_printed = true;
        std::cout << "Proceed with these changes? [y/N] " << std::flush;
        std::string s_answer;
        std::getline(std::cin, s_answer);
        if ("y" != s_answer && "Y" != s_answer) {
            std::cout << "cancelled\n";
            return EXIT_OK;
        }
    }

    std::string s_error;
    if (!o_integrator.appimage_integrator_install(o_plan, s_error)) {
        if (!b_advisories_printed) {
            print_plan_advisories(o_plan);
        }
        std::cerr << "error: " << s_error << '\n';
        return EXIT_ERROR;
    }
    std::cout << "installed: " << o_plan.desktop_entry_path << '\n'
              << "appimage: " << o_plan.installed_path << '\n'
              << "identifier: " << o_plan.identifier << '\n';
    if (!b_advisories_printed) {
        print_plan_advisories(o_plan);
    }
    return EXIT_OK;
}

int command_uninstall(const std::string &s_identifier, bool b_remove_appimage) {
    const appimage_integrator_c o_integrator;
    std::string s_error;
    if (!o_integrator.appimage_integrator_uninstall(s_identifier, b_remove_appimage, s_error)) {
        std::cerr << "error: " << s_error << '\n';
        return EXIT_ERROR;
    }
    std::cout << "uninstalled: " << s_identifier << '\n';
    return EXIT_OK;
}

int command_list(bool b_json) {
    const appimage_integrator_c o_integrator;
    const std::vector<installed_appimage_o> o_installed = o_integrator.appimage_integrator_list_installed();
    if (b_json) {
        std::cout << '[';
    }
    bool b_first = true;
    for (const installed_appimage_o &o_entry : o_installed) {
        std::error_code o_exists_error;
        const bool b_missing = !fs::exists(o_entry.appimage_path, o_exists_error);
        if (b_json) {
            if (!b_first) {
                std::cout << ',';
            }
            std::cout << "{\"identifier\":\""
                      << gnome_appimage::tools::json_escape(o_entry.identifier)
                      << "\",\"appimage\":\""
                      << gnome_appimage::tools::json_escape(o_entry.appimage_path)
                      << "\",\"desktop_entry\":\""
                      << gnome_appimage::tools::json_escape(o_entry.desktop_entry_path)
                      << "\",\"version\":\""
                      << gnome_appimage::tools::json_escape(o_entry.version)
                      << "\",\"version_source\":\""
                      << gnome_appimage::tools::json_escape(o_entry.version_source)
                      << "\",\"update_information\":\""
                      << gnome_appimage::tools::json_escape(o_entry.update_information)
                      << "\",\"integrated_at\":\""
                      << gnome_appimage::tools::json_escape(o_entry.integrated_at)
                      << "\",\"previous_appimage_path\":\""
                      << gnome_appimage::tools::json_escape(o_entry.previous_appimage_path)
                      << "\",\"missing\":" << (b_missing ? "true" : "false") << "}";
        } else {
            std::cout << o_entry.identifier << '\t' << o_entry.appimage_path << '\t'
                      << o_entry.desktop_entry_path
                      << (b_missing ? "\t[MISSING: the launcher points at a file that is not "
                                      "there]"
                                    : "")
                      << '\n';
        }
        b_first = false;
    }
    if (b_json) {
        std::cout << "]\n";
    }
    return EXIT_OK;
}

// has_display() and the JSON writer are defined further down the file.
bool has_display();

std::string trim_spaces(const std::string &s_text) {
    const std::size_t i_first = s_text.find_first_not_of(" \t\r\n");
    if (std::string::npos == i_first) {
        return {};
    }
    return s_text.substr(i_first, s_text.find_last_not_of(" \t\r\n") - i_first + 1);
}

// -- running windows and AppImage processes ------------------------------------
//
// GNOME does not let other programs enumerate windows: the shell owns the window
// list and its Introspect.GetWindows method answers "GetWindows is not allowed"
// (GNOME Shell 46, js/dbusServices/shellIntrospect.js).  Hyprland, the compositor
// OMarchy uses, does let them: `hyprctl -j clients` lists every window with its
// class, title, pid, and address.  Three sources are used, in order:
//
//   * Hyprland clients, whose class is the Wayland application id or the XWayland
//     WM_CLASS class the dock and launcher match on;
//   * X11 and XWayland clients on other desktops, which xlsclients and xprop can
//     see, with the WM_CLASS the dock matches on;
//   * the processes themselves, which name the app an AppImage runs.  GTK sets a
//     Wayland window's application id from the GtkApplication id when there is one
//     and from the program name otherwise, so the executable's basename is the id
//     an AppImage whose app does not use GtkApplication will report.

// One running AppImage, with whatever the window system says about it.
struct running_appimage_o {
    std::string appimage;
    int i_pid = 0;
    std::string process;
    std::string executable;
    std::string window_id;
    std::string window_instance;
    std::string window_class;
    std::string title;
};

std::string read_proc_text(const std::string &s_path) {
    std::ifstream o_input(s_path);
    if (!o_input) {
        return {};
    }
    std::ostringstream o_buffer;
    o_buffer << o_input.rdbuf();
    return o_buffer.str();
}

std::vector<std::string> read_command_line(int i_pid) {
    std::vector<std::string> o_arguments;
    const std::string s_raw = read_proc_text("/proc/" + std::to_string(i_pid) + "/cmdline");
    std::string s_current;
    for (const char c_character : s_raw) {
        if ('\0' == c_character) {
            if (!s_current.empty()) {
                o_arguments.push_back(s_current);
                s_current.clear();
            }
            continue;
        }
        s_current += c_character;
    }
    if (!s_current.empty()) {
        o_arguments.push_back(s_current);
    }
    return o_arguments;
}

std::string process_executable(int i_pid) {
    std::error_code o_error;
    const fs::path o_target =
        fs::read_symlink("/proc/" + std::to_string(i_pid) + "/exe", o_error);
    return o_error ? std::string() : o_target.string();
}

int process_parent(int i_pid) {
    // /proc/<pid>/stat: pid (comm) state ppid ..., and comm may contain spaces.
    const std::string s_stat = read_proc_text("/proc/" + std::to_string(i_pid) + "/stat");
    const std::size_t i_close = s_stat.rfind(')');
    if (std::string::npos == i_close || i_close + 3 > s_stat.size()) {
        return 0;
    }
    std::istringstream o_fields(s_stat.substr(i_close + 1));
    std::string s_state;
    int i_parent = 0;
    o_fields >> s_state >> i_parent;
    return i_parent;
}

// An executable path inside a mounted or extracted AppImage.
bool is_appimage_internal_path(const std::string &s_path) {
    return std::string::npos != s_path.find("/.mount_")
           || std::string::npos != s_path.find("/appimage_extracted_");
}

// One KEY=value entry from a process environment, which /proc stores NUL-separated.
std::string process_environment_value(int i_pid, const std::string &s_key) {
    const std::string s_environment =
        read_proc_text("/proc/" + std::to_string(i_pid) + "/environ");
    const std::string s_prefix = s_key + "=";
    std::size_t i_start = 0;
    while (i_start < s_environment.size()) {
        const std::size_t i_end = s_environment.find('\0', i_start);
        const std::string s_entry = s_environment.substr(
            i_start, std::string::npos == i_end ? std::string::npos : i_end - i_start);
        if (0 == s_entry.compare(0, s_prefix.size(), s_prefix)) {
            return s_entry.substr(s_prefix.size());
        }
        if (std::string::npos == i_end) {
            break;
        }
        i_start = i_end + 1;
    }
    return {};
}

bool looks_like_appimage_path(const std::string &s_text) {
    return s_text.size() > APPIMAGE_SUFFIX_LENGTH
           && 0 == s_text.compare(s_text.size() - APPIMAGE_SUFFIX_LENGTH,
                                 APPIMAGE_SUFFIX_LENGTH, ".AppImage");
}

// The AppImage path named by a process's own program name or executable.  Only
// argv[0] counts: another argument that happens to end in .AppImage is not what
// the process is, or the activator opened on an AppImage would be mistaken for it
// and its own window would supply the window class.  The AppImage runtime puts the
// file in APPIMAGE for the payload, which is where the rest of the answer lives.
std::string appimage_from_process_start(int i_pid) {
    const std::vector<std::string> o_arguments = read_command_line(i_pid);
    if (!o_arguments.empty() && looks_like_appimage_path(o_arguments[0])) {
        return o_arguments[0];
    }
    const std::string s_executable = process_executable(i_pid);
    if (looks_like_appimage_path(s_executable)) {
        return s_executable;
    }
    return {};
}

// The AppImage a process belongs to.  The AppImage runtime puts the file in the
// APPIMAGE environment variable of everything it starts, and that survives the
// runtime process exiting, which is what happens in practice: the payload is
// reparented and no ancestor names the file any more.  The program name is checked
// first because it also covers the runtime process itself and a program started
// with an AppImage path as its argv[0]; the ancestry is the last resort.
std::string appimage_of_process(int i_pid) {
    const std::string s_from_start = appimage_from_process_start(i_pid);
    if (!s_from_start.empty()) {
        return s_from_start;
    }
    const std::string s_from_environment = process_environment_value(i_pid, "APPIMAGE");
    if (!s_from_environment.empty()) {
        return s_from_environment;
    }
    int i_current = process_parent(i_pid);
    for (int i_depth = 0; i_depth < 8 && 0 < i_current; i_depth++) {
        const std::string s_from_parent_start = appimage_from_process_start(i_current);
        if (!s_from_parent_start.empty()) {
            return s_from_parent_start;
        }
        const std::string s_parent_environment =
            process_environment_value(i_current, "APPIMAGE");
        if (!s_parent_environment.empty()) {
            return s_parent_environment;
        }
        const int i_parent = process_parent(i_current);
        if (i_parent == i_current) {
            break;
        }
        i_current = i_parent;
    }
    return {};
}

// A window found on the X display, whatever listed it.
struct x11_window_o {
    std::string id;
    std::string title;
    std::string instance;
    std::string window_class;
};

// The pid xprop reports for a window, and the AppImage that process belongs to.
void attach_window(std::vector<running_appimage_o> &o_running, const x11_window_o &o_window) {
    const std::string s_pid_text = capture_command({"xprop", "-id", o_window.id, "_NET_WM_PID"});
    const std::size_t i_digits = s_pid_text.find_last_not_of("0123456789");
    const int i_pid = std::string::npos == i_digits || i_digits + 1 >= s_pid_text.size()
                          ? 0
                          : std::atoi(s_pid_text.substr(i_digits + 1).c_str());
    const std::string s_appimage = 0 < i_pid ? appimage_of_process(i_pid) : std::string();
    if (s_appimage.empty()) {
        return;
    }
    running_appimage_o o_entry;
    o_entry.appimage = s_appimage;
    o_entry.i_pid = i_pid;
    o_entry.executable = process_executable(i_pid);
    o_entry.process = fs::path(o_entry.executable).filename().string();
    o_entry.window_id = o_window.id;
    o_entry.window_instance = o_window.instance;
    o_entry.window_class = o_window.window_class;
    o_entry.title = o_window.title;
    o_running.push_back(std::move(o_entry));
}

// Windows from xlsclients, which is the friendly form: it prints the window, its
// title, and the WM_CLASS the dock matches on.  It only lists windows a window
// manager has marked with WM_STATE, so it finds nothing on a bare X server.
std::size_t attach_xlsclients_windows(std::vector<running_appimage_o> &o_running,
                                      std::size_t i_before) {
    const std::string s_listing = capture_command({"xlsclients", "-l"});
    std::istringstream o_lines(s_listing);
    std::string s_line;
    x11_window_o o_window;
    const auto finish_window = [&]() {
        if (!o_window.id.empty()) {
            attach_window(o_running, o_window);
        }
        o_window = x11_window_o{};
    };
    while (std::getline(o_lines, s_line)) {
        const std::string s_trimmed = trim_spaces(s_line);
        if (0 == s_trimmed.rfind("Window ", 0)) {
            finish_window();
            o_window.id = trim_spaces(s_trimmed.substr(7));
            const std::size_t i_colon = o_window.id.find(':');
            if (std::string::npos != i_colon) {
                o_window.id = o_window.id.substr(0, i_colon);
            }
            continue;
        }
        if (0 == s_trimmed.rfind("Name:", 0)) {
            o_window.title = trim_spaces(s_trimmed.substr(5));
            continue;
        }
        if (0 == s_trimmed.rfind("Instance/Class:", 0)) {
            const std::string s_pair = trim_spaces(s_trimmed.substr(15));
            const std::size_t i_slash = s_pair.find('/');
            o_window.instance = std::string::npos == i_slash ? s_pair : s_pair.substr(0, i_slash);
            o_window.window_class =
                std::string::npos == i_slash ? s_pair : s_pair.substr(i_slash + 1);
            continue;
        }
    }
    finish_window();
    return o_running.size() - i_before;
}

// Windows from xwininfo's tree, for an X server with no window manager: every mapped
// window is listed with its title and its instance/class pair, WM_STATE or not.
std::size_t attach_xwininfo_windows(std::vector<running_appimage_o> &o_running,
                                    std::size_t i_before) {
    const std::string s_listing = capture_command({"xwininfo", "-root", "-tree"});
    std::istringstream o_lines(s_listing);
    std::string s_line;
    while (std::getline(o_lines, s_line)) {
        // 0x20000e "title": ("instance" "class")  1096x823+0+0  +0+0
        const std::string s_entry = trim_spaces(s_line);
        const std::size_t i_space = s_entry.find(' ');
        if (std::string::npos == i_space || 0 != s_entry.compare(0, 2, "0x")) {
            continue;
        }
        const std::size_t i_marker = s_entry.find(": (");
        if (std::string::npos == i_marker) {
            continue;
        }
        const std::size_t i_instance_open = s_entry.find('"', i_marker);
        const std::size_t i_instance_close = std::string::npos == i_instance_open
                                                ? std::string::npos
                                                : s_entry.find('"', i_instance_open + 1);
        const std::size_t i_class_open = std::string::npos == i_instance_close
                                             ? std::string::npos
                                             : s_entry.find('"', i_instance_close + 1);
        const std::size_t i_class_close = std::string::npos == i_class_open
                                              ? std::string::npos
                                              : s_entry.find('"', i_class_open + 1);
        if (std::string::npos == i_class_close) {
            continue;
        }
        x11_window_o o_window;
        o_window.id = s_entry.substr(0, i_space);
        const std::size_t i_title_open = s_entry.find('"');
        const std::size_t i_title_close = s_entry.rfind('"', i_marker);
        if (std::string::npos != i_title_open && i_title_close > i_title_open) {
            o_window.title =
                s_entry.substr(i_title_open + 1, i_title_close - i_title_open - 1);
        }
        o_window.instance =
            s_entry.substr(i_instance_open + 1, i_instance_close - i_instance_open - 1);
        o_window.window_class =
            s_entry.substr(i_class_open + 1, i_class_close - i_class_open - 1);
        if (o_window.window_class.empty()) {
            continue;
        }
        attach_window(o_running, o_window);
    }
    return o_running.size() - i_before;
}

// Every X11 or XWayland window that belongs to a running AppImage.
void attach_x11_windows(std::vector<running_appimage_o> &o_running) {
    if (!command_exists("xprop") || !has_display()) {
        return;
    }
    const std::size_t i_before = o_running.size();
    if (command_exists("xlsclients") && 0 < attach_xlsclients_windows(o_running, i_before)) {
        return;
    }
    // A bare X server, or a window no manager has marked: ask the tree directly.
    // Windows found this way come from the same server, so nothing is duplicated.
    if (command_exists("xwininfo")) {
        attach_xwininfo_windows(o_running, i_before);
    }
}

// Whether this session is Hyprland, which is what OMarchy runs.  The guidance
// printed when no window is found depends on it: Hyprland exposes its window
// list through hyprctl while GNOME exposes it only in Looking Glass.
bool hyprland_is_running() {
    const char *s_signature = std::getenv("HYPRLAND_INSTANCE_SIGNATURE");
    if (nullptr != s_signature && '\0' != s_signature[0]) {
        return true;
    }
    const char *s_desktop = std::getenv("XDG_CURRENT_DESKTOP");
    if (nullptr != s_desktop) {
        std::string s_lower(s_desktop);
        for (char &c_character : s_lower) {
            c_character = static_cast<char>(std::tolower(static_cast<unsigned char>(c_character)));
        }
        if (std::string::npos != s_lower.find("hyprland")
            || std::string::npos != s_lower.find("omarchy")) {
            return true;
        }
    }
    return command_exists("hyprctl");
}

// Windows from Hyprland's `clients` IPC answer.  It lists every toplevel,
// including native Wayland ones a GNOME session cannot enumerate.  `class` is
// the Wayland application id for a native Wayland client and the WM_CLASS class
// for an XWayland client; `initialClass` is the fallback when a window rule
// cleared it.  pid 0 means the client did not tell the compositor its process.
std::size_t attach_hyprland_windows(std::vector<running_appimage_o> &o_running,
                                    std::size_t i_before) {
    if (!command_exists("hyprctl")) {
        return 0;
    }
    std::string s_listing;
    int i_status = -1;
    if (!capture_command_stdout({"hyprctl", "-j", "clients"}, s_listing, i_status)
        || 0 != i_status) {
        return 0;
    }
    std::string s_parse_error;
    const gnome_appimage::json::value_c o_clients =
        gnome_appimage::json::value_c::value_parse(s_listing, s_parse_error);
    if (!o_clients.value_is_array()) {
        return 0;
    }
    for (const gnome_appimage::json::value_c &o_client : o_clients.value_items()) {
        if (!o_client.value_is_object()) {
            continue;
        }
        std::string s_window_class = o_client.value_string_or("class");
        if (s_window_class.empty()) {
            s_window_class = o_client.value_string_or("initialClass");
        }
        if (s_window_class.empty()) {
            continue;
        }
        const double d_pid = o_client.value_number_or("pid", 0.0);
        if (!(1.0 <= d_pid && d_pid <= 2147483647.0) || d_pid != std::floor(d_pid)) {
            continue;
        }
        const int i_pid = static_cast<int>(d_pid);
        const std::string s_appimage = appimage_of_process(i_pid);
        if (s_appimage.empty()) {
            continue;
        }
        running_appimage_o o_entry;
        o_entry.appimage = s_appimage;
        o_entry.i_pid = i_pid;
        o_entry.executable = process_executable(i_pid);
        o_entry.process = fs::path(o_entry.executable).filename().string();
        o_entry.window_id = o_client.value_string_or("address");
        o_entry.window_class = s_window_class;
        o_entry.title = o_client.value_string_or("title");
        o_running.push_back(std::move(o_entry));
    }
    return o_running.size() - i_before;
}

// Whether a process with this name is running.  The executable the kernel reports is the
// strongest evidence; the name in /proc/<pid>/comm is the fallback for a process whose
// executable cannot be read.
bool process_named_is_running(const std::string &s_name) {
    std::error_code o_error;
    for (const fs::directory_entry &o_entry : fs::directory_iterator("/proc", o_error)) {
        const std::string s_entry = o_entry.path().filename().string();
        if (s_entry.empty() || 0 == s_entry.find_first_not_of("0123456789")) {
            continue;
        }
        const int i_pid = std::atoi(s_entry.c_str());
        const std::string s_executable = process_executable(i_pid);
        if (!s_executable.empty() && fs::path(s_executable).filename().string() == s_name) {
            return true;
        }
        std::string s_comm = read_proc_text("/proc/" + s_entry + "/comm");
        while (!s_comm.empty() && ('\n' == s_comm.back() || '\r' == s_comm.back())) {
            s_comm.pop_back();
        }
        if (s_comm == s_name) {
            return true;
        }
    }
    return false;
}

// Whether an appimaged daemon is running.  The AppImage specification names one as a
// reason not to integrate, because two integrators would write launchers for the same
// files.  The answer is remembered for this run: it is asked while building every
// command's options, and the process is short-lived, so one look is enough.
bool appimaged_is_running() {
    static const bool b_running = process_named_is_running("appimaged");
    return b_running;
}

// The AppImages that are running now, from the processes that belong to them.
std::vector<running_appimage_o> find_running_appimages() {
    std::vector<running_appimage_o> o_running;
    std::error_code o_error;
    for (const fs::directory_entry &o_entry : fs::directory_iterator("/proc", o_error)) {
        const std::string s_name = o_entry.path().filename().string();
        if (s_name.empty() || 0 == s_name.find_first_not_of("0123456789")) {
            continue;
        }
        const int i_pid = std::atoi(s_name.c_str());
        const std::string s_executable = process_executable(i_pid);
        if (!is_appimage_internal_path(s_executable)) {
            continue;
        }
        const std::string s_appimage = appimage_of_process(i_pid);
        if (s_appimage.empty()) {
            continue;
        }
        running_appimage_o o_found;
        o_found.appimage = s_appimage;
        o_found.i_pid = i_pid;
        o_found.executable = s_executable;
        o_found.process = fs::path(s_executable).filename().string();
        o_running.push_back(std::move(o_found));
    }
    // A window is the better evidence, and it also covers AppImages whose processes
    // are not inside a mount (a synthetic AppImage, or a tool started on one).
    // Hyprland lists XWayland clients too, so its window list is authoritative
    // whenever it finds at least one AppImage window; X11 is the fallback when
    // there is no Hyprland or it found none.
    if (0 == attach_hyprland_windows(o_running, o_running.size())) {
        attach_x11_windows(o_running);
    }
    // Group by AppImage, and inside a group put the entries that carry a window class
    // first: that is the class the dock matches on, so both the report and
    // window_class_for_appimage() must see it before a bare process name.
    std::sort(o_running.begin(), o_running.end(),
              [](const running_appimage_o &o_left, const running_appimage_o &o_right) {
                  if (o_left.appimage != o_right.appimage) {
                      return o_left.appimage < o_right.appimage;
                  }
                  if (o_left.window_class.empty() != o_right.window_class.empty()) {
                      return !o_left.window_class.empty();
                  }
                  return o_left.i_pid < o_right.i_pid;
              });
    return o_running;
}

// The class the dock would match this AppImage's window on: X11's WM_CLASS when the
// window is an X11 client, otherwise the process name GTK falls back to.
std::string window_class_for_appimage(const std::string &s_path, std::string &s_source,
                                      std::string &s_error) {
    const std::vector<running_appimage_o> o_running = find_running_appimages();
    std::error_code o_error;
    const fs::path o_wanted = fs::weakly_canonical(fs::path(s_path), o_error);
    std::vector<std::string> o_window_classes;
    std::vector<std::string> o_window_sources;
    std::vector<std::string> o_process_classes;
    std::vector<std::string> o_process_sources;
    for (const running_appimage_o &o_entry : o_running) {
        std::error_code o_entry_error;
        const fs::path o_candidate = fs::weakly_canonical(fs::path(o_entry.appimage), o_entry_error);
        if (o_candidate != o_wanted) {
            continue;
        }
        if (!o_entry.window_class.empty()) {
            if (o_window_classes.end()
                == std::find(o_window_classes.begin(), o_window_classes.end(),
                             o_entry.window_class)) {
                o_window_classes.push_back(o_entry.window_class);
                o_window_sources.push_back("the window " + o_entry.window_id + " of process "
                                           + std::to_string(o_entry.i_pid));
            }
            continue;
        }
        if (!o_entry.process.empty()
            && o_process_classes.end()
                   == std::find(o_process_classes.begin(), o_process_classes.end(),
                                o_entry.process)) {
            o_process_classes.push_back(o_entry.process);
            o_process_sources.push_back("process " + std::to_string(o_entry.i_pid) + " ("
                                        + o_entry.executable + ")");
        }
    }
    // A window's WM_CLASS is what the dock matches on.  The program name is only
    // the fallback for an AppImage that has no visible window, so a process beside
    // a window does not make the choice ambiguous.
    if (!o_window_classes.empty()) {
        o_process_classes.clear();
        o_process_sources.clear();
    }
    const std::vector<std::string> &o_classes =
        o_window_classes.empty() ? o_process_classes : o_window_classes;
    const std::vector<std::string> &o_sources =
        o_window_classes.empty() ? o_process_sources : o_window_sources;
    if (1 == o_classes.size()) {
        s_source = o_sources[0];
        return o_classes[0];
    }
    if (1 < o_classes.size()) {
        std::ostringstream o_message;
        o_message << "more than one window class is reported for " << s_path << ":";
        for (std::size_t i_index = 0; i_index < o_classes.size(); i_index++) {
            o_message << "\n  " << o_classes[i_index] << "  (" << o_sources[i_index] << ')';
        }
        o_message << "\npass --wm-class CLASS to choose one";
        s_error = o_message.str();
        return {};
    }
    std::ostringstream o_message;
    o_message << "no running process belongs to " << s_path;
    if (o_running.empty()) {
        o_message << ", and no AppImage is running";
    } else {
        o_message << "; running AppImages:";
        for (const running_appimage_o &o_entry : o_running) {
            o_message << "\n  " << o_entry.appimage;
        }
    }
    o_message << "\nstart the application, then try again so its window class is read automatically,"
                 " or pass --wm-class CLASS";
    s_error = o_message.str();
    return {};
}

int command_windows(bool b_json) {
    const std::vector<running_appimage_o> o_running = find_running_appimages();
    if (b_json) {
        std::cout << '[';
        bool b_first = true;
        for (const running_appimage_o &o_entry : o_running) {
            if (!b_first) {
                std::cout << ',';
            }
            b_first = false;
            std::cout << "{\"appimage\":\"" << gnome_appimage::tools::json_escape(o_entry.appimage)
                      << "\",\"pid\":" << o_entry.i_pid << ",\"process\":\""
                      << gnome_appimage::tools::json_escape(o_entry.process)
                      << "\",\"executable\":\""
                      << gnome_appimage::tools::json_escape(o_entry.executable)
                      << "\",\"window_id\":\"" << gnome_appimage::tools::json_escape(o_entry.window_id)
                      << "\",\"wm_instance\":\""
                      << gnome_appimage::tools::json_escape(o_entry.window_instance)
                      << "\",\"wm_class\":\"" << gnome_appimage::tools::json_escape(o_entry.window_class)
                      << "\",\"title\":\"" << gnome_appimage::tools::json_escape(o_entry.title)
                      << "\"}";
        }
        std::cout << "]\n";
        return EXIT_OK;
    }
    if (o_running.empty()) {
        std::cout << "no running AppImage was found\n";
        std::cout << "Start the application, then run this command again or integrate it again;\n"
                     "the running application's window class is read automatically.\n";
        if (hyprland_is_running()) {
            std::cout << "If the application is running and still not found: run 'hyprctl clients',\n"
                         "read the 'class' field, then re-integrate with:\n"
                         "  appimage-integrate install --wm-class <that value> <AppImage>\n";
        } else {
            std::cout << "GNOME does not let other programs list a native Wayland window, so if the\n"
                         "application is running and still not found: press Alt+F2, run 'lg', open the\n"
                         "Windows tab, read 'wmclass', then re-integrate with:\n"
                         "  appimage-integrate install --wm-class <that value> <AppImage>\n";
        }
        return EXIT_OK;
    }
    std::string s_current_appimage;
    std::vector<std::string> o_suggested_classes;
    for (const running_appimage_o &o_entry : o_running) {
        if (o_entry.appimage != s_current_appimage) {
            s_current_appimage = o_entry.appimage;
            o_suggested_classes.clear();
            std::cout << o_entry.appimage << '\n';
        }
        if (!o_entry.window_id.empty()) {
            std::cout << "  window  " << o_entry.window_id << "  ";
            if (!o_entry.window_instance.empty()) {
                std::cout << o_entry.window_instance << '/';
            }
            std::cout << o_entry.window_class;
            if (!o_entry.title.empty()) {
                std::cout << "  \"" << o_entry.title << '"';
            }
            std::cout << '\n';
        }
        if (0 < o_entry.i_pid) {
            std::cout << "  process " << o_entry.i_pid << "  " << o_entry.executable << '\n';
        }
        const std::string s_class =
            o_entry.window_class.empty() ? o_entry.process : o_entry.window_class;
        if (s_class.empty()
            || o_suggested_classes.end() != std::find(o_suggested_classes.begin(),
                                                      o_suggested_classes.end(), s_class)) {
            continue;
        }
        o_suggested_classes.push_back(s_class);
        std::cout << "  --wm-class " << s_class;
        if (o_entry.window_class.empty()) {
            std::cout << "   (the program name, which GTK reports as the window app id when "
                         "the application sets no GtkApplication id)";
        }
        std::cout << '\n';
    }
    return EXIT_OK;
}

// A JSON array of strings, for the lists a command reports alongside its results.
void print_quoted_list(const std::vector<std::string> &o_items) {
    for (std::size_t i_index = 0; i_index < o_items.size(); i_index++) {
        if (0 < i_index) {
            std::cout << ',';
        }
        std::cout << '"' << gnome_appimage::tools::json_escape(o_items[i_index]) << '"';
    }
}

// Rewrite every recorded launcher from the AppImage's embedded entry, so launchers
// written before a change to the template gain the new keys in one command.  What the
// embedded entry does not carry is preserved from the launcher it replaces: the Name=
// a user chose, the desktop id, the icon name, and the window class.
// Build the install plan that re-renders one recorded launcher.  Shared by `refresh`,
// which does it for every record, and by `update`, which does it for the file it has
// just replaced.  Returns false with a reason when the record cannot be re-rendered.
bool build_refresh_plan_for(const appimage_integrator_c &o_integrator,
                            const installed_appimage_o &o_entry,
                            const std::string &s_appimage_path,
                            const std::string &s_replaced_appimage_path,
                            bool b_wm_class_from_window,
                            const std::string &s_wm_class_override, integration_plan_o &o_plan,
                            std::string &s_class_source, std::string &s_error) {
    using gnome_appimage::desktop::desktop_entry_file_o;
    using gnome_appimage::desktop::desktop_entry_reader_c;

    std::error_code o_exists_error;
    if (!fs::exists(s_appimage_path, o_exists_error)) {
        s_error = "the AppImage is not at " + s_appimage_path;
        return false;
    }
    // Read the launcher being replaced: its Name= may have been chosen by hand, and its
    // class is what the dock currently matches on.
    std::string s_name;
    std::string s_launcher_class;
    desktop_entry_file_o o_launcher;
    std::vector<gnome_appimage::desktop::desktop_entry_diagnostic_o> o_diagnostics;
    if (desktop_entry_reader_c::desktop_entry_reader_parse_file(o_entry.desktop_entry_path, o_launcher,
                                           o_diagnostics)) {
        s_name = o_launcher.desktop_entry_file_value("Desktop Entry", "Name").value_or(std::string());
        s_launcher_class =
            o_launcher.desktop_entry_file_value("Desktop Entry", "StartupWMClass").value_or(std::string());
    }

    // The class to write: an explicit --wm-class, then the running application when
    // asked to read it, then what the launcher already has, then a class this tool
    // recorded earlier.  Nothing is invented, so a launcher keeps its class unless one
    // of the two explicit sources supplies a better one.
    std::string s_class;
    s_class_source.clear();
    if (!s_wm_class_override.empty()) {
        s_class = s_wm_class_override;
        s_class_source = "--wm-class";
    }
    if (s_class.empty() && b_wm_class_from_window) {
        std::string s_where;
        std::string s_window_error;
        s_class = window_class_for_appimage(s_appimage_path, s_where, s_window_error);
        if (!s_class.empty()) {
            s_class_source = "the running application, " + s_where;
        }
    }
    // The record's explicit choice comes before the launcher's class: a launcher can be
    // holding the embedded entry's guess again (an install that lost the record, a hand
    // edit), and letting it win here would quietly overwrite the choice with the guess.
    if (s_class.empty() && o_entry.startup_wm_class_is_explicit
        && !o_entry.startup_wm_class.empty()) {
        s_class = o_entry.startup_wm_class;
        s_class_source = "the record";
    }
    if (s_class.empty() && !s_launcher_class.empty()) {
        s_class = s_launcher_class;
        s_class_source = "the launcher being replaced";
    }

    integration_options_o o_options;
    o_options.tool_path = tool_path(o_integrator);
    o_options.install_directory = fs::path(s_appimage_path).parent_path().string();
    o_options.desktop_file_name = o_entry.desktop_id;
    o_options.icon_name_override = o_entry.icon_name;
    o_options.name_override = s_name;
    o_options.startup_wm_class_override = s_class;
    o_options.move_appimage = false;
    o_options.refresh_own_launchers = true;
    o_options.identifier_override = o_entry.identifier;
    o_options.replaced_appimage_path = s_replaced_appimage_path;
    // A launcher that runs under a sandbox keeps running under it: the choice is part of
    // what the record describes, and a rewrite that dropped it would change how the
    // application starts behind the owner's back.
    o_options.sandbox = o_entry.sandbox;
    o_options.extract_and_run = o_entry.extract_and_run;
    o_options.appimaged_running = appimaged_is_running();

    if (!o_integrator.appimage_integrator_plan(s_appimage_path, o_options, o_plan)) {
        s_error = o_plan.error;
        return false;
    }
    return true;
}

// The common case: re-render a record against the file it already names.
bool build_refresh_plan(const appimage_integrator_c &o_integrator,
                        const installed_appimage_o &o_entry, bool b_wm_class_from_window,
                        const std::string &s_wm_class_override, integration_plan_o &o_plan,
                        std::string &s_class_source, std::string &s_error) {
    return build_refresh_plan_for(o_integrator, o_entry, o_entry.appimage_path, std::string(),
                                  b_wm_class_from_window, s_wm_class_override, o_plan,
                                  s_class_source, s_error);
}

int command_refresh(bool b_json, bool b_assume_yes, bool b_dry_run, bool b_wm_class_from_window,
                    const std::string &s_wm_class_override) {
    using gnome_appimage::desktop::desktop_entry_file_o;
    using gnome_appimage::desktop::desktop_entry_reader_c;
    using gnome_appimage::tools::json_escape;

    const appimage_integrator_c o_integrator;
    const std::vector<installed_appimage_o> o_installed = o_integrator.appimage_integrator_list_installed();
    if (o_installed.empty()) {
        if (b_json) {
            std::cout << "{\"launchers\":[],\"skipped\":[],\"written\":0}\n";
        } else {
            std::cout << "nothing is recorded, so there is no launcher to refresh\n";
        }
        return EXIT_OK;
    }

    std::vector<integration_plan_o> o_plans;
    std::vector<std::string> o_class_sources;
    std::vector<std::string> o_skipped;
    for (const installed_appimage_o &o_entry : o_installed) {
        integration_plan_o o_plan;
        std::string s_class_source;
        std::string s_error;
        if (!build_refresh_plan(o_integrator, o_entry, b_wm_class_from_window,
                                s_wm_class_override, o_plan, s_class_source, s_error)) {
            o_skipped.push_back(o_entry.desktop_id + ": " + s_error);
            continue;
        }
        o_plans.push_back(std::move(o_plan));
        o_class_sources.push_back(s_class_source);
    }

    if (b_json) {
        std::cout << "{\"launchers\":[";
    } else {
        std::cout << "launchers to rewrite: " << o_plans.size() << '\n';
    }
    for (std::size_t i_index = 0; i_index < o_plans.size(); i_index++) {
        const integration_plan_o &o_plan = o_plans[i_index];
        if (b_json) {
            if (0 < i_index) {
                std::cout << ',';
            }
            std::cout << "{\"identifier\":\"" << json_escape(o_plan.identifier)
                      << "\",\"desktop_entry\":\"" << json_escape(o_plan.desktop_entry_path)
                      << "\",\"name\":\"" << json_escape(o_plan.name)
                      << "\",\"startup_wm_class\":\""
                      << json_escape(o_plan.startup_wm_class)
                      << "\",\"startup_wm_class_source\":"
                      << (o_class_sources[i_index].empty()
                              ? std::string("null")
                              : "\"" + json_escape(o_class_sources[i_index]) + "\"")
                      << ",\"mode\":\"" << json_escape(o_plan.mode) << "\""
                      << ",\"extract_and_run\":"
                      << (o_plan.extract_and_run ? "true" : "false") << "}";
            continue;
        }
        std::cout << "  " << o_plan.desktop_entry_path << '\n'
                  << "    " << o_plan.mode << '\n'
                  << "    name: " << o_plan.name << '\n'
                  << "    startup-wm-class: "
                  << (o_plan.startup_wm_class.empty() ? "(none)" : o_plan.startup_wm_class);
        if (!o_class_sources[i_index].empty()) {
            std::cout << "   (from " << o_class_sources[i_index] << ')';
        }
        std::cout << '\n';
    }
    if (!b_json) {
        for (const std::string &s_skipped : o_skipped) {
            std::cout << "  skipped: " << s_skipped << '\n';
        }
    }
    if (b_dry_run) {
        if (b_json) {
            std::cout << "],\"skipped\":[";
            print_quoted_list(o_skipped);
            std::cout << "],\"failed\":[],\"dry_run\":true,\"written\":0}\n";
        } else {
            std::cout << "dry run: nothing was written\n";
        }
        return EXIT_OK;
    }
    if (!b_assume_yes) {
        if (b_json) {
            std::cerr << "error: refusing to write without --yes on a non-interactive input\n";
            return EXIT_ERROR;
        }
        if (0 == isatty(STDIN_FILENO)) {
            std::cerr << "error: refusing to write without --yes on a non-interactive input\n";
            return EXIT_ERROR;
        }
        std::cout << "Rewrite these launchers? [y/N] " << std::flush;
        std::string s_answer;
        std::getline(std::cin, s_answer);
        if ("y" != s_answer && "Y" != s_answer) {
            std::cout << "cancelled\n";
            return EXIT_OK;
        }
    }

    std::vector<std::string> o_failed;
    int i_written = 0;
    for (std::size_t i_index = 0; i_index < o_plans.size(); i_index++) {
        const integration_plan_o &o_plan = o_plans[i_index];
        std::string s_error;
        if (!o_integrator.appimage_integrator_install(o_plan, s_error)) {
            o_failed.push_back(o_plan.desktop_entry_path + ": " + s_error);
            std::cerr << "error: " << o_plan.desktop_entry_path << ": " << s_error << '\n';
            continue;
        }
        i_written++;
        if (b_json) {
            continue;
        }
        std::cout << "rewritten: " << o_plan.desktop_entry_path;
        if (!o_plan.startup_wm_class.empty()) {
            std::cout << "  StartupWMClass=" << o_plan.startup_wm_class;
            if (!o_class_sources[i_index].empty()) {
                std::cout << " (from " << o_class_sources[i_index] << ')';
            }
        }
        std::cout << '\n';
    }
    if (b_json) {
        std::cout << "],\"skipped\":[";
        print_quoted_list(o_skipped);
        std::cout << "],\"failed\":[";
        print_quoted_list(o_failed);
        std::cout << "],\"written\":" << i_written << "}\n";
    } else {
        std::cout << "rewritten launchers: " << i_written << " of " << o_plans.size();
        if (!o_skipped.empty()) {
            std::cout << ", skipped " << o_skipped.size();
        }
        if (!o_failed.empty()) {
            std::cout << ", failed " << o_failed.size();
        }
        std::cout << '\n';
    }
    return o_skipped.empty() && o_failed.empty() ? EXIT_OK : EXIT_ERROR;
}


// -- update checks --------------------------------------------------------------
//
// The update-information value names where newer builds of an AppImage live.  These
// helpers resolve that value, ask the transport what it has, and compare it with what
// is installed.  Nothing is downloaded or installed: checking is a read.

// One asset of a GitHub release.
struct update_asset_o {
    std::string name;
    long long i_size = 0;
    std::string url;
    // The asset's sha256 digest as the API reports it (the "digest" field), hex only.
    std::string digest;
};

// One release of a GitHub repository.
struct update_release_o {
    std::string tag;
    bool b_prerelease = false;
    bool b_draft = false;
    // The release body, the notes a release publishes, empty when the API
    // supplies none or the transport is not GitHub releases.
    std::string body;
    std::vector<update_asset_o> o_assets;
};

// What one check found.
struct update_check_o {
    std::string appimage;
    std::string information;
    std::string installed_version;
    std::string installed_source;
    std::string latest_version;
    // The release's notes (the GitHub release body) when the transport supplies
    // them; the text report prints them truncated, the JSON carries them whole.
    std::string release_notes;
    // An advisory about the transport, such as a plain HTTP URL: reported, never
    // a reason to refuse.
    std::string warning;
    std::string relation;
    std::string asset_name;
    long long i_asset_size = 0;
    std::string zsync_name;
    long long i_zsync_size = 0;
    // The .zsync URL a zsync client would fetch a delta against, when the
    // transport names one; empty when no delta fetch is possible.
    std::string zsync_url;
    // The plain zsync header's other identity fields: SHA-1 as written, MTime as
    // written, and whether the supplied fields identify the installed file.
    std::string zsync_sha1;
    std::string zsync_mtime;
    std::string identity;  // "same", "different", or empty when not compared
    std::vector<std::string> identity_differences;
    bool b_update_available = false;
    // True when the check never asked: the local cache answered every request.
    bool b_served_from_cache = false;
    // Where the offered file would come from, and where its published digest sits when
    // the release publishes one.
    std::string download_url;
    std::string digest_url;
    // The published digest for the offered file, when the API supplies it directly.
    std::string published_digest;
    // Empty when the check was made; otherwise why it could not be.
    std::string problem;
    // Set when this run replaced the file, for the report and the notification.
    std::string applied;
    // Where the offered file was put, and what happened to the one it replaced.
    std::string installed_path;
    // True when the offered file was already beside the installed one.
    bool b_used_local_copy = false;
    std::string kept_previous;
    std::string removed_previous;
    // What the update attempt actually did, one step per line, for the report.
    std::vector<std::string> o_attempt;
};

// Run a command and capture its output, keeping the exit status: a network failure
// must be reportable, which popen-with-stderr-discarded cannot do.  A non-zero
// u_max_output bounds the memory the captured output can take; the child is killed
// when it produces more.
bool run_capture(const std::vector<std::string> &o_arguments, std::string &o_output,
                 int &i_status, std::size_t u_max_output = 0,
                 bool *p_too_large = nullptr) {
    if (nullptr != p_too_large) {
        *p_too_large = false;
    }
    int i_pipe[2];
    if (0 != pipe(i_pipe)) {
        return false;
    }
    const pid_t i_child = fork();
    if (0 > i_child) {
        close(i_pipe[0]);
        close(i_pipe[1]);
        return false;
    }
    if (0 == i_child) {
        dup2(i_pipe[1], STDOUT_FILENO);
        dup2(i_pipe[1], STDERR_FILENO);
        close(i_pipe[0]);
        close(i_pipe[1]);
        std::vector<char *> o_argv;
        o_argv.reserve(o_arguments.size() + 1);
        for (const std::string &s_argument : o_arguments) {
            o_argv.push_back(const_cast<char *>(s_argument.c_str()));
        }
        o_argv.push_back(nullptr);
        execvp(o_argv[0], o_argv.data());
        _exit(127);
    }
    close(i_pipe[1]);
    char s_buffer[4096];
    ssize_t i_count = 0;
    bool b_too_large = false;
    while (0 < (i_count = read(i_pipe[0], s_buffer, sizeof(s_buffer)))) {
        if (0 < u_max_output
            && (u_max_output <= o_output.size()
                || u_max_output - o_output.size() < static_cast<std::size_t>(i_count))) {
            b_too_large = true;
            break;
        }
        o_output.append(s_buffer, static_cast<std::size_t>(i_count));
    }
    close(i_pipe[0]);
    if (b_too_large) {
        // A child may trap SIGTERM; stop it outright after the output bound.
        kill(i_child, SIGKILL);
    }
    int i_wait_status = 0;
    while (0 > waitpid(i_child, &i_wait_status, 0) && EINTR == errno) {
    }
    if (b_too_large) {
        if (nullptr != p_too_large) {
            *p_too_large = true;
        }
        i_status = -1;
        return false;
    }
    i_status = WIFEXITED(i_wait_status) ? WEXITSTATUS(i_wait_status) : -1;
    return true;
}

std::string first_line(const std::string &s_text) {
    const std::size_t i_end = s_text.find('\n');
    return std::string::npos == i_end ? s_text : s_text.substr(0, i_end);
}

std::string tool_user_agent() {
    return std::string("gnome-appimage-integration/")
           + gnome_appimage::version::version_string();
}

// What one HTTP request returned.  Status 200 is the assumption for a transport
// that does not show a status line (a stand-in curl in a test), so a real answer
// with headers carries its own status.
struct http_response_o {
    long i_status = 200;
    std::string s_headers;
    std::string s_body;
    // True when the answer came from the local cache instead of the network.
    bool b_from_cache = false;
};

bool http_status_ok(const http_response_o &o_response) {
    return 200 <= o_response.i_status && 300 > o_response.i_status;
}

// Return true when a bearer token contains no whitespace or control characters,
// so it can safely appear in an HTTP Authorization header.
bool github_token_valid(const std::string &s_token) {
    if (s_token.empty()) {
        return false;
    }
    for (const char c_character : s_token) {
        const unsigned char u_character = static_cast<unsigned char>(c_character);
        if (0x21 > u_character || 0x7e < u_character) {
            return false;
        }
    }
    return true;
}

// The token the person supplied for GitHub, from the environment or `gh auth token`:
// it never appears in a report, and an empty or invalid value is treated as unset.
std::string github_token() {
    for (const char *s_name : {"GITHUB_TOKEN", "GH_TOKEN"}) {
        const char *s_value = std::getenv(s_name);
        if (nullptr != s_value && '\0' != s_value[0]) {
            const std::string s_token(s_value);
            if (github_token_valid(s_token)) {
                return s_token;
            }
        }
    }
    if (!command_exists("gh")) {
        return {};
    }
    std::string s_token;
    int i_status = -1;
    if (!capture_command_stdout({"gh", "auth", "token"}, s_token, i_status) || 0 != i_status) {
        return {};
    }
    while (!s_token.empty() && ('\n' == s_token.back() || '\r' == s_token.back())) {
        s_token.pop_back();
    }
    return github_token_valid(s_token) ? s_token : std::string();
}

// One cached GitHub API answer: when it was stored, the ETag it carries, and
// the response headers and body, which is what a later check reports.
struct github_cache_entry_o {
    std::time_t i_time = 0;
    std::string s_etag;
    std::string s_headers;
    std::string s_body;
};

// How long a cached GitHub answer answers without asking again.  A quarter of
// an hour keeps repeated checks off the API's rate limit; GITHUB_CACHE_SECONDS
// overrides the window, and zero always revalidates.
constexpr long GITHUB_CACHE_DEFAULT_SECONDS = 900;

// The cache directory: $XDG_CACHE_HOME, or $HOME/.cache when it is unset.
// Empty when neither exists, which disables caching.
std::string github_cache_directory() {
    const char *p_cache_home = std::getenv("XDG_CACHE_HOME");
    std::string s_base =
        (nullptr != p_cache_home && '\0' != p_cache_home[0] && '/' == p_cache_home[0])
            ? std::string(p_cache_home)
            : std::string();
    if (s_base.empty()) {
        const char *p_home = std::getenv("HOME");
        if (nullptr == p_home || '\0' == p_home[0] || '/' != p_home[0]) {
            return {};
        }
        s_base = std::string(p_home) + "/.cache";
    }
    return s_base + "/gnome-appimage-integration/github";
}

bool parse_bounded_uint64(const std::string &s_line, std::uint64_t u_max,
                          std::uint64_t &u_value);

long github_cache_seconds() {
    const char *p_value = std::getenv("GITHUB_CACHE_SECONDS");
    if (nullptr == p_value || '\0' == p_value[0]) {
        return GITHUB_CACHE_DEFAULT_SECONDS;
    }
    std::uint64_t u_value = 0;
    if (!parse_bounded_uint64(p_value,
                              static_cast<std::uint64_t>(std::numeric_limits<long>::max()),
                              u_value)) {
        return GITHUB_CACHE_DEFAULT_SECONDS;
    }
    return static_cast<long>(u_value);
}

std::string github_cache_path(const std::string &s_url) {
    const std::string s_directory = github_cache_directory();
    if (s_directory.empty()) {
        return {};
    }
    return s_directory + "/" + gnome_appimage::crypto::sha256_hex(s_url) + ".cache";
}

constexpr std::size_t GITHUB_CACHE_MAX_HEADERS = 1U << 20;
constexpr std::size_t GITHUB_CACHE_MAX_BODY = 16U << 20;

// Parse a decimal non-negative integer bounded by u_max; rejects garbage and overflow.
bool parse_bounded_uint64(const std::string &s_line, std::uint64_t u_max,
                          std::uint64_t &u_value) {
    if (s_line.empty()) {
        return false;
    }
    std::uint64_t u_result = 0;
    for (const char c_character : s_line) {
        if ('0' > c_character || '9' < c_character) {
            return false;
        }
        const std::uint64_t u_digit = static_cast<std::uint64_t>(c_character - '0');
        if (u_result > (u_max - u_digit) / 10) {
            return false;
        }
        u_result = u_result * 10 + u_digit;
    }
    u_value = u_result;
    return true;
}

// Read one cache file: the stored time, the ETag, and the length-prefixed
// headers and body.  Anything malformed or oversized is a miss, never an error:
// a cache is an optimization, and the request behind it always works.
bool github_cache_read(const std::string &s_path, github_cache_entry_o &o_entry) {
    o_entry = github_cache_entry_o{};
    std::ifstream o_stream(s_path, std::ios::binary);
    if (!o_stream) {
        return false;
    }
    std::string s_line;
    std::uint64_t u_time = 0;
    if (!std::getline(o_stream, s_line)
        || !parse_bounded_uint64(s_line, static_cast<std::uint64_t>(std::numeric_limits<std::time_t>::max()),
                                 u_time)) {
        return false;
    }
    o_entry.i_time = static_cast<std::time_t>(u_time);
    std::uint64_t u_headers = 0;
    if (!std::getline(o_stream, o_entry.s_etag) || !std::getline(o_stream, s_line)
        || !parse_bounded_uint64(s_line, GITHUB_CACHE_MAX_HEADERS, u_headers)) {
        return false;
    }
    o_entry.s_headers.resize(static_cast<std::size_t>(u_headers));
    if (0 < u_headers) {
        o_stream.read(&o_entry.s_headers[0], static_cast<std::streamsize>(u_headers));
        if (o_stream.gcount() != static_cast<std::streamsize>(u_headers)) {
            return false;
        }
    }
    // Consume the separator newline written after the headers block.
    char c_separator = '\0';
    if (!o_stream.get(c_separator) || '\n' != c_separator) {
        return false;
    }
    std::uint64_t u_body = 0;
    if (!std::getline(o_stream, s_line)
        || !parse_bounded_uint64(s_line, GITHUB_CACHE_MAX_BODY, u_body)) {
        return false;
    }
    o_entry.s_body.resize(static_cast<std::size_t>(u_body));
    if (0 < u_body) {
        o_stream.read(&o_entry.s_body[0], static_cast<std::streamsize>(u_body));
        if (o_stream.gcount() != static_cast<std::streamsize>(u_body)) {
            return false;
        }
    }
    return true;
}

void github_cache_write(const std::string &s_path, const http_response_o &o_response,
                        const std::string &s_etag) {
    if (s_path.empty() || o_response.s_headers.size() > GITHUB_CACHE_MAX_HEADERS
        || o_response.s_body.size() > GITHUB_CACHE_MAX_BODY) {
        return;
    }
    std::error_code o_error;
    const fs::path o_directory = fs::path(s_path).parent_path();
    fs::create_directories(o_directory, o_error);
    // The cache directory belongs to the owner alone: another local user who could
    // write it could plant an entry for a later check.
    static_cast<void>(fs::permissions(o_directory, fs::perms::owner_all,
                                      fs::perm_options::replace, o_error));
    o_error.clear();
    std::string s_temp = s_path + ".tmp.XXXXXX";
    std::vector<char> o_template(s_temp.begin(), s_temp.end());
    o_template.push_back('\0');
    const int i_descriptor = mkstemp(o_template.data());
    if (0 > i_descriptor) {
        return;
    }
    s_temp = o_template.data();
    // The entry belongs to the owner alone from its creation: mkstemp makes it 0600.
    const std::string s_content =
        std::to_string(static_cast<long long>(std::time(nullptr))) + '\n' + s_etag + '\n'
        + std::to_string(o_response.s_headers.size()) + '\n' + o_response.s_headers + '\n'
        + std::to_string(o_response.s_body.size()) + '\n' + o_response.s_body;
    bool b_ok = true;
    const char *p_data = s_content.data();
    std::size_t u_remaining = s_content.size();
    while (0 < u_remaining) {
        const ssize_t i_written = write(i_descriptor, p_data, u_remaining);
        if (0 > i_written) {
            if (EINTR == errno) {
                continue;
            }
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
        fs::remove(s_temp, o_error);
        return;
    }
    fs::rename(s_temp, s_path, o_error);
    if (o_error) {
        std::error_code o_remove_error;
        fs::remove(s_temp, o_remove_error);
    }
}

bool is_github_url(const std::string &s_url) {
    const std::size_t i_scheme = s_url.find("://");
    if (std::string::npos == i_scheme) {
        return false;
    }
    const std::size_t i_host = i_scheme + 3;
    const std::size_t i_end = s_url.find_first_of("/:?#", i_host);
    std::string s_host = s_url.substr(i_host, std::string::npos == i_end
                                                   ? std::string::npos
                                                   : i_end - i_host);
    for (char &c_character : s_host) {
        c_character = static_cast<char>(std::tolower(static_cast<unsigned char>(c_character)));
    }
    return "api.github.com" == s_host || "github.com" == s_host
           || (11 <= s_host.size()
               && 0 == s_host.compare(s_host.size() - 11, 11, ".github.com"));
}

// True when the URL starts with the scheme, ignoring case.
bool url_starts_with_scheme(const std::string &s_url, const char *s_scheme) {
    const std::size_t i_length = std::strlen(s_scheme);
    if (s_url.size() < i_length) {
        return false;
    }
    for (std::size_t i_index = 0; i_index < i_length; i_index++) {
        if (std::tolower(static_cast<unsigned char>(s_url[i_index])) != s_scheme[i_index]) {
            return false;
        }
    }
    return true;
}

// True when the URL's scheme is http or https, in any case: every URL this tool
// fetches must be one, so a transport cannot name a file:// or another scheme.
bool is_http_scheme_url(const std::string &s_url) {
    return url_starts_with_scheme(s_url, "http://")
           || url_starts_with_scheme(s_url, "https://");
}

// True when the URL's scheme is https: credentials are attached only to it.
bool is_https_scheme_url(const std::string &s_url) {
    return url_starts_with_scheme(s_url, "https://");
}

// A header value from the raw response header text, matched without caring about
// case.  The last occurrence wins when a redirect leaves more than one block.
std::string header_value(const std::string &s_headers, const std::string &s_name) {
    std::istringstream o_lines(s_headers);
    std::string s_line;
    std::string s_lower_name =
        s_name;
    for (char &c_character : s_lower_name) {
        c_character = static_cast<char>(std::tolower(static_cast<unsigned char>(c_character)));
    }
    std::string s_value;
    while (std::getline(o_lines, s_line)) {
        if (!s_line.empty() && '\r' == s_line.back()) {
            s_line.pop_back();
        }
        const std::size_t i_colon = s_line.find(':');
        if (std::string::npos == i_colon) {
            continue;
        }
        std::string s_key = s_line.substr(0, i_colon);
        for (char &c_character : s_key) {
            c_character =
                static_cast<char>(std::tolower(static_cast<unsigned char>(c_character)));
        }
        if (s_key == s_lower_name) {
            s_value = trim_spaces(s_line.substr(i_colon + 1));
        }
    }
    return s_value;
}

// The rel="next" URL from a GitHub Link header, or empty when this is the last
// page.
std::string next_link_from_headers(const std::string &s_headers) {
    std::istringstream o_lines(s_headers);
    std::string s_line;
    while (std::getline(o_lines, s_line)) {
        if (!s_line.empty() && '\r' == s_line.back()) {
            s_line.pop_back();
        }
        const std::size_t i_colon = s_line.find(':');
        if (std::string::npos == i_colon) {
            continue;
        }
        std::string s_key = s_line.substr(0, i_colon);
        for (char &c_character : s_key) {
            c_character =
                static_cast<char>(std::tolower(static_cast<unsigned char>(c_character)));
        }
        if ("link" != s_key) {
            continue;
        }
        const std::string s_value = s_line.substr(i_colon + 1);
        std::size_t i_search = 0;
        while (std::string::npos != (i_search = s_value.find('<', i_search))) {
            const std::size_t i_close = s_value.find('>', i_search);
            if (std::string::npos == i_close) {
                break;
            }
            const std::size_t i_comma = s_value.find(',', i_close);
            const std::string s_parameters =
                s_value.substr(i_close + 1, std::string::npos == i_comma
                                                ? std::string::npos
                                                : i_comma - i_close - 1);
            std::string s_lower = s_parameters;
            for (char &c_character : s_lower) {
                c_character =
                    static_cast<char>(std::tolower(static_cast<unsigned char>(c_character)));
            }
            if (std::string::npos != s_lower.find("rel=\"next\"")
                || std::string::npos != s_lower.find("rel=next")) {
                return s_value.substr(i_search + 1, i_close - i_search - 1);
            }
            i_search = i_close + 1;
        }
    }
    return {};
}

// The directory for scratch files: the runtime directory, then TMPDIR, then /tmp.
std::string temporary_directory() {
    for (const char *s_name : {"XDG_RUNTIME_DIR", "TMPDIR"}) {
        const char *s_value = std::getenv(s_name);
        if (nullptr != s_value && '\0' != s_value[0] && '/' == s_value[0]) {
            return s_value;
        }
    }
    return "/tmp";
}

// Hold a curl config file containing the GitHub Authorization header with mode
// 0600 so the bearer token never appears in curl's process arguments.
class curl_header_config_c {
public:
    explicit curl_header_config_c(const std::string &s_token) {
        if (s_token.empty()) {
            return;
        }
        std::string s_template = temporary_directory() + "/gnome-appimage-curl-XXXXXX";
        std::vector<char> o_buffer(s_template.begin(), s_template.end());
        o_buffer.push_back('\0');
        const int i_descriptor = mkstemp(o_buffer.data());
        if (0 > i_descriptor) {
            return;
        }
        fchmod(i_descriptor, S_IRUSR | S_IWUSR);
        std::string s_escaped;
        for (const char c_character : s_token) {
            if ('\\' == c_character || '"' == c_character) {
                s_escaped += '\\';
            }
            s_escaped += c_character;
        }
        const std::string s_line = "header = \"Authorization: Bearer " + s_escaped + "\"\n";
        const char *p_data = s_line.data();
        std::size_t u_remaining = s_line.size();
        bool b_ok = true;
        while (0 < u_remaining) {
            const ssize_t i_written = write(i_descriptor, p_data, u_remaining);
            if (0 > i_written) {
                if (EINTR == errno) {
                    continue;
                }
                b_ok = false;
                break;
            }
            p_data += i_written;
            u_remaining -= static_cast<std::size_t>(i_written);
        }
        if (0 != close(i_descriptor)) {
            b_ok = false;
        }
        if (b_ok) {
            s_path_ = o_buffer.data();
        } else {
            unlink(o_buffer.data());
        }
    }

    ~curl_header_config_c() {
        if (!s_path_.empty()) {
            unlink(s_path_.c_str());
        }
    }

    curl_header_config_c(const curl_header_config_c &) = delete;
    curl_header_config_c &operator=(const curl_header_config_c &) = delete;

    const std::string &curl_header_config_path() const {
        return s_path_;
    }

private:
    std::string s_path_;
};

// Fetch a URL with curl.  The Accept header selects the GitHub API media type; for a
// plain zsync file only the first few kilobytes are asked for, which is all the header
// of a .zsync file needs.  `-D -` puts the response headers ahead of the body, so the
// caller can see the status, rate-limit headers and pagination links.
bool http_get(const std::string &s_url, const std::string &s_accept, bool b_first_block,
              bool b_github_auth, http_response_o &o_response, std::string &s_error,
              const std::string &s_if_none_match = std::string(),
              bool *p_sent_token = nullptr) {
    if (nullptr != p_sent_token) {
        *p_sent_token = false;
    }
    if (!is_http_scheme_url(s_url)) {
        s_error = "only http:// and https:// URLs can be fetched, not: " + s_url;
        return false;
    }
    if (!command_exists("curl")) {
        s_error = "curl is not installed, so no update check can be made";
        return false;
    }
    std::vector<std::string> o_command = {"curl", "-sS", "-L", "--max-time", "25",
                                          "--proto", "=http,https",
                                          "--proto-redir", "=http,https",
                                          "-D", "-",
                                          "-H", "User-Agent: " + tool_user_agent()};
    if (!s_accept.empty()) {
        o_command.push_back("-H");
        o_command.push_back("Accept: " + s_accept);
    }
    if (!s_if_none_match.empty()) {
        o_command.push_back("-H");
        o_command.push_back("If-None-Match: " + s_if_none_match);
    }
    const std::string s_token =
        (b_github_auth && is_https_scheme_url(s_url)) ? github_token() : std::string();
    curl_header_config_c o_auth_config(s_token);
    if (!s_token.empty()) {
        if (o_auth_config.curl_header_config_path().empty()) {
            s_error = "cannot write temporary curl authorization config";
            return false;
        }
        o_command.push_back("-K");
        o_command.push_back(o_auth_config.curl_header_config_path());
        if (nullptr != p_sent_token) {
            *p_sent_token = true;
        }
    }
    if (b_first_block) {
        o_command.push_back("-r");
        o_command.push_back("0-4095");
    }
    o_command.push_back(s_url);
    constexpr std::size_t HTTP_RESPONSE_MAX_BYTES = 16U << 20;
    std::string s_output;
    int i_status = 0;
    bool b_too_large = false;
    if (!run_capture(o_command, s_output, i_status, HTTP_RESPONSE_MAX_BYTES,
                     &b_too_large)) {
        s_error = b_too_large
                      ? "the response is larger than "
                            + std::to_string(HTTP_RESPONSE_MAX_BYTES) + " bytes"
                      : "cannot run curl";
        return false;
    }
    if (0 != i_status) {
        s_error = "the request failed: " + first_line(s_output);
        return false;
    }
    o_response = http_response_o{};
    std::size_t i_position = 0;
    bool b_saw_headers = false;
    while (0 == s_output.compare(i_position, 5, "HTTP/")) {
        const std::size_t i_crlf = s_output.find("\r\n\r\n", i_position);
        const std::size_t i_lf = s_output.find("\n\n", i_position);
        std::size_t i_end = std::string::npos;
        std::size_t i_separator = 0;
        if (std::string::npos != i_crlf && (std::string::npos == i_lf || i_crlf <= i_lf)) {
            i_end = i_crlf;
            i_separator = 4;
        } else if (std::string::npos != i_lf) {
            i_end = i_lf;
            i_separator = 2;
        }
        if (std::string::npos == i_end) {
            break;
        }
        const std::string s_block = s_output.substr(i_position, i_end - i_position);
        long i_code = 0;
        if (2 == std::sscanf(s_block.c_str(), "HTTP/%*s %ld", &i_code)
            || 1 == std::sscanf(s_block.c_str(), "HTTP/%*s %ld", &i_code)) {
            o_response.i_status = i_code;
        }
        o_response.s_headers = s_block + "\n";
        b_saw_headers = true;
        i_position = i_end + i_separator;
    }
    if (b_saw_headers) {
        o_response.s_body = s_output.substr(i_position);
    } else {
        o_response.s_body = s_output;
    }
    return true;
}

// One readable sentence from a GitHub API error body, when it has one.
std::string api_message(const std::string &s_body) {
    std::string s_json_error;
    const gnome_appimage::json::value_c o_value =
        gnome_appimage::json::value_c::value_parse(s_body, s_json_error);
    if (!s_json_error.empty() || !o_value.value_is_object()) {
        return {};
    }
    const gnome_appimage::json::value_c *p_message = o_value.value_member("message");
    if (nullptr == p_message || !p_message->value_is_string()) {
        return {};
    }
    return p_message->value_as_string();
}

// Call the GitHub API and turn its HTTP errors into a reason a person can act on.
// A cached answer answers without asking again while it is fresh, and a stale
// one revalidates with its ETag, so repeated checks cost the API nothing but a
// 304, and within the window nothing at all.
bool github_api_get(const std::string &s_url, http_response_o &o_response,
                    std::string &s_error) {
    const std::string s_cache_path = github_cache_path(s_url);
    github_cache_entry_o o_cached;
    const bool b_have_cache = !s_cache_path.empty() && github_cache_read(s_cache_path, o_cached);
    const long i_cache_seconds = github_cache_seconds();
    const std::time_t i_now = std::time(nullptr);
    if (b_have_cache && 0 < i_cache_seconds && o_cached.i_time <= i_now
        && static_cast<long long>(i_now - o_cached.i_time) <= i_cache_seconds) {
        o_response.i_status = 200;
        o_response.s_headers = o_cached.s_headers;
        o_response.s_body = o_cached.s_body;
        o_response.b_from_cache = true;
        return true;
    }
    bool b_sent_token = false;
    if (!http_get(s_url, "application/vnd.github+json", false, true, o_response, s_error,
                  b_have_cache ? o_cached.s_etag : std::string(), &b_sent_token)) {
        return false;
    }
    if (304 == o_response.i_status && b_have_cache) {
        // Unchanged: serve the cached answer and refresh its window.
        o_response.i_status = 200;
        o_response.s_headers = o_cached.s_headers;
        o_response.s_body = o_cached.s_body;
        o_response.b_from_cache = true;
        github_cache_write(s_cache_path, o_response, o_cached.s_etag);
        return true;
    }
    if (http_status_ok(o_response)) {
        // Only an answer with an ETag is cached: without one a later check could
        // only revalidate by fetching everything again.
        const std::string s_etag = header_value(o_response.s_headers, "etag");
        if (!s_etag.empty()) {
            github_cache_write(s_cache_path, o_response, s_etag);
        }
        return true;
    }
    const std::string s_message = api_message(o_response.s_body);
    const std::string s_remaining = header_value(o_response.s_headers, "x-ratelimit-remaining");
    const std::string s_reset = header_value(o_response.s_headers, "x-ratelimit-reset");
    std::string s_lower_message = s_message;
    for (char &c_character : s_lower_message) {
        c_character = static_cast<char>(std::tolower(static_cast<unsigned char>(c_character)));
    }
    const bool b_rate_limit =
        (403 == o_response.i_status || 429 == o_response.i_status)
        && ("0" == s_remaining || std::string::npos != s_lower_message.find("rate limit"));
    if (b_rate_limit) {
        s_error = "GitHub API rate limit exceeded";
        if (!s_reset.empty()) {
            const std::time_t o_reset = static_cast<std::time_t>(std::atoll(s_reset.c_str()));
            std::tm o_utc{};
            if (0 < o_reset && nullptr != gmtime_r(&o_reset, &o_utc)) {
                char a_time[32] = {};
                if (0 < std::strftime(a_time, sizeof(a_time), "%Y-%m-%dT%H:%M:%SZ", &o_utc)) {
                    s_error += ", resetting at ";
                    s_error += a_time;
                }
            }
        }
        if (!b_sent_token) {
            s_error += "; set GITHUB_TOKEN or GH_TOKEN, or run gh auth login, to authenticate";
        } else {
            s_error += "; the configured GITHUB_TOKEN/GH_TOKEN or gh auth token is also "
                       "rate-limited";
        }
        return false;
    }
    s_error = "GitHub API answered HTTP " + std::to_string(o_response.i_status);
    if (!s_message.empty()) {
        s_error += ": " + s_message;
    }
    return false;
}

// Read the fields of one release object from the GitHub API.
bool release_from_object(const gnome_appimage::json::value_c &o_object,
                         update_release_o &o_release) {
    const gnome_appimage::json::value_c *p_tag = o_object.value_member("tag_name");
    if (nullptr == p_tag || !p_tag->value_is_string()) {
        return false;
    }
    o_release.tag = p_tag->value_as_string();
    const gnome_appimage::json::value_c *p_prerelease = o_object.value_member("prerelease");
    o_release.b_prerelease = nullptr != p_prerelease && p_prerelease->value_as_boolean();
    const gnome_appimage::json::value_c *p_draft = o_object.value_member("draft");
    o_release.b_draft = nullptr != p_draft && p_draft->value_as_boolean();
    const gnome_appimage::json::value_c *p_body = o_object.value_member("body");
    if (nullptr != p_body && p_body->value_is_string()) {
        o_release.body = p_body->value_as_string();
    }
    const gnome_appimage::json::value_c *p_assets = o_object.value_member("assets");
    if (nullptr == p_assets || !p_assets->value_is_array()) {
        return true;
    }
    for (const gnome_appimage::json::value_c &o_asset : p_assets->value_items()) {
        const gnome_appimage::json::value_c *p_name = o_asset.value_member("name");
        if (nullptr == p_name || !p_name->value_is_string()) {
            continue;
        }
        update_asset_o o_found;
        o_found.name = p_name->value_as_string();
        const gnome_appimage::json::value_c *p_size = o_asset.value_member("size");
        if (nullptr != p_size && p_size->value_is_number()) {
            const double d_size = p_size->value_as_number();
            if (std::isfinite(d_size) && 0.0 <= d_size
                && d_size < static_cast<double>(std::numeric_limits<long long>::max())
                && std::floor(d_size) == d_size) {
                o_found.i_size = static_cast<long long>(d_size);
            }
        }
        const gnome_appimage::json::value_c *p_url = o_asset.value_member("browser_download_url");
        if (nullptr != p_url && p_url->value_is_string()) {
            o_found.url = p_url->value_as_string();
        }
        const gnome_appimage::json::value_c *p_digest = o_asset.value_member("digest");
        if (nullptr != p_digest && p_digest->value_is_string()) {
            std::string s_digest = p_digest->value_as_string();
            if (0 == s_digest.compare(0, 7, "sha256:")) {
                s_digest = s_digest.substr(7);
            }
            if (64 == s_digest.size()) {
                bool b_hex = true;
                for (char &c_digit : s_digest) {
                    if (!std::isxdigit(static_cast<unsigned char>(c_digit))) {
                        b_hex = false;
                        break;
                    }
                    c_digit = static_cast<char>(std::tolower(static_cast<unsigned char>(c_digit)));
                }
                if (b_hex) {
                    o_found.digest = s_digest;
                }
            }
        }
        o_release.o_assets.push_back(std::move(o_found));
    }
    return true;
}

// Read the releases out of one API answer.  A single-release request answers with
// one object; a list request answers with an array, from which drafts are skipped.
bool releases_from_response(const std::string &s_body, bool b_is_list,
                            std::vector<update_release_o> &o_releases, bool &b_array_empty,
                            std::string &s_error) {
    std::string s_json_error;
    const gnome_appimage::json::value_c o_value =
        gnome_appimage::json::value_c::value_parse(s_body, s_json_error);
    if (!s_json_error.empty()) {
        s_error = "the answer is not JSON: " + s_json_error;
        return false;
    }
    if (!b_is_list) {
        if (!o_value.value_is_object()) {
            s_error = "the answer describes no release";
            return false;
        }
        update_release_o o_release;
        if (!release_from_object(o_value, o_release)) {
            const std::string s_message = api_message(s_body);
            s_error = !s_message.empty() ? "the API answered: " + s_message
                                         : "the answer describes no release";
            return false;
        }
        if (o_release.b_draft) {
            s_error = "the API answered with a draft release, which is not published";
            return false;
        }
        o_releases.push_back(std::move(o_release));
        return true;
    }
    if (!o_value.value_is_array()) {
        s_error = "the API answered with no releases";
        return false;
    }
    b_array_empty = o_value.value_items().empty();
    for (const gnome_appimage::json::value_c &o_item : o_value.value_items()) {
        update_release_o o_candidate;
        if (!release_from_object(o_item, o_candidate) || o_candidate.b_draft) {
            continue;
        }
        o_releases.push_back(std::move(o_candidate));
    }
    return true;
}

const update_asset_o *find_asset(const update_release_o &o_release,
                                 const std::string &s_pattern) {
    for (const update_asset_o &o_asset : o_release.o_assets) {
        if (gnome_appimage::appimage::update_pattern_matches(s_pattern, o_asset.name)) {
            return &o_asset;
        }
    }
    return nullptr;
}

// Take the first release that fits from parsed entries, newest first: it must fit
// the prerelease condition and carry both assets the update information names.  A
// release that fits the condition but lacks an asset is skipped, so a repository
// whose newest build ships none of the named file still updates from the newest
// build that does.
bool take_fitting_release(const std::vector<update_release_o> &o_releases,
                          bool b_want_prerelease,
                          const gnome_appimage::appimage::update_information_o &o_update,
                          update_release_o &o_release) {
    for (const update_release_o &o_candidate : o_releases) {
        if (b_want_prerelease && !o_candidate.b_prerelease) {
            continue;
        }
        if (nullptr == find_asset(o_candidate, o_update.zsync_pattern)) {
            continue;
        }
        if (!o_update.image_pattern.empty()
            && nullptr == find_asset(o_candidate, o_update.image_pattern)) {
            continue;
        }
        o_release = o_candidate;
        return true;
    }
    return false;
}

// The version a release tag names: a leading v or V in front of a digit is how people
// tag releases, and it is not part of the version.
std::string release_version(const std::string &s_tag) {
    if (2 <= s_tag.size() && ('v' == s_tag[0] || 'V' == s_tag[0])
        && 0 != std::isdigit(static_cast<unsigned char>(s_tag[1]))) {
        return s_tag.substr(1);
    }
    return s_tag;
}

// Resolve a URL reference from a .zsync header (the URL: line) against the
// .zsync file's own URL: the reference may be absolute, host-relative, or
// relative to the .zsync file's directory.  An alias .zsync often names a
// different, versioned file than the .zsync URL's basename.
std::string resolve_url_reference(const std::string &s_base, const std::string &s_reference) {
    if (std::string::npos != s_reference.find("://")) {
        return s_reference;
    }
    const std::size_t i_scheme = s_base.find("://");
    const std::size_t i_host_start = std::string::npos == i_scheme ? 0 : i_scheme + 3;
    const std::size_t i_path = s_base.find('/', i_host_start);
    const std::string s_origin =
        std::string::npos == i_path ? s_base : s_base.substr(0, i_path);
    if (!s_reference.empty() && '/' == s_reference[0]) {
        if ('/' == s_reference[1]) {
            // Protocol-relative: //host/path takes the base URL's scheme.
            const std::size_t i_colon = s_base.find(':');
            if (std::string::npos != i_colon) {
                return s_base.substr(0, i_colon) + ":" + s_reference;
            }
        }
        return s_origin + s_reference;
    }
    const std::size_t i_last_slash = s_base.rfind('/');
    if (std::string::npos == i_last_slash
        || (std::string::npos != i_scheme && i_last_slash < i_scheme + 3)) {
        return s_origin + "/" + s_reference;
    }
    return s_base.substr(0, i_last_slash + 1) + s_reference;
}

// SHA-1, for the identity field a plain zsync control file carries.  It is used
// only for comparison with that header, not as a security check.
class sha1_c {
public:
    void sha1_update(const std::uint8_t *p_data, std::size_t u_size) {
        u_total_ += u_size;
        while (0 < u_size) {
            const std::size_t u_take = std::min(u_size, sizeof(o_buffer_) - u_used_);
            std::memcpy(o_buffer_ + u_used_, p_data, u_take);
            u_used_ += u_take;
            p_data += u_take;
            u_size -= u_take;
            if (sizeof(o_buffer_) == u_used_) {
                sha1_transform(o_buffer_);
                u_used_ = 0;
            }
        }
    }

    std::string sha1_hex_digest() {
        const std::uint64_t u_bits = u_total_ * 8;
        const std::uint8_t u_one = 0x80;
        sha1_update(&u_one, 1);
        const std::uint8_t u_zero = 0;
        while (56 != u_used_) {
            sha1_update(&u_zero, 1);
        }
        std::uint8_t o_length[8];
        for (int i_index = 0; i_index < 8; i_index++) {
            o_length[7 - i_index] = static_cast<std::uint8_t>(u_bits >> (8 * i_index));
        }
        sha1_update(o_length, 8);
        static const char *HEX = "0123456789abcdef";
        std::string s_digest;
        for (const std::uint32_t u_word : o_state_) {
            for (int i_shift = 28; 0 <= i_shift; i_shift -= 4) {
                s_digest += HEX[(u_word >> i_shift) & 0x0f];
            }
        }
        return s_digest;
    }

private:
    static std::uint32_t sha1_rotate_left(std::uint32_t u_value, unsigned int u_bits) {
        return (u_value << u_bits) | (u_value >> (32U - u_bits));
    }

    void sha1_transform(const std::uint8_t *p_block) {
        std::uint32_t o_words[80];
        for (int i_index = 0; i_index < 16; i_index++) {
            o_words[i_index] =
                (static_cast<std::uint32_t>(p_block[i_index * 4]) << 24)
                | (static_cast<std::uint32_t>(p_block[i_index * 4 + 1]) << 16)
                | (static_cast<std::uint32_t>(p_block[i_index * 4 + 2]) << 8)
                | static_cast<std::uint32_t>(p_block[i_index * 4 + 3]);
        }
        for (int i_index = 16; i_index < 80; i_index++) {
            o_words[i_index] = sha1_rotate_left(o_words[i_index - 3] ^ o_words[i_index - 8]
                                               ^ o_words[i_index - 14] ^ o_words[i_index - 16],
                                           1);
        }
        std::uint32_t a = o_state_[0];
        std::uint32_t b = o_state_[1];
        std::uint32_t c = o_state_[2];
        std::uint32_t d = o_state_[3];
        std::uint32_t e = o_state_[4];
        for (int i_index = 0; i_index < 80; i_index++) {
            std::uint32_t f = 0;
            std::uint32_t k = 0;
            if (i_index < 20) {
                f = (b & c) | ((~b) & d);
                k = 0x5A827999U;
            } else if (i_index < 40) {
                f = b ^ c ^ d;
                k = 0x6ED9EBA1U;
            } else if (i_index < 60) {
                f = (b & c) | (b & d) | (c & d);
                k = 0x8F1BBCDCU;
            } else {
                f = b ^ c ^ d;
                k = 0xCA62C1D6U;
            }
            const std::uint32_t u_temp =
                sha1_rotate_left(a, 5) + f + e + k + o_words[i_index];
            e = d;
            d = c;
            c = sha1_rotate_left(b, 30);
            b = a;
            a = u_temp;
        }
        o_state_[0] += a;
        o_state_[1] += b;
        o_state_[2] += c;
        o_state_[3] += d;
        o_state_[4] += e;
    }

    std::uint32_t o_state_[5] = {0x67452301U, 0xEFCDAB89U, 0x98BADCFEU, 0x10325476U,
                                 0xC3D2E1F0U};
    std::uint64_t u_total_ = 0;
    std::uint8_t o_buffer_[64] = {};
    std::size_t u_used_ = 0;
};

bool sha1_of_file(const std::string &s_path, std::string &s_digest, std::string &s_error) {
    std::ifstream o_input(s_path, std::ios::binary);
    if (!o_input) {
        s_error = "cannot read " + s_path;
        return false;
    }
    sha1_c o_hash;
    std::vector<char> o_buffer(1 << 16);
    while (o_input) {
        o_input.read(o_buffer.data(), static_cast<std::streamsize>(o_buffer.size()));
        const std::streamsize i_count = o_input.gcount();
        if (0 < i_count) {
            o_hash.sha1_update(reinterpret_cast<const std::uint8_t *>(o_buffer.data()),
                          static_cast<std::size_t>(i_count));
        }
    }
    s_digest = o_hash.sha1_hex_digest();
    return true;
}

// The time a zsync control file's MTime names.  The format is an HTTP-style date,
// either with a numeric zone or the word GMT.  A date whose fields normalize to a
// different day, such as 32 January, is not a date this tool accepts.
bool parse_zsync_mtime(const std::string &s_text, std::time_t &o_time) {
    const char *FORMATS[] = {"%a, %d %b %Y %H:%M:%S %z", "%a, %d %b %Y %H:%M:%S GMT",
                             "%a, %d %b %Y %H:%M:%S UTC", "%a, %d %b %Y %H:%M:%S",
                             "%Y-%m-%dT%H:%M:%SZ"};
    for (const char *s_format : FORMATS) {
        std::tm o_tm{};
        char *p_end = strptime(s_text.c_str(), s_format, &o_tm);
        if (nullptr == p_end || '\0' != *p_end) {
            continue;
        }
        o_tm.tm_isdst = 0;
        const std::time_t o_local = timegm(&o_tm);
        std::tm o_round{};
        if (nullptr == gmtime_r(&o_local, &o_round)
            || o_round.tm_year != o_tm.tm_year || o_round.tm_mon != o_tm.tm_mon
            || o_round.tm_mday != o_tm.tm_mday || o_round.tm_hour != o_tm.tm_hour
            || o_round.tm_min != o_tm.tm_min || o_round.tm_sec != o_tm.tm_sec) {
            continue;
        }
        if (std::string::npos != std::string(s_format).find("%a")) {
            static const char *WEEKDAYS[] = {"Sun", "Mon", "Tue", "Wed",
                                             "Thu", "Fri", "Sat"};
            if (3 > s_text.size()) {
                continue;
            }
            bool b_weekday_matches = 0 <= o_round.tm_wday && 6 >= o_round.tm_wday;
            if (b_weekday_matches) {
                for (int i_index = 0; i_index < 3; i_index++) {
                    if (std::tolower(static_cast<unsigned char>(s_text[i_index]))
                        != std::tolower(static_cast<unsigned char>(
                               WEEKDAYS[o_round.tm_wday][i_index]))) {
                        b_weekday_matches = false;
                        break;
                    }
                }
            }
            if (!b_weekday_matches) {
                continue;
            }
        }
        std::time_t o_value = o_local;
        if (std::string::npos != std::string(s_format).find("%z")) {
            o_value -= o_tm.tm_gmtoff;
        }
        o_time = o_value;
        return true;
    }
    return false;
}

std::string join_sentences(const std::vector<std::string> &o_parts,
                           const std::string &s_separator) {
    std::string s_result;
    for (const std::string &s_part : o_parts) {
        if (!s_result.empty()) {
            s_result += s_separator;
        }
        s_result += s_part;
    }
    return s_result;
}

bool is_usable_offered_name(const std::string &s_name) {
    if (s_name.empty() || "." == s_name || ".." == s_name) {
        return false;
    }
    for (const char c_character : s_name) {
        const unsigned char u_character = static_cast<unsigned char>(c_character);
        if ('/' == c_character || '\\' == c_character || 0x20 > u_character
            || 0x7f == u_character) {
            return false;
        }
    }
    return true;
}

// Ask the transport named by one update-information value what it has, and compare that
// with the installed version.  Fills `o_result.problem` rather than failing.
void check_update(const std::string &s_appimage, const std::string &s_information,
                  const std::string &s_installed_version, const std::string &s_installed_source,
                  update_check_o &o_result) {
    using gnome_appimage::appimage::update_transport_e;
    using gnome_appimage::appimage::update_plain_http_warning;

    o_result.appimage = s_appimage;
    o_result.information = s_information;
    o_result.installed_version = s_installed_version;
    o_result.installed_source = s_installed_source;

    const gnome_appimage::appimage::update_information_o o_update =
        understand_update_information(s_information);
    if (update_transport_e::absent == o_update.transport) {
        o_result.problem = "the AppImage carries no update information, so there is nothing "
                           "to ask";
        return;
    }
    if (!o_update.usable) {
        o_result.problem = o_update.problem;
        return;
    }

    std::string s_error;
    if (update_transport_e::github_releases == o_update.transport) {
        update_release_o o_release;
        if (!o_update.request_is_list) {
            http_response_o o_response;
            if (!github_api_get(o_update.request_url, o_response, s_error)) {
                o_result.problem = s_error;
                return;
            }
            o_result.b_served_from_cache = o_response.b_from_cache;
            std::vector<update_release_o> o_releases;
            bool b_array_empty = false;
            if (!releases_from_response(o_response.s_body, false, o_releases, b_array_empty,
                                        s_error)) {
                o_result.problem = s_error;
                return;
            }
            o_release = o_releases.front();
        } else {
            const bool b_want_prerelease = "latest-pre" == o_update.release;
            std::string s_page_url = o_update.request_url;
            bool b_found = false;
            bool b_all_cached = true;
            for (int i_page = 0; i_page < 10 && !b_found; i_page++) {
                http_response_o o_response;
                if (!github_api_get(s_page_url, o_response, s_error)) {
                    o_result.problem = s_error;
                    return;
                }
                if (!o_response.b_from_cache) {
                    b_all_cached = false;
                }
                std::vector<update_release_o> o_releases;
                bool b_array_empty = false;
                if (!releases_from_response(o_response.s_body, true, o_releases, b_array_empty,
                                            s_error)) {
                    o_result.problem = s_error;
                    return;
                }
                if (b_array_empty && 0 == i_page) {
                    o_result.problem = "the API answered with no releases";
                    return;
                }
                if (take_fitting_release(o_releases, b_want_prerelease, o_update, o_release)) {
                    b_found = true;
                    break;
                }
                const std::string s_next = next_link_from_headers(o_response.s_headers);
                if (s_next.empty()) {
                    break;
                }
                if (!is_github_url(s_next)) {
                    o_result.problem =
                        "the API named a next page outside GitHub, which is not followed: "
                        + s_next;
                    return;
                }
                if (!is_https_scheme_url(s_next)) {
                    o_result.problem =
                        "the API named a next page that is not HTTPS, which is not followed: "
                        + s_next;
                    return;
                }
                s_page_url = s_next;
            }
            if (!b_found) {
                o_result.problem = "the API answered with no release that fits";
                return;
            }
            o_result.b_served_from_cache = b_all_cached;
        }
        o_result.latest_version = release_version(o_release.tag);
        o_result.release_notes = o_release.body;
        const update_asset_o *p_zsync = find_asset(o_release, o_update.zsync_pattern);
        if (nullptr == p_zsync) {
            o_result.problem = "release " + o_release.tag + " has no asset matching "
                               + o_update.zsync_pattern;
            return;
        }
        o_result.zsync_name = p_zsync->name;
        o_result.i_zsync_size = p_zsync->i_size;
        o_result.zsync_url = p_zsync->url;
        if (!is_http_scheme_url(o_result.zsync_url)) {
            o_result.problem = "the update transport names a non-HTTP URL: "
                               + o_result.zsync_url;
            return;
        }
        if (o_update.image_pattern.empty()) {
            o_result.problem = "the update information names no AppImage, only a zsync file";
            return;
        }
        const update_asset_o *p_image = find_asset(o_release, o_update.image_pattern);
        if (nullptr == p_image) {
            o_result.problem = "release " + o_release.tag + " has no asset matching "
                               + o_update.image_pattern;
            return;
        }
        o_result.asset_name = p_image->name;
        if (!is_usable_offered_name(o_result.asset_name)) {
            o_result.problem = "the release names an unusable asset file name: "
                               + o_result.asset_name;
            return;
        }
        o_result.i_asset_size = p_image->i_size;
        o_result.download_url = p_image->url;
        if (!is_http_scheme_url(o_result.download_url)) {
            o_result.problem = "the update transport names a non-HTTP URL: "
                               + o_result.download_url;
            return;
        }
        o_result.published_digest = p_image->digest;
        // A release usually publishes a sha256 sidecar beside the file, named after it
        // in either case.
        for (const update_asset_o &o_asset : o_release.o_assets) {
            if (o_asset.name == p_image->name
                || 0 != o_asset.name.find(p_image->name)) {
                continue;
            }
            std::string s_suffix = o_asset.name.substr(p_image->name.size());
            for (char &c_digit : s_suffix) {
                c_digit = static_cast<char>(std::tolower(static_cast<unsigned char>(c_digit)));
            }
            if (std::string::npos != s_suffix.find("sha256")) {
                o_result.digest_url = o_asset.url;
                break;
            }
        }
    } else {
        http_response_o o_response;
        if (!http_get(o_update.request_url, {}, true, false, o_response, s_error)) {
            o_result.problem = s_error;
            return;
        }
        if (!http_status_ok(o_response)) {
            o_result.problem = "the server answered HTTP "
                               + std::to_string(o_response.i_status);
            return;
        }
        // A .zsync file starts with "key: value" header lines; Filename names the
        // AppImage this zsync file updates, and URL names where it lives when it is
        // not beside the .zsync file.  Length, SHA-1 and MTime are the file's identity.
        std::istringstream o_lines(o_response.s_body);
        std::string s_line;
        std::string s_target_url;
        bool b_has_length = false;
        while (std::getline(o_lines, s_line)) {
            const std::string s_trimmed = trim_spaces(s_line);
            if (0 == s_trimmed.compare(0, 9, "Filename:")) {
                o_result.asset_name = trim_spaces(s_trimmed.substr(9));
            } else if (0 == s_trimmed.compare(0, 7, "Length:")) {
                const std::string s_length = trim_spaces(s_trimmed.substr(7));
                std::uint64_t u_length = 0;
                if (!parse_bounded_uint64(
                        s_length,
                        static_cast<std::uint64_t>(std::numeric_limits<long long>::max()),
                        u_length)) {
                    o_result.problem =
                        "the zsync file's Length is not a decimal number: " + s_length;
                    return;
                }
                o_result.i_asset_size = static_cast<long long>(u_length);
                b_has_length = true;
            } else if (0 == s_trimmed.compare(0, 6, "SHA-1:")) {
                o_result.zsync_sha1 = trim_spaces(s_trimmed.substr(6));
                for (char &c_digit : o_result.zsync_sha1) {
                    c_digit =
                        static_cast<char>(std::tolower(static_cast<unsigned char>(c_digit)));
                }
            } else if (0 == s_trimmed.compare(0, 6, "MTime:")) {
                o_result.zsync_mtime = trim_spaces(s_trimmed.substr(6));
            } else if (0 == s_trimmed.compare(0, 4, "URL:")) {
                s_target_url = trim_spaces(s_trimmed.substr(4));
            }
        }
        if (o_result.asset_name.empty()) {
            o_result.problem = "the zsync file names no Filename, so nothing can be compared";
            return;
        }
        if (!is_usable_offered_name(o_result.asset_name)) {
            o_result.problem = "the zsync file names an unusable Filename: "
                               + o_result.asset_name;
            return;
        }
        o_result.download_url = s_target_url.empty()
                                    ? o_update.image_pattern
                                    : resolve_url_reference(o_update.request_url, s_target_url);
        if (!is_http_scheme_url(o_result.download_url)) {
            o_result.problem = "the update transport names a non-HTTP URL: "
                               + o_result.download_url;
            return;
        }
        o_result.zsync_url = o_update.request_url;
        o_result.warning = update_plain_http_warning(o_update.request_url);
        if (o_result.warning.empty() && !o_result.download_url.empty()) {
            o_result.warning = update_plain_http_warning(o_result.download_url);
        }

        // Compare every identity field the control file actually supplied with the
        // installed file.
        struct stat o_installed_status = {};
        const bool b_have_status = 0 == stat(s_appimage.c_str(), &o_installed_status);
        const std::string s_installed_name = fs::path(s_appimage).filename().string();
        o_result.identity = "same";
        const auto add_difference = [&o_result](const std::string &s_difference) {
            o_result.identity = "different";
            o_result.identity_differences.push_back(s_difference);
        };
        if (o_result.asset_name != s_installed_name) {
            add_difference("Filename differs: offered " + o_result.asset_name
                           + ", installed " + s_installed_name);
        }
        if (b_has_length && b_have_status
            && static_cast<long long>(o_installed_status.st_size) != o_result.i_asset_size) {
            add_difference("Length differs: offered " + std::to_string(o_result.i_asset_size)
                           + ", installed "
                           + std::to_string(o_installed_status.st_size));
        }
        if (!o_result.zsync_sha1.empty()) {
            std::string s_installed_sha1;
            std::string s_sha1_error;
            if (!sha1_of_file(s_appimage, s_installed_sha1, s_sha1_error)) {
                add_difference("SHA-1 could not be computed: " + s_sha1_error);
            } else if (s_installed_sha1 != o_result.zsync_sha1) {
                add_difference("SHA-1 differs: offered " + o_result.zsync_sha1
                               + ", installed " + s_installed_sha1);
            }
        }
        if (!o_result.zsync_mtime.empty()) {
            std::time_t o_offered_mtime = 0;
            std::time_t o_installed_mtime = 0;
            if (!parse_zsync_mtime(o_result.zsync_mtime, o_offered_mtime)) {
                add_difference("MTime is not a date this tool can parse: "
                               + o_result.zsync_mtime);
            } else if (b_have_status) {
                o_installed_mtime = o_installed_status.st_mtime;
                if (o_installed_mtime != o_offered_mtime) {
                    add_difference("MTime differs: offered " + o_result.zsync_mtime
                                   + ", installed " + std::to_string(o_installed_mtime));
                }
            }
        }
        const std::string s_offered_version =
            integration_version_from_filename(o_result.asset_name);
        if (s_offered_version.empty()) {
            o_result.relation =
                "same" == o_result.identity ? "same-file" : "other-file";
            return;
        }
        o_result.latest_version = s_offered_version;
    }

    if (o_result.installed_version.empty()) {
        o_result.relation = "unknown";
        return;
    }
    const int i_relation = gnome_appimage::version::compare_versions(o_result.latest_version,
                                                                    o_result.installed_version);
    if (0 > i_relation) {
        o_result.relation = "older";
    } else if (0 < i_relation) {
        o_result.relation = "newer";
        o_result.b_update_available = true;
    } else {
        o_result.relation = "same";
    }
}

// The sentence a person reads for one check.
std::string update_check_sentence(const update_check_o &o_check) {
    if (!o_check.applied.empty()) {
        return o_check.applied;
    }
    if (!o_check.problem.empty()) {
        return "cannot check: " + o_check.problem;
    }
    if ("newer" == o_check.relation) {
        return "an update is available: " + o_check.latest_version;
    }
    if ("same" == o_check.relation) {
        return "up to date (" + o_check.latest_version + ")";
    }
    if ("same-file" == o_check.relation) {
        return "up to date: the transport offers the file that is installed";
    }
    if ("other-file" == o_check.relation) {
        std::string s_sentence = "a different file is offered: " + o_check.asset_name;
        if (!o_check.identity_differences.empty()) {
            s_sentence += " (" + join_sentences(o_check.identity_differences, "; ") + ")";
        }
        return s_sentence
               + " (the transport names no version, so this tool cannot tell whether it is "
                 "newer)";
    }
    if ("older" == o_check.relation) {
        return "the release is older than the installed version: " + o_check.latest_version
               + " against " + o_check.installed_version;
    }
    return "the installed version is unknown, and the release names "
           + o_check.latest_version;
}

// How many lines of a release body the text report prints.  A release body is
// markdown and can be enormous; the JSON carries the whole text.
constexpr std::size_t RELEASE_NOTES_MAX_LINES = 20;

// The first u_max_lines of a release body at line boundaries, with a marker
// when the rest was left out.
std::string truncate_release_notes(const std::string &s_notes, std::size_t u_max_lines) {
    std::vector<std::string> o_lines;
    std::istringstream o_stream(s_notes);
    std::string s_line;
    while (std::getline(o_stream, s_line)) {
        o_lines.push_back(s_line);
    }
    if (o_lines.size() <= u_max_lines) {
        return s_notes;
    }
    std::string s_result;
    for (std::size_t i_index = 0; i_index < u_max_lines; i_index++) {
        s_result += (s_result.empty() ? std::string() : "\n") + o_lines[i_index];
    }
    s_result += "\n... (truncated; the release page has the rest)";
    return s_result;
}

void print_update_check_text(const update_check_o &o_check) {
    std::cout << "checking: " << o_check.appimage << '\n';
    std::cout << "  update-information: "
              << (o_check.information.empty() ? "(absent)" : o_check.information) << '\n';
    if (!o_check.installed_version.empty()) {
        std::cout << "  installed-version: " << o_check.installed_version;
        if (!o_check.installed_source.empty()) {
            std::cout << "  (from " << o_check.installed_source << ')';
        }
        std::cout << '\n';
    }
    std::cout << "  result: " << update_check_sentence(o_check) << '\n';
    if (!o_check.warning.empty()) {
        std::cout << "  warning: " << o_check.warning << '\n';
    }
    if (o_check.b_served_from_cache) {
        std::cout << "  cached: the answer came from the local cache\n";
    }
    if (!o_check.release_notes.empty()) {
        std::cout << "  release-notes:\n";
        std::istringstream o_notes(
            truncate_release_notes(o_check.release_notes, RELEASE_NOTES_MAX_LINES));
        std::string s_note_line;
        while (std::getline(o_notes, s_note_line)) {
            std::cout << "    " << s_note_line << '\n';
        }
    }
    if (!o_check.asset_name.empty()) {
        std::cout << "  appimage-asset: " << o_check.asset_name;
        if (0 < o_check.i_asset_size) {
            std::cout << "  (" << o_check.i_asset_size << " bytes)";
        }
        std::cout << '\n';
    }
    if (!o_check.zsync_name.empty()) {
        std::cout << "  zsync-asset: " << o_check.zsync_name;
        if (0 < o_check.i_zsync_size) {
            std::cout << "  (" << o_check.i_zsync_size << " bytes)";
        }
        std::cout << '\n';
    }
    if (!o_check.zsync_sha1.empty()) {
        std::cout << "  zsync-sha1: " << o_check.zsync_sha1 << '\n';
    }
    if (!o_check.zsync_mtime.empty()) {
        std::cout << "  zsync-mtime: " << o_check.zsync_mtime << '\n';
    }
    if (!o_check.identity_differences.empty()) {
        std::cout << "  identity: "
                  << join_sentences(o_check.identity_differences, "; ") << '\n';
    }
}

// Tell the user the result without a terminal: the launcher's context action runs this
// from the shell's menu, where nothing else would be visible.
void notify_update_checks(const std::vector<update_check_o> &o_checks) {
    std::string s_text;
    for (const update_check_o &o_check : o_checks) {
        if (!s_text.empty()) {
            s_text += "\n";
        }
        s_text += fs::path(o_check.appimage).filename().string() + ": "
                  + update_check_sentence(o_check);
    }
    if (s_text.empty()) {
        return;
    }
    if (command_exists("zenity") && has_display()) {
        static_cast<void>(capture_command(
            {"zenity", "--info", "--title=AppImage updates", "--text=" + s_text}));
        return;
    }
    if (command_exists("notify-send")) {
        static_cast<void>(capture_command(
            {"notify-send", "AppImage updates", s_text}));
        return;
    }
    std::cerr << "note: neither zenity nor notify-send is installed; the result is:\n"
              << s_text << '\n';
}

// Check each of these AppImages once.  Reading the file is what an update check is
// about, not whether it is integrated, so a launcher conflict must not stop it.
std::vector<update_check_o> run_update_checks(const appimage_integrator_c &o_integrator,
                                              const std::vector<std::string> &o_paths) {
    std::vector<update_check_o> o_checks;
    for (const std::string &s_target : o_paths) {
        gnome_appimage::appimage::appimage_info_o o_info;
        update_check_o o_check;
        if (!gnome_appimage::appimage::appimage_reader_c::appimage_reader_read(s_target, o_info)) {
            o_check.appimage = s_target;
            o_check.problem = o_info.error;
            o_checks.push_back(std::move(o_check));
            continue;
        }
        std::string s_version_source;
        const std::string s_version = o_integrator.appimage_integrator_appimage_version(s_target, s_version_source);
        check_update(s_target, o_info.update_information, s_version, s_version_source, o_check);
        o_checks.push_back(std::move(o_check));
    }
    return o_checks;
}


// Run a command with the terminal attached, for a download that takes minutes: curl's
// progress has to be visible, so this does not capture the output.
bool run_inherit(const std::vector<std::string> &o_arguments, int &i_status) {
    const pid_t i_child = fork();
    if (0 > i_child) {
        return false;
    }
    if (0 == i_child) {
        std::vector<char *> o_argv;
        o_argv.reserve(o_arguments.size() + 1);
        for (const std::string &s_argument : o_arguments) {
            o_argv.push_back(const_cast<char *>(s_argument.c_str()));
        }
        o_argv.push_back(nullptr);
        execvp(o_argv[0], o_argv.data());
        _exit(127);
    }
    int i_wait_status = 0;
    waitpid(i_child, &i_wait_status, 0);
    i_status = WIFEXITED(i_wait_status) ? WEXITSTATUS(i_wait_status) : -1;
    return true;
}

// The digest of a whole file, lowercase hexadecimal.
bool sha256_of_file(const std::string &s_path, std::string &s_digest, std::string &s_error) {
    std::ifstream o_input(s_path, std::ios::binary);
    if (!o_input) {
        s_error = "cannot read " + s_path;
        return false;
    }
    gnome_appimage::crypto::sha256_c o_hash;
    std::vector<char> o_buffer(1 << 16);
    while (o_input) {
        o_input.read(o_buffer.data(), static_cast<std::streamsize>(o_buffer.size()));
        const std::streamsize i_count = o_input.gcount();
        if (0 < i_count) {
            o_hash.sha256_update(reinterpret_cast<const std::uint8_t *>(o_buffer.data()),
                          static_cast<std::size_t>(i_count));
        }
    }
    s_digest = o_hash.sha256_hex_digest();
    return true;
}

// The first 64-character hexadecimal run in a text, which is what a published
// `<file>-SHA256.txt` holds.
std::string first_hex_digest(const std::string &s_text) {
    std::string s_current;
    for (const char c_character : s_text) {
        if (0 != std::isxdigit(static_cast<unsigned char>(c_character))) {
            s_current += static_cast<char>(std::tolower(static_cast<unsigned char>(c_character)));
            if (64 == s_current.size()) {
                return s_current;
            }
            continue;
        }
        s_current.clear();
    }
    return {};
}

// The zsync client to fetch a delta with, when one is installed.  zsync and zsync2
// take `-i <seed> -o <output> <url.zsync>`, which fits the temporary-file flow:
// the installed file seeds the delta and the verified result is the temporary
// file.  appimageupdatetool rewrites the installed file in place and cannot fill
// that temporary file, so it is not used.
std::string find_zsync_client() {
    if (command_exists("zsync2")) {
        return "zsync2";
    }
    if (command_exists("zsync")) {
        return "zsync";
    }
    return {};
}

// Download a URL to a file.  curl writes the file; the progress is left on the
// terminal, because this can be hundreds of megabytes.
bool download_file(const std::string &s_url, const std::string &s_path, long long i_max_size,
                   std::string &s_error) {
    if (!is_http_scheme_url(s_url)) {
        s_error = "only http:// and https:// URLs can be downloaded, not: " + s_url;
        return false;
    }
    if (!command_exists("curl")) {
        s_error = "curl is not installed, so nothing can be downloaded";
        return false;
    }
    std::vector<std::string> o_command = {
        "curl", "-sS", "-L", "-f", "--connect-timeout", "20", "--speed-limit", "1024",
        "--speed-time", "60", "--proto", "=http,https", "--proto-redir", "=http,https",
        "-H", "User-Agent: " + tool_user_agent()};
    if (0 < i_max_size) {
        o_command.push_back("--max-filesize");
        o_command.push_back(std::to_string(i_max_size));
    }
    const std::string s_token =
        (is_github_url(s_url) && is_https_scheme_url(s_url)) ? github_token() : std::string();
    curl_header_config_c o_auth_config(s_token);
    if (!s_token.empty()) {
        if (o_auth_config.curl_header_config_path().empty()) {
            s_error = "cannot write temporary curl authorization config";
            return false;
        }
        o_command.push_back("-K");
        o_command.push_back(o_auth_config.curl_header_config_path());
    }
    o_command.push_back("-o");
    o_command.push_back(s_path);
    o_command.push_back("--progress-bar");
    o_command.push_back(s_url);
    int i_status = 0;
    const bool b_ran = run_inherit(o_command, i_status);
    if (!b_ran) {
        s_error = "cannot run curl";
        return false;
    }
    if (0 != i_status) {
        if (63 == i_status && 0 < i_max_size) {
            s_error = "the download is larger than the announced "
                      + std::to_string(i_max_size) + " bytes";
        } else {
            s_error = "the download failed (curl exit " + std::to_string(i_status) + ")";
        }
        return false;
    }
    std::error_code o_error;
    if (!fs::is_regular_file(s_path, o_error) || 0 == fs::file_size(s_path, o_error)) {
        s_error = "the download produced no file";
        return false;
    }
    return true;
}

// Give a downloaded file the same executable bits its readability suggests, which is
// what an AppImage needs and what the integrator does for a file it places.
bool make_executable_file(const std::string &s_path, std::string &s_error) {
    struct stat o_status = {};
    if (0 != stat(s_path.c_str(), &o_status)) {
        s_error = "cannot read the mode of " + s_path;
        return false;
    }
    const mode_t u_mode = o_status.st_mode | ((o_status.st_mode & 0444) >> 2);
    if (0 != chmod(s_path.c_str(), u_mode)) {
        s_error = "cannot make " + s_path + " executable";
        return false;
    }
    return true;
}

// What verifying a downloaded file found.
struct update_verification_o {
    std::string digest;
    std::string digest_against;   // the published digest, when there was one
    bool b_digest_published = false;
    std::string signature;        // the signature label of the downloaded file
    bool b_refused = false;
    std::string problem;
};

// Check a downloaded file before it replaces a working one.  A published digest is
// compared; the file's own `.sha256_sig` is verified when it holds one.  Either kind of
// mismatch refuses the update, and a file with nothing to check is reported as
// unverified rather than as verified.
bool verify_download(const std::string &s_path, const std::string &s_digest_url,
                     const std::string &s_published_digest,
                     update_verification_o &o_result, std::string &s_error) {
    using gnome_appimage::appimage::appimage_detection_e;
    using gnome_appimage::appimage::appimage_info_o;
    using gnome_appimage::appimage::appimage_reader_c;
    using gnome_appimage::appimage::appimage_signature_e;
    using gnome_appimage::appimage::appimage_signature_label;
    using gnome_appimage::appimage::appimage_signature_result_e;
    using gnome_appimage::appimage::verify_appimage_signature;

    if (!sha256_of_file(s_path, o_result.digest, s_error)) {
        return false;
    }
    if (!s_published_digest.empty()) {
        o_result.b_digest_published = true;
        o_result.digest_against = s_published_digest;
        if (s_published_digest != o_result.digest) {
            o_result.problem = "the downloaded file is not the published one: expected "
                               + s_published_digest + " but it is " + o_result.digest;
            o_result.b_refused = true;
            return true;
        }
    } else if (!s_digest_url.empty()) {
        std::string s_body;
        std::string s_fetch_error;
        http_response_o o_digest_response;
        const bool b_fetched = http_get(s_digest_url, {}, false, is_github_url(s_digest_url),
                                        o_digest_response, s_fetch_error);
        if (b_fetched && http_status_ok(o_digest_response)) {
            s_body = o_digest_response.s_body;
            const std::string s_published = first_hex_digest(s_body);
            if (s_published.empty()) {
                o_result.problem = "the published digest file holds no digest";
                o_result.b_refused = true;
                return true;
            }
            o_result.b_digest_published = true;
            o_result.digest_against = s_published;
            if (s_published != o_result.digest) {
                o_result.problem = "the downloaded file is not the published one: expected "
                                   + s_published + " but it is " + o_result.digest;
                o_result.b_refused = true;
                return true;
            }
        } else {
            // The release named a digest but it could not be fetched: that is not a
            // mismatch, but it is not a verification either.
            if (s_fetch_error.empty()) {
                s_fetch_error = "HTTP " + std::to_string(o_digest_response.i_status);
            }
            o_result.problem = "the published digest could not be fetched: " + s_fetch_error;
        }
    }

    appimage_info_o o_info;
    if (!appimage_reader_c::appimage_reader_read(s_path, o_info)) {
        o_result.problem = "the downloaded file cannot be read as an AppImage: " + o_info.error;
        o_result.b_refused = true;
        return true;
    }
    if (appimage_detection_e::type2 != o_info.detection) {
        o_result.problem = "the downloaded file is not a type 2 AppImage";
        o_result.b_refused = true;
        return true;
    }
    o_result.signature = appimage_signature_label(o_info);
    if (appimage_signature_e::hex_digest == o_info.signature
        || appimage_signature_e::pgp_signature == o_info.signature) {
        std::string s_signature_error;
        static_cast<void>(verify_appimage_signature(s_path, o_info, s_signature_error));
        o_result.signature = appimage_signature_label(o_info);
        if (appimage_signature_result_e::mismatch == o_info.signature_result) {
            o_result.problem = "the downloaded file's own signature does not match it: "
                               + s_signature_error;
            o_result.b_refused = true;
            return true;
        }
    }
    return true;
}

// The file name a transport offered, without any directory part: an asset name from a
// release, or the Filename a zsync file named.
std::string offered_file_name(const update_check_o &o_check) {
    if (!is_usable_offered_name(o_check.asset_name)) {
        return {};
    }
    return fs::path(o_check.asset_name).filename().string();
}

std::string canonical_key(const std::string &s_path) {
    std::error_code o_error;
    return fs::weakly_canonical(fs::path(s_path), o_error).string();
}

// One file a transaction may overwrite, captured before the first write.
struct file_snapshot_o {
    std::string path;
    bool b_existed = false;
    bool b_regular = false;
    fs::perms o_permissions = fs::perms::none;
    std::string s_content;
};

bool snapshot_file(std::vector<file_snapshot_o> &o_snapshots, const std::string &s_path,
                   std::string &s_error) {
    if (s_path.empty()) {
        return true;
    }
    for (const file_snapshot_o &o_existing : o_snapshots) {
        if (o_existing.path == s_path) {
            return true;
        }
    }
    file_snapshot_o o_snapshot;
    o_snapshot.path = s_path;
    std::error_code o_error;
    if (fs::is_regular_file(s_path, o_error)) {
        o_snapshot.b_existed = true;
        o_snapshot.b_regular = true;
        const fs::file_status o_status = fs::status(s_path, o_error);
        if (!o_error) {
            o_snapshot.o_permissions = o_status.permissions();
        }
        std::ifstream o_input(s_path, std::ios::binary);
        if (!o_input) {
            s_error = "cannot read " + s_path;
            return false;
        }
        std::ostringstream o_data;
        o_data << o_input.rdbuf();
        if (o_input.bad()) {
            s_error = "failed while reading " + s_path;
            return false;
        }
        o_snapshot.s_content = o_data.str();
    } else {
        o_snapshot.b_existed = fs::exists(s_path, o_error);
    }
    o_snapshots.push_back(std::move(o_snapshot));
    return true;
}

bool write_snapshot_file(const file_snapshot_o &o_snapshot) {
    std::error_code o_error;
    const fs::path o_path(o_snapshot.path);
    const fs::path o_directory = o_path.parent_path();
    if (!o_directory.empty()) {
        fs::create_directories(o_directory, o_error);
        if (o_error) {
            return false;
        }
    }
    mode_t u_mode = S_IRUSR | S_IWUSR | S_IRGRP | S_IROTH;
    if (fs::perms::none != o_snapshot.o_permissions) {
        u_mode = static_cast<mode_t>(o_snapshot.o_permissions) & 07777;
    }
    std::string s_template = o_snapshot.path + ".tmp.XXXXXX";
    std::vector<char> o_template(s_template.begin(), s_template.end());
    o_template.push_back('\0');
    const int i_descriptor = mkstemp(o_template.data());
    if (0 > i_descriptor) {
        return false;
    }
    const std::string s_temp = o_template.data();
    bool b_ok = 0 == fchmod(i_descriptor, u_mode);
    const char *p_data = o_snapshot.s_content.data();
    std::size_t u_remaining = o_snapshot.s_content.size();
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
    fs::rename(s_temp, o_snapshot.path, o_error);
    if (o_error) {
        std::error_code o_remove_error;
        fs::remove(s_temp, o_remove_error);
        return false;
    }
    return true;
}

bool restore_file_snapshots(const std::vector<file_snapshot_o> &o_snapshots) {
    bool b_ok = true;
    for (const file_snapshot_o &o_snapshot : o_snapshots) {
        std::error_code o_error;
        if (!o_snapshot.b_existed) {
            if (fs::exists(o_snapshot.path, o_error)
                && !fs::is_directory(o_snapshot.path, o_error)) {
                fs::remove(o_snapshot.path, o_error);
                if (o_error) {
                    b_ok = false;
                }
            }
            continue;
        }
        if (!o_snapshot.b_regular) {
            continue;
        }
        if (!write_snapshot_file(o_snapshot)) {
            b_ok = false;
        }
    }
    return b_ok;
}

bool snapshot_plan_files(const appimage_integrator_c &o_integrator,
                         const integration_plan_o &o_plan,
                         std::vector<file_snapshot_o> &o_snapshots, std::string &s_error) {
    if (!snapshot_file(o_snapshots, o_plan.manifest_path, s_error)
        || !snapshot_file(o_snapshots, o_plan.desktop_entry_path, s_error)) {
        return false;
    }
    const std::string &s_icon_directory = o_integrator.appimage_integrator_icon_directory();
    for (const integration_icon_o &o_icon : o_plan.icons) {
        if (!snapshot_file(o_snapshots,
                           (fs::path(s_icon_directory) / o_icon.size_directory / "apps"
                            / (o_plan.icon_name + o_icon.extension))
                               .string(),
                           s_error)) {
            return false;
        }
    }
    const std::string &s_mime_directory = o_integrator.appimage_integrator_mime_directory();
    for (const integration_mime_package_o &o_package : o_plan.mime_package_files) {
        if (!snapshot_file(o_snapshots,
                           (fs::path(s_mime_directory) / o_package.installed_name).string(),
                           s_error)) {
            return false;
        }
    }
    const std::string &s_appstream_directory =
        o_integrator.appimage_integrator_appstream_directory();
    for (const integration_appstream_package_o &o_package : o_plan.appstream_package_files) {
        if (!snapshot_file(o_snapshots,
                           (fs::path(s_appstream_directory) / o_package.installed_name).string(),
                           s_error)) {
            return false;
        }
    }
    return true;
}

std::set<std::string> directory_entry_names(const std::string &s_directory) {
    std::set<std::string> o_names;
    std::error_code o_error;
    if (!fs::is_directory(s_directory, o_error)) {
        return o_names;
    }
    for (const fs::directory_entry &o_entry : fs::directory_iterator(s_directory, o_error)) {
        o_names.insert(o_entry.path().filename().string());
    }
    return o_names;
}

void remove_new_directory_entries(const std::string &s_directory,
                                  const std::set<std::string> &o_before) {
    std::error_code o_error;
    if (!fs::is_directory(s_directory, o_error)) {
        return;
    }
    std::vector<std::string> o_new_paths;
    for (const fs::directory_entry &o_entry : fs::directory_iterator(s_directory, o_error)) {
        if (o_before.end() == o_before.find(o_entry.path().filename().string())) {
            o_new_paths.push_back(o_entry.path().string());
        }
    }
    for (const std::string &s_path : o_new_paths) {
        std::error_code o_remove_error;
        fs::remove_all(s_path, o_remove_error);
    }
}

void add_attempt_step(update_check_o &o_result, const std::string &s_step) {
    if (!s_step.empty()) {
        o_result.o_attempt.push_back(s_step);
    }
}

// Collapse a tool's multi-line output into one short sentence for a step.
std::string compact_message(const std::string &s_text) {
    std::istringstream o_lines(s_text);
    std::string s_result;
    std::string s_line;
    while (std::getline(o_lines, s_line)) {
        const std::string s_trimmed = trim_spaces(s_line);
        if (s_trimmed.empty()) {
            continue;
        }
        if (!s_result.empty()) {
            s_result += "; ";
        }
        s_result += s_trimmed;
    }
    return s_result;
}

// Replace an installed AppImage with a verified download of the file a transport
// offered.  The offered file keeps its own name, every record that ran the old file is
// pointed at the new one, and the old file is kept beside it as `<name>.previous`.
// Replacement is transactional: if a launcher or record cannot be written, the old
// file, every launcher and every record are put back and the download is removed.
bool apply_update(const appimage_integrator_c &o_integrator,
                  const std::vector<installed_appimage_o> &o_records,
                  const update_check_o &o_check, bool b_keep_previous, update_check_o &o_result,
                  std::string &s_error) {
    const std::string s_old = o_check.appimage;
    std::string s_name = offered_file_name(o_check);
    if (s_name.empty()) {
        s_name = fs::path(s_old).filename().string();
    }
    const std::string s_destination =
        (fs::path(s_old).parent_path() / s_name).string();
    const std::string s_part = s_destination + ".part";
    std::error_code o_error;
    fs::remove(s_part, o_error);

    const bool b_same_path = canonical_key(s_destination) == canonical_key(s_old);
    const bool b_local_copy =
        !b_same_path && fs::is_regular_file(s_destination, o_error);

    update_verification_o o_verification;
    std::string s_fetch_note;
    if (b_local_copy) {
        add_attempt_step(o_result, "used the local copy already at " + s_destination);
        if (!verify_download(s_destination, o_check.digest_url, o_check.published_digest,
                             o_verification, s_error)) {
            add_attempt_step(o_result, "verification could not run: " + s_error);
            return false;
        }
        if (o_verification.b_refused) {
            add_attempt_step(o_result,
                             "verification refused the file: " + o_verification.problem);
            s_error = "the file already here is not usable: " + o_verification.problem
                      + " (remove " + s_destination + " to download the offered file)";
            return false;
        }
        if (!make_executable_file(s_destination, s_error)) {
            add_attempt_step(o_result, "could not make the file executable: " + s_error);
            return false;
        }
    } else {
        bool b_fetched_delta = false;
        const std::string s_zsync_client =
            o_check.zsync_url.empty() ? std::string() : find_zsync_client();
        if (!s_zsync_client.empty()) {
            add_attempt_step(o_result, "tried the zsync client (" + s_zsync_client + ") from "
                                           + o_check.zsync_url);
            std::string s_zsync_output;
            int i_status_zsync = 0;
            const bool b_ran_zsync = run_capture(
                {s_zsync_client, "-i", s_old, "-o", s_part, o_check.zsync_url}, s_zsync_output,
                i_status_zsync);
            if (b_ran_zsync && 0 == i_status_zsync && fs::is_regular_file(s_part, o_error)
                && 0 < fs::file_size(s_part, o_error)) {
                b_fetched_delta = true;
                add_attempt_step(o_result, "the zsync client fetched a delta");
                s_fetch_note = "fetched a delta with " + s_zsync_client + " from "
                               + o_check.zsync_url;
            } else {
                fs::remove(s_part, o_error);
                std::string s_reason = compact_message(s_zsync_output);
                if (s_reason.empty()) {
                    s_reason = b_ran_zsync ? "exit status " + std::to_string(i_status_zsync)
                                           : "could not run";
                }
                add_attempt_step(o_result, "the zsync client failed: " + s_reason);
                add_attempt_step(o_result,
                                 "falling back to the full download from "
                                     + o_check.download_url);
                s_fetch_note = "the zsync client (" + s_zsync_client
                               + ") could not fetch a delta (" + s_reason
                               + "); downloaded from " + o_check.download_url;
            }
        } else if (!o_check.zsync_url.empty()) {
            add_attempt_step(o_result,
                             "no zsync client is installed; downloading the full file from "
                                 + o_check.download_url);
        }
        if (!b_fetched_delta) {
            if (!download_file(o_check.download_url, s_part, o_check.i_asset_size, s_error)) {
                add_attempt_step(o_result, "the download failed: " + s_error);
                fs::remove(s_part, o_error);
                return false;
            }
            add_attempt_step(o_result, "downloaded the full file from " + o_check.download_url);
            if (s_fetch_note.empty()) {
                s_fetch_note = "downloaded from " + o_check.download_url;
            }
        }
        // The announced size is the one integrity signal left when there is no digest
        // or signature to check against: a truncated or substituted download is a
        // different size than the transport named, and the transaction has not
        // started yet, so the download is simply removed.
        if (0 < o_check.i_asset_size) {
            std::error_code o_size_error;
            const long long i_downloaded =
                static_cast<long long>(fs::file_size(s_part, o_size_error));
            if (!o_size_error && i_downloaded != o_check.i_asset_size) {
                s_error = "the download is " + std::to_string(i_downloaded)
                          + " bytes, but the transport announced "
                          + std::to_string(o_check.i_asset_size) + " bytes";
                add_attempt_step(o_result, s_error);
                fs::remove(s_part, o_error);
                return false;
            }
        }
        if (!verify_download(s_part, o_check.digest_url, o_check.published_digest,
                             o_verification, s_error)) {
            add_attempt_step(o_result, "verification could not run: " + s_error);
            fs::remove(s_part, o_error);
            return false;
        }
        if (o_verification.b_refused) {
            add_attempt_step(o_result, "verification failed: " + o_verification.problem);
            fs::remove(s_part, o_error);
            s_error = o_verification.problem;
            return false;
        }
    }
    if (o_verification.b_digest_published) {
        add_attempt_step(o_result, "verified: the digest matches the published "
                                       + o_verification.digest);
    } else if (!o_verification.signature.empty()
               && "present (empty padding)" != o_verification.signature) {
        add_attempt_step(o_result,
                         "verified: the file's own signature is " + o_verification.signature);
    } else {
        add_attempt_step(o_result,
                         "not verified: no published digest or signature to check against");
    }
    if (!o_verification.problem.empty()) {
        add_attempt_step(o_result, o_verification.problem);
    }

    std::string s_note = b_local_copy ? "used the copy already at " + s_destination
                                      : s_fetch_note;
    if (o_verification.b_digest_published) {
        s_note += ", digest matches the published " + o_verification.digest;
    } else if (!o_verification.signature.empty()
               && "present (empty padding)" != o_verification.signature) {
        s_note += ", signature " + o_verification.signature;
    } else {
        s_note += ", with no published digest or signature to check it against";
    }
    if (!o_verification.problem.empty()) {
        s_note += "; " + o_verification.problem;
    }

    // Put the new file where the plan reader can see it, keeping the old file in a
    // staging name until every launcher and record has been written.
    bool b_new_created = false;
    bool b_old_staged = false;
    const std::string s_old_staging = s_old + ".update-old";
    const auto undo_prepared_file = [&]() {
        std::error_code o_undo_error;
        if (b_same_path) {
            if (b_old_staged) {
                o_undo_error.clear();
                fs::remove(s_destination, o_undo_error);
                o_undo_error.clear();
                fs::rename(s_old_staging, s_old, o_undo_error);
                b_old_staged = false;
            }
        } else if (b_new_created) {
            o_undo_error.clear();
            fs::remove(s_destination, o_undo_error);
            b_new_created = false;
        }
        o_undo_error.clear();
        fs::remove(s_part, o_undo_error);
    };
    if (b_same_path) {
        fs::remove(s_old_staging, o_error);
        fs::rename(s_old, s_old_staging, o_error);
        if (o_error) {
            s_error = "cannot move the installed file aside: " + o_error.message();
            add_attempt_step(o_result, s_error);
            fs::remove(s_part, o_error);
            return false;
        }
        b_old_staged = true;
        o_error.clear();
        fs::rename(s_part, s_destination, o_error);
        if (o_error) {
            s_error = "cannot put the download in place: " + o_error.message();
            add_attempt_step(o_result, "could not put the file in place: " + s_error);
            undo_prepared_file();
            return false;
        }
        b_new_created = true;
        if (!make_executable_file(s_destination, s_error)) {
            add_attempt_step(o_result, "could not make the file executable: " + s_error);
            undo_prepared_file();
            return false;
        }
    } else if (!b_local_copy) {
        fs::rename(s_part, s_destination, o_error);
        if (o_error) {
            s_error = "cannot put the download in place: " + o_error.message();
            add_attempt_step(o_result, "could not put the file in place: " + s_error);
            fs::remove(s_part, o_error);
            return false;
        }
        b_new_created = true;
        if (!make_executable_file(s_destination, s_error)) {
            add_attempt_step(o_result, "could not make the file executable: " + s_error);
            undo_prepared_file();
            return false;
        }
    }

    const std::string s_old_key = canonical_key(s_old);
    std::vector<installed_appimage_o> o_matching;
    for (const installed_appimage_o &o_entry : o_records) {
        if (canonical_key(o_entry.appimage_path) == s_old_key) {
            o_matching.push_back(o_entry);
        }
    }

    std::vector<integration_plan_o> o_plans;
    std::vector<std::string> o_old_previous_paths;
    for (const installed_appimage_o &o_entry : o_matching) {
        if (!o_entry.previous_appimage_path.empty()) {
            o_old_previous_paths.push_back(o_entry.previous_appimage_path);
        }
        integration_plan_o o_plan;
        std::string s_class_source;
        std::string s_plan_error;
        if (!build_refresh_plan_for(o_integrator, o_entry, s_destination, s_old, false,
                                    std::string(), o_plan, s_class_source, s_plan_error)) {
            s_error = "cannot prepare the launcher " + o_entry.desktop_id + ": "
                      + s_plan_error;
            add_attempt_step(o_result, s_error);
            undo_prepared_file();
            return false;
        }
        if (b_keep_previous) {
            o_plan.previous_appimage_path = s_old;
        }
        o_plans.push_back(std::move(o_plan));
    }

    std::vector<file_snapshot_o> o_snapshots;
    for (const installed_appimage_o &o_entry : o_matching) {
        if (!snapshot_file(o_snapshots, o_entry.manifest_path, s_error)
            || !snapshot_file(o_snapshots, o_entry.desktop_entry_path, s_error)) {
            add_attempt_step(o_result, "could not snapshot a launcher or record: " + s_error);
            undo_prepared_file();
            return false;
        }
    }
    for (const integration_plan_o &o_plan : o_plans) {
        if (!snapshot_plan_files(o_integrator, o_plan, o_snapshots, s_error)) {
            add_attempt_step(o_result, "could not snapshot a launcher or record: " + s_error);
            undo_prepared_file();
            return false;
        }
    }
    const std::string s_backup_directory =
        (fs::path(o_integrator.appimage_integrator_state_directory()) / "backup").string();
    const bool b_backup_existed = fs::is_directory(s_backup_directory, o_error);
    const std::set<std::string> o_backups_before = directory_entry_names(s_backup_directory);
    const auto rollback_transaction = [&]() {
        const bool b_restored = restore_file_snapshots(o_snapshots);
        remove_new_directory_entries(s_backup_directory, o_backups_before);
        if (!b_backup_existed) {
            std::error_code o_directory_error;
            fs::remove(s_backup_directory, o_directory_error);
        }
        undo_prepared_file();
        return b_restored;
    };

    for (const integration_plan_o &o_plan : o_plans) {
        std::string s_install_error;
        if (!o_integrator.appimage_integrator_install(o_plan, s_install_error)) {
            s_error = "cannot re-render the launcher " + o_plan.desktop_entry_path + ": "
                      + s_install_error;
            add_attempt_step(o_result, "could not re-render the launcher "
                                           + o_plan.desktop_entry_path + ": "
                                           + s_install_error);
            const bool b_restored = rollback_transaction();
            add_attempt_step(o_result,
                             "rolled back: restored the previous file, launchers, and records");
            if (!b_restored) {
                add_attempt_step(o_result, "some files could not be restored during rollback");
            }
            return false;
        }
        s_note += "; launcher re-rendered: " + o_plan.desktop_entry_path;
    }

    // Every launcher and record now names the new file; make the old one the single
    // kept previous file, or remove it when no backup was asked for.
    if (b_same_path) {
        if (b_keep_previous) {
            const std::string s_previous = s_old + ".previous";
            o_error.clear();
            fs::rename(s_old_staging, s_previous, o_error);
            if (o_error) {
                s_error = "cannot keep the previous file: " + o_error.message();
                add_attempt_step(o_result, "could not keep the previous file: " + s_error);
                rollback_transaction();
                return false;
            }
            b_old_staged = false;
            o_result.kept_previous = s_previous;
        } else {
            o_error.clear();
            fs::remove(s_old_staging, o_error);
            if (o_error) {
                s_error = "cannot remove the previous file: " + o_error.message();
                add_attempt_step(o_result, "could not remove the previous file: " + s_error);
                rollback_transaction();
                return false;
            }
            b_old_staged = false;
            o_result.removed_previous = s_old;
        }
    } else {
        if (b_keep_previous) {
            const std::string s_previous = s_old + ".previous";
            o_error.clear();
            fs::rename(s_old, s_previous, o_error);
            if (o_error) {
                s_error = "cannot keep the previous file: " + o_error.message();
                add_attempt_step(o_result, "could not keep the previous file: " + s_error);
                rollback_transaction();
                return false;
            }
            o_result.kept_previous = s_previous;
        } else {
            o_error.clear();
            fs::remove(s_old, o_error);
            if (o_error) {
                s_error = "cannot remove the previous file: " + o_error.message();
                add_attempt_step(o_result, "could not remove the previous file: " + s_error);
                rollback_transaction();
                return false;
            }
            o_result.removed_previous = s_old;
        }
    }

    // Only one previous generation is kept: a second update makes the older kept copy
    // unreachable from the record, so remove it rather than leaving it orphaned.
    for (const std::string &s_prior : o_old_previous_paths) {
        const std::string s_prior_file = s_prior + ".previous";
        if (s_prior_file == o_result.kept_previous) {
            continue;
        }
        std::error_code o_prior_error;
        if (fs::exists(s_prior_file, o_prior_error)) {
            o_prior_error.clear();
            fs::remove(s_prior_file, o_prior_error);
            if (!o_prior_error) {
                add_attempt_step(o_result,
                                 "removed the superseded previous file " + s_prior_file);
            }
        }
    }

    add_attempt_step(o_result, "installed " + s_destination);
    if (!o_result.kept_previous.empty()) {
        add_attempt_step(o_result, "kept the previous file as " + o_result.kept_previous);
    } else if (!o_result.removed_previous.empty()) {
        add_attempt_step(o_result,
                         "removed the previous file " + o_result.removed_previous);
    }

    o_result.installed_path = s_destination;
    o_result.b_used_local_copy = b_local_copy;
    o_result.applied = s_note;
    return true;
}

int command_update_rollback(const appimage_integrator_c &o_integrator,
                            const std::string &s_path, bool b_json, bool b_dry_run,
                            bool b_assume_yes) {
    using gnome_appimage::tools::json_escape;

    const std::string s_current_key = canonical_key(s_path);
    const std::vector<installed_appimage_o> o_installed =
        o_integrator.appimage_integrator_list_installed();
    std::vector<installed_appimage_o> o_records;
    for (const installed_appimage_o &o_entry : o_installed) {
        if (canonical_key(o_entry.appimage_path) == s_current_key) {
            o_records.push_back(o_entry);
        }
    }
    if (o_records.empty()) {
        std::cerr << "error: no installed AppImage is recorded at " << s_path << '\n';
        return EXIT_ERROR;
    }
    const std::string s_previous_path = o_records.front().previous_appimage_path;
    if (s_previous_path.empty()) {
        std::cerr << "error: nothing to roll back for " << s_path
                  << ": no previous file is recorded (an update with --no-backup does "
                     "not keep one)\n";
        return EXIT_ERROR;
    }
    const std::string s_previous_key = canonical_key(s_previous_path);
    for (const installed_appimage_o &o_entry : o_records) {
        if (o_entry.previous_appimage_path.empty()
            || canonical_key(o_entry.previous_appimage_path) != s_previous_key) {
            std::cerr << "error: the records for " << s_path
                      << " disagree about the previous file\n";
            return EXIT_ERROR;
        }
    }
    const bool b_same_path = s_previous_key == s_current_key;
    const std::string s_previous_file = s_previous_path + ".previous";
    std::error_code o_error;
    if (!fs::is_regular_file(s_previous_file, o_error)) {
        std::cerr << "error: no previous file is kept as " << s_previous_file
                  << ", so " << s_path << " cannot be rolled back\n";
        return EXIT_ERROR;
    }
    if (!b_same_path && fs::exists(s_previous_path, o_error)) {
        std::cerr << "error: cannot restore the previous file at " << s_previous_path
                  << ": a file is already there\n";
        return EXIT_ERROR;
    }

    if (b_dry_run) {
        if (b_json) {
            std::cout << "{\"rollbacks\":[{\"appimage\":\"" << json_escape(s_path)
                      << "\",\"restored\":\"" << json_escape(s_previous_path)
                      << "\"}],\"written\":0,\"dry_run\":true}\n";
        } else {
            std::cout << "would roll back: " << s_path << " to " << s_previous_path << '\n'
                      << "dry run: nothing was written\n";
        }
        return EXIT_OK;
    }
    if (!b_assume_yes) {
        if (b_json || 0 == isatty(STDIN_FILENO)) {
            std::cerr << "error: refusing to write without --yes on a non-interactive input\n";
            return EXIT_ERROR;
        }
        std::cout << "Roll back " << s_path << " to " << s_previous_path << "? [y/N] "
                  << std::flush;
        std::string s_answer;
        std::getline(std::cin, s_answer);
        if ("y" != s_answer && "Y" != s_answer) {
            std::cout << "cancelled\n";
            return EXIT_OK;
        }
    }

    const std::string s_stage_path = s_path + ".rollback-current";
    fs::remove(s_stage_path, o_error);
    bool b_staged_current = false;
    bool b_previous_restored = false;
    if (b_same_path) {
        fs::rename(s_path, s_stage_path, o_error);
        if (o_error) {
            std::cerr << "error: cannot move " << s_path
                      << " aside for the rollback: " << o_error.message() << '\n';
            return EXIT_ERROR;
        }
        b_staged_current = true;
        o_error.clear();
        fs::rename(s_previous_file, s_path, o_error);
        if (o_error) {
            std::error_code o_undo_error;
            fs::rename(s_stage_path, s_path, o_undo_error);
            b_staged_current = false;
            std::cerr << "error: cannot put the previous file back at " << s_path << ": "
                      << o_error.message() << '\n';
            return EXIT_ERROR;
        }
        b_previous_restored = true;
    } else {
        fs::rename(s_previous_file, s_previous_path, o_error);
        if (o_error) {
            std::cerr << "error: cannot restore the previous file at " << s_previous_path
                      << ": " << o_error.message() << '\n';
            return EXIT_ERROR;
        }
        b_previous_restored = true;
    }
    const auto undo_file_rollback = [&]() {
        std::error_code o_undo_error;
        if (b_same_path) {
            if (b_previous_restored) {
                fs::rename(s_path, s_previous_file, o_undo_error);
                b_previous_restored = false;
            }
            if (b_staged_current) {
                o_undo_error.clear();
                fs::rename(s_stage_path, s_path, o_undo_error);
                b_staged_current = false;
            }
        } else if (b_previous_restored) {
            fs::rename(s_previous_path, s_previous_file, o_undo_error);
            b_previous_restored = false;
        }
        o_undo_error.clear();
        fs::remove(s_stage_path, o_undo_error);
    };

    std::vector<integration_plan_o> o_plans;
    for (const installed_appimage_o &o_entry : o_records) {
        integration_plan_o o_plan;
        std::string s_class_source;
        std::string s_plan_error;
        if (!build_refresh_plan_for(o_integrator, o_entry, s_previous_path, s_path, false,
                                    std::string(), o_plan, s_class_source, s_plan_error)) {
            undo_file_rollback();
            std::cerr << "error: cannot prepare the rollback of " << o_entry.desktop_id
                      << ": " << s_plan_error << '\n';
            return EXIT_ERROR;
        }
        o_plans.push_back(std::move(o_plan));
    }

    std::vector<file_snapshot_o> o_snapshots;
    std::string s_snapshot_error;
    for (const installed_appimage_o &o_entry : o_records) {
        if (!snapshot_file(o_snapshots, o_entry.manifest_path, s_snapshot_error)
            || !snapshot_file(o_snapshots, o_entry.desktop_entry_path, s_snapshot_error)) {
            undo_file_rollback();
            std::cerr << "error: cannot snapshot a launcher or record: " << s_snapshot_error
                      << '\n';
            return EXIT_ERROR;
        }
    }
    for (const integration_plan_o &o_plan : o_plans) {
        if (!snapshot_plan_files(o_integrator, o_plan, o_snapshots, s_snapshot_error)) {
            undo_file_rollback();
            std::cerr << "error: cannot snapshot a launcher or record: " << s_snapshot_error
                      << '\n';
            return EXIT_ERROR;
        }
    }
    const std::string s_backup_directory =
        (fs::path(o_integrator.appimage_integrator_state_directory()) / "backup").string();
    const bool b_backup_existed = fs::is_directory(s_backup_directory, o_error);
    const std::set<std::string> o_backups_before = directory_entry_names(s_backup_directory);
    for (const integration_plan_o &o_plan : o_plans) {
        std::string s_install_error;
        if (!o_integrator.appimage_integrator_install(o_plan, s_install_error)) {
            restore_file_snapshots(o_snapshots);
            remove_new_directory_entries(s_backup_directory, o_backups_before);
            if (!b_backup_existed) {
                std::error_code o_directory_error;
                fs::remove(s_backup_directory, o_directory_error);
            }
            undo_file_rollback();
            std::cerr << "error: cannot restore the launcher "
                      << o_plan.desktop_entry_path << ": " << s_install_error << '\n';
            return EXIT_ERROR;
        }
    }

    // The restored file is in place and every record and launcher names it; remove the
    // newer file the update had installed.
    o_error.clear();
    if (b_same_path) {
        fs::remove(s_stage_path, o_error);
        if (o_error) {
            restore_file_snapshots(o_snapshots);
            remove_new_directory_entries(s_backup_directory, o_backups_before);
            undo_file_rollback();
            std::cerr << "error: cannot remove the rolled-back file " << s_path << ": "
                      << o_error.message() << '\n';
            return EXIT_ERROR;
        }
        b_staged_current = false;
    } else {
        fs::remove(s_path, o_error);
        if (o_error) {
            restore_file_snapshots(o_snapshots);
            remove_new_directory_entries(s_backup_directory, o_backups_before);
            undo_file_rollback();
            std::cerr << "error: cannot remove the updated file " << s_path << ": "
                      << o_error.message() << '\n';
            return EXIT_ERROR;
        }
    }

    if (b_json) {
        std::cout << "{\"rollbacks\":[{\"appimage\":\"" << json_escape(s_path)
                  << "\",\"restored\":\"" << json_escape(s_previous_path)
                  << "\"}],\"written\":1}\n";
    } else {
        std::cout << "rolled back: " << s_previous_path;
        if (!b_same_path) {
            std::cout << "  (was " << s_path << ')';
        }
        std::cout << '\n';
        for (const integration_plan_o &o_plan : o_plans) {
            std::cout << "  launcher restored: " << o_plan.desktop_entry_path << '\n';
        }
    }
    return EXIT_OK;
}

int command_update(const std::string &s_path, bool b_all, bool b_json, bool b_notify,
                   bool b_check, bool b_assume_yes, bool b_dry_run, bool b_keep_previous,
                   bool b_force, bool b_rollback) {
    using gnome_appimage::tools::json_escape;

    const appimage_integrator_c o_integrator;
    if (b_rollback) {
        if (b_all || s_path.empty()) {
            std::cerr << "error: update --rollback needs an AppImage path\n";
            return EXIT_USAGE;
        }
        return command_update_rollback(o_integrator, s_path, b_json, b_dry_run, b_assume_yes);
    }
    std::vector<std::string> o_paths;
    if (b_all) {
        // Several records can describe launchers for one file; handle the file once.
        std::vector<std::string> o_seen;
        for (const installed_appimage_o &o_entry : o_integrator.appimage_integrator_list_installed()) {
            std::error_code o_error;
            const std::string s_key =
                fs::weakly_canonical(fs::path(o_entry.appimage_path), o_error).string();
            if (o_seen.end() != std::find(o_seen.begin(), o_seen.end(), s_key)) {
                continue;
            }
            o_seen.push_back(s_key);
            o_paths.push_back(o_entry.appimage_path);
        }
        if (o_paths.empty()) {
            if (b_json) {
                std::cout << "{\"checks\":[]}\n";
            } else {
                std::cout << "nothing is recorded, so there is nothing to check\n";
            }
            return EXIT_OK;
        }
    } else {
        o_paths.push_back(s_path);
    }

    std::vector<update_check_o> o_checks = run_update_checks(o_integrator, o_paths);

    if (b_check) {
        bool b_failed = false;
        for (const update_check_o &o_check : o_checks) {
            if (!o_check.problem.empty()) {
                b_failed = true;
            }
        }
        if (b_json) {
            std::cout << "{\"checks\":[";
            for (std::size_t i_index = 0; i_index < o_checks.size(); i_index++) {
                const update_check_o &o_check = o_checks[i_index];
                if (0 < i_index) {
                    std::cout << ',';
                }
                std::cout << "{\"appimage\":\"" << json_escape(o_check.appimage)
                          << "\",\"update_information\":\"" << json_escape(o_check.information)
                          << "\",\"installed_version\":\""
                          << json_escape(o_check.installed_version)
                          << "\",\"installed_version_source\":"
                          << (o_check.installed_source.empty()
                                  ? std::string("null")
                                  : "\"" + json_escape(o_check.installed_source) + "\"")
                          << ",\"latest_version\":\"" << json_escape(o_check.latest_version)
                          << "\",\"latest_release_notes\":\"" << json_escape(o_check.release_notes)
                          << "\",\"relation\":\"" << json_escape(o_check.relation)
                          << "\",\"update_available\":"
                          << (o_check.b_update_available ? "true" : "false")
                          << ",\"appimage_asset\":\"" << json_escape(o_check.asset_name)
                          << "\",\"appimage_asset_size\":" << o_check.i_asset_size
                          << ",\"zsync_asset\":\"" << json_escape(o_check.zsync_name)
                          << "\",\"zsync_asset_size\":" << o_check.i_zsync_size
                          << ",\"zsync_filename\":\"" << json_escape(o_check.asset_name)
                          << "\",\"zsync_length\":" << o_check.i_asset_size
                          << ",\"zsync_sha1\":\"" << json_escape(o_check.zsync_sha1)
                          << "\",\"zsync_mtime\":\"" << json_escape(o_check.zsync_mtime)
                          << "\",\"zsync_identity\":\"" << json_escape(o_check.identity)
                          << "\",\"download_url\":\"" << json_escape(o_check.download_url)
                          << "\",\"cached\":" << (o_check.b_served_from_cache ? "true" : "false")
                          << ",\"warning\":\"" << json_escape(o_check.warning)
                          << "\",\"problem\":\"" << json_escape(o_check.problem) << "\"}";
            }
            std::cout << "]}\n";
        } else {
            for (const update_check_o &o_check : o_checks) {
                print_update_check_text(o_check);
            }
            if (1 < o_checks.size()) {
                std::size_t i_checked = 0;
                std::size_t i_available = 0;
                for (const update_check_o &o_check : o_checks) {
                    if (o_check.problem.empty()) {
                        i_checked++;
                    }
                    if (o_check.b_update_available) {
                        i_available++;
                    }
                }
                std::cout << "checked " << i_checked << " of " << o_checks.size()
                          << ", could not check " << (o_checks.size() - i_checked)
                          << ", updates available " << i_available << '\n';
            }
            if (0 < o_checks.size()) {
                std::cout << "note: this command only checks; it does not download or install "
                             "an update\n";
            }
        }
        if (b_notify) {
            notify_update_checks(o_checks);
        }
        return b_failed ? EXIT_ERROR : EXIT_OK;
    }

    // Applying: decide first, so nothing is downloaded before the choices are known.
    const std::vector<installed_appimage_o> o_records = o_integrator.appimage_integrator_list_installed();
    std::vector<std::size_t> o_todo;
    bool b_failed = false;
    bool b_suggested_force = false;
    for (std::size_t i_index = 0; i_index < o_checks.size(); i_index++) {
        const update_check_o &o_check = o_checks[i_index];
        if (!o_check.problem.empty()) {
            b_failed = true;
            if (!b_json) {
                std::cerr << "cannot update: " << update_check_sentence(o_check) << '\n';
            }
            continue;
        }
        if (o_check.b_update_available) {
            o_todo.push_back(i_index);
            continue;
        }
        if (b_force && !o_check.download_url.empty() && "same-file" != o_check.relation) {
            o_todo.push_back(i_index);
            continue;
        }
        if (!b_json) {
            if ("same-file" == o_check.relation || "same" == o_check.relation) {
                std::cout << "skipped: " << o_check.appimage << " is "
                          << update_check_sentence(o_check) << '\n';
            } else {
                b_suggested_force = true;
                std::cout << "skipped: " << o_check.appimage << ": "
                          << update_check_sentence(o_check)
                          << "; pass --force to take what the transport offers\n";
            }
        }
    }

    if (o_todo.empty()) {
        if (b_json) {
            std::cout << "{\"updates\":[],\"written\":0}\n";
        } else if (0 < o_checks.size()) {
            if (b_suggested_force) {
                std::cout << "nothing to update without --force\n";
            } else {
                std::cout << "nothing to update\n";
            }
        }
        if (b_notify) {
            notify_update_checks(o_checks);
        }
        return b_failed ? EXIT_ERROR : EXIT_OK;
    }

    if (!b_json) {
        for (const std::size_t i_index : o_todo) {
            const update_check_o &o_check = o_checks[i_index];
            std::cout << "updating: " << o_check.appimage << '\n'
                      << "  installed-version: " << o_check.installed_version << '\n'
                      << "  offered: " << o_check.latest_version << '\n'
                      << "  download: " << o_check.download_url << '\n';
            if (0 < o_check.i_asset_size) {
                std::cout << "  size: " << o_check.i_asset_size << " bytes\n";
            }
            const std::string s_name = offered_file_name(o_check);
            if (!s_name.empty() && s_name != fs::path(o_check.appimage).filename().string()) {
                std::cout << "  will be placed beside it as: " << s_name << '\n';
                std::error_code o_local_error;
                const std::string s_destination =
                    (fs::path(o_check.appimage).parent_path() / s_name).string();
                if (fs::is_regular_file(s_destination, o_local_error)) {
                    std::cout << "  that file is already here, so nothing is downloaded: "
                              << s_destination << '\n';
                }
            }
        }
    }
    if (b_dry_run) {
        if (b_json) {
            std::cout << "{\"updates\":[";
            for (std::size_t i_index = 0; i_index < o_todo.size(); i_index++) {
                if (0 < i_index) {
                    std::cout << ',';
                }
                const update_check_o &o_check = o_checks[o_todo[i_index]];
                std::cout << "{\"appimage\":\"" << json_escape(o_check.appimage)
                          << "\",\"download\":\"" << json_escape(o_check.download_url)
                          << "\",\"installed\":\""
                          << json_escape((fs::path(o_check.appimage).parent_path()
                                          / offered_file_name(o_check))
                                             .string())
                          << "\",\"applied\":false}";
            }
            std::cout << "],\"written\":0,\"dry_run\":true}\n";
        } else {
            std::cout << "dry run: nothing was written\n";
        }
        return EXIT_OK;
    }
    if (!b_assume_yes) {
        if (b_json || 0 == isatty(STDIN_FILENO)) {
            std::cerr << "error: refusing to write without --yes on a non-interactive input\n";
            return EXIT_ERROR;
        }
        std::cout << "Replace " << o_todo.size() << " AppImage(s)? [y/N] " << std::flush;
        std::string s_answer;
        std::getline(std::cin, s_answer);
        if ("y" != s_answer && "Y" != s_answer) {
            std::cout << "cancelled\n";
            return EXIT_OK;
        }
    }

    std::size_t i_written = 0;
    for (const std::size_t i_index : o_todo) {
        update_check_o o_applied;
        update_check_o &o_check = o_checks[i_index];
        if (!b_json) {
            std::cout << "downloading: " << o_check.download_url << '\n';
        }
        std::string s_error;
        if (!apply_update(o_integrator, o_records, o_check, b_keep_previous, o_applied,
                          s_error)) {
            o_check.problem = s_error;
            o_check.o_attempt = o_applied.o_attempt;
            b_failed = true;
            std::cerr << "error: " << o_check.appimage << ": " << s_error << '\n';
            if (!b_json && !o_check.o_attempt.empty()) {
                std::cerr << "  attempted:\n";
                for (const std::string &s_step : o_check.o_attempt) {
                    std::cerr << "    " << s_step << '\n';
                }
            }
            continue;
        }
        const std::string s_applied = o_applied.applied;
        const std::string s_installed = o_applied.installed_path;
        const std::string s_kept = o_applied.kept_previous;
        const std::string s_removed = o_applied.removed_previous;
        o_check.applied = s_applied;
        o_check.installed_path = s_installed;
        o_check.b_used_local_copy = o_applied.b_used_local_copy;
        o_check.kept_previous = s_kept;
        o_check.removed_previous = s_removed;
        o_check.o_attempt = o_applied.o_attempt;
        i_written++;
        if (!b_json) {
            std::cout << "updated: " << s_installed;
            if (s_installed != o_check.appimage) {
                std::cout << "  (was " << o_check.appimage << ')';
            }
            std::cout << '\n' << "  " << s_applied << '\n';
            if (!s_kept.empty()) {
                std::cout << "  the previous file is kept as " << s_kept << '\n';
            } else if (!s_removed.empty()) {
                std::cout << "  the previous file was removed\n";
            }
            if (!o_check.o_attempt.empty()) {
                std::cout << "  what was done:\n";
                for (const std::string &s_step : o_check.o_attempt) {
                    std::cout << "    " << s_step << '\n';
                }
            }
        }
    }

    if (b_json) {
        std::cout << "{\"updates\":[";
        for (std::size_t i_index = 0; i_index < o_checks.size(); i_index++) {
            const update_check_o &o_check = o_checks[i_index];
            if (0 < i_index) {
                std::cout << ',';
            }
            std::cout << "{\"appimage\":\"" << json_escape(o_check.appimage)
                      << "\",\"installed_version\":\""
                      << json_escape(o_check.installed_version)
                      << "\",\"latest_version\":\"" << json_escape(o_check.latest_version)
                      << "\",\"update_available\":"
                      << (o_check.b_update_available ? "true" : "false")
                      << ",\"applied\":" << (o_check.applied.empty() ? "false" : "true")
                      << ",\"installed\":\"" << json_escape(o_check.installed_path)
                      << "\",\"used_local_copy\":" << (o_check.b_used_local_copy ? "true" : "false")
                      << ",\"kept_previous\":\"" << json_escape(o_check.kept_previous)
                      << "\",\"detail\":\"" << json_escape(o_check.applied)
                      << "\",\"attempt\":[";
            for (std::size_t i_step = 0; i_step < o_check.o_attempt.size(); i_step++) {
                if (0 < i_step) {
                    std::cout << ',';
                }
                std::cout << '"' << json_escape(o_check.o_attempt[i_step]) << '"';
            }
            std::cout << "],\"problem\":\"" << json_escape(o_check.problem) << "\"}";
        }
        std::cout << "],\"written\":" << i_written << "}\n";
    } else {
        std::cout << "updated " << i_written << " of " << o_todo.size() << '\n';
    }
    if (b_notify) {
        notify_update_checks(o_checks);
    }
    return b_failed ? EXIT_ERROR : EXIT_OK;
}

// -- migrate --------------------------------------------------------------------
//
// Adopt a launcher another tool wrote: read the AppImage it runs, install this tool's
// launcher for that file, and let the displaced launcher be backed up so `uninstall`
// restores it.  That is exactly `install --replace`, with the AppImage taken from the
// old launcher instead of from the command line.

// The program a launcher runs: its Exec, or its TryExec when Exec names nothing.
std::string launcher_appimage(const gnome_appimage::desktop::desktop_entry_file_o &o_entry) {
    const std::string s_exec = integration_launcher_program(
        o_entry.desktop_entry_file_value("Desktop Entry", "Exec").value_or(std::string()));
    if (!s_exec.empty()) {
        return s_exec;
    }
    return o_entry.desktop_entry_file_value("Desktop Entry", "TryExec").value_or(std::string());
}

int command_migrate(const std::string &s_target, bool b_assume_yes, bool b_dry_run,
                    bool b_json) {
    using gnome_appimage::desktop::desktop_entry_candidate_o;
    using gnome_appimage::desktop::desktop_entry_file_o;
    using gnome_appimage::desktop::desktop_entry_locator_c;
    using gnome_appimage::desktop::desktop_entry_reader_c;
    using gnome_appimage::tools::json_escape;

    // The argument is either a launcher file or a desktop file ID.
    std::string s_launcher = s_target;
    std::error_code o_exists_error;
    if (!fs::is_regular_file(s_target, o_exists_error)) {
        const desktop_entry_locator_c o_locator;
        const std::optional<desktop_entry_candidate_o> o_candidate = o_locator.desktop_entry_locator_locate(s_target);
        if (!o_candidate.has_value()) {
            std::cerr << "error: no launcher named " << s_target
                      << " on the desktop file search path\n";
            return EXIT_ERROR;
        }
        s_launcher = o_candidate->path;
    }

    desktop_entry_file_o o_entry;
    std::vector<gnome_appimage::desktop::desktop_entry_diagnostic_o> o_diagnostics;
    if (!desktop_entry_reader_c::desktop_entry_reader_parse_file(s_launcher, o_entry, o_diagnostics)) {
        std::cerr << "error: cannot read the launcher " << s_launcher << '\n';
        return EXIT_ERROR;
    }
    const std::string s_integrated_by =
        o_entry.desktop_entry_file_value("Desktop Entry", "X-Integrated-By").value_or(std::string());
    const std::string s_name = o_entry.desktop_entry_file_value("Desktop Entry", "Name").value_or(std::string());
    const std::string s_appimage = launcher_appimage(o_entry);

    const bool b_ours = "gnome-appimage-integration" == s_integrated_by;
    // One JSON object per run, whatever the outcome.
    const auto o_print_json = [&](bool b_migrated, const std::string &s_problem,
                                  const integration_plan_o *p_plan) {
        std::cout << "{\"launcher\":\"" << json_escape(s_launcher) << "\",\"name\":\""
                  << json_escape(s_name) << "\",\"appimage\":\"" << json_escape(s_appimage)
                  << "\",\"written_by_this_tool\":" << (b_ours ? "true" : "false")
                  << ",\"migrated\":" << (b_migrated ? "true" : "false")
                  << ",\"problem\":\"" << json_escape(s_problem) << "\"";
        if (nullptr != p_plan) {
            std::cout << ",\"desktop_entry\":\""
                      << json_escape(p_plan->desktop_entry_path) << "\",\"identifier\":\""
                      << json_escape(p_plan->identifier) << "\",\"installed\":\""
                      << json_escape(p_plan->installed_path) << "\"";
        }
        std::cout << "}\n";
    };

    if (!b_json) {
        std::cout << "migrating: " << s_launcher << '\n'
                  << "  name:    " << (s_name.empty() ? "(none)" : s_name) << '\n'
                  << "  runs:    " << (s_appimage.empty() ? "(nothing)" : s_appimage) << '\n'
                  << "  origin:  "
                  << (s_integrated_by.empty() ? "another tool" : s_integrated_by) << '\n';
    }

    if (b_ours) {
        if (b_json) {
            o_print_json(false, "this tool already wrote that launcher", nullptr);
        } else {
            std::cout << "nothing to migrate: this tool already wrote that launcher; use "
                         "`refresh` to re-render it, or `install --replace` to take it over "
                         "from another AppImage\n";
        }
        return EXIT_OK;
    }
    if (s_appimage.empty()) {
        if (b_json) {
            o_print_json(false, "the launcher names no program to run", nullptr);
        } else {
            std::cerr << "error: " << s_launcher << " names no program to run\n";
        }
        return EXIT_ERROR;
    }
    if (!fs::exists(s_appimage, o_exists_error)) {
        if (b_json) {
            o_print_json(false, "the launcher runs " + s_appimage + ", which is not there",
                         nullptr);
        } else {
            std::cerr << "error: " << s_launcher << " runs " << s_appimage
                      << ", which is not there; restore it or remove the launcher\n";
        }
        return EXIT_ERROR;
    }

    // Replace, so the launcher being migrated is backed up and `uninstall` restores it.
    const integration_options_o o_options = options_from(
        std::string(), std::string(), std::string(), std::string(), std::string(), std::string(),
        false, true, true, integration_conflict_policy_e::replace);
    const appimage_integrator_c o_integrator;
    integration_options_o o_effective = o_options;
    o_effective.tool_path = tool_path(o_integrator);

    integration_plan_o o_plan;
    if (!plan_with_running_class(o_integrator, s_appimage, o_effective, o_plan)) {
        if (b_json) {
            o_print_json(false, o_plan.error, nullptr);
        } else {
            std::cerr << "error: " << o_plan.error << '\n';
        }
        return EXIT_ERROR;
    }
    if (b_json) {
        print_plan_json(o_plan);
    } else {
        print_plan_text(o_plan);
    }
    bool b_advisories_printed = false;
    if (b_dry_run) {
        if (!b_json) {
            std::cout << "dry run: nothing was written\n";
            print_plan_advisories(o_plan);
        }
        return EXIT_OK;
    }
    if (!b_assume_yes) {
        if (b_json || 0 == isatty(STDIN_FILENO)) {
            if (!b_json) {
                print_plan_advisories(o_plan);
            }
            std::cerr << "error: refusing to write without --yes on a non-interactive input\n";
            return EXIT_ERROR;
        }
        if (!b_json) {
            print_plan_advisories(o_plan);
            b_advisories_printed = true;
        }
        std::cout << "Migrate " << s_name << " to this tool and back up " << s_launcher
                  << "? [y/N] " << std::flush;
        std::string s_answer;
        std::getline(std::cin, s_answer);
        if ("y" != s_answer && "Y" != s_answer) {
            std::cout << "cancelled\n";
            return EXIT_OK;
        }
    }

    std::string s_error;
    if (!o_integrator.appimage_integrator_install(o_plan, s_error)) {
        if (!b_json && !b_advisories_printed) {
            print_plan_advisories(o_plan);
        }
        if (b_json) {
            o_print_json(false, s_error, nullptr);
        } else {
            std::cerr << "error: " << s_error << '\n';
        }
        return EXIT_ERROR;
    }
    if (b_json) {
        o_print_json(true, {}, &o_plan);
        return EXIT_OK;
    }
    std::cout << "displaced: " << s_launcher << "  (backed up; uninstall restores it)\n"
              << "installed: " << o_plan.desktop_entry_path << '\n'
              << "appimage: " << o_plan.installed_path << '\n'
              << "identifier: " << o_plan.identifier << '\n';
    if (o_plan.appimage_path != o_plan.installed_path) {
        // The displaced launcher is restored exactly as it was, so it will name the path
        // the AppImage had before this run, not the managed one.
        std::cout << "note: the AppImage moved from " << o_plan.appimage_path << " to "
                  << o_plan.installed_path
                  << "; the restored launcher will name the path it had before\n";
    }
    if (!b_advisories_printed) {
        print_plan_advisories(o_plan);
    }
    return EXIT_OK;
}

int command_audit(bool b_json, bool b_check) {
    const appimage_integrator_c o_integrator;
    std::vector<audit_finding_o> o_findings = o_integrator.appimage_integrator_audit();
    if (b_check) {
        // Asking the transport is opt-in: it needs the network and the desktop's
        // AppImages, and an audit that reaches out on its own would be a surprise.
        std::vector<std::string> o_paths;
        std::vector<std::string> o_seen;
        for (const installed_appimage_o &o_entry : o_integrator.appimage_integrator_list_installed()) {
            std::error_code o_error;
            const std::string s_key =
                fs::weakly_canonical(fs::path(o_entry.appimage_path), o_error).string();
            if (o_seen.end() != std::find(o_seen.begin(), o_seen.end(), s_key)) {
                continue;
            }
            o_seen.push_back(s_key);
            o_paths.push_back(o_entry.appimage_path);
        }
        for (const update_check_o &o_check : run_update_checks(o_integrator, o_paths)) {
            const std::string s_subject = fs::path(o_check.appimage).filename().string();
            if (!o_check.problem.empty()) {
                o_findings.push_back(
                    {audit_finding_o::severity_e::info, s_subject,
                     "the update check could not be made: " + o_check.problem,
                     "run: appimage-inspect --update-url " + o_check.appimage});
            } else if (o_check.b_update_available) {
                std::string s_message = update_check_sentence(o_check);
                if (!o_check.installed_version.empty()) {
                    s_message += ", against the installed " + o_check.installed_version;
                }
                o_findings.push_back(
                    {audit_finding_o::severity_e::warning, s_subject, s_message,
                     "run: appimage-integrate update " + o_check.appimage});
            } else {
                o_findings.push_back({audit_finding_o::severity_e::info, s_subject,
                                      update_check_sentence(o_check), {}});
            }
        }
    }
    bool b_has_error = false;
    if (b_json) {
        std::cout << '[';
    }
    bool b_first = true;
    for (const audit_finding_o &o_finding : o_findings) {
        const char *s_severity = audit_finding_o::severity_e::error == o_finding.severity
                                     ? "error"
                                     : (audit_finding_o::severity_e::warning == o_finding.severity
                                            ? "warning"
                                            : "info");
        if (audit_finding_o::severity_e::error == o_finding.severity) {
            b_has_error = true;
        }
        if (b_json) {
            if (!b_first) {
                std::cout << ',';
            }
            std::cout << "{\"severity\":\"" << s_severity << "\",\"subject\":\""
                      << gnome_appimage::tools::json_escape(o_finding.subject)
                      << "\",\"message\":\""
                      << gnome_appimage::tools::json_escape(o_finding.message)
                      << "\",\"remedy\":\""
                      << gnome_appimage::tools::json_escape(o_finding.remedy) << "\"}";
        } else {
            std::cout << s_severity << ": " << o_finding.subject << ": " << o_finding.message
                      << '\n';
            if (!o_finding.remedy.empty()) {
                std::cout << "    remedy: " << o_finding.remedy << '\n';
            }
        }
        b_first = false;
    }
    if (b_json) {
        std::cout << "]\n";
    }
    return b_has_error ? EXIT_ERROR : EXIT_OK;
}

// Why this AppImage cannot run on this machine, or empty when it can or the file is
// not an AppImage the reader understands.  The same check is in the plan, so the
// window and the command line agree.
std::string run_problem_for_file(const std::string &s_path) {
    using gnome_appimage::appimage::appimage_cpu_check;
    using gnome_appimage::appimage::appimage_cpu_check_o;
    using gnome_appimage::appimage::appimage_cpu_compatibility_e;
    using gnome_appimage::appimage::appimage_info_o;
    using gnome_appimage::appimage::appimage_reader_c;

    appimage_info_o o_info;
    if (!appimage_reader_c::appimage_reader_read(s_path, o_info)) {
        return "";
    }
    const appimage_cpu_check_o o_cpu = appimage_cpu_check(o_info.elf);
    if (appimage_cpu_compatibility_e::incompatible == o_cpu.compatibility) {
        return o_cpu.problem;
    }
    return "";
}

int command_run(const std::string &s_path,
                const std::vector<std::string> &o_arguments,
                bool b_extract_and_run) {
    struct stat o_status;
    if (0 != stat(s_path.c_str(), &o_status)) {
        std::cerr << "error: cannot stat " << s_path << '\n';
        return EXIT_ERROR;
    }
    const std::string s_run_problem = run_problem_for_file(s_path);
    if (!s_run_problem.empty()) {
        std::cerr << "error: " << s_run_problem << "; not running it\n";
        return EXIT_ERROR;
    }
    if (0 == (o_status.st_mode & S_IXUSR)) {
        const mode_t u_mode = static_cast<mode_t>(o_status.st_mode | S_IXUSR | S_IXGRP | S_IXOTH);
        if (0 != chmod(s_path.c_str(), u_mode)) {
            std::cerr << "error: cannot make " << s_path << " executable\n";
            return EXIT_ERROR;
        }
        std::cout << "note: made " << s_path << " executable\n";
    }

    // Whether this file can mount here at all.  The device and the helper were the whole
    // question until the older runtimes were considered: one that loads libfuse.so.2 by
    // name fails on a machine whose /dev/fuse is perfectly usable, so the runtime's own
    // libraries are part of whether mounting will work.
    const std::vector<std::string> o_mount_reasons = mount_reasons_for_file(s_path);
    if (b_extract_and_run || !o_mount_reasons.empty()) {
        if (!b_extract_and_run) {
            std::string s_reasons;
            for (const std::string &s_reason : o_mount_reasons) {
                s_reasons += s_reasons.empty() ? s_reason : ", " + s_reason;
            }
            std::cout << "note: FUSE is unavailable (" << s_reasons
                      << "); using APPIMAGE_EXTRACT_AND_RUN=1\n";
        }
        setenv("APPIMAGE_EXTRACT_AND_RUN", "1", 1);
    }

    std::vector<std::string> o_command;
    o_command.push_back(s_path);
    for (const std::string &s_argument : o_arguments) {
        o_command.push_back(s_argument);
    }
    std::vector<char *> o_raw;
    for (const std::string &s_argument : o_command) {
        o_raw.push_back(const_cast<char *>(s_argument.c_str()));
    }
    o_raw.push_back(nullptr);
    execv(s_path.c_str(), o_raw.data());
    std::cerr << "error: cannot execute " << s_path << '\n';
    return EXIT_ERROR;
}

// Locate the handler icon next to the tool, in the prefix's icon theme, or in the
// source tree.  The prefix's theme directory is what a release tarball carries: the
// tarball holds share/icons/, not bin/icons/, so a lookup that stopped at bin/ found
// nothing and installed no icon at all.
std::string handler_icon_source(const std::string &s_tool) {
    const fs::path o_tool(s_tool);
    const std::vector<fs::path> o_candidates = {
        o_tool.parent_path() / "icons/appimage-activator.svg",
        o_tool.parent_path() / "appimage-activator.svg",
        o_tool.parent_path().parent_path() / "share/icons/hicolor/scalable/apps"
            / "appimage-activator.svg",
        o_tool.parent_path().parent_path().parent_path()
            / "sources/tools/icons/appimage-activator.svg",
    };
    for (const fs::path &o_candidate : o_candidates) {
        std::error_code o_error;
        if (fs::exists(o_candidate, o_error)) {
            return o_candidate.string();
        }
    }
    return {};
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

std::string read_text_file(const std::string &s_path) {
    std::ifstream o_input(s_path);
    if (!o_input) {
        return {};
    }
    std::ostringstream o_buffer;
    o_buffer << o_input.rdbuf();
    return o_buffer.str();
}

std::string handler_desktop_path(const appimage_integrator_c &o_integrator) {
    return (fs::path(o_integrator.appimage_integrator_application_directories()[0])
            / HANDLER_DESKTOP_ID)
        .string();
}

// The pre-rename entry, if it is still on disk.
std::string handler_legacy_desktop_path(const appimage_integrator_c &o_integrator) {
    return (fs::path(o_integrator.appimage_integrator_application_directories()[0])
            / HANDLER_LEGACY_DESKTOP_ID)
        .string();
}

int command_handler_status(const appimage_integrator_c &o_integrator) {
    const std::vector<std::string> o_types = {"application/vnd.appimage",
                                              "application/x-appimage",
                                              "application/x-iso9660-appimage"};
    for (const std::string &s_type : o_types) {
        const std::string s_default =
            capture_command({"xdg-mime", "query", "default", s_type});
        std::cout << s_type << ": " << (s_default.empty() ? "(none)" : s_default);
        if (HANDLER_DESKTOP_ID == s_default) {
            std::cout << "  [" << HANDLER_NAME << "]";
        } else if (HANDLER_LEGACY_DESKTOP_ID == s_default) {
            std::cout << "  [the old " << HANDLER_LEGACY_NAME
                      << " entry; run: appimage-integrate handler install]";
        }
        std::cout << '\n';
    }
    const std::string s_desktop = handler_desktop_path(o_integrator);
    std::cout << HANDLER_NAME << " entry: " << s_desktop << " ("
              << (fs::exists(s_desktop) ? "present" : "absent") << ")\n";
    const std::string s_legacy = handler_legacy_desktop_path(o_integrator);
    if (fs::exists(s_legacy)) {
        std::cout << "leftover " << HANDLER_LEGACY_NAME << " entry: " << s_legacy
                  << "  [run: appimage-integrate handler install]\n";
    }
    return EXIT_OK;
}

int command_handler_install(const appimage_integrator_c &o_integrator) {
    if (!command_exists("xdg-mime")) {
        std::cerr << "error: xdg-mime is required to register the handler\n";
        return EXIT_ERROR;
    }
    std::error_code o_error;
    const fs::path o_state_directory(o_integrator.appimage_integrator_state_directory());
    const fs::path o_data_home = o_state_directory.parent_path();
    o_error.clear();
    fs::create_directories(o_state_directory, o_error);
    if (o_error) {
        std::cerr << "error: cannot create the handler state directory "
                  << o_state_directory.string() << ": " << o_error.message() << '\n';
        return EXIT_ERROR;
    }

    const std::vector<std::string> o_types = {"application/vnd.appimage",
                                              "application/x-appimage",
                                              "application/x-iso9660-appimage"};
    const std::string s_tool = tool_path(o_integrator);

    // The launcher must carry the activator icon.
    std::ostringstream o_desktop;
    o_desktop << "[Desktop Entry]\n"
              << "Type=Application\n"
              << "Name=" << HANDLER_NAME << '\n'
              << "Comment=Run or integrate an AppImage\n"
              << "Exec=" << s_tool << " handle %f\n"
              << "Icon=" << HANDLER_ICON_NAME << '\n'
              << "StartupWMClass=" << HANDLER_ICON_NAME << '\n'
              << "Terminal=false\n"
              << "NoDisplay=true\n"
              << "MimeType=application/vnd.appimage;application/x-appimage;"
                 "application/x-iso9660-appimage;\n"
              << "X-Integrated-By=gnome-appimage-integration\n"
              << "X-Integrated-At=" << gnome_appimage::version::version_string() << '\n';
    const std::string s_desktop = handler_desktop_path(o_integrator);
    // The applications directory must exist before the entry is written.  On a machine
    // that has never had a user-installed launcher it does not, and the write below
    // then failed silently: `handler install` recorded a default for an entry that was
    // never there, which is what "the handler was not installed" looked like.  Say so
    // and stop instead.
    fs::create_directories(fs::path(s_desktop).parent_path(), o_error);
    if (!write_text_file(s_desktop, o_desktop.str())) {
        std::cerr << "error: cannot write the handler entry " << s_desktop << '\n';
        return EXIT_ERROR;
    }

    // Install the icon into the user's icon theme.
    std::string s_icon_installed;
    const std::string s_icon_source = handler_icon_source(s_tool);
    if (!s_icon_source.empty()) {
        const fs::path o_theme_directory = o_data_home / "icons/hicolor/scalable/apps";
        o_error.clear();
        fs::create_directories(o_theme_directory, o_error);
        if (o_error) {
            std::cerr << "error: cannot install the handler icon: cannot create "
                      << o_theme_directory.string() << ": " << o_error.message() << '\n';
            return EXIT_ERROR;
        }
        std::error_code o_icon_error;
        const std::string s_icon_target =
            (o_theme_directory / (std::string(HANDLER_ICON_NAME) + ".svg")).string();
        fs::copy_file(s_icon_source, s_icon_target, fs::copy_options::overwrite_existing,
                      o_icon_error);
        if (o_icon_error) {
            std::cerr << "error: cannot install the handler icon " << s_icon_target
                      << ": " << o_icon_error.message() << '\n';
            return EXIT_ERROR;
        }
        s_icon_installed = s_icon_target;
        refresh_icon_cache((o_data_home / "icons/hicolor").string());
    }

    // Raster copies of the same mark, one per standard size.  Every other
    // integrated app carries a raster fallback, and the shell's dash does not
    // reliably rasterise a scalable SVG in the user theme, so the handler must
    // carry one too or its dock icon is blank.
    std::vector<std::string> o_raster_icons_installed;
    if (!s_icon_source.empty()) {
        for (const char *s_size : {"16", "24", "32", "48", "64", "128", "256", "512"}) {
            std::error_code o_source_error;
            const fs::path o_png_source =
                fs::path(s_icon_source).parent_path()
                / (std::string(HANDLER_ICON_NAME) + "-" + s_size + ".png");
            if (!fs::exists(o_png_source, o_source_error)) {
                continue;
            }
            const fs::path o_png_directory =
                o_data_home / ("icons/hicolor/" + std::string(s_size) + "x" + s_size + "/apps");
            o_error.clear();
            fs::create_directories(o_png_directory, o_error);
            if (o_error) {
                std::cerr << "error: cannot install the handler icon: cannot create "
                          << o_png_directory.string() << ": " << o_error.message() << '\n';
                return EXIT_ERROR;
            }
            std::error_code o_png_error;
            const std::string s_png_target =
                (o_png_directory / (std::string(HANDLER_ICON_NAME) + ".png")).string();
            fs::copy_file(o_png_source, s_png_target, fs::copy_options::overwrite_existing,
                          o_png_error);
            if (o_png_error) {
                std::cerr << "error: cannot install the handler icon " << s_png_target
                          << ": " << o_png_error.message() << '\n';
                return EXIT_ERROR;
            }
            o_raster_icons_installed.push_back(s_png_target);
        }
        if (!o_raster_icons_installed.empty()) {
            refresh_icon_cache((o_data_home / "icons/hicolor").string());
        }
    }

    // The AppImage MIME types must also answer for the activator by name, not only
    // through the definition's generic-icon.  That generic icon is merged with
    // shared-mime-info's own, whose application-x-executable then wins, so the only
    // reliable way to make .AppImage files carry this mark is an icon named for each
    // MIME type in the mimetypes context, which the themed-icon lookup checks first.
    std::vector<std::string> o_mime_icons_installed;
    if (!s_icon_source.empty()) {
        const fs::path o_mime_directory = o_data_home / "icons/hicolor/scalable/mimetypes";
        o_error.clear();
        fs::create_directories(o_mime_directory, o_error);
        if (o_error) {
            std::cerr << "error: cannot install the handler icon: cannot create "
                      << o_mime_directory.string() << ": " << o_error.message() << '\n';
            return EXIT_ERROR;
        }
        for (const char *s_mime_icon :
             {"application-vnd.appimage", "application-x-appimage",
              "application-x-iso9660-appimage"}) {
            std::error_code o_mime_error;
            const std::string s_mime_target =
                (o_mime_directory / (std::string(s_mime_icon) + ".svg")).string();
            fs::copy_file(s_icon_source, s_mime_target, fs::copy_options::overwrite_existing,
                          o_mime_error);
            if (o_mime_error) {
                std::cerr << "error: cannot install the handler icon " << s_mime_target
                          << ": " << o_mime_error.message() << '\n';
                return EXIT_ERROR;
            }
            o_mime_icons_installed.push_back(s_mime_target);
        }
        if (!o_mime_icons_installed.empty()) {
            refresh_icon_cache((o_data_home / "icons/hicolor").string());
        }
    }

    // What an earlier install of this handler recorded.  It is read before the MIME
    // definition below because that needs it: when this tool created the definition, a
    // re-install finds it already correct and must still remember that it is ours, or
    // the later uninstall would leave it behind.
    std::map<std::string, std::string> o_previous_by_type;
    bool b_mime_was_ours = false;
    std::string s_mime_package_previous;
    {
        std::ifstream o_old_manifest((o_state_directory / HANDLER_MANIFEST).string());
        if (!o_old_manifest) {
            o_old_manifest.open((o_state_directory / HANDLER_LEGACY_MANIFEST).string());
        }
        std::string s_old_line;
        while (std::getline(o_old_manifest, s_old_line)) {
            if (0 == s_old_line.compare(0, 13, "mime_package=")) {
                s_mime_package_previous = s_old_line.substr(13);
                continue;
            }
            if (0 == s_old_line.compare(0, 13, "mime_created=")) {
                b_mime_was_ours = "1" == s_old_line.substr(13);
                continue;
            }
            const std::size_t i_old_tab = s_old_line.find('\t');
            if (0 != s_old_line.compare(0, 17, "previous_default=")
                || std::string::npos == i_old_tab) {
                continue;
            }
            o_previous_by_type[s_old_line.substr(17, i_old_tab - 17)] =
                s_old_line.substr(i_old_tab + 1);
        }
    }

    // Point the AppImage MIME types at the same icon, backing up the definition.
    // The rename means an existing definition may name either the original
    // generic icon or this tool's pre-rename icon.  When there is no definition at
    // all the machine never had one, so install ours: without it a fresh machine has
    // no icon of its own for AppImage files, and, on a system whose shared-mime-info
    // is older than the AppImage types, no file type either.  The record says the
    // definition was ours, so uninstall removes it instead of restoring a backup that
    // does not exist.
    std::string s_mime_package;
    std::string s_mime_backup;
    bool b_mime_created = false;
    const fs::path o_mime_package = o_data_home / "mime/packages/appimage.xml";
    std::error_code o_mime_error;
    const bool b_mime_package_exists = fs::exists(o_mime_package, o_mime_error);
    if (o_mime_error) {
        std::cerr << "error: cannot inspect the MIME definition "
                  << o_mime_package.string() << ": " << o_mime_error.message() << '\n';
        return EXIT_ERROR;
    }
    if (!b_mime_package_exists) {
        fs::create_directories(o_mime_package.parent_path(), o_mime_error);
        if (o_mime_error) {
            std::cerr << "error: cannot write the MIME definition "
                      << o_mime_package.string() << ": cannot create "
                      << o_mime_package.parent_path().string() << ": "
                      << o_mime_error.message() << '\n';
            return EXIT_ERROR;
        }
        if (!write_text_file(o_mime_package.string(), handler_mime_definition())) {
            std::cerr << "error: cannot write the MIME definition "
                      << o_mime_package.string() << '\n';
            return EXIT_ERROR;
        }
        s_mime_package = o_mime_package.string();
        b_mime_created = true;
        if (command_exists("update-mime-database")) {
            const std::string s_update =
                capture_command({"update-mime-database", (o_data_home / "mime").string()});
            static_cast<void>(s_update);
        }
    } else {
        std::string s_content = read_text_file(o_mime_package.string());
        const std::vector<std::string> o_old_icons = {"application-x-executable",
                                                      HANDLER_LEGACY_ICON_NAME};
        bool b_rewrite = false;
        for (const std::string &s_old_icon : o_old_icons) {
            if (std::string::npos != s_content.find(s_old_icon)) {
                b_rewrite = true;
                break;
            }
        }
        if (b_rewrite) {
            const fs::path o_backup_directory = o_state_directory / "backup";
            o_mime_error.clear();
            fs::create_directories(o_backup_directory, o_mime_error);
            if (o_mime_error) {
                std::cerr << "error: cannot create the MIME backup directory "
                          << o_backup_directory.string() << ": " << o_mime_error.message()
                          << '\n';
                return EXIT_ERROR;
            }
            s_mime_backup = (o_backup_directory / "appimage.xml").string();
            std::error_code o_backup_error;
            if (!fs::exists(s_mime_backup, o_backup_error)
                && !write_text_file(s_mime_backup, s_content)) {
                std::cerr << "error: cannot back up the existing MIME definition to "
                          << s_mime_backup << '\n';
                return EXIT_ERROR;
            }
            for (const std::string &s_old_icon : o_old_icons) {
                std::size_t i_position = 0;
                while ((i_position = s_content.find(s_old_icon, i_position))
                       != std::string::npos) {
                    s_content.replace(i_position, s_old_icon.size(), HANDLER_ICON_NAME);
                    i_position += std::string(HANDLER_ICON_NAME).size();
                }
            }
            if (!write_text_file(o_mime_package.string(), s_content)) {
                std::cerr << "error: cannot write the MIME definition "
                          << o_mime_package.string() << '\n';
                return EXIT_ERROR;
            }
            s_mime_package = o_mime_package.string();
            if (command_exists("update-mime-database")) {
                const std::string s_update = capture_command(
                    {"update-mime-database", (o_data_home / "mime").string()});
                static_cast<void>(s_update);
            }
        }
        // The definition on disk is already this tool's own from an earlier install, so
        // there is nothing to rewrite; the fact still has to reach the new record, or
        // the later uninstall would leave it behind.
        if (s_mime_package.empty() && b_mime_was_ours
            && s_mime_package_previous == o_mime_package.string()) {
            s_mime_package = o_mime_package.string();
            b_mime_created = true;
        }
    }

    std::ostringstream o_manifest;
    o_manifest << "handler_desktop=" << s_desktop << '\n';
    if (!s_icon_installed.empty()) {
        o_manifest << "icon=" << s_icon_installed << '\n';
    }
    for (const std::string &s_raster_icon : o_raster_icons_installed) {
        o_manifest << "icon=" << s_raster_icon << '\n';
    }
    for (const std::string &s_mime_icon : o_mime_icons_installed) {
        o_manifest << "icon=" << s_mime_icon << '\n';
    }
    if (!s_mime_package.empty()) {
        o_manifest << "mime_package=" << s_mime_package << '\n';
        o_manifest << "mime_backup=" << s_mime_backup << '\n';
        if (b_mime_created) {
            o_manifest << "mime_created=1\n";
        }
    }
    // Preserve the real previous defaults when our own handler is re-installed,
    // including across the rename, when they live in the pre-rename manifest.
    for (const std::string &s_type : o_types) {
        std::string s_previous;
        int i_query_status = -1;
        if (!capture_command_stdout({"xdg-mime", "query", "default", s_type}, s_previous,
                                    i_query_status)
            || 0 != i_query_status) {
            std::cerr << "error: xdg-mime could not query the current default for "
                      << s_type << '\n';
            return EXIT_ERROR;
        }
        while (!s_previous.empty()
               && ('\n' == s_previous.back() || '\r' == s_previous.back())) {
            s_previous.pop_back();
        }
        if (HANDLER_DESKTOP_ID == s_previous || HANDLER_LEGACY_DESKTOP_ID == s_previous) {
            const auto o_old = o_previous_by_type.find(s_type);
            if (o_previous_by_type.end() != o_old && !o_old->second.empty()) {
                s_previous = o_old->second;
            }
        }
        o_manifest << "previous_default=" << s_type << '\t' << s_previous << '\n';
    }
    const std::string s_manifest = (o_state_directory / HANDLER_MANIFEST).string();
    if (!write_text_file(s_manifest, o_manifest.str())) {
        std::cerr << "error: cannot write the handler record " << s_manifest << '\n';
        return EXIT_ERROR;
    }

    std::vector<std::string> o_command = {"xdg-mime", "default", HANDLER_DESKTOP_ID};
    for (const std::string &s_type : o_types) {
        o_command.push_back(s_type);
    }
    std::string s_result;
    int i_mime_status = -1;
    if (!capture_command_stdout(o_command, s_result, i_mime_status) || 0 != i_mime_status) {
        std::cerr << "error: xdg-mime could not register the handler defaults\n";
        return EXIT_ERROR;
    }
    if (command_exists("update-desktop-database")) {
        const std::string s_update = capture_command(
            {"update-desktop-database",
             o_integrator.appimage_integrator_application_directories()[0]});
        static_cast<void>(s_update);
    }

    // The rename leaves two things behind that would still answer for the AppImage
    // MIME types: the pre-rename entry, its icon, and its own record.
    std::vector<std::string> o_removed_legacy;
    const std::string s_legacy_desktop = handler_legacy_desktop_path(o_integrator);
    for (const std::string &s_path :
         {s_legacy_desktop,
          (o_data_home / "icons/hicolor/scalable/apps"
           / (std::string(HANDLER_LEGACY_ICON_NAME) + ".svg"))
              .string(),
          (o_state_directory / HANDLER_LEGACY_MANIFEST).string()}) {
        std::error_code o_exists_error;
        const bool b_exists = fs::exists(s_path, o_exists_error);
        if (o_exists_error) {
            std::cerr << "error: cannot inspect pre-rename file " << s_path << ": "
                      << o_exists_error.message() << '\n';
            return EXIT_ERROR;
        }
        if (!b_exists) {
            continue;
        }
        std::error_code o_remove_error;
        const bool b_removed = fs::remove(s_path, o_remove_error);
        if (o_remove_error || !b_removed) {
            std::cerr << "error: cannot remove pre-rename file " << s_path;
            if (o_remove_error) {
                std::cerr << ": " << o_remove_error.message();
            }
            std::cerr << '\n';
            return EXIT_ERROR;
        }
        o_removed_legacy.push_back(s_path);
    }
    if (!o_removed_legacy.empty()) {
        refresh_icon_cache((o_data_home / "icons/hicolor").string());
        std::cout << "removed the pre-rename " << HANDLER_LEGACY_NAME << " files:\n";
        for (const std::string &s_path : o_removed_legacy) {
            std::cout << "  " << s_path << '\n';
        }
    }

    std::cout << HANDLER_NAME << " installed: " << s_desktop << '\n';
    if (!s_icon_installed.empty()) {
        std::cout << "handler icon: " << s_icon_installed << '\n';
    }
    std::cout << "previous defaults recorded in " << s_manifest << '\n';
    return command_handler_status(o_integrator);
}

// Remove a handler file when present, reporting a failed removal so uninstall
// does not claim success while a recorded path is still there.
bool handler_remove_path(const std::string &s_path, const char *s_label) {
    if (s_path.empty()) {
        return true;
    }
    std::error_code o_error;
    fs::remove(s_path, o_error);
    if (o_error) {
        std::cerr << "error: cannot remove " << s_label << ' ' << s_path << ": "
                  << o_error.message() << '\n';
        return false;
    }
    return true;
}

int command_handler_uninstall(const appimage_integrator_c &o_integrator) {
    const fs::path o_state_directory(o_integrator.appimage_integrator_state_directory());
    // Fall back to the pre-rename record, so an install from before the rename can
    // still be reversed while its entry is on disk.
    std::string s_manifest = (o_state_directory / HANDLER_MANIFEST).string();
    std::string s_legacy_manifest = (o_state_directory / HANDLER_LEGACY_MANIFEST).string();
    std::ifstream o_input(s_manifest);
    if (!o_input) {
        s_manifest = s_legacy_manifest;
        o_input.open(s_manifest);
    }
    if (!o_input) {
        std::cerr << "error: no handler manifest at "
                  << (o_state_directory / HANDLER_MANIFEST).string() << '\n';
        return EXIT_ERROR;
    }
    std::string s_line;
    std::string s_mime_package;
    std::string s_mime_backup;
    bool b_mime_created = false;
    std::vector<std::string> o_icons;
    while (std::getline(o_input, s_line)) {
        if (0 == s_line.compare(0, 5, "icon=")) {
            o_icons.push_back(s_line.substr(5));
            continue;
        }
        if (0 == s_line.compare(0, 13, "mime_package=")) {
            s_mime_package = s_line.substr(13);
            continue;
        }
        if (0 == s_line.compare(0, 12, "mime_backup=")) {
            s_mime_backup = s_line.substr(12);
            continue;
        }
        if (0 == s_line.compare(0, 13, "mime_created=")) {
            b_mime_created = "1" == s_line.substr(13);
            continue;
        }
        const std::size_t i_tab = s_line.find('\t');
        if (0 != s_line.compare(0, 17, "previous_default=") || std::string::npos == i_tab) {
            continue;
        }
        const std::string s_type = s_line.substr(17, i_tab - 17);
        const std::string s_previous = s_line.substr(i_tab + 1);
        if (s_previous.empty()) {
            continue;
        }
        if (command_exists("xdg-mime")) {
            std::string s_result;
            int i_mime_status = -1;
            if (!capture_command_stdout({"xdg-mime", "default", s_previous, s_type},
                                        s_result, i_mime_status)
                || 0 != i_mime_status) {
                std::cerr << "error: xdg-mime could not restore the default for "
                          << s_type << '\n';
                return EXIT_ERROR;
            }
        }
    }
    o_input.close();

    std::error_code o_error;
    const std::string s_icon_directory =
        (fs::path(o_integrator.appimage_integrator_state_directory()).parent_path()
         / "icons/hicolor")
            .string();
    // Remove the recorded icons, and both names this handler has used, because the
    // record being reversed may predate the rename.
    for (const std::string &s_icon : o_icons) {
        if (!handler_remove_path(s_icon, "icon")) {
            return EXIT_ERROR;
        }
    }
    for (const char *s_icon_name : {HANDLER_ICON_NAME, HANDLER_LEGACY_ICON_NAME}) {
        const std::string s_icon =
            (fs::path(s_icon_directory) / "scalable/apps"
             / (std::string(s_icon_name) + ".svg"))
                .string();
        if (!handler_remove_path(s_icon, "handler icon")) {
            return EXIT_ERROR;
        }
    }
    for (const char *s_size : {"16", "24", "32", "48", "64", "128", "256", "512"}) {
        for (const char *s_icon_name : {HANDLER_ICON_NAME, HANDLER_LEGACY_ICON_NAME}) {
            const std::string s_icon =
                (fs::path(s_icon_directory)
                 / (std::string(s_size) + "x" + s_size + "/apps")
                 / (std::string(s_icon_name) + ".png"))
                    .string();
            if (!handler_remove_path(s_icon, "handler icon")) {
                return EXIT_ERROR;
            }
        }
    }
    for (const char *s_mime_icon :
         {"application-vnd.appimage", "application-x-appimage",
          "application-x-iso9660-appimage"}) {
        const std::string s_icon =
            (fs::path(s_icon_directory) / "scalable/mimetypes"
             / (std::string(s_mime_icon) + ".svg"))
                .string();
        if (!handler_remove_path(s_icon, "MIME icon")) {
            return EXIT_ERROR;
        }
    }
    refresh_icon_cache(s_icon_directory);
    if (!s_mime_package.empty() && !s_mime_backup.empty()) {
        o_error.clear();
        const bool b_backup_exists = fs::exists(s_mime_backup, o_error);
        if (o_error) {
            std::cerr << "error: cannot inspect the MIME backup " << s_mime_backup
                      << ": " << o_error.message() << '\n';
            return EXIT_ERROR;
        }
        if (!b_backup_exists) {
            std::cerr << "error: cannot restore the MIME definition: backup "
                      << s_mime_backup << " is missing\n";
            return EXIT_ERROR;
        }
        std::error_code o_restore_error;
        fs::copy_file(s_mime_backup, s_mime_package, fs::copy_options::overwrite_existing,
                      o_restore_error);
        if (o_restore_error) {
            std::cerr << "error: cannot restore the MIME definition from "
                      << s_mime_backup << " to " << s_mime_package << ": "
                      << o_restore_error.message() << '\n';
            return EXIT_ERROR;
        }
        if (command_exists("update-mime-database")) {
            const std::string s_mime_directory =
                fs::path(s_mime_package).parent_path().parent_path().string();
            const std::string s_result = capture_command({"update-mime-database", s_mime_directory});
            static_cast<void>(s_result);
        }
    } else if (b_mime_created && !s_mime_package.empty()) {
        // The definition was this tool's own, so there is no earlier one to restore:
        // removing it is what putting the machine back as it was means.
        if (!handler_remove_path(s_mime_package, "MIME definition")) {
            return EXIT_ERROR;
        }
        if (command_exists("update-mime-database")) {
            const std::string s_mime_directory =
                fs::path(s_mime_package).parent_path().parent_path().string();
            const std::string s_result = capture_command({"update-mime-database", s_mime_directory});
            static_cast<void>(s_result);
        }
    }
    for (const std::string &s_path : {handler_desktop_path(o_integrator),
                                      handler_legacy_desktop_path(o_integrator)}) {
        if (!handler_remove_path(s_path, "handler entry")) {
            return EXIT_ERROR;
        }
    }
    for (const std::string &s_path : {s_manifest, s_legacy_manifest}) {
        if (!handler_remove_path(s_path, "handler record")) {
            return EXIT_ERROR;
        }
    }
    std::cout << HANDLER_NAME << " removed and previous defaults restored\n";
    return command_handler_status(o_integrator);
}

// Why this file cannot mount its payload here, or empty when it can.  The device and the
// mount helper were the whole question until the older runtimes were considered: one that
// loads libfuse.so.2 by name fails on a machine whose /dev/fuse is perfectly usable, so
// every path that starts an AppImage asks this rather than the device alone.
std::vector<std::string> mount_reasons_for_file(const std::string &s_path) {
    appimage_mount_needs_o o_needs;
    std::vector<std::string> o_missing_libraries;
    gnome_appimage::appimage::appimage_info_o o_info;
    if (gnome_appimage::appimage::appimage_reader_c::appimage_reader_read(s_path, o_info)
        && gnome_appimage::appimage::appimage_detection_e::type2 == o_info.detection
        && o_info.has_squashfs) {
        o_needs.mounts = true;
        o_needs.libraries = o_info.fuse_libraries;
        for (const std::string &s_library : o_info.fuse_libraries) {
            if (!library_is_available(s_library)) {
                o_missing_libraries.push_back(s_library);
            }
        }
    }
    return appimage_mount_reasons(o_needs, o_missing_libraries,
                                  0 == access("/dev/fuse", R_OK | W_OK),
                                  command_exists("fusermount3")
                                      || command_exists("fusermount"));
}

bool has_display() {
    return nullptr != std::getenv("DISPLAY") || nullptr != std::getenv("WAYLAND_DISPLAY");
}

// Write a report to a private temporary file for `zenity --text-info --filename`.
std::string write_temp_report(const std::string &s_text) {
    std::string s_template = temporary_directory() + "/appimage-report-XXXXXX";
    std::vector<char> o_buffer(s_template.begin(), s_template.end());
    o_buffer.push_back('\0');
    const int i_descriptor = mkstemp(o_buffer.data());
    if (0 > i_descriptor) {
        return {};
    }
    const std::string s_path = o_buffer.data();
    bool b_ok = true;
    const char *p_data = s_text.data();
    std::size_t u_remaining = s_text.size();
    while (0 < u_remaining) {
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
        unlink(s_path.c_str());
        return {};
    }
    return s_path;
}

void show_text_info(const std::string &s_title, const std::string &s_text) {
    if (!command_exists("zenity") || !has_display()) {
        std::cout << s_text;
        return;
    }
    const std::string s_path = write_temp_report(s_text);
    if (s_path.empty()) {
        std::cout << s_text;
        return;
    }
    const std::string s_result = capture_command(
        {"zenity", "--text-info", "--title=" + s_title, "--width=760", "--height=560",
         "--filename=" + s_path});
    static_cast<void>(s_result);
    unlink(s_path.c_str());
}

// A desktop notice that stays visible for a few seconds.
void show_notice(const std::string &s_title, const std::string &s_body) {
    // Always leave a trace in the log, even when a notification is shown.
    std::cout << s_title << ": " << s_body << '\n';
    if (!has_display()) {
        return;
    }
    if (command_exists("notify-send")) {
        const std::string s_result = capture_command(
            {"notify-send", "-a", HANDLER_NAME, "-u", "normal", "-t", "5000", s_title,
             s_body});
        static_cast<void>(s_result);
        return;
    }
    if (command_exists("zenity")) {
        const std::string s_result =
            capture_command({"zenity", "--info", "--timeout=5", "--title=AppImage",
                             "--text=" + s_title + "\n" + s_body});
        static_cast<void>(s_result);
    }
}

// Start the AppImage in its own session and keep the handler alive only long
// enough to show a notice with the child's process id.
int run_detached_with_notice(const std::string &s_path, const std::string &s_name,
                             const std::vector<std::string> &o_arguments,
                             bool b_extract_and_run) {
    struct stat o_status;
    if (0 != stat(s_path.c_str(), &o_status)) {
        show_text_info("AppImage", "Cannot stat " + s_path);
        return EXIT_ERROR;
    }
    const std::string s_run_problem = run_problem_for_file(s_path);
    if (!s_run_problem.empty()) {
        std::cerr << "error: " << s_run_problem << "; not running it\n";
        show_text_info("AppImage", s_run_problem + "\nNot running it.\n");
        return EXIT_ERROR;
    }
    if (0 == (o_status.st_mode & S_IXUSR)) {
        const mode_t u_mode = static_cast<mode_t>(o_status.st_mode | S_IXUSR | S_IXGRP | S_IXOTH);
        if (0 != chmod(s_path.c_str(), u_mode)) {
            show_text_info("AppImage", "Cannot make " + s_path + " executable");
            return EXIT_ERROR;
        }
    }

    const std::vector<std::string> o_mount_reasons = mount_reasons_for_file(s_path);
    const bool b_fuse_available = o_mount_reasons.empty();
    const bool b_extract = b_extract_and_run || !b_fuse_available;
    const std::string s_label = s_name.empty() ? fs::path(s_path).filename().string() : s_name;

    const pid_t i_child = fork();
    if (0 > i_child) {
        show_text_info("AppImage", "Cannot fork to start " + s_label);
        return EXIT_ERROR;
    }
    if (0 == i_child) {
        setsid();
        if (nullptr == std::freopen("/dev/null", "w", stdout)) {
            _exit(127);
        }
        if (nullptr == std::freopen("/dev/null", "w", stderr)) {
            _exit(127);
        }
        if (b_extract) {
            setenv("APPIMAGE_EXTRACT_AND_RUN", "1", 1);
        }
        std::vector<std::string> o_command;
        o_command.push_back(s_path);
        o_command.insert(o_command.end(), o_arguments.begin(), o_arguments.end());
        std::vector<char *> o_raw;
        for (const std::string &s_argument : o_command) {
            o_raw.push_back(const_cast<char *>(s_argument.c_str()));
        }
        o_raw.push_back(nullptr);
        execv(s_path.c_str(), o_raw.data());
        _exit(127);
    }

    show_notice("Starting " + s_label,
                "process " + std::to_string(static_cast<long long>(i_child))
                    + (b_extract ? " (extract and run)" : ""));
    return EXIT_OK;
}

bool appimage_update_is_usable(const std::string &s_path) {
    using gnome_appimage::appimage::appimage_info_o;
    using gnome_appimage::appimage::appimage_reader_c;
    appimage_info_o o_info;
    if (!appimage_reader_c::appimage_reader_read(s_path, o_info)) {
        return false;
    }
    return understand_update_information(o_info.update_information).usable;
}

int command_handle(const std::string &s_path, bool b_update) {
    const std::string s_name = embedded_name(s_path);
    const std::string s_label = s_name.empty() ? fs::path(s_path).filename().string() : s_name;

    // Prefer the graphical activator: it can remember its size, keep a text area
    // for Inspect, and offer the conflict choices.
    const appimage_integrator_c o_integrator;
    const std::string s_tool = tool_path(o_integrator);
    const std::string s_ui = handler_ui_program(s_tool);
    if (!s_ui.empty() && has_display()) {
        std::vector<std::string> o_command = {s_ui, "--tool", s_tool};
        if (b_update) {
            // The launcher's Update item opens the window and clicks its Update button.
            o_command.push_back("--start");
            o_command.push_back("update");
        }
        o_command.push_back(s_path);
        std::vector<char *> o_raw;
        for (const std::string &s_argument : o_command) {
            o_raw.push_back(const_cast<char *>(s_argument.c_str()));
        }
        o_raw.push_back(nullptr);
        execvp(o_raw[0], o_raw.data());
        // Fall through to the zenity flow if execvp failed, which happens when the
        // file is a script without an interpreter.
    }

    const bool b_update_usable = appimage_update_is_usable(s_path);
    if (!command_exists("zenity") || !has_display()) {
        std::cout << "AppImage: " << s_label << '\n'
                  << "  appimage-integrate run \"" << s_path << "\"\n"
                  << "  appimage-integrate install \"" << s_path << "\"\n";
        if (command_exists("firejail")) {
            std::cout << "  appimage-integrate install --sandbox firejail \"" << s_path
                      << "\"\n";
        }
        std::cout << "  appimage-inspect \"" << s_path << "\"\n";
        if (b_update_usable) {
            std::cout << "  appimage-integrate update \"" << s_path << "\"\n";
        }
        return EXIT_OK;
    }

    // The sandbox is offered here, where the decision is made, and only where it can be
    // honoured: a list that offered something absent would be a button that fails.
    std::vector<std::string> o_choices = {"zenity", "--list", "--radiolist",
                                          "--title=AppImage",
                                          "--text=What do you want to do with " + s_label + "?",
                                          "--column=", "--column=Action", "TRUE", "Run once",
                                          "FALSE", "Integrate"};
    if (command_exists("firejail")) {
        o_choices.push_back("FALSE");
        o_choices.push_back("Integrate under firejail");
    }
    o_choices.push_back("FALSE");
    o_choices.push_back("Inspect");
    if (b_update_usable) {
        o_choices.push_back("FALSE");
        o_choices.push_back("Update");
    }
    for (const char *s_tail : {"FALSE", "Cancel", "--height=320", "--width=460"}) {
        o_choices.emplace_back(s_tail);
    }
    const std::string s_choice = capture_command(o_choices);

    if ("Run once" == s_choice) {
        return run_detached_with_notice(s_path, s_name, {}, false);
    }

    if ("Inspect" == s_choice) {
        const appimage_integrator_c o_integrator;
        integration_options_o o_options;
        o_options.conflict_policy = integration_conflict_policy_e::fail;
        o_options.tool_path = tool_path(o_integrator);
        o_options.appimaged_running = appimaged_is_running();
        integration_plan_o o_plan;
        static_cast<void>(plan_with_running_class(o_integrator, s_path, o_options, o_plan));
        show_text_info(s_label, o_integrator.appimage_integrator_describe(s_path, o_options));
        return EXIT_OK;
    }

    if ("Update" == s_choice) {
        std::ostringstream o_report;
        std::streambuf *p_stdout = std::cout.rdbuf(o_report.rdbuf());
        std::streambuf *p_stderr = std::cerr.rdbuf(o_report.rdbuf());
        const int i_status = command_update(s_path, false, false, false, false, true, false,
                                            true, false, false);
        std::cout.rdbuf(p_stdout);
        std::cerr.rdbuf(p_stderr);
        show_text_info("AppImage", o_report.str());
        return i_status;
    }

    if ("Integrate" == s_choice || "Integrate under firejail" == s_choice) {
        const appimage_integrator_c o_integrator;
        integration_options_o o_options;
        o_options.tool_path = tool_path(o_integrator);
        if ("Integrate under firejail" == s_choice) {
            o_options.sandbox = integration_sandbox_e::firejail;
        }
        o_options.appimaged_running = appimaged_is_running();
        integration_plan_o o_plan;
        if (!plan_with_running_class(o_integrator, s_path, o_options, o_plan)) {
            if (o_plan.conflicts.empty()) {
                show_text_info("AppImage", "Cannot integrate " + s_label + ":\n\n" + o_plan.error);
                return EXIT_ERROR;
            }
            std::string s_prompt = s_label + " is already represented by:\n";
            for (const integration_conflict_o &o_conflict : o_plan.conflicts) {
                s_prompt += "\n  " + o_conflict.path + "\n      (" + o_conflict.origin + ")";
            }
            const std::string s_action = capture_command(
                {"zenity", "--list", "--radiolist", "--title=AppImage",
                 "--text=" + s_prompt, "--column=", "--column=Action", "TRUE",
                 "Replace existing", "FALSE", "Add alongside", "FALSE", "Cancel",
                 "--height=340", "--width=680"});
            if ("Replace existing" == s_action) {
                o_options.conflict_policy = integration_conflict_policy_e::replace;
            } else if ("Add alongside" == s_action) {
                o_options.conflict_policy = integration_conflict_policy_e::add;
            } else {
                return EXIT_OK;
            }
            if (!plan_with_running_class(o_integrator, s_path, o_options, o_plan)) {
                show_text_info("AppImage", "Cannot integrate " + s_label + ":\n\n" + o_plan.error);
                return EXIT_ERROR;
            }
        }

        std::string s_error;
        if (!o_integrator.appimage_integrator_install(o_plan, s_error)) {
            show_text_info("AppImage", "Cannot integrate " + s_label + ":\n\n" + s_error);
            return EXIT_ERROR;
        }

        std::string s_report = "Integrated " + s_label + "\n\n";
        s_report += o_integrator.appimage_integrator_describe_plan(o_plan);
        s_report += "\nwhat was done:\n";
        for (const integration_action_o &o_action : o_plan.actions) {
            s_report += "  " + o_action.description + ": "
                        + (o_action.target_path.empty() ? o_action.source_path
                                                        : o_action.target_path)
                        + "\n";
        }
        show_text_info("AppImage", s_report);
        return run_detached_with_notice(o_plan.installed_path, s_name, {}, false);
    }

    return EXIT_OK;
}

}  // namespace

int main(int i_argument_count, char **p_arguments) {
    if (1 >= i_argument_count) {
        print_usage(std::cerr);
        return EXIT_USAGE;
    }
    const std::string s_command = p_arguments[1];
    if ("--help" == s_command || "help" == s_command) {
        print_usage(std::cout);
        return EXIT_OK;
    }
    if ("--version" == s_command) {
        std::cout << "appimage-integrate " << gnome_appimage::version::version_string()
                  << " (build " << gnome_appimage::version::version_build_counter() << ")\n";
        return EXIT_OK;
    }

    std::string s_path;
    std::string s_install_dir;
    std::string s_desktop_file_name;
    std::string s_exec_args;
    std::string s_wm_class;
    std::string s_icon_name;
    std::string s_name;
    std::string s_identifier;
    bool b_move = true;
    bool b_icons = true;
    integration_conflict_policy_e e_conflict_policy = integration_conflict_policy_e::fail;
    integration_sandbox_e e_sandbox = integration_sandbox_e::none;
    bool b_extract_and_run = false;
    bool b_detached = false;
    bool b_json = false;
    bool b_assume_yes = false;
    bool b_remove_appimage = false;
    bool b_ignore_signature = false;
    bool b_wm_class_from_window = false;
    bool b_dry_run = false;
    bool b_check = false;
    bool b_all = false;
    bool b_notify = false;
    bool b_keep_previous = true;
    bool b_force = false;
    bool b_rollback = false;
    bool b_handle_update = false;
    std::vector<std::string> o_run_arguments;

    for (int i_index = 2; i_index < i_argument_count; i_index++) {
        const std::string s_argument = p_arguments[i_index];
        // Everything after the AppImage path belongs to the AppImage itself.
        if ("run" == s_command && !s_path.empty()) {
            o_run_arguments.push_back(s_argument);
            continue;
        }
        const bool b_needs_value =
            "--install-dir" == s_argument || "--desktop-file-name" == s_argument
            || "--exec-args" == s_argument || "--wm-class" == s_argument
            || "--icon-name" == s_argument || "--identifier" == s_argument
            || "--name" == s_argument || "--sandbox" == s_argument;
        if (b_needs_value && i_argument_count > i_index + 1) {
            const std::string s_value = p_arguments[++i_index];
            if ("--install-dir" == s_argument) {
                s_install_dir = s_value;
            } else if ("--desktop-file-name" == s_argument) {
                s_desktop_file_name = s_value;
            } else if ("--exec-args" == s_argument) {
                s_exec_args = s_value;
            } else if ("--wm-class" == s_argument) {
                s_wm_class = s_value;
            } else if ("--icon-name" == s_argument) {
                s_icon_name = s_value;
            } else if ("--name" == s_argument) {
                s_name = s_value;
            } else if ("--sandbox" == s_argument) {
                if (!integration_sandbox_from_name(s_value, e_sandbox)) {
                    std::cerr << "error: --sandbox takes none or firejail, not " << s_value
                              << '\n';
                    return EXIT_USAGE;
                }
            } else {
                s_identifier = s_value;
            }
        } else if ("--no-move" == s_argument) {
            b_move = false;
        } else if ("--no-icons" == s_argument) {
            b_icons = false;
        } else if ("--ignore-signature" == s_argument) {
            b_ignore_signature = true;
        } else if ("--wm-class-from-window" == s_argument) {
            b_wm_class_from_window = true;
        } else if ("--dry-run" == s_argument) {
            b_dry_run = true;
        } else if ("--check" == s_argument) {
            b_check = true;
        } else if ("--all" == s_argument) {
            b_all = true;
        } else if ("--notify" == s_argument) {
            b_notify = true;
        } else if ("--no-backup" == s_argument) {
            b_keep_previous = false;
        } else if ("--force" == s_argument) {
            b_force = true;
        } else if ("--rollback" == s_argument) {
            b_rollback = true;
        } else if ("--update" == s_argument) {
            b_handle_update = true;
        } else if ("--replace" == s_argument) {
            e_conflict_policy = integration_conflict_policy_e::replace;
        } else if ("--add" == s_argument) {
            e_conflict_policy = integration_conflict_policy_e::add;
        } else if ("--extract-and-run" == s_argument) {
            b_extract_and_run = true;
        } else if ("--detached" == s_argument) {
            b_detached = true;
        } else if ("--json" == s_argument) {
            b_json = true;
        } else if ("--yes" == s_argument) {
            b_assume_yes = true;
        } else if ("--remove-appimage" == s_argument) {
            b_remove_appimage = true;
        } else if (!s_argument.empty() && '-' == s_argument[0]) {
            std::cerr << "error: unknown option: " << s_argument << '\n';
            return EXIT_USAGE;
        } else if (s_path.empty()) {
            s_path = s_argument;
        } else if ("run" == s_command) {
            o_run_arguments.push_back(s_argument);
        } else {
            std::cerr << "error: only one path may be given\n";
            return EXIT_USAGE;
        }
    }

    // refresh resolves a class per recorded launcher, inside the command.
    if (b_wm_class_from_window && "refresh" != s_command) {
        if (s_path.empty()) {
            std::cerr << "error: --wm-class-from-window needs an AppImage path\n";
            return EXIT_USAGE;
        }
        std::string s_source;
        std::string s_error;
        s_wm_class = window_class_for_appimage(s_path, s_source, s_error);
        if (s_wm_class.empty()) {
            std::cerr << "error: " << s_error << '\n';
            return EXIT_ERROR;
        }
        // A diagnostic, so --json output stays machine-readable.
        std::cerr << "StartupWMClass " << s_wm_class << " read from " << s_source << '\n';
    }

    const appimage_integrator_c o_integrator;

    if ("plan" == s_command) {
        if (s_path.empty()) {
            std::cerr << "error: plan needs an AppImage path\n";
            return EXIT_USAGE;
        }
        return command_plan_or_explain(
            s_path,
            options_from(s_install_dir, s_desktop_file_name, s_exec_args, s_wm_class, s_icon_name,
                          s_name, b_ignore_signature,
                          b_move, b_icons, e_conflict_policy, e_sandbox, b_extract_and_run),
            b_json);
    }
    if ("explain" == s_command) {
        if (s_path.empty()) {
            std::cerr << "error: explain needs an AppImage path\n";
            return EXIT_USAGE;
        }
        if (b_json) {
            return command_explain_json(
                s_path,
                options_from(s_install_dir, s_desktop_file_name, s_exec_args, s_wm_class,
                              s_icon_name, s_name, b_ignore_signature, b_move, b_icons,
                              e_conflict_policy, e_sandbox, b_extract_and_run));
        }
        return command_explain(
            s_path,
            options_from(s_install_dir, s_desktop_file_name, s_exec_args, s_wm_class, s_icon_name,
                          s_name, b_ignore_signature,
                          b_move, b_icons, e_conflict_policy, e_sandbox, b_extract_and_run));
    }
    if ("install" == s_command) {
        if (s_path.empty()) {
            std::cerr << "error: install needs an AppImage path\n";
            return EXIT_USAGE;
        }
        return command_install(
            s_path,
            options_from(s_install_dir, s_desktop_file_name, s_exec_args, s_wm_class, s_icon_name,
                          s_name, b_ignore_signature,
                          b_move, b_icons, e_conflict_policy, e_sandbox, b_extract_and_run),
            b_assume_yes);
    }
    if ("uninstall" == s_command) {
        if (s_identifier.empty()) {
            std::cerr << "error: uninstall needs --identifier\n";
            return EXIT_USAGE;
        }
        return command_uninstall(s_identifier, b_remove_appimage);
    }
    if ("list" == s_command) {
        return command_list(b_json);
    }
    if ("update" == s_command) {
        if (b_rollback && b_check) {
            std::cerr << "error: --rollback and --check cannot be combined\n";
            return EXIT_USAGE;
        }
        if (b_rollback && b_all) {
            std::cerr << "error: update --rollback needs an AppImage path, not --all\n";
            return EXIT_USAGE;
        }
        if (!b_all && s_path.empty()) {
            std::cerr << "error: update needs an AppImage path, or --all\n";
            return EXIT_USAGE;
        }
        return command_update(s_path, b_all, b_json, b_notify, b_check, b_assume_yes, b_dry_run,
                              b_keep_previous, b_force, b_rollback);
    }
    if ("migrate" == s_command) {
        if (s_path.empty()) {
            std::cerr << "error: migrate needs a launcher file or a desktop file ID\n";
            return EXIT_USAGE;
        }
        return command_migrate(s_path, b_assume_yes, b_dry_run, b_json);
    }
    if ("refresh" == s_command) {
        return command_refresh(b_json, b_assume_yes, b_dry_run, b_wm_class_from_window, s_wm_class);
    }
    if ("run" == s_command) {
        if (s_path.empty()) {
            std::cerr << "error: run needs an AppImage path\n";
            return EXIT_USAGE;
        }
        if (b_detached) {
            return run_detached_with_notice(s_path, embedded_name(s_path), o_run_arguments,
                                            b_extract_and_run);
        }
        return command_run(s_path, o_run_arguments, b_extract_and_run);
    }
    if ("windows" == s_command) {
        return command_windows(b_json);
    }
    if ("audit" == s_command) {
        return command_audit(b_json, b_check);
    }
    if ("handler" == s_command) {
        const std::string s_subcommand = s_path.empty() ? std::string("status") : s_path;
        if ("install" == s_subcommand) {
            return command_handler_install(o_integrator);
        }
        if ("uninstall" == s_subcommand) {
            return command_handler_uninstall(o_integrator);
        }
        return command_handler_status(o_integrator);
    }
    if ("handle" == s_command) {
        if (s_path.empty()) {
            std::cerr << "error: handle needs an AppImage path\n";
            return EXIT_USAGE;
        }
        return command_handle(s_path, b_handle_update);
    }

    std::cerr << "error: unknown command: " << s_command << '\n';
    print_usage(std::cerr);
    return EXIT_USAGE;
}
