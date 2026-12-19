#!/bin/sh
#
# Portable test: project-owned C++ methods use domain-first semantic names.
set -eu

. "$(dirname -- "$0")/lib/test_helpers.sh"

skip_unless_tool python3

DIRECTORY_REPOSITORY=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)

python3 - "$DIRECTORY_REPOSITORY" <<'PY'
from pathlib import Path
import re
import sys


def mask_cpp(text):
    masked = list(text)
    index = 0
    state = "code"
    while index < len(text):
        character = text[index]
        following = text[index + 1] if index + 1 < len(text) else ""
        if state == "code":
            if character == "/" and following == "/":
                state = "line"
                masked[index] = masked[index + 1] = " "
                index += 2
                continue
            if character == "/" and following == "*":
                state = "block"
                masked[index] = masked[index + 1] = " "
                index += 2
                continue
            if character == '"':
                state = "string"
                masked[index] = " "
            elif character == "'":
                state = "character"
                masked[index] = " "
        elif state == "line":
            if character == "\n":
                state = "code"
            else:
                masked[index] = " "
        elif state == "block":
            if character == "*" and following == "/":
                masked[index] = masked[index + 1] = " "
                state = "code"
                index += 2
                continue
            if character != "\n":
                masked[index] = " "
        else:
            if character == "\\":
                masked[index] = " "
                index += 1
            elif (state == "string" and character == '"') or (
                state == "character" and character == "'"
            ):
                state = "code"
                masked[index] = " "
            elif character != "\n":
                masked[index] = " "
        index += 1
    return "".join(masked)


CLASS_PATTERN = re.compile(
    r"\b(class|struct)\s+([A-Za-z_]\w*)\b"
    r"(?P<base>\s*:\s*(?:(?:public|protected|private)\s+"
    r"[A-Za-z_:]\w*(?:::\w+)*(?:\s*,\s*(?:public|protected|private)\s+"
    r"[A-Za-z_:]\w*(?:::\w+)*)*)?)?\s*\{"
)
IGNORED_STATEMENTS = {
    "catch",
    "for",
    "if",
    "return",
    "sizeof",
    "static_assert",
    "switch",
    "while",
}


def method_name_from_line(line):
    opening_paren = line.find("(")
    if opening_paren < 0:
        return None
    prefix = line[:opening_paren].rstrip()
    if (
        prefix.lstrip().startswith(":")
        or "=" in prefix
        or "friend " in prefix
        or "operator" in prefix
    ):
        return None
    method_match = re.search(r"([A-Za-z_]\w*)$", prefix)
    if not method_match:
        return None
    return method_match.group(1)


def domain_from_class(class_name):
    return re.sub(r"_[co]$", "", class_name)


def method_violations(source, file_name):
    masked = mask_cpp(source)
    lines = source.splitlines()
    masked_lines = masked.splitlines()
    violations = []

    for class_match in CLASS_PATTERN.finditer(masked):
        class_name = class_match.group(2)
        if class_name.endswith("_e"):
            continue

        base_match = (
            re.search(
                r":\s*(?:(?:public|protected|private)\s+)([A-Za-z_:]\w*(?:::\w+)*)",
                class_match.group("base"),
            )
            if class_match.group("base")
            else None
        )
        class_domain = domain_from_class(class_name)
        interface_domain = (
            domain_from_class(base_match.group(1).split("::")[-1])
            if base_match
            else None
        )
        depth = 1
        first_line = masked.count("\n", 0, class_match.end()) + 1

        for line_index in range(first_line, len(lines)):
            visible_line = masked_lines[line_index]
            if depth == 1:
                method_name = method_name_from_line(visible_line)
                if method_name:
                    declaration = visible_line
                    continuation_index = line_index + 1
                    while (
                        ";" not in declaration
                        and "{" not in declaration
                        and continuation_index < len(masked_lines)
                    ):
                        declaration += masked_lines[continuation_index]
                        continuation_index += 1
                    domain = (
                        interface_domain
                        if interface_domain and re.search(r"\boverride\b", declaration)
                        else class_domain
                    )
                    if (
                        method_name not in IGNORED_STATEMENTS
                        and method_name != class_name
                        and not method_name.startswith("operator")
                        and "friend " not in declaration
                        and not re.search(rf"\b{re.escape(class_name)}\s*\(", declaration)
                        and not re.fullmatch(
                            rf"{re.escape(domain)}_[a-z][a-z0-9]*(?:_[a-z][a-z0-9]*)*",
                            method_name,
                        )
                    ):
                        violations.append(
                            f"{file_name}:{line_index + 1}: "
                            f"{class_name}::{method_name} must use "
                            f"{domain}_<role>[_<purpose>...]"
                        )

            depth += visible_line.count("{") - visible_line.count("}")
            if depth == 0:
                break

    return violations


def verify_examples():
    good = """\
class geometry_c {
    void geometry_save();
    geometry_c();
    ~geometry_c();
    void operator=(const geometry_c &);
};
class payload_reader_c {
    virtual void payload_reader_open() = 0;
};
class iso9660_reader_c : public payload_reader_c {
    void iso9660_reader_superblock();
    void payload_reader_open(
        const std::string &path,
        std::string &error
    ) override;
};
"""
    bad = """\
class geometry_c {
    void save_geometry();
    void save();
    void unrelated_save();
    void geometry__save();
    void geometry_();
};
"""
    if method_violations(good, "good.cpp"):
        raise AssertionError("valid semantic-sort examples were rejected")
    if len(method_violations(bad, "bad.cpp")) != 5:
        raise AssertionError("operation-first and one-word examples were not rejected")


def main():
    verify_examples()
    repository = Path(sys.argv[1])
    violations = []
    for source_directory in (repository / "sources", repository / "tests"):
        for source_file in sorted(source_directory.rglob("*")):
            if source_file.suffix not in {".cpp", ".h"}:
                continue
            relative_name = source_file.relative_to(repository).as_posix()
            violations.extend(method_violations(source_file.read_text(), relative_name))

    if violations:
        print("\n".join(violations), file=sys.stderr)
        return 1
    print("C++ method naming: ok")
    return 0


sys.exit(main())
PY
