#!/usr/bin/env python3
"""Writes the engine's plural rules and number formats for every language.

    python3 tools/make_language_data.py

Downloads Unicode's CLDR data (the version below) from the npm registry and writes
engine/src/loc/generated/LanguageData.inl, and the license that comes with the data. The file is
checked in, so building the engine needs neither this script nor a network. Run it again only to
move to a newer CLDR.
"""

import io
import json
import pathlib
import tarfile
import urllib.request

CLDR = "49.1.0"
ROOT = pathlib.Path(__file__).resolve().parent.parent
OUT_DIR = ROOT / "engine" / "src" / "loc" / "generated"


def package(name):
    """The files of an npm package, by path."""
    url = f"https://registry.npmjs.org/{name}/-/{name}-{CLDR}.tgz"
    with urllib.request.urlopen(url) as response:
        archive = tarfile.open(fileobj=io.BytesIO(response.read()))
    return {m.name.removeprefix("package/"): archive.extractfile(m).read()
            for m in archive.getmembers() if m.isfile()}


def literal(text):
    """A C++ string literal. Everything but plain ASCII is escaped, invisible marks included."""
    out = ""
    for byte in text.encode():
        plain = 0x20 <= byte < 0x7F and byte not in b'"\\'
        out += chr(byte) if plain else f"\\{byte:03o}"
    return f'"{out}"'


def parent(code):
    return code.rpartition("-")[0]


def without_repeats(rows):
    """Drops the rows that say the same as the one for the shorter code ("fr-BE", "fr")."""
    def inherited(code):
        code = parent(code)
        while code and code not in rows:
            code = parent(code)
        return rows.get(code)
    return {code: row for code, row in rows.items() if row != inherited(code)}


def plural_rules(core, kind):
    path = {"cardinal": "plurals", "ordinal": "ordinals"}[kind]
    data = json.loads(core[f"supplemental/{path}.json"])
    out = {}
    for code, rules in data["supplemental"][f"plurals-type-{kind}"].items():
        parts = []
        for name, rule in rules.items():
            condition = rule.split("@")[0].strip()
            if condition:
                parts.append(f"{name.removeprefix('pluralRule-count-')}: {condition}")
        out[code] = "; ".join(parts)
    return out


def number_formats(core, numbers):
    systems = json.loads(core["supplemental/numberingSystems.json"])["supplemental"]
    systems = systems["numberingSystems"]
    out = {}
    for path, data in numbers.items():
        if not path.endswith("/numbers.json"):
            continue
        code = path.split("/")[1]
        n = json.loads(data)["main"][code]["numbers"]
        system = n["defaultNumberingSystem"]
        if systems[system]["_type"] != "numeric":
            system = "latn"
        symbols = n[f"symbols-numberSystem-{system}"]
        pattern = n[f"decimalFormats-numberSystem-{system}"]["standard"].split(";")[0]
        groups = pattern.split(".")[0].split(",")
        first = len(groups[-1]) if len(groups) > 1 else 0
        rest = len(groups[-2]) if len(groups) > 2 else first
        percent = n[f"percentFormats-numberSystem-{system}"]["standard"].split(";")[0]
        digits = [i for i, c in enumerate(percent) if c in "#0,."]
        before, after = percent[: digits[0]], percent[digits[-1] + 1 :]
        sign = symbols["percentSign"]
        out[code] = (
            symbols["decimal"], symbols["group"], symbols["minusSign"],
            before.replace("%", sign), after.replace("%", sign),
            first, rest, int(n["minimumGroupingDigits"]), ord(systems[system]["_digits"][0]))
    return out


def right_to_left(core):
    scripts = json.loads(core["scriptMetadata.json"])["scriptMetadata"]
    likely = json.loads(core["supplemental/likelySubtags.json"])["supplemental"]["likelySubtags"]
    rtl = {s for s, about in scripts.items() if about["rtl"] == "YES"}
    codes = {code for code, full in likely.items()
             if "-" not in code and code != "und" and full.split("-")[1] in rtl}
    return sorted(rtl), sorted(codes)


def main():
    core = package("cldr-core")
    numbers = package("cldr-numbers-full")
    lines = [f"// Made by tools/make_language_data.py from Unicode CLDR {CLDR}. Do not edit.",
             "// Copyright (c) 1991-2026 Unicode, Inc. See UNICODE-LICENSE.txt beside this file.",
             "// clang-format off", ""]
    for kind in ("cardinal", "ordinal"):
        lines.append(f"constexpr PluralRow k{kind.capitalize()}Rules[] = {{")
        rows = without_repeats(plural_rules(core, kind))
        lines += [f"    {{{literal(c)}, {literal(r)}}}," for c, r in sorted(rows.items())]
        lines += ["};", ""]
    lines.append("constexpr NumberRow kNumberFormats[] = {")
    for code, row in sorted(without_repeats(number_formats(core, numbers)).items()):
        cells = ", ".join(literal(v) if isinstance(v, str) else
                          (hex(v) if i == 8 else str(v)) for i, v in enumerate(row))
        lines.append(f"    {{{literal(code)}, {cells}}},")
    lines += ["};", ""]
    scripts, codes = right_to_left(core)
    for name, values in (("Scripts", scripts), ("Languages", codes)):
        lines.append(f"constexpr std::string_view kRightToLeft{name}[] = {{")
        lines += ["    " + ", ".join(literal(v) for v in values[i : i + 10]) + ","
                  for i in range(0, len(values), 10)]
        lines += ["};", ""]
    lines.append("// clang-format on")
    OUT_DIR.mkdir(parents=True, exist_ok=True)
    (OUT_DIR / "LanguageData.inl").write_text("\n".join(lines) + "\n")
    (OUT_DIR / "UNICODE-LICENSE.txt").write_bytes(core["LICENSE"])


if __name__ == "__main__":
    main()
