#pragma once

#include <string>
#include <vector>

namespace gnome_appimage::appimage {
class payload_reader_c;
}

namespace gnome_appimage::integration {

// One advisory finding about the AppDir shape of an AppImage payload.  The
// findings are warnings: a readable AppImage is still inspected, planned, and
// audited when a top-level item is missing or malformed.
struct appdir_conformance_finding_o {
    std::string item;    // the top-level item, for example "/AppRun"
    std::string problem; // what is wrong with it, for example "is missing"
};

// Render a finding as one sentence without a trailing newline.
std::string appdir_conformance_finding_sentence(const appdir_conformance_finding_o &o_finding);

// Read the pixel dimensions out of a PNG header: the eight-byte signature and
// an IHDR chunk.  Returns false when the data is not a PNG or carries no
// readable dimensions.  The integrator uses it to place an installed icon in
// its hicolor size directory, and the conformance check to read /.DirIcon.
bool read_png_size(const std::string &s_data, int &o_width, int &o_height);

// Check the AppDir top-level items of an open payload reader.  Returns false
// only when the payload root itself cannot be listed; missing or malformed
// items are recorded in o_findings and still return true.
bool appdir_conformance_check(appimage::payload_reader_c &o_reader,
                              std::vector<appdir_conformance_finding_o> &o_findings,
                              std::string &s_error);

}  // namespace gnome_appimage::integration
