#pragma once

#include "desktop/desktop_entry_reader.h"

#include <cstdint>
#include <map>
#include <string>
#include <vector>

namespace gnome_appimage::integration {

// One file the integration will write or move.
struct integration_action_o {
    enum class kind_e {
        move_appimage,
        copy_appimage,
        install_icon,
        write_desktop_entry,
        write_mime_package,
        write_manifest,
        update_desktop_database,
        update_mime_database,
        remove_path,
        restore_mime_default,
    };

    kind_e kind = kind_e::write_desktop_entry;
    std::string source_path;
    std::string target_path;
    std::string description;
};

// One icon copied out of the payload.
struct integration_icon_o {
    std::string source_in_payload;
    std::string installed_name;
    std::string size_directory;
    std::string extension;
    std::string content;
    int pixel_size = 0;
};

// One MIME definition file copied out of the payload.
struct integration_mime_package_o {
    std::string source_in_payload;
    std::string installed_name;
    std::string content;
};

// One AppStream metadata file copied out of the payload.  Unlike a MIME definition, the
// name is the component id, because AppStream requires it to be, so two integrations of
// the same application (two architectures, say) write the same file and it has to be
// removed only when the last of them goes.
struct integration_appstream_package_o {
    std::string source_in_payload;
    std::string component_id;
    std::string installed_name;
    std::string content;
};

// One reason the AppImage specification gives for not integrating on this machine.
// The specification says integration SHOULD NOT happen when any of these holds; this
// project reports them and lets the person decide, because it is an explicit request
// that started the integration, which is the permission the same section asks for.
struct integration_optout_o {
    std::string condition;   // the file, the process, or the variable
    std::string consequence; // what is different about integrating here
};

// A sentence naming the condition and what it means, for a warning line.
std::string integration_optout_sentence(const integration_optout_o &o_optout);

// What a runtime needs before it can mount its payload.  A type-2 AppImage mounts rather
// than extracts, which needs the FUSE device; a runtime built before the static ones also
// loads a FUSE library by name, which a modern distribution may not ship.
struct appimage_mount_needs_o {
    bool mounts = false;
    std::vector<std::string> libraries;
};

// Why this AppImage cannot start on this machine, or empty when it can.  The verdict takes
// the host's state as arguments so that every combination can be tested without a FUSE
// device; the probes that produce the state are separate and deliberately thin.
std::string appimage_mount_problem(const appimage_mount_needs_o &o_needs,
                                   const std::vector<std::string> &o_missing_libraries,
                                   bool b_fuse_device_available,
                                   bool b_mount_helper_available);

// The same verdict as a list of what is missing, for a caller that is about to work around
// it rather than report it -- `run` extracts the payload instead of mounting when anything
// here is non-empty, and says which piece was absent.
std::vector<std::string> appimage_mount_reasons(
    const appimage_mount_needs_o &o_needs,
    const std::vector<std::string> &o_missing_libraries,
    bool b_fuse_device_available,
    bool b_mount_helper_available);

// The host's side of the question: whether /dev/fuse can be opened, whether a fusermount
// binary is on PATH, and whether a library named by a runtime can be loaded.
bool fuse_device_is_available();
bool mount_helper_is_available();
bool library_is_available(const std::string &s_library);

// Which of the specification's conditions hold, in specification order.  The sentinel
// paths are parameters so that every one of them can be exercised without writing under
// /usr or /etc; plan() passes the specification's own three paths.
std::vector<integration_optout_o> desktop_integration_optouts(
    const std::map<std::string, std::string> &o_environment,
    const std::vector<std::string> &o_sentinel_paths,
    bool b_appimaged_running);

// An existing launcher that already represents the same application.
struct integration_conflict_o {
    std::string desktop_id;
    std::string path;
    std::string name;
    std::string appimage_path;
    std::string icon;
    std::string wm_class;
    std::string version;
    std::string origin;
    bool managed = false;
    bool upgrade = false;
    // The launcher is ours and refers to this same AppImage, but at a path that is
    // no longer where the AppImage is, so it needs repairing rather than replacing.
    bool repair = false;
    bool exec_exists = false;
};

// How the application is started: directly, or through a sandbox that is present on the
// machine.  The choice is recorded with the integration, because the launcher's Exec
// carries it and every later rewrite has to keep it.
enum class integration_sandbox_e {
    none,
    firejail,
};

// Find a dotted version in a file name, for example
// FreeCAD_1.1.3-Linux-x86_64.AppImage -> 1.1.3.  A leading v or V is not part of it.
std::string integration_version_from_filename(const std::string &s_filename);

// The name as it is written in a record and asked for on the command line.
std::string integration_sandbox_name(integration_sandbox_e e_sandbox);

// The program a launcher's Exec runs after unwrapping the env assignments and the
// firejail --appimage launcher this tool writes.
std::string integration_launcher_program(const std::string &s_exec);

// The sandbox a name means, or none when it names one this tool does not know.  The
// distinction matters: an unknown name must be refused rather than silently ignored.
bool integration_sandbox_from_name(const std::string &s_name,
                                   integration_sandbox_e &e_sandbox);

// Whether the program a sandbox needs is on PATH.
bool integration_sandbox_is_available(integration_sandbox_e e_sandbox);

// What to do when the application is already represented by another launcher.
enum class integration_conflict_policy_e {
    fail,
    replace,
    add,
};

// A complete, printable plan. Building a plan never writes to the filesystem.
struct integration_plan_o {
    bool valid = false;
    std::string error;
    // Whether this file's ELF machine can run on this host.  False only for a known
    // incompatible machine or byte order; a 32-bit build on a 64-bit kernel is allowed
    // with a note, because the kernel may carry compatibility.
    bool can_run = true;
    std::string run_problem;

    std::string appimage_path;
    std::string installed_path;
    std::string identifier;
    std::string desktop_id;
    std::string desktop_entry_path;
    std::string desktop_entry_text;
    std::string manifest_path;
    std::string icon_name;
    std::string embedded_desktop_path;
    integration_sandbox_e sandbox = integration_sandbox_e::none;
    // Run through env APPIMAGE_EXTRACT_AND_RUN=1 in the launcher instead of mounting.
    bool extract_and_run = false;
    std::string startup_wm_class;
    // True when the class came from --wm-class, or from a --wm-class of an earlier
    // install.  An explicit choice outlives the embedded entry, which may name a
    // class the dock does not match.
    bool startup_wm_class_is_explicit = false;
    std::string exec_command;
    std::string extra_exec_arguments;
    std::string field_code;
    std::string name;
    std::string generic_name;
    std::string comment;
    std::string version;
    std::string version_source;
    // The newest version among the launchers that already represent this application,
    // and how this file compares with it: newer, older, same, or unknown.
    std::string installed_version;
    std::string version_relation;
    std::string detection_name;
    std::string compression_name;
    // Which operation this plan performs, in the user's words: a new integration,
    // an update in place, a repair of a moved AppImage, a replacement, or an add.
    std::string mode;
    std::string update_information;
    // The file this plan replaces when an update retargets a record; persisted so
    // `update --rollback` can put the preceding file and record back.
    std::string previous_appimage_path;
    std::uint64_t file_size = 0;
    std::uint64_t payload_size = 0;
    std::uint64_t payload_offset = 0;
    // A label for the signature section: empty when there is none, otherwise
    // "present (empty padding)", "present, payload digest verified", and so on.
    std::string signature;
    std::string signature_stored;
    std::string signature_computed;
    bool signature_mismatch = false;
    // The owner asked to integrate a mismatching file anyway.
    bool signature_ignored = false;
    bool replace_conflicts = false;
    bool move_appimage = true;

    std::vector<integration_icon_o> icons;
    std::vector<std::string> mime_types;
    std::vector<integration_mime_package_o> mime_package_files;
    std::vector<integration_appstream_package_o> appstream_package_files;
    std::vector<integration_conflict_o> conflicts;
    // How the runtime will start: whether it mounts its payload with FUSE, and which FUSE
    // library it loads by name.  A launcher still works when the machine cannot mount; the
    // click does not.
    bool mounts_with_fuse = false;
    std::vector<std::string> fuse_libraries;
    // The AppImage specification's conditions against integrating on this machine, all
    // of those that hold.  They are reported and nothing more: the person asked.
    std::vector<integration_optout_o> optouts;
    std::vector<std::string> warnings;
    std::vector<std::string> notes;
    // Plain-language explanations for omissions or warnings that need more context than
    // the warning sentence alone.  The graphical window shows these on its About page.
    std::vector<std::string> explanations;
    // The machine-readable action the plan would take (new, integrated, update_in_place,
    // repair, conflict, replace, add_alongside), so a reader does not match prose.
    std::string mode_kind;
    std::vector<integration_action_o> actions;
};

// User-tunable integration choices.
struct integration_options_o {
    std::string install_directory;
    std::string desktop_file_name;
    std::string extra_exec_arguments;
    std::string startup_wm_class_override;
    // The sandbox the launcher will run the application through.  Asking for one that is
    // not installed is an error rather than a silent fallback, because the person asked.
    integration_sandbox_e sandbox = integration_sandbox_e::none;
    // Launch through APPIMAGE_EXTRACT_AND_RUN=1 instead of mounting the payload.
    bool extract_and_run = false;
    std::string icon_name_override;
    // Replaces the Name= written to the launcher, so several launchers for one
    // application can be told apart in the menu.
    std::string name_override;
    std::string tool_path;
    integration_conflict_policy_e conflict_policy = integration_conflict_policy_e::fail;
    bool move_appimage = true;
    bool write_icons = true;
    bool make_executable = true;
    bool update_caches = true;
    // Integrate a file whose payload does not match its recorded digest.
    bool ignore_signature = false;
    // Whether a process named appimaged is running.  The process table is the command
    // line tool's business, not this library's, so the answer is handed in.
    bool appimaged_running = false;
    // Keep a recorded launcher's identity when rewriting it, so a second launcher for
    // one AppImage keeps its own suffixed identifier and its own record.
    std::string identifier_override;
    // Rewriting a launcher that is already recorded: another launcher this tool wrote
    // for the same AppImage file (a deliberate second copy for one application) is not
    // a conflict, because the file is not claiming anything new.
    bool refresh_own_launchers = false;
    // While rewriting a record against a file that replaces the one the record names,
    // launchers that ran the replaced file are this application too, not competitors.
    std::string replaced_appimage_path;
};

// One installed AppImage, read back from its manifest.
struct installed_appimage_o {
    std::string identifier;
    std::string appimage_path;
    std::string desktop_entry_path;
    std::string desktop_id;
    std::string icon_name;
    std::string manifest_path;
    // What the record says about the window class, so a launcher can be rewritten
    // without losing a class that was chosen earlier.
    std::string startup_wm_class;
    bool startup_wm_class_is_explicit = false;
    integration_sandbox_e sandbox = integration_sandbox_e::none;
    bool extract_and_run = false;
    // What the file stated when it was integrated, where that came from, the
    // update provenance the file carried, and when the integration was written.
    std::string version;
    std::string version_source;
    std::string update_information;
    std::string integrated_at;
    // The file this record replaced in its most recent update, when that file was kept.
    std::string previous_appimage_path;
};

// One audit finding about the real desktop.
struct audit_finding_o {
    enum class severity_e { info, warning, error };

    severity_e severity = severity_e::info;
    std::string subject;
    std::string message;
    std::string remedy;
};

// Plan, install, uninstall, and audit AppImage desktop integration.
class appimage_integrator_c {
public:
    appimage_integrator_c();
    explicit appimage_integrator_c(const std::map<std::string, std::string> &o_environment);

    // Build a plan by reading the AppImage. Never writes to the filesystem.
    bool appimage_integrator_plan(const std::string &s_appimage_path,
              const integration_options_o &o_options,
              integration_plan_o &o_plan) const;

    // Execute a plan and write the manifest that makes it reversible.
    bool appimage_integrator_install(const integration_plan_o &o_plan, std::string &s_error) const;

    // Reverse an install. Optionally delete the AppImage itself.
    bool appimage_integrator_uninstall(const std::string &s_identifier,
                   bool b_remove_appimage,
                   std::string &s_error) const;

    std::vector<installed_appimage_o> appimage_integrator_list_installed() const;

    // The version an AppImage states, and where it was found: X-AppImage-Version,
    // then AppStream metadata, then the file name.  Empty when it states none.  This
    // does not look at the desktop at all, so it is safe to call for any file.
    std::string appimage_integrator_appimage_version(const std::string &s_appimage_path,
                                 std::string &s_source) const;

    // Inspect the real desktop and report everything that is inconsistent.
    std::vector<audit_finding_o> appimage_integrator_audit() const;

    // A human-readable report of what this AppImage is and what install would write.
    std::string appimage_integrator_describe(const std::string &s_appimage_path,
                         const integration_options_o &o_options) const;

    // A human-readable report of what an install did, or would do.
    std::string appimage_integrator_describe_plan(const integration_plan_o &o_plan) const;

    const std::vector<std::string> &appimage_integrator_application_directories() const {
        return o_application_directories_;
    }
    const std::string &appimage_integrator_state_directory() const { return s_state_directory_; }
    const std::string &appimage_integrator_icon_directory() const { return s_icon_directory_; }
    const std::string &appimage_integrator_mime_directory() const {
        return s_mime_packages_directory_;
    }
    const std::string &appimage_integrator_appstream_directory() const {
        return s_appstream_directory_;
    }

private:
    void appimage_integrator_build();

    std::map<std::string, std::string> o_environment_;
    std::vector<std::string> o_application_directories_;
    std::string s_data_home_;
    std::string s_applications_directory_;
    std::string s_icon_directory_;
    std::string s_mime_packages_directory_;
    std::string s_appstream_directory_;
    std::string s_state_directory_;
    std::string s_install_directory_;
    std::string s_tool_path_;
};

// Compute the stable identifier used to name the manifest and the icon.
std::string integration_identifier(const std::string &s_content_probe);

// Sanitize a string into a desktop-entry-safe token.
std::string integration_sanitize_token(const std::string &s_text);

}  // namespace gnome_appimage::integration
