#include "integration/appdir_conformance.h"

#include "appimage/payload_reader.h"
#include "appimage/squashfs_reader.h"
#include "desktop/desktop_entry_reader.h"

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <sys/stat.h>

namespace gnome_appimage::integration {

namespace {

using gnome_appimage::appimage::squashfs_entry_o;
using gnome_appimage::appimage::squashfs_node_type_e;
using gnome_appimage::appimage::squashfs_node_type_name;
using gnome_appimage::appimage::squashfs_stat_o;
using gnome_appimage::desktop::desktop_entry_diagnostic_o;
using gnome_appimage::desktop::desktop_entry_file_o;
using gnome_appimage::desktop::desktop_entry_reader_c;
using gnome_appimage::desktop::desktop_entry_severity_e;
using gnome_appimage::desktop::desktop_entry_validate;

bool text_ends_with(const std::string &s_text, const std::string &s_suffix) {
    return s_text.size() >= s_suffix.size()
           && 0 == s_text.compare(s_text.size() - s_suffix.size(), s_suffix.size(), s_suffix);
}

const squashfs_entry_o *find_root_entry(const std::vector<squashfs_entry_o> &o_entries,
                                        const std::string &s_name) {
    for (const squashfs_entry_o &o_entry : o_entries) {
        if (o_entry.name == s_name) {
            return &o_entry;
        }
    }
    return nullptr;
}

void append_desktop_findings(const std::string &s_path,
                             const std::vector<desktop_entry_diagnostic_o> &o_diagnostics,
                             std::vector<appdir_conformance_finding_o> &o_findings) {
    for (const desktop_entry_diagnostic_o &o_diagnostic : o_diagnostics) {
        if (desktop_entry_severity_e::error != o_diagnostic.severity) {
            continue;
        }
        std::string s_problem = "has a malformed desktop entry";
        if (0 < o_diagnostic.line_number) {
            s_problem += " at line " + std::to_string(o_diagnostic.line_number);
        }
        s_problem += ": " + o_diagnostic.message;
        o_findings.push_back({s_path, s_problem});
    }
}

void check_apprun(appimage::payload_reader_c &o_reader,
                  const std::vector<squashfs_entry_o> &o_root_entries,
                  std::vector<appdir_conformance_finding_o> &o_findings) {
    const squashfs_entry_o *p_apprun = find_root_entry(o_root_entries, "AppRun");
    if (nullptr == p_apprun) {
        o_findings.push_back({"/AppRun", "is missing"});
        return;
    }
    if (squashfs_node_type_e::regular_file != p_apprun->type
        && squashfs_node_type_e::symlink != p_apprun->type) {
        o_findings.push_back({"/AppRun", std::string("is not a regular file (found ")
                                              + squashfs_node_type_name(p_apprun->type) + ")"});
        return;
    }
    if (squashfs_node_type_e::regular_file != p_apprun->type) {
        return;
    }
    squashfs_stat_o o_stat;
    std::string s_error;
    if (!o_reader.payload_reader_stat("/AppRun", o_stat, s_error)) {
        o_findings.push_back({"/AppRun", "cannot be inspected: " + s_error});
        return;
    }
    const std::uint16_t u_execute_bits =
        static_cast<std::uint16_t>(S_IXUSR | S_IXGRP | S_IXOTH);
    if (0 != o_stat.mode && 0 == (o_stat.mode & u_execute_bits)) {
        o_findings.push_back({"/AppRun", "is not executable"});
    }
}

void check_root_desktop_entries(appimage::payload_reader_c &o_reader,
                                const std::vector<squashfs_entry_o> &o_root_entries,
                                std::vector<appdir_conformance_finding_o> &o_findings) {
    std::vector<const squashfs_entry_o *> o_desktop_entries;
    for (const squashfs_entry_o &o_entry : o_root_entries) {
        if (text_ends_with(o_entry.name, ".desktop")) {
            o_desktop_entries.push_back(&o_entry);
        }
    }
    if (o_desktop_entries.empty()) {
        o_findings.push_back({"root desktop entry", "is missing"});
        return;
    }
    if (1 < o_desktop_entries.size()) {
        std::vector<std::string> o_names;
        for (const squashfs_entry_o *p_entry : o_desktop_entries) {
            o_names.push_back(p_entry->name);
        }
        std::sort(o_names.begin(), o_names.end());
        std::string s_names;
        for (const std::string &s_name : o_names) {
            s_names += s_names.empty() ? s_name : ", " + s_name;
        }
        o_findings.push_back({"root desktop entry",
                              "is ambiguous: several entries exist: " + s_names});
    }
    for (const squashfs_entry_o *p_entry : o_desktop_entries) {
        const std::string &s_path = p_entry->path;
        if (squashfs_node_type_e::regular_file != p_entry->type
            && squashfs_node_type_e::symlink != p_entry->type) {
            o_findings.push_back(
                {s_path, std::string("is not a regular file (found ")
                             + squashfs_node_type_name(p_entry->type) + ")"});
            continue;
        }
        std::string s_data;
        std::string s_error;
        if (!o_reader.payload_reader_read_file(s_path, s_data, s_error)) {
            o_findings.push_back({s_path, "cannot be read: " + s_error});
            continue;
        }
        desktop_entry_file_o o_entry_file;
        std::vector<desktop_entry_diagnostic_o> o_diagnostics;
        if (!desktop_entry_reader_c::desktop_entry_reader_parse_text(
                s_data, o_entry_file, o_diagnostics)) {
            append_desktop_findings(s_path, o_diagnostics, o_findings);
            continue;
        }
        const std::vector<desktop_entry_diagnostic_o> o_validation =
            desktop_entry_validate(o_entry_file);
        append_desktop_findings(s_path, o_validation, o_findings);
    }
}

void check_diricon(appimage::payload_reader_c &o_reader,
                   const std::vector<squashfs_entry_o> &o_root_entries,
                   std::vector<appdir_conformance_finding_o> &o_findings) {
    const squashfs_entry_o *p_diricon = find_root_entry(o_root_entries, ".DirIcon");
    if (nullptr == p_diricon) {
        o_findings.push_back({"/.DirIcon", "is missing"});
        return;
    }
    if (squashfs_node_type_e::regular_file != p_diricon->type
        && squashfs_node_type_e::symlink != p_diricon->type) {
        o_findings.push_back(
            {"/.DirIcon", std::string("is not a regular file (found ")
                              + squashfs_node_type_name(p_diricon->type) + ")"});
        return;
    }
    std::string s_data;
    std::string s_error;
    if (!o_reader.payload_reader_read_file("/.DirIcon", s_data, s_error)) {
        o_findings.push_back({"/.DirIcon", "cannot be read: " + s_error});
        return;
    }
    // The AppDir specification calls for a 256x256 PNG.  Both findings are
    // advisory: a payload with another image is reported, not refused.
    int i_width = 0;
    int i_height = 0;
    if (!read_png_size(s_data, i_width, i_height)) {
        o_findings.push_back(
            {"/.DirIcon", "is not a PNG (the AppDir specification calls for a 256x256 PNG)"});
        return;
    }
    if (256 != i_width || 256 != i_height) {
        o_findings.push_back({"/.DirIcon",
                              "is " + std::to_string(i_width) + "x" + std::to_string(i_height)
                                  + " (the AppDir specification suggests 256x256)"});
    }
}

}  // namespace

bool read_png_size(const std::string &s_data, int &o_width, int &o_height) {
    if (24 > s_data.size()) {
        return false;
    }
    const unsigned char u_signature[8] = {0x89, 'P', 'N', 'G', 0x0d, 0x0a, 0x1a, 0x0a};
    for (std::size_t i_index = 0; i_index < 8; i_index++) {
        if (static_cast<unsigned char>(s_data[i_index]) != u_signature[i_index]) {
            return false;
        }
    }
    if (0 != std::memcmp(s_data.data() + 12, "IHDR", 4)) {
        return false;
    }
    const auto read_be32 = [&s_data](std::size_t i_offset) {
        return (static_cast<std::uint32_t>(static_cast<unsigned char>(s_data[i_offset])) << 24)
               | (static_cast<std::uint32_t>(static_cast<unsigned char>(s_data[i_offset + 1])) << 16)
               | (static_cast<std::uint32_t>(static_cast<unsigned char>(s_data[i_offset + 2])) << 8)
               | static_cast<std::uint32_t>(static_cast<unsigned char>(s_data[i_offset + 3]));
    };
    o_width = static_cast<int>(read_be32(16));
    o_height = static_cast<int>(read_be32(20));
    return 0 < o_width && 0 < o_height;
}

std::string appdir_conformance_finding_sentence(const appdir_conformance_finding_o &o_finding) {
    return o_finding.item + " " + o_finding.problem;
}

bool appdir_conformance_check(appimage::payload_reader_c &o_reader,
                              std::vector<appdir_conformance_finding_o> &o_findings,
                              std::string &s_error) {
    o_findings.clear();
    s_error.clear();
    std::vector<squashfs_entry_o> o_root_entries;
    if (!o_reader.payload_reader_list_root(o_root_entries, s_error)) {
        return false;
    }
    check_apprun(o_reader, o_root_entries, o_findings);
    check_root_desktop_entries(o_reader, o_root_entries, o_findings);
    check_diricon(o_reader, o_root_entries, o_findings);
    return true;
}

}  // namespace gnome_appimage::integration
