#ifndef GNOME_APPIMAGE_JSON_READER_H
#define GNOME_APPIMAGE_JSON_READER_H

#include <string>
#include <utility>
#include <vector>

namespace gnome_appimage::json {

// A minimal JSON value: enough to read what this project writes, and to keep the
// activator's geometry file while editing one entry of it.  It is a value, not a
// general-purpose library; malformed input is reported through an error string.
//
// Member order is preserved, so writing back a document that was read keeps the
// members this code does not understand exactly where they were.
class value_c {
public:
    enum class kind_e { null_value, boolean, number, string, array, object };

    // Parse one document.  On failure the returned value is null and s_error says
    // why and where.
    static value_c value_parse(const std::string &s_text, std::string &s_error);

    static value_c value_make_null();
    static value_c value_make_boolean(bool b_value);
    static value_c value_make_number(double d_value);
    static value_c value_make_string(const std::string &s_text);
    static value_c value_make_array();
    static value_c value_make_object();

    kind_e value_kind() const;
    bool value_is_null() const;
    bool value_is_boolean() const;
    bool value_is_number() const;
    bool value_is_string() const;
    bool value_is_array() const;
    bool value_is_object() const;

    // Accessors for a value of the matching kind, otherwise a safe default.
    bool value_as_boolean(bool b_fallback = false) const;
    double value_as_number(double d_fallback = 0.0) const;
    const std::string &value_as_string() const;
    const std::vector<value_c> &value_items() const;

    // Members of an object, or nullptr when this value is not an object.
    const value_c *value_member(const std::string &s_key) const;
    const std::vector<std::pair<std::string, value_c>> &value_members() const;
    void value_set(const std::string &s_key, value_c o_value);
    void value_append(value_c o_value);

    // Convenience readers for a member of an object.
    std::string value_string_or(const std::string &s_key,
                          const std::string &s_fallback = std::string()) const;
    bool value_boolean_or(const std::string &s_key, bool b_fallback) const;
    double value_number_or(const std::string &s_key, double d_fallback = 0.0) const;
    std::vector<value_c> value_array_or_empty(const std::string &s_key) const;

    // Serialise with two-space indentation and sorted keys, the format the
    // activator has always written.
    std::string value_to_text() const;

    // Serialise with two-space indentation, preserving member order, for showing
    // a document to a person without reshuffling its fields.
    std::string value_to_readable_text() const;

private:
    kind_e e_kind_ = kind_e::null_value;
    bool b_boolean_ = false;
    double d_number_ = 0.0;
    std::string s_string_;
    std::vector<value_c> o_items_;
    std::vector<std::pair<std::string, value_c>> o_members_;
};

}  // namespace gnome_appimage::json

#endif
