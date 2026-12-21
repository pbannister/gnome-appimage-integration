#include "json/json_reader.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <sstream>

namespace gnome_appimage::json {
namespace {

class parser_c {
public:
    parser_c(const std::string &s_text, std::string &s_error)
        : s_text_(s_text), s_error_(s_error) {}

    bool parser_parse(value_c &o_result) {
        parser_skip_space();
        if (!parser_parse_value(o_result)) {
            return false;
        }
        parser_skip_space();
        if (i_index_ != s_text_.size()) {
            return parser_fail("unexpected trailing text");
        }
        return true;
    }

private:
    bool parser_fail(const std::string &s_message) {
        std::ostringstream o_error;
        o_error << s_message << " at offset " << i_index_;
        s_error_ = o_error.str();
        return false;
    }

    bool parser_at_end() const { return i_index_ >= s_text_.size(); }

    char parser_peek() const { return parser_at_end() ? '\0' : s_text_[i_index_]; }

    void parser_skip_space() {
        while (!parser_at_end()) {
            const char c_character = s_text_[i_index_];
            if (' ' != c_character && '\t' != c_character && '\n' != c_character
                && '\r' != c_character) {
                break;
            }
            i_index_++;
        }
    }

    bool parser_consume(const char *s_literal) {
        const std::string s_expected(s_literal);
        if (0 != s_text_.compare(i_index_, s_expected.size(), s_expected)) {
            return parser_fail("expected " + s_expected);
        }
        i_index_ += s_expected.size();
        return true;
    }

    bool parser_parse_value(value_c &o_result) {
        if (parser_at_end()) {
            return parser_fail("unexpected end of input");
        }
        switch (parser_peek()) {
            case '{': {
                if (MAX_NESTING_DEPTH <= i_depth_) {
                    return parser_fail("nesting is too deep");
                }
                i_depth_++;
                const bool b_ok = parser_parse_object(o_result);
                i_depth_--;
                return b_ok;
            }
            case '[': {
                if (MAX_NESTING_DEPTH <= i_depth_) {
                    return parser_fail("nesting is too deep");
                }
                i_depth_++;
                const bool b_ok = parser_parse_array(o_result);
                i_depth_--;
                return b_ok;
            }
            case '"': {
                std::string s_text;
                if (!parser_parse_string(s_text)) {
                    return false;
                }
                o_result = value_c::value_make_string(s_text);
                return true;
            }
            case 't':
                if (!parser_consume("true")) {
                    return false;
                }
                o_result = value_c::value_make_boolean(true);
                return true;
            case 'f':
                if (!parser_consume("false")) {
                    return false;
                }
                o_result = value_c::value_make_boolean(false);
                return true;
            case 'n':
                if (!parser_consume("null")) {
                    return false;
                }
                o_result = value_c::value_make_null();
                return true;
            default:
                return parser_parse_number(o_result);
        }
    }

    bool parser_parse_object(value_c &o_result) {
        i_index_++;  // '{'
        value_c o_object = value_c::value_make_object();
        parser_skip_space();
        if ('}' == parser_peek()) {
            i_index_++;
            o_result = o_object;
            return true;
        }
        while (true) {
            parser_skip_space();
            std::string s_key;
            if (!parser_parse_string(s_key)) {
                return false;
            }
            parser_skip_space();
            if (':' != parser_peek()) {
                return parser_fail("expected :");
            }
            i_index_++;
            parser_skip_space();
            value_c o_value;
            if (!parser_parse_value(o_value)) {
                return false;
            }
            o_object.value_set(s_key, o_value);
            parser_skip_space();
            if (',' == parser_peek()) {
                i_index_++;
                continue;
            }
            if ('}' == parser_peek()) {
                i_index_++;
                o_result = o_object;
                return true;
            }
            return parser_fail("expected , or }");
        }
    }

    bool parser_parse_array(value_c &o_result) {
        i_index_++;  // '['
        value_c o_array = value_c::value_make_array();
        parser_skip_space();
        if (']' == parser_peek()) {
            i_index_++;
            o_result = o_array;
            return true;
        }
        while (true) {
            parser_skip_space();
            value_c o_value;
            if (!parser_parse_value(o_value)) {
                return false;
            }
            o_array.value_append(o_value);
            parser_skip_space();
            if (',' == parser_peek()) {
                i_index_++;
                continue;
            }
            if (']' == parser_peek()) {
                i_index_++;
                o_result = o_array;
                return true;
            }
            return parser_fail("expected , or ]");
        }
    }

    bool parser_parse_hex4(unsigned int &u_value) {
        if (i_index_ + 4 > s_text_.size()) {
            return parser_fail("truncated \\u escape");
        }
        u_value = 0;
        for (int i_digit = 0; i_digit < 4; i_digit++) {
            const char c_character = s_text_[i_index_++];
            u_value <<= 4;
            if ('0' <= c_character && '9' >= c_character) {
                u_value |= static_cast<unsigned int>(c_character - '0');
            } else if ('a' <= c_character && 'f' >= c_character) {
                u_value |= static_cast<unsigned int>(c_character - 'a' + 10);
            } else if ('A' <= c_character && 'F' >= c_character) {
                u_value |= static_cast<unsigned int>(c_character - 'A' + 10);
            } else {
                return parser_fail("invalid hexadecimal digit");
            }
        }
        return true;
    }

    static void parser_append_utf8(std::string &s_text, unsigned int u_code_point) {
        if (0x80 > u_code_point) {
            s_text += static_cast<char>(u_code_point);
        } else if (0x800 > u_code_point) {
            s_text += static_cast<char>(0xc0 | (u_code_point >> 6));
            s_text += static_cast<char>(0x80 | (u_code_point & 0x3f));
        } else if (0x10000 > u_code_point) {
            s_text += static_cast<char>(0xe0 | (u_code_point >> 12));
            s_text += static_cast<char>(0x80 | ((u_code_point >> 6) & 0x3f));
            s_text += static_cast<char>(0x80 | (u_code_point & 0x3f));
        } else {
            s_text += static_cast<char>(0xf0 | (u_code_point >> 18));
            s_text += static_cast<char>(0x80 | ((u_code_point >> 12) & 0x3f));
            s_text += static_cast<char>(0x80 | ((u_code_point >> 6) & 0x3f));
            s_text += static_cast<char>(0x80 | (u_code_point & 0x3f));
        }
    }

    bool parser_parse_string(std::string &s_result) {
        if ('"' != parser_peek()) {
            return parser_fail("expected a string");
        }
        i_index_++;
        s_result.clear();
        while (true) {
            if (parser_at_end()) {
                return parser_fail("unterminated string");
            }
            const char c_character = s_text_[i_index_++];
            if ('"' == c_character) {
                return true;
            }
            if ('\\' != c_character) {
                if (static_cast<unsigned char>(c_character) < 0x20) {
                    return parser_fail("unescaped control character in string");
                }
                s_result += c_character;
                continue;
            }
            if (parser_at_end()) {
                return parser_fail("unterminated escape");
            }
            const char c_escape = s_text_[i_index_++];
            switch (c_escape) {
                case '"':
                    s_result += '"';
                    break;
                case '\\':
                    s_result += '\\';
                    break;
                case '/':
                    s_result += '/';
                    break;
                case 'b':
                    s_result += '\b';
                    break;
                case 'f':
                    s_result += '\f';
                    break;
                case 'n':
                    s_result += '\n';
                    break;
                case 'r':
                    s_result += '\r';
                    break;
                case 't':
                    s_result += '\t';
                    break;
                case 'u': {
                    unsigned int u_code_point = 0;
                    if (!parser_parse_hex4(u_code_point)) {
                        return false;
                    }
                    if (0xd800 <= u_code_point && u_code_point <= 0xdbff) {
                        if (parser_at_end() || '\\' != parser_peek()) {
                            return parser_fail("unpaired high surrogate");
                        }
                        i_index_++;
                        if (parser_at_end() || 'u' != parser_peek()) {
                            return parser_fail("high surrogate not followed by a \\u escape");
                        }
                        i_index_++;
                        unsigned int u_low = 0;
                        if (!parser_parse_hex4(u_low)) {
                            return false;
                        }
                        if (0xdc00 > u_low || 0xdfff < u_low) {
                            return parser_fail("invalid low surrogate");
                        }
                        u_code_point = 0x10000 + ((u_code_point - 0xd800) << 10)
                                       + (u_low - 0xdc00);
                    } else if (0xdc00 <= u_code_point && u_code_point <= 0xdfff) {
                        return parser_fail("unpaired low surrogate");
                    }
                    parser_append_utf8(s_result, u_code_point);
                    break;
                }
                default:
                    return parser_fail("unknown escape");
            }
        }
    }

    bool parser_parse_number(value_c &o_result) {
        const std::size_t i_begin = i_index_;
        if ('-' == parser_peek()) {
            i_index_++;
        }
        if (parser_at_end()) {
            return parser_fail("expected a digit");
        }
        if ('0' == parser_peek()) {
            i_index_++;
            if (!parser_at_end() && '0' <= parser_peek() && '9' >= parser_peek()) {
                return parser_fail("leading zero in number");
            }
        } else if ('1' <= parser_peek() && '9' >= parser_peek()) {
            while (!parser_at_end() && '0' <= parser_peek() && '9' >= parser_peek()) {
                i_index_++;
            }
        } else {
            return parser_fail("expected a digit");
        }
        if ('.' == parser_peek()) {
            i_index_++;
            if (parser_at_end() || '0' > parser_peek() || '9' < parser_peek()) {
                return parser_fail("expected a digit after the decimal point");
            }
            while (!parser_at_end() && '0' <= parser_peek() && '9' >= parser_peek()) {
                i_index_++;
            }
        }
        if ('e' == parser_peek() || 'E' == parser_peek()) {
            i_index_++;
            if ('+' == parser_peek() || '-' == parser_peek()) {
                i_index_++;
            }
            if (parser_at_end() || '0' > parser_peek() || '9' < parser_peek()) {
                return parser_fail("expected a digit in the exponent");
            }
            while (!parser_at_end() && '0' <= parser_peek() && '9' >= parser_peek()) {
                i_index_++;
            }
        }
        const std::string s_number = s_text_.substr(i_begin, i_index_ - i_begin);
        const double d_value = std::strtod(s_number.c_str(), nullptr);
        if (!std::isfinite(d_value)) {
            return parser_fail("number is out of range");
        }
        o_result = value_c::value_make_number(d_value);
        return true;
    }

    static constexpr std::size_t MAX_NESTING_DEPTH = 128;
    const std::string &s_text_;
    std::string &s_error_;
    std::size_t i_index_ = 0;
    std::size_t i_depth_ = 0;
};

std::string number_text(double d_value) {
    if (!std::isfinite(d_value)) {
        return "null";
    }
    if (std::floor(d_value) == d_value && std::abs(d_value) < 1e15) {
        std::ostringstream o_text;
        o_text << static_cast<long long>(d_value);
        return o_text.str();
    }
    std::ostringstream o_text;
    o_text << d_value;
    return o_text.str();
}

void write_indent(std::ostringstream &o_out, int i_depth) {
    for (int i_index = 0; i_index < i_depth; i_index++) {
        o_out << "  ";
    }
}

void write_quoted_string(std::ostringstream &o_out, const std::string &s_text) {
    o_out << '"';
    for (const char c_character : s_text) {
        switch (c_character) {
            case '"':
                o_out << "\\\"";
                break;
            case '\\':
                o_out << "\\\\";
                break;
            case '\b':
                o_out << "\\b";
                break;
            case '\f':
                o_out << "\\f";
                break;
            case '\n':
                o_out << "\\n";
                break;
            case '\r':
                o_out << "\\r";
                break;
            case '\t':
                o_out << "\\t";
                break;
            default:
                if (static_cast<unsigned char>(c_character) < 0x20) {
                    char a_buffer[8];
                    std::snprintf(a_buffer, sizeof(a_buffer), "\\u%04x",
                                  static_cast<unsigned int>(
                                      static_cast<unsigned char>(c_character)));
                    o_out << a_buffer;
                } else {
                    o_out << c_character;
                }
                break;
        }
    }
    o_out << '"';
}

void write_value(std::ostringstream &o_out, const value_c &o_value, int i_depth,
                 bool b_sort_members) {
    switch (o_value.value_kind()) {
        case value_c::kind_e::null_value:
            o_out << "null";
            return;
        case value_c::kind_e::boolean:
            o_out << (o_value.value_as_boolean() ? "true" : "false");
            return;
        case value_c::kind_e::number:
            o_out << number_text(o_value.value_as_number());
            return;
        case value_c::kind_e::string:
            write_quoted_string(o_out, o_value.value_as_string());
            return;
        case value_c::kind_e::array: {
            const std::vector<value_c> &o_items = o_value.value_items();
            if (o_items.empty()) {
                o_out << "[]";
                return;
            }
            o_out << "[\n";
            for (std::size_t i_index = 0; i_index < o_items.size(); i_index++) {
                write_indent(o_out, i_depth + 1);
                write_value(o_out, o_items[i_index], i_depth + 1, b_sort_members);
                if (i_index + 1 < o_items.size()) {
                    o_out << ',';
                }
                o_out << '\n';
            }
            write_indent(o_out, i_depth);
            o_out << ']';
            return;
        }
        case value_c::kind_e::object: {
            std::vector<std::pair<std::string, const value_c *>> o_members;
            for (const std::pair<std::string, value_c> &o_member : o_value.value_members()) {
                o_members.emplace_back(o_member.first, &o_member.second);
            }
            if (b_sort_members) {
                // Members are sorted on the way out, so the file is stable however it
                // was built up.
                std::sort(o_members.begin(), o_members.end(),
                          [](const std::pair<std::string, const value_c *> &o_left,
                             const std::pair<std::string, const value_c *> &o_right) {
                              return o_left.first < o_right.first;
                          });
            }
            if (o_members.empty()) {
                o_out << "{}";
                return;
            }
            o_out << "{\n";
            for (std::size_t i_index = 0; i_index < o_members.size(); i_index++) {
                write_indent(o_out, i_depth + 1);
                write_quoted_string(o_out, o_members[i_index].first);
                o_out << ": ";
                write_value(o_out, *o_members[i_index].second, i_depth + 1, b_sort_members);
                if (i_index + 1 < o_members.size()) {
                    o_out << ',';
                }
                o_out << '\n';
            }
            write_indent(o_out, i_depth);
            o_out << '}';
            return;
        }
    }
}

const std::string s_no_string;
const std::vector<value_c> o_no_items;

}  // namespace

value_c value_c::value_parse(const std::string &s_text, std::string &s_error) {
    value_c o_result;
    parser_c o_parser(s_text, s_error);
    if (!o_parser.parser_parse(o_result)) {
        return value_c();
    }
    return o_result;
}

value_c value_c::value_make_null() {
    return value_c();
}

value_c value_c::value_make_boolean(bool b_value) {
    value_c o_value;
    o_value.e_kind_ = kind_e::boolean;
    o_value.b_boolean_ = b_value;
    return o_value;
}

value_c value_c::value_make_number(double d_value) {
    value_c o_value;
    o_value.e_kind_ = kind_e::number;
    o_value.d_number_ = d_value;
    return o_value;
}

value_c value_c::value_make_string(const std::string &s_text) {
    value_c o_value;
    o_value.e_kind_ = kind_e::string;
    o_value.s_string_ = s_text;
    return o_value;
}

value_c value_c::value_make_array() {
    value_c o_value;
    o_value.e_kind_ = kind_e::array;
    return o_value;
}

value_c value_c::value_make_object() {
    value_c o_value;
    o_value.e_kind_ = kind_e::object;
    return o_value;
}

value_c::kind_e value_c::value_kind() const {
    return e_kind_;
}

bool value_c::value_is_null() const {
    return kind_e::null_value == e_kind_;
}

bool value_c::value_is_boolean() const {
    return kind_e::boolean == e_kind_;
}

bool value_c::value_is_number() const {
    return kind_e::number == e_kind_;
}

bool value_c::value_is_string() const {
    return kind_e::string == e_kind_;
}

bool value_c::value_is_array() const {
    return kind_e::array == e_kind_;
}

bool value_c::value_is_object() const {
    return kind_e::object == e_kind_;
}

bool value_c::value_as_boolean(bool b_fallback) const {
    return kind_e::boolean == e_kind_ ? b_boolean_ : b_fallback;
}

double value_c::value_as_number(double d_fallback) const {
    return kind_e::number == e_kind_ ? d_number_ : d_fallback;
}

const std::string &value_c::value_as_string() const {
    return kind_e::string == e_kind_ ? s_string_ : s_no_string;
}

const std::vector<value_c> &value_c::value_items() const {
    return kind_e::array == e_kind_ ? o_items_ : o_no_items;
}

const value_c *value_c::value_member(const std::string &s_key) const {
    if (kind_e::object != e_kind_) {
        return nullptr;
    }
    for (const std::pair<std::string, value_c> &o_member : o_members_) {
        if (o_member.first == s_key) {
            return &o_member.second;
        }
    }
    return nullptr;
}

const std::vector<std::pair<std::string, value_c>> &value_c::value_members() const {
    return o_members_;
}

void value_c::value_set(const std::string &s_key, value_c o_value) {
    if (kind_e::object != e_kind_) {
        return;
    }
    for (std::pair<std::string, value_c> &o_member : o_members_) {
        if (o_member.first == s_key) {
            o_member.second = std::move(o_value);
            return;
        }
    }
    o_members_.emplace_back(s_key, std::move(o_value));
}

void value_c::value_append(value_c o_value) {
    if (kind_e::array == e_kind_) {
        o_items_.push_back(std::move(o_value));
    }
}

std::string value_c::value_string_or(const std::string &s_key,
                               const std::string &s_fallback) const {
    const value_c *p_member = value_member(s_key);
    if (nullptr == p_member || !p_member->value_is_string()) {
        return s_fallback;
    }
    return p_member->value_as_string();
}

bool value_c::value_boolean_or(const std::string &s_key, bool b_fallback) const {
    const value_c *p_member = value_member(s_key);
    if (nullptr == p_member || !p_member->value_is_boolean()) {
        return b_fallback;
    }
    return p_member->value_as_boolean();
}

double value_c::value_number_or(const std::string &s_key, double d_fallback) const {
    const value_c *p_member = value_member(s_key);
    if (nullptr == p_member || !p_member->value_is_number()) {
        return d_fallback;
    }
    return p_member->value_as_number();
}

std::vector<value_c> value_c::value_array_or_empty(const std::string &s_key) const {
    const value_c *p_member = value_member(s_key);
    if (nullptr == p_member || !p_member->value_is_array()) {
        return {};
    }
    return p_member->value_items();
}

std::string value_c::value_to_text() const {
    std::ostringstream o_out;
    write_value(o_out, *this, 0, true);
    o_out << '\n';
    return o_out.str();
}

std::string value_c::value_to_readable_text() const {
    std::ostringstream o_out;
    write_value(o_out, *this, 0, false);
    o_out << '\n';
    return o_out.str();
}

}  // namespace gnome_appimage::json
