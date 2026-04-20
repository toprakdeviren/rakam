#!/usr/bin/env python3
"""
gen_metadata.py — libphonenumber XML -> C header

Reads libphonenumber/resources/PhoneNumberMetadata.xml and emits
generated/metadata.h + metadata.c with static tables.

V1 output (per territory):
  - country_code (1..3 digit int)
  - region (ISO alpha-2, or "001" for non-geo)
  - national_prefix (single char or empty)
  - international_prefix (verbatim string, may be alt-separated)
  - min/max national length (union of possibleLengths across types)

Also emits a flat 1000-entry country-code -> region-index table
(indexed by the integer country code). -1 = unknown.

Regex handling: deferred. V1 uses possibleLengths only. leadingDigits
and nationalNumberPattern compilation lands in V2.
"""
from __future__ import annotations

import argparse
import re
import sys
import xml.etree.ElementTree as ET
from dataclasses import dataclass, field
from pathlib import Path


# ── model ──────────────────────────────────────────────────────────────────

@dataclass
class NumberFormat:
    # group shape: (min, max) width per capture group
    group_shape: list[tuple[int, int]] = field(default_factory=list)
    # expanded leading-digit prefixes; '.' is a wildcard (from \d)
    leading_prefixes: list[str] = field(default_factory=list)
    format: str = ""                    # raw "$1 $2 $3" style
    intl_format: str = ""               # explicit override, "NA", or "" meaning inherit
    np_rule: str = ""                   # nationalPrefixFormattingRule


@dataclass
class ValidateRule:
    prefix: str  # '.' = wildcard
    min_len: int
    max_len: int
    type_name: str  # "generalDesc", "fixedLine", ...


@dataclass
class ShortRule:
    prefix: str
    min_len: int
    max_len: int
    is_emergency: bool


@dataclass
class Region:
    region_id: str
    country_code: int
    main_for_code: bool = False
    national_prefix: str = ""
    intl_prefix: str = ""
    national_prefix_for_parsing: str = ""
    national_prefix_transform_rule: str = ""
    preferred_intl_prefix: str = ""
    leading_digits: str = ""  # raw regex from XML (small subset)
    min_len: int = 255
    max_len: int = 0
    examples: dict[str, str] = field(default_factory=dict)  # type -> digits
    formats: list[NumberFormat] = field(default_factory=list)
    validate_rules: list[ValidateRule] = field(default_factory=list)
    short_rules: list[ShortRule] = field(default_factory=list)

    def record_length(self, spec: str) -> None:
        # possibleLengths national="7,10" | "5,[8-10]" | "8"
        for part in spec.split(","):
            part = part.strip()
            if not part:
                continue
            if part.startswith("[") and part.endswith("]"):
                part = part[1:-1]
            if "-" in part:
                lo, hi = part.split("-", 1)
                lo_i, hi_i = int(lo), int(hi)
            else:
                lo_i = hi_i = int(part)
            if lo_i < self.min_len:
                self.min_len = lo_i
            if hi_i > self.max_len:
                self.max_len = hi_i


# ── parser ─────────────────────────────────────────────────────────────────

LENGTH_TYPES = (
    "fixedLine", "mobile", "pager", "tollFree", "premiumRate",
    "sharedCost", "personalNumber", "voip", "uan", "voicemail",
)


def parse_short_numbers_xml(path: Path, regions: list[Region]) -> int:
    """
    Load ShortNumberMetadata.xml and attach short-code + emergency rules
    to each region. Rules are compiled via the same regex expander used
    for nationalNumberPattern. Returns the number of rules attached.
    """
    if not path.exists():
        return 0
    tree = ET.parse(path)
    root = tree.getroot()
    by_id = {r.region_id: r for r in regions}
    total = 0

    for territory in root.iter("territory"):
        rid = territory.attrib.get("id", "")
        reg = by_id.get(rid)
        if reg is None:
            continue

        emerg_prefixes: set[tuple[str, int, int]] = set()
        em = territory.find("emergency/nationalNumberPattern")
        if em is not None and em.text:
            pat = "".join(em.text.split())
            try:
                for (prefix, mn, mx) in expand_pattern_to_rules(pat):
                    emerg_prefixes.add((prefix, mn, mx))
            except ValueError as exc:
                print(f"[warn] {rid} emergency pattern: {exc}", file=sys.stderr)

        sc = territory.find("shortCode/nationalNumberPattern")
        if sc is not None and sc.text:
            pat = "".join(sc.text.split())
            try:
                for (prefix, mn, mx) in expand_pattern_to_rules(pat):
                    is_em = (prefix, mn, mx) in emerg_prefixes
                    reg.short_rules.append(ShortRule(prefix, mn, mx, is_em))
                    total += 1
            except ValueError as exc:
                print(f"[warn] {rid} shortCode pattern: {exc}", file=sys.stderr)

        # Emergency rules that didn't appear verbatim under shortCode should
        # still be emitted (libphonenumber treats emergency as a superset-
        # qualifier of short). In practice the shortCode pattern covers
        # them, but handle the edge case.
        for (prefix, mn, mx) in emerg_prefixes:
            if not any(r.prefix == prefix and r.min_len == mn and r.max_len == mx
                       for r in reg.short_rules):
                reg.short_rules.append(ShortRule(prefix, mn, mx, True))
                total += 1

    return total


def parse_alt_formats_xml(path: Path, regions: list[Region]) -> int:
    """
    Load PhoneNumberAlternateFormats.xml and append its numberFormat entries
    to the main-for-code region of each listed country code. Alt formats are
    appended AFTER the main formats so pick_format() prefers the main ones.

    Returns the number of alt formats merged in.
    """
    if not path.exists():
        return 0
    tree = ET.parse(path)
    root = tree.getroot()

    main_by_cc: dict[int, Region] = {}
    for r in regions:
        if r.main_for_code and r.country_code not in main_by_cc:
            main_by_cc[r.country_code] = r
    # regions with unique cc aren't flagged as main; still treat as anchor
    for r in regions:
        if r.country_code not in main_by_cc:
            main_by_cc[r.country_code] = r

    merged = 0
    for territory in root.iter("territory"):
        cc_str = territory.attrib.get("countryCode", "")
        if not cc_str:
            continue
        cc = int(cc_str)
        anchor = main_by_cc.get(cc)
        if anchor is None:
            continue
        af = territory.find("availableFormats")
        if af is None:
            continue
        for nf_el in af.findall("numberFormat"):
            nf = _parse_numberformat(nf_el, "", anchor.region_id)
            if nf is not None:
                anchor.formats.append(nf)
                merged += 1
    return merged


def parse_xml(path: Path) -> list[Region]:
    tree = ET.parse(path)
    root = tree.getroot()
    out: list[Region] = []
    for territory in root.iter("territory"):
        rid = territory.attrib.get("id", "")
        cc = territory.attrib.get("countryCode", "")
        if not rid or not cc:
            continue
        r = Region(
            region_id=rid,
            country_code=int(cc),
            main_for_code=territory.attrib.get("mainCountryForCode") == "true",
            national_prefix=territory.attrib.get("nationalPrefix", ""),
            intl_prefix=territory.attrib.get("internationalPrefix", ""),
            national_prefix_for_parsing="".join(
                territory.attrib.get("nationalPrefixForParsing", "").split()
            ),
            national_prefix_transform_rule="".join(
                territory.attrib.get("nationalPrefixTransformRule", "").split()
            ),
            preferred_intl_prefix="".join(
                territory.attrib.get("preferredInternationalPrefix", "").split()
            ),
            leading_digits="".join(
                territory.attrib.get("leadingDigits", "").split()
            ),
        )
        for tname in LENGTH_TYPES:
            t = territory.find(tname)
            if t is None:
                continue
            pl = t.find("possibleLengths")
            if pl is not None and "national" in pl.attrib:
                r.record_length(pl.attrib["national"])
            ex = t.find("exampleNumber")
            if ex is not None and ex.text:
                r.examples[tname] = ex.text.strip()
            nnp = t.find("nationalNumberPattern")
            if nnp is not None and nnp.text:
                pattern = "".join(nnp.text.split())
                try:
                    for (prefix, mn, mx) in expand_pattern_to_rules(pattern):
                        r.validate_rules.append(ValidateRule(prefix, mn, mx, tname))
                except ValueError as exc:
                    print(f"[warn] {rid} {tname}: unparsable nationalNumberPattern: "
                          f"{exc}", file=sys.stderr)

        gen = territory.find("generalDesc")
        if gen is not None:
            nnp = gen.find("nationalNumberPattern")
            if nnp is not None and nnp.text:
                pattern = "".join(nnp.text.split())
                try:
                    for (prefix, mn, mx) in expand_pattern_to_rules(pattern):
                        r.validate_rules.append(ValidateRule(prefix, mn, mx, "generalDesc"))
                except ValueError as exc:
                    print(f"[warn] {rid} general: unparsable: {exc}",
                          file=sys.stderr)

        af = territory.find("availableFormats")
        territory_np_rule = territory.attrib.get("nationalPrefixFormattingRule", "")
        if af is not None:
            for nf_el in af.findall("numberFormat"):
                nf = _parse_numberformat(nf_el, territory_np_rule, r.region_id)
                if nf is not None:
                    r.formats.append(nf)
        if r.max_len == 0:
            # fall back: libphonenumber uses 2..17 as an absolute outer bound
            r.min_len, r.max_len = 2, 17
        out.append(r)
    return out


# ── emit ───────────────────────────────────────────────────────────────────

HEADER_TOP = """\
/* AUTO-GENERATED by tools/gen_metadata.py — DO NOT EDIT */
#ifndef RAKAM_GENERATED_METADATA_H
#define RAKAM_GENERATED_METADATA_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define RAKAM_INTL_PREFIX_MAX 16
#define RAKAM_CC_TABLE_SIZE   1000

typedef struct {
    uint16_t country_code;
    char     region[4];      /* ISO alpha-2 or "001" */
    uint8_t  main_for_code;
    uint8_t  min_len;
    uint8_t  max_len;
    uint8_t  has_national_prefix;
    char     national_prefix[4];
    char     intl_prefix[RAKAM_INTL_PREFIX_MAX];
    /*
     * The dial-out prefix this region actually uses (e.g. "011" for US,
     * "00" for DE, "0011" for AU, "8~10" for RU). Computed offline from
     * preferredInternationalPrefix when present, else the leading digit
     * run of internationalPrefix. Empty for non-geographical regions.
     */
    char     dial_out_prefix[RAKAM_INTL_PREFIX_MAX];
} rakam_region_info_t;

/* Shared string pool for variable-length region strings. Offset 0 = "". */
extern const char rakam_string_pool[];
extern const size_t rakam_string_pool_size;

/*
 * National-prefix stripping rules, compiled offline from each region's
 * nationalPrefixForParsing regex + nationalPrefixTransformRule.
 *
 * Each rule represents one concrete match+transform case:
 *
 *   Match step: input must start with the nibble-packed prefix (each nibble
 *   is a digit 0..9 or 0xF for wildcard). If exact_length != 0, input
 *   length must equal it.
 *
 *   Action step: output =
 *       prepend_literal +
 *       input[copy_from .. copy_from + copy_len] +    (captured span)
 *       input[skip_len .. in_len]                      (unchanged tail)
 *
 * Rules are emitted per region sorted longest-prefix-first, so a linear
 * scan that stops on the first match applies the most specific rule.
 */

#define RAKAM_NP_PREFIX_MAX 8

typedef struct {
    uint32_t match_nibbles;
    uint8_t  match_len;
    uint8_t  exact_length;   /* 0 = any */
    uint16_t prepend_off;    /* offset into rakam_string_pool */
    uint8_t  prepend_len;
    uint8_t  copy_from;
    uint8_t  copy_len;
    uint8_t  skip_len;
} rakam_np_rule_t;

typedef struct {
    uint16_t rule_idx;
    uint16_t rule_count;
} rakam_region_np_t;

extern const rakam_np_rule_t    rakam_np_rules[];
extern const size_t               rakam_np_rules_count;
extern const rakam_region_np_t  rakam_region_np[];

extern const rakam_region_info_t rakam_regions[];
extern const size_t                rakam_regions_count;

/* country_code -> first region index (main_for_code wins). -1 if unknown. */
extern const int16_t rakam_cc_to_region[RAKAM_CC_TABLE_SIZE];

/*
 * Disambiguation rules for shared country codes (NANPA +1, +7, ...).
 * Longest-prefix-first: sorted by (cc, -prefix_len, prefix).
 * Scan entries with matching cc; first prefix that matches overrides main.
 */
typedef struct {
    uint16_t country_code;
    int16_t  region_idx;
    uint32_t prefix;
    uint8_t  prefix_len;
} rakam_cc_override_t;

extern const rakam_cc_override_t rakam_cc_overrides[];
extern const size_t                rakam_cc_overrides_count;

/*
 * Format recipes. A region has 0..N format specs in rakam_format_specs[];
 * the slice is described by rakam_region_formats[region_idx]. Each spec
 * carries:
 *   - group_shape: (min,max) widths for up to 6 capture groups
 *   - leading_prefixes: 0..N prefix strings selected when the first digits
 *       of the national number match; '.' is a wildcard (from \\d in the
 *       source regex); kept to 6 chars or fewer. Empty list = always match.
 *   - nat_template / intl_template: template strings. Expansion tokens:
 *       $1..$5        -> emit that capture group's digits
 *       $NP           -> emit region.national_prefix
 *       everything else emitted verbatim (literals '(', ')', '-', ' ', …)
 *   - intl_disabled: 1 iff XML specified <intlFormat>NA</intlFormat>.
 */

#define RAKAM_FORMAT_MAX_GROUPS 6
#define RAKAM_LEADING_PREFIX_MAX 6

typedef struct {
    char    chars[RAKAM_LEADING_PREFIX_MAX + 1]; /* '.' = any digit */
    uint8_t length;
} rakam_leading_prefix_t;

typedef struct {
    uint16_t leading_idx;
    uint16_t leading_count;        /* 0 = always-match */
    uint8_t  num_groups;
    uint8_t  group_min[RAKAM_FORMAT_MAX_GROUPS];
    uint8_t  group_max[RAKAM_FORMAT_MAX_GROUPS];
    uint16_t nat_template_off;     /* offset into rakam_format_pool */
    uint16_t intl_template_off;
    uint8_t  intl_disabled;
    uint8_t  _pad[1];
} rakam_format_spec_t;

typedef struct {
    uint16_t format_idx;
    uint8_t  format_count;
    uint8_t  _pad;
} rakam_region_formats_t;

extern const rakam_leading_prefix_t rakam_leading_prefixes[];
extern const size_t                   rakam_leading_prefixes_count;

/*
 * Per-region example numbers (mined from the XML's <exampleNumber>).
 * Used by rakam_get_example_number() and bulk tests.
 */
#define RAKAM_EXAMPLE_DIGITS_MAX 17   /* mirrors RAKAM_MAX_DIGITS */

typedef struct {
    char          region[4];
    uint16_t      country_code;
    uint8_t       type;          /* rakam_type_t value */
    char          national[RAKAM_EXAMPLE_DIGITS_MAX + 1];
} rakam_example_entry_t;

extern const rakam_example_entry_t rakam_examples[];
extern const size_t                  rakam_examples_count;

/*
 * Short-number rules compiled from ShortNumberMetadata.xml. Each rule
 * represents one concrete branch of the region's shortCode (and
 * optionally emergency) pattern. At runtime a number is a valid short
 * number for the region iff any rule matches its length + prefix;
 * it is additionally an emergency number iff the matching rule has
 * is_emergency set.
 */
typedef struct {
    uint32_t prefix_nibbles;
    uint8_t  prefix_len;
    uint8_t  min_len;
    uint8_t  max_len;
    uint8_t  is_emergency;
} rakam_short_rule_t;

typedef struct {
    uint16_t rule_idx;
    uint16_t rule_count;
} rakam_region_short_t;

extern const rakam_short_rule_t    rakam_short_rules[];
extern const size_t                  rakam_short_rules_count;
/* Parallel to rakam_regions[]; entry region_idx gives that region's slice. */
extern const rakam_region_short_t rakam_region_short[];

extern const rakam_format_spec_t    rakam_format_specs[];
extern const size_t                   rakam_format_specs_count;

extern const char                     rakam_format_pool[];
extern const size_t                   rakam_format_pool_size;

/* Parallel to rakam_regions[]; entry region_idx describes that region's slice. */
extern const rakam_region_formats_t  rakam_region_formats[];

/*
 * Regex-free strict validation: each region's nationalNumberPattern (and
 * per-type patterns) are expanded into (prefix, min_len, max_len) tuples.
 * A number is valid iff it matches any generalDesc rule; its type is the
 * first per-type rule it matches in {fixedLine, mobile, tollFree, ...}.
 *
 * type_tag encoding (matches rakam_type_t):
 *     0  = generalDesc (used only for validity, not typing)
 *     1  = fixedLine                5 = sharedCost        9  = pager
 *     2  = mobile                   6 = personalNumber    10 = uan
 *     3  = fixedOrMobile (unused)   7 = voip              11 = voicemail
 *     4  = tollFree                 8 = premiumRate (see note)
 *
 * Because many types share lengths and prefixes, rules are deduplicated
 * across types on emit where content would otherwise be identical.
 */

#define RAKAM_VALIDATE_PREFIX_MAX 8

/*
 * Packed 8-byte rule record.
 *
 *   prefix_nibbles: each 4-bit nibble holds one prefix character.
 *                   values 0..9 encode that exact digit; 0xF encodes a
 *                   wildcard (from '\\d' or padding past prefix_len).
 *                   Nibble i occupies bits (4*i .. 4*i+3) — little endian.
 *   prefix_len:     number of significant nibbles (0..8).
 *   min_len/max_len: overall national-number length window.
 *   type_tag:       rakam_type_t value, 0 for generalDesc.
 *
 * Nibble packing cuts the rule record from 16B (padded char[9]+4) to 8B,
 * halving the generated validation-rule table without changing the O(N)
 * per-region scan shape.
 */
typedef struct {
    uint32_t prefix_nibbles;
    uint8_t  prefix_len;
    uint8_t  min_len;
    uint8_t  max_len;
    uint8_t  type_tag;
} rakam_validate_rule_t;

typedef struct {
    uint32_t rule_idx;
    uint32_t rule_count;
} rakam_region_validate_t;

/*
 * Rules are deduplicated across regions. rakam_validate_rules[] holds the
 * unique set; each region's slice lives in rakam_region_rule_idx[] as
 * uint16_t indices into that pool. rakam_region_validate[region_idx] gives
 * the (offset, count) slice inside rakam_region_rule_idx[].
 */
extern const rakam_validate_rule_t    rakam_validate_rules[];
extern const size_t                     rakam_validate_rules_count;
extern const uint16_t                   rakam_region_rule_idx[];
extern const size_t                     rakam_region_rule_idx_count;
extern const rakam_region_validate_t  rakam_region_validate[];

#ifdef __cplusplus
}
#endif

#endif
"""


def c_escape(s: str) -> str:
    out = []
    for ch in s:
        if ch == "\\":
            out.append("\\\\")
        elif ch == '"':
            out.append('\\"')
        elif ch == "\n":
            out.append("\\n")
        elif 32 <= ord(ch) < 127:
            out.append(ch)
        else:
            out.append(f"\\x{ord(ch):02x}")
    return "".join(out)


def emit_header(out_path: Path) -> None:
    out_path.write_text(HEADER_TOP)


def emit_source(regions: list[Region], header_name: str, out_path: Path,
                xml_root: Path) -> None:
    lines: list[str] = []
    lines.append(f'/* AUTO-GENERATED by tools/gen_metadata.py — DO NOT EDIT */')
    lines.append(f'#include "{header_name}"')
    lines.append("")

    # string intern pool for variable-length region fields
    string_pool: dict[str, int] = {"": 0}
    pool_bytes = bytearray(b"\0")

    def intern(s: str) -> int:
        if s in string_pool:
            return string_pool[s]
        off = len(pool_bytes)
        string_pool[s] = off
        pool_bytes.extend(s.encode("utf-8"))
        pool_bytes.append(0)
        return off

    def effective_dial_out(region: Region) -> str:
        """
        Pick the user-facing dial-out prefix. Priority:
          1. preferredInternationalPrefix (explicit in XML for 27 regions)
          2. leading digit/~ run of internationalPrefix (stops on regex chars)
          3. empty for non-geographical / purely-regex prefixes < 2 chars
        """
        if region.preferred_intl_prefix:
            return region.preferred_intl_prefix
        ip = region.intl_prefix
        out = ""
        for ch in ip:
            if ch.isdigit() or ch == "~":
                out += ch
            else:
                break
        return out if len(out) >= 2 else ""

    lines.append("const rakam_region_info_t rakam_regions[] = {")
    for r in regions:
        np = c_escape(r.national_prefix)
        ip = c_escape(r.intl_prefix)[:15]
        dop = c_escape(effective_dial_out(r))[:15]
        lines.append("    {")
        lines.append(f"        .country_code = {r.country_code},")
        lines.append(f'        .region = "{r.region_id}",')
        lines.append(f"        .main_for_code = {1 if r.main_for_code else 0},")
        lines.append(f"        .min_len = {r.min_len},")
        lines.append(f"        .max_len = {r.max_len},")
        lines.append(f"        .has_national_prefix = {1 if r.national_prefix else 0},")
        lines.append(f'        .national_prefix = "{np}",')
        lines.append(f'        .intl_prefix = "{ip}",')
        lines.append(f'        .dial_out_prefix = "{dop}",')
        lines.append("    },")
    lines.append("};")
    lines.append("")
    lines.append(f"const size_t rakam_regions_count = "
                 f"sizeof(rakam_regions) / sizeof(rakam_regions[0]);")
    lines.append("")

    # country code -> region index
    cc_to_idx = [-1] * 1000
    for idx, r in enumerate(regions):
        if r.country_code >= 1000:
            continue
        existing = cc_to_idx[r.country_code]
        if existing == -1 or r.main_for_code:
            cc_to_idx[r.country_code] = idx

    lines.append("const int16_t rakam_cc_to_region[RAKAM_CC_TABLE_SIZE] = {")
    row = []
    for i, v in enumerate(cc_to_idx):
        row.append(f"{v:>4}")
        if (i + 1) % 10 == 0:
            lines.append("    " + ",".join(row) + ",")
            row = []
    if row:
        lines.append("    " + ",".join(row) + ",")
    lines.append("};")
    lines.append("")

    emit_overrides_into_source(regions, lines, xml_root)
    emit_formats_into_source(regions, lines)
    emit_validation_into_source(regions, lines)
    emit_np_rules_into_source(regions, lines, intern)
    emit_examples_into_source(regions, lines)
    emit_short_rules_into_source(regions, lines)

    # emit string pool LAST so all strings interned above are included
    lines.append("const char rakam_string_pool[] = {")
    row: list[str] = []
    for byte in pool_bytes:
        row.append(str(byte))
        if len(row) == 16:
            lines.append("    " + ", ".join(row) + ",")
            row = []
    if row:
        lines.append("    " + ", ".join(row) + ",")
    lines.append("};")
    lines.append("const size_t rakam_string_pool_size = "
                 "sizeof(rakam_string_pool) / sizeof(rakam_string_pool[0]);")
    lines.append("")

    out_path.write_text("\n".join(lines))


def _expand_class(chars: str) -> list[str]:
    out: list[str] = []
    i = 0
    while i < len(chars):
        if i + 2 < len(chars) and chars[i + 1] == "-":
            lo, hi = chars[i], chars[i + 2]
            out.extend(chr(c) for c in range(ord(lo), ord(hi) + 1))
            i += 3
        else:
            out.append(chars[i])
            i += 1
    return out


def _parse_alt(s: str, i: int = 0, max_len: int | None = None) -> tuple[list[str], int]:
    """
    Expand a regex subset:
      - digit literals
      - '\\d'              -> '.' wildcard
      - [abc], [a-z]       -> character class, including ranges
      - (?:...)            -> non-capturing group
      - |                  -> alternation

    When max_len is set, each branch is truncated at that length. Past that
    point new characters stop extending the branch (matching ends there);
    duplicates are collapsed to keep the set bounded on patterns like China
    Mobile's deeply nested leadingDigits.
    """
    branches: list[list[str]] = [[""]]

    def extend(chunks: list[str]) -> None:
        cur = branches[-1]
        new: list[str] = []
        for b in cur:
            if max_len is not None and len(b) >= max_len:
                new.append(b)
                continue
            for ch in chunks:
                nb = b + ch
                if max_len is not None and len(nb) > max_len:
                    nb = nb[:max_len]
                new.append(nb)
        # dedup while preserving membership; order irrelevant downstream
        branches[-1] = list(dict.fromkeys(new))

    while i < len(s) and s[i] != ")":
        c = s[i]
        if c == "|":
            branches.append([""])
            i += 1
        elif c == "(":
            if s[i:i + 3] != "(?:":
                raise ValueError(f"only (?: groups supported: {s!r} @ {i}")
            sub, end = _parse_alt(s, i + 3, max_len)
            if end >= len(s) or s[end] != ")":
                raise ValueError(f"unterminated group: {s!r}")
            extend(sub)
            i = end + 1
        elif c == "[":
            j = s.index("]", i)
            extend(_expand_class(s[i + 1:j]))
            i = j + 1
        elif c == "\\" and i + 1 < len(s) and s[i + 1] == "d":
            extend(["."])
            i += 2
        elif c.isdigit():
            extend([c])
            i += 1
        else:
            raise ValueError(f"unsupported char {c!r} in {s!r}")
    flat = list(dict.fromkeys(x for br in branches for x in br))
    return flat, i


def expand_leading_digits(pattern: str, max_len: int | None = None) -> list[str]:
    if not pattern:
        return []
    flat, end = _parse_alt(pattern, max_len=max_len)
    if end != len(pattern):
        raise ValueError(f"trailing data in {pattern!r}")
    return flat


# ── nationalPrefixForParsing -> flat action rules (regex-free) ────────────
#
# Each rule is compiled from the regex + transform into:
#
#   match:  prefix string with '.' wildcards + optional exact-length flag
#   action: output = prepend_literal
#                  + input[copy_from .. copy_from+copy_len]     (captured span)
#                  + input[skip_len .. end]                     (unchanged tail)
#
# At runtime we scan rules longest-match-first; first rule whose match
# prefix + length constraint satisfy the input applies its action.


@dataclass
class _NPBranch:
    prefix: str = ""
    captures: dict[int, tuple[int, int]] = field(default_factory=dict)
    cap_starts: dict[int, int] = field(default_factory=dict)
    end_anchor: bool = False

    def clone(self) -> "_NPBranch":
        return _NPBranch(
            prefix=self.prefix,
            captures=dict(self.captures),
            cap_starts=dict(self.cap_starts),
            end_anchor=self.end_anchor,
        )


def _np_expand_seq(pattern: str, pos: int, max_prefix: int,
                    group_counter: list[int]) -> tuple[list[_NPBranch], int]:
    """Expand a sequence (possibly |-separated). Returns (branches, end_pos)."""
    accumulated: list[_NPBranch] = []
    current: list[_NPBranch] = [_NPBranch()]

    while pos < len(pattern) and pattern[pos] != ")":
        c = pattern[pos]
        if c == "|":
            accumulated.extend(current)
            current = [_NPBranch()]
            pos += 1
            continue
        if c == "$":
            for b in current:
                b.end_anchor = True
            pos += 1
            continue
        current, pos = _np_expand_atom(pattern, pos, max_prefix, group_counter, current)

    accumulated.extend(current)
    return accumulated, pos


def _np_expand_atom(pattern: str, pos: int, max_prefix: int,
                     group_counter: list[int],
                     branches: list[_NPBranch]) -> tuple[list[_NPBranch], int]:
    """Consume one atom (+ optional quantifier), update branches."""
    saved = [b.clone() for b in branches]
    c = pattern[pos]

    if c == "(":
        capturing = not (pos + 2 < len(pattern) and pattern[pos + 1] == "?"
                         and pattern[pos + 2] == ":")
        body_start = pos + 1 if capturing else pos + 3
        gnum = -1
        if capturing:
            gnum = group_counter[0]
            group_counter[0] += 1
            for b in branches:
                b.cap_starts[gnum] = len(b.prefix)

        sub_branches, end_pos = _np_expand_seq(pattern, body_start, max_prefix,
                                                group_counter)
        if end_pos >= len(pattern) or pattern[end_pos] != ")":
            raise ValueError(f"unterminated group at {pos} in {pattern!r}")

        new_branches: list[_NPBranch] = []
        for b in branches:
            outer_len = len(b.prefix)
            for sb in sub_branches:
                nb = b.clone()
                combined = nb.prefix + sb.prefix
                if len(combined) > max_prefix:
                    combined = combined[:max_prefix]
                nb.prefix = combined
                capped = len(nb.prefix)
                # shift sub-captures; clamp at the combined prefix length so
                # the capture never reaches past the actual stored prefix
                for g, (s, e) in sb.captures.items():
                    shifted_s = min(s + outer_len, capped)
                    shifted_e = min(e + outer_len, capped)
                    nb.captures[g] = (shifted_s, shifted_e)
                # close our capture span (end at current prefix length)
                if capturing and gnum in nb.cap_starts:
                    start = min(nb.cap_starts[gnum], capped)
                    nb.captures[gnum] = (start, capped)
                nb.end_anchor = nb.end_anchor or sb.end_anchor
                new_branches.append(nb)
        branches = _np_dedup(new_branches)
        pos = end_pos + 1

    elif c == "[":
        j = pattern.index("]", pos)
        cls = _expand_class(pattern[pos + 1:j])
        new_branches = []
        for b in branches:
            if len(b.prefix) >= max_prefix:
                new_branches.append(b)
                continue
            for ch in cls:
                nb = b.clone()
                nb.prefix = nb.prefix + ch
                new_branches.append(nb)
        branches = _np_dedup(new_branches)
        pos = j + 1

    elif c == "\\" and pos + 1 < len(pattern) and pattern[pos + 1] == "d":
        pos += 2
        n_min, n_max = 1, 1
        if pos < len(pattern) and pattern[pos] == "{":
            m = _DD_RE.match(pattern, pos)
            if not m:
                raise ValueError(f"bad quant at {pos}")
            n_min = int(m.group(1))
            hi = m.group(2)
            n_max = int(hi) if hi not in (None, "") else n_min
            pos = m.end()
        # Expand: add n_min wildcards; then for each extra 1..(n_max-n_min), fork
        # For our rule purposes, extra wildcards beyond n_min make the capture
        # length variable — we handle by emitting one branch per length choice.
        new_branches = []
        for b in branches:
            for extras in range(n_min, n_max + 1):
                nb = b.clone()
                to_add = min(extras, max_prefix - len(nb.prefix))
                nb.prefix = nb.prefix + "." * max(0, to_add)
                new_branches.append(nb)
        branches = _np_dedup(new_branches)

    elif c.isdigit():
        new_branches = []
        for b in branches:
            nb = b.clone()
            if len(nb.prefix) < max_prefix:
                nb.prefix = nb.prefix + c
            new_branches.append(nb)
        branches = new_branches
        pos += 1

    else:
        raise ValueError(f"unsupported char {c!r} at {pos} in {pattern!r}")

    # Optional quantifier '?' on the whole atom: combine "before" + "after".
    if pos < len(pattern) and pattern[pos] == "?":
        branches = _np_dedup(saved + branches)
        pos += 1

    return branches, pos


def _np_dedup(branches: list[_NPBranch]) -> list[_NPBranch]:
    seen: dict[tuple, _NPBranch] = {}
    for b in branches:
        key = (b.prefix, tuple(sorted(b.captures.items())), b.end_anchor)
        if key not in seen:
            seen[key] = b
    return list(seen.values())


@dataclass
class NPRule:
    match: str         # prefix with '.' wildcards, <= 8 chars
    exact_length: int  # 0 = no constraint, else input length must equal this
    prepend: str       # literal digits to emit before the copy/tail
    copy_from: int     # input position to copy from
    copy_len: int      # number of chars to copy
    skip_len: int      # total chars of input replaced (== match prefix length)


def compile_np_pattern(pattern: str, transform_rule: str,
                       max_prefix: int = 8) -> list[NPRule]:
    """
    Enumerate the regex into concrete rules. Returns them sorted longest-
    match-first so a linear scan picks the most specific rule.
    """
    if not pattern:
        return []
    branches, end = _np_expand_seq(pattern, 0, max_prefix, [1])
    if end != len(pattern):
        raise ValueError(f"trailing input in {pattern!r}")

    rules: list[NPRule] = []
    for b in branches:
        # A branch that consumed no input has nothing to strip — drop it.
        if not b.prefix:
            continue

        # Inspect which capture groups the transform references.
        refs: list[int] = []
        i = 0
        while i < len(transform_rule):
            if (transform_rule[i] == "$" and i + 1 < len(transform_rule)
                    and transform_rule[i + 1].isdigit()):
                refs.append(int(transform_rule[i + 1]))
                i += 2
            else:
                i += 1

        # libphonenumber semantic: if the transform rule references any
        # capture that didn't fire (or matched empty), fall back to a plain
        # strip of the matched prefix — no transform is applied.
        missing = False
        for g in refs:
            span = b.captures.get(g)
            if span is None or span[0] == span[1]:
                missing = True
                break

        if not transform_rule or missing:
            rules.append(NPRule(
                match=b.prefix,
                exact_length=len(b.prefix) if b.end_anchor else 0,
                prepend="",
                copy_from=0,
                copy_len=0,
                skip_len=len(b.prefix),
            ))
            continue

        # Build prepend + (at most one wildcarded copy span) from the
        # transform rule. Literal-digit captures are baked straight into
        # prepend; wildcarded captures become the copy span.
        prepend = ""
        copy_from = 0
        copy_len = 0
        i = 0
        while i < len(transform_rule):
            c = transform_rule[i]
            if c == "$" and i + 1 < len(transform_rule) and transform_rule[i + 1].isdigit():
                g = int(transform_rule[i + 1])
                s, e = b.captures[g]
                span = b.prefix[s:e]
                if "." not in span:
                    prepend += span
                else:
                    if copy_len:
                        raise ValueError(
                            f"multiple wildcarded $N in {transform_rule!r}")
                    copy_from = s
                    copy_len = e - s
                i += 2
                continue
            prepend += c
            i += 1

        rules.append(NPRule(
            match=b.prefix,
            exact_length=len(b.prefix) if b.end_anchor else 0,
            prepend=prepend,
            copy_from=copy_from,
            copy_len=copy_len,
            skip_len=len(b.prefix),
        ))

    # dedup identical rules (same match + same action)
    seen: dict[tuple, NPRule] = {}
    for r in rules:
        key = (r.match, r.exact_length, r.prepend, r.copy_from, r.copy_len, r.skip_len)
        if key not in seen:
            seen[key] = r
    # longest-match-first; for ties, exact-length first (more specific)
    return sorted(seen.values(),
                  key=lambda r: (-len(r.match), -r.exact_length, r.match))


# ── nationalNumberPattern -> (prefix, min, max) rules ─────────────────────

_DD_RE = re.compile(r"\{(\d+)(?:,(\d*))?\}")


def _rule_parse(s: str, i: int = 0, max_prefix: int = 8, cap_total_digits: int = 17
                ) -> tuple[list[tuple[str, int, int]], int]:
    """
    Walk a nationalNumberPattern and produce a list of
    (prefix, min_len, max_len) tuples — one per alternation branch.

      - Literal digits extend the prefix exactly.
      - '\\d' / '\\d{N}' / '\\d{N,M}' contribute wildcards to the prefix
        (up to max_prefix) and extend the length range.
      - '[...]' character classes fork the current branches.
      - '(?:A|B)' applies the cartesian product inside a group.
      - Top-level '|' starts a fresh branch set.

    Max prefix length caps specificity so a pathological regex (CN mobile,
    TH toll-free) doesn't blow up the table. A true dead-cert mismatch past
    the prefix limit still passes the prefix test; the length window usually
    still rules it out.
    """
    collected: list[tuple[str, int, int]] = []
    current: list[tuple[str, int, int]] = [("", 0, 0)]

    def _extend_prefix(prefix: str, chars: str) -> str:
        if len(prefix) >= max_prefix:
            return prefix
        room = max_prefix - len(prefix)
        return prefix + chars[:room]

    def _apply_each(new_cur: list[tuple[str, int, int]]) -> None:
        # dedup to keep branch counts sane on deeply nested regexes
        nonlocal current
        current = list(dict.fromkeys(new_cur))

    while i < len(s) and s[i] != ")":
        c = s[i]
        before = list(current)
        atom_consumed = True

        if c == "|":
            collected.extend(current)
            current = [("", 0, 0)]
            i += 1
            continue
        elif c == "(":
            if s[i:i + 3] != "(?:":
                raise ValueError(f"only (?: groups supported: {s!r} @ {i}")
            sub, end = _rule_parse(s, i + 3, max_prefix, cap_total_digits)
            if end >= len(s) or s[end] != ")":
                raise ValueError(f"unterminated group: {s!r}")
            nxt: list[tuple[str, int, int]] = []
            for (p, mn, mx) in current:
                for (sp, smn, smx) in sub:
                    nxt.append((_extend_prefix(p, sp), mn + smn, mx + smx))
            _apply_each(nxt)
            i = end + 1
        elif c == "[":
            j = s.index("]", i)
            cls = _expand_class(s[i + 1:j])
            nxt = []
            for (p, mn, mx) in current:
                for ch in cls:
                    nxt.append((_extend_prefix(p, ch), mn + 1, mx + 1))
            _apply_each(nxt)
            i = j + 1
        elif c == "\\" and i + 1 < len(s) and s[i + 1] == "d":
            i += 2
            if i < len(s) and s[i] == "{":
                m = _DD_RE.match(s, i)
                if not m:
                    raise ValueError(f"bad \\d quantifier at {i}: {s!r}")
                n_min = int(m.group(1))
                hi_raw = m.group(2)
                if hi_raw is None:
                    n_max = n_min
                elif hi_raw == "":
                    n_max = cap_total_digits
                else:
                    n_max = int(hi_raw)
                i = m.end()
            else:
                n_min = n_max = 1
            nxt = []
            for (p, mn, mx) in current:
                nxt.append((_extend_prefix(p, "." * n_min), mn + n_min, mx + n_max))
            _apply_each(nxt)
        elif c.isdigit():
            nxt = []
            for (p, mn, mx) in current:
                nxt.append((_extend_prefix(p, c), mn + 1, mx + 1))
            _apply_each(nxt)
            i += 1
        else:
            raise ValueError(f"unsupported char {c!r} in {s!r}")

        # Optional quantifier '?' after any atom: the branch either took the
        # atom (current) or skipped it (before). Merge the two sets.
        if atom_consumed and i < len(s) and s[i] == "?":
            _apply_each(before + current)
            i += 1

    collected.extend(current)
    return collected, i


def expand_pattern_to_rules(pattern: str, max_prefix: int = 8
                             ) -> list[tuple[str, int, int]]:
    if not pattern:
        return []
    rules, end = _rule_parse(pattern, max_prefix=max_prefix)
    if end != len(pattern):
        raise ValueError(f"trailing data in {pattern!r}")
    # dedup
    return list(dict.fromkeys(rules))


# ── numberFormat parsing ───────────────────────────────────────────────────

_GROUP_SHAPE_RE = re.compile(r"\(\\d(?:\{(\d+)(?:,(\d+))?\})?\)")


def _parse_group_shape(pattern: str) -> list[tuple[int, int]] | None:
    """
    Return [(min, max), ...] for each capture group in a pattern, or None if
    the pattern uses a feature we don't model. All known libphonenumber
    numberFormat patterns are a concatenation of (\\d) / (\\d{N}) / (\\d{N,M}).
    """
    groups: list[tuple[int, int]] = []
    pos = 0
    while pos < len(pattern):
        m = _GROUP_SHAPE_RE.match(pattern, pos)
        if not m:
            return None
        lo_s, hi_s = m.group(1), m.group(2)
        if lo_s is None:
            lo = hi = 1
        else:
            lo = int(lo_s)
            hi = int(hi_s) if hi_s else lo
        groups.append((lo, hi))
        pos = m.end()
    return groups or None


def _apply_np_rule(raw_format: str, np_rule: str) -> str:
    """
    Apply the nationalPrefixFormattingRule by substituting the rule for $1
    inside the raw format. e.g. raw="$1 $2 $3", rule="$NP$FG" -> "$NP$1 $2 $3".
    $FG stands for the "first group" marker and is replaced with $1.
    """
    if not np_rule:
        return raw_format
    expansion = np_rule.replace("$FG", "$1")
    return raw_format.replace("$1", expansion, 1)


def _parse_numberformat(nf_el, territory_np_rule: str, rid: str) -> NumberFormat | None:
    pattern = nf_el.attrib.get("pattern", "")
    shape = _parse_group_shape(pattern)
    if shape is None:
        print(f"[warn] {rid}: skipping unsupported pattern {pattern!r}",
              file=sys.stderr)
        return None

    fmt_el = nf_el.find("format")
    raw_format = fmt_el.text.strip() if fmt_el is not None and fmt_el.text else ""
    if not raw_format:
        return None

    intl_el = nf_el.find("intlFormat")
    intl_format = intl_el.text.strip() if intl_el is not None and intl_el.text else ""

    np_rule = nf_el.attrib.get("nationalPrefixFormattingRule", territory_np_rule)

    leads_raw = [
        "".join((ld.text or "").split())
        for ld in nf_el.findall("leadingDigits")
    ]
    # most-restrictive is last; if none given, no prefix check needed.
    expanded: list[str] = []
    if leads_raw:
        last = leads_raw[-1]
        try:
            expanded = expand_leading_digits(last, max_len=6)
        except ValueError as exc:
            print(f"[warn] {rid}: leadingDigits {last!r} unparsable: {exc}",
                  file=sys.stderr)
            expanded = []

    return NumberFormat(
        group_shape=shape,
        leading_prefixes=expanded,
        format=raw_format,
        intl_format=intl_format,
        np_rule=np_rule,
    )


_CA_PROVINCE_KEYWORDS = (
    "Manitoba", "Ontario", "Quebec", "Alberta", "British Columbia",
    "Saskatchewan", "Nova Scotia", "New Brunswick", "Newfoundland",
    "Yukon", "Northwest Territories", "Nunavut", "Prince Edward",
    "Canada",
)


def _extract_extra_nanpa_overrides(xml_root: Path) -> list[tuple[str, str]]:
    """
    Pull extra NANPA area-code overrides from libphonenumber's geocoding
    data. Returns [(region_id, area_code), ...]. We mine:
      - CA area codes from resources/geocoding/en/1.txt
      - GG (1481) and JE (1534) as hard-coded fixed-line prefixes
        (libphonenumber ships these independently; the XML lacks
        leadingDigits for them).
    """
    out: list[tuple[str, str]] = []

    geo_1 = xml_root / "geocoding" / "en" / "1.txt"
    seen: set[str] = set()
    if geo_1.exists():
        with geo_1.open() as f:
            for line in f:
                line = line.strip()
                if not line or line.startswith("#"):
                    continue
                if "|" not in line:
                    continue
                key, place = line.split("|", 1)
                if len(key) != 4 or not key.startswith("1") or not key.isdigit():
                    continue  # only 4-digit prefixes (1 + 3-digit area code)
                if not any(k in place for k in _CA_PROVINCE_KEYWORDS):
                    continue
                npa = key[1:]  # drop the leading '1'
                if npa in seen:
                    continue
                seen.add(npa)
                out.append(("CA", npa))

    # Guernsey / Jersey fixed-line prefixes on +44.
    # Mobile codes stay under GB — libphonenumber does the same by default.
    out.append(("GG", "1481"))
    out.append(("JE", "1534"))
    return out


def emit_overrides_into_source(regions: list[Region], lines: list[str],
                                xml_root: Path) -> None:
    """
    Emit rakam_cc_overrides[] — one entry per expanded (cc, region, prefix).
    Sorted by (country_code, -prefix_len, prefix) so longest-prefix-wins on
    a linear scan works out of the box.

    Sources:
      1. Per-region `leadingDigits` attribute on <territory> (XML)
      2. Extra NANPA area codes mined from libphonenumber's geocoding data
         (CA from 1.txt; GG/JE hard-coded fixed-line prefixes).
    """
    entries: list[tuple[int, int, str, str]] = []  # (cc, region_idx, prefix, rid)
    region_index = {r.region_id: i for i, r in enumerate(regions)}
    region_by_id = {r.region_id: r for r in regions}

    for r in regions:
        if not r.leading_digits or r.main_for_code:
            continue
        try:
            prefixes = expand_leading_digits(r.leading_digits)
        except ValueError as exc:
            print(f"[warn] {r.region_id}: unparsable leadingDigits "
                  f"({r.leading_digits!r}): {exc}", file=sys.stderr)
            continue
        for p in prefixes:
            entries.append((r.country_code, region_index[r.region_id], p, r.region_id))

    # Extra NANPA / BE / etc. overrides that don't live in the XML
    for rid, prefix in _extract_extra_nanpa_overrides(xml_root):
        if rid not in region_by_id:
            continue
        r = region_by_id[rid]
        entries.append((r.country_code, region_index[rid], prefix, rid))

    entries.sort(key=lambda e: (e[0], -len(e[2]), e[2]))

    lines.append("const rakam_cc_override_t rakam_cc_overrides[] = {")
    for cc, idx, prefix, rid in entries:
        if len(prefix) > 9:  # fits in uint32_t; 9 digits = max 999_999_999
            continue
        prefix_int = int(prefix)
        lines.append(
            f"    {{ .country_code = {cc}, .region_idx = {idx}, "
            f".prefix = {prefix_int}, .prefix_len = {len(prefix)} }}, /* {rid} */"
        )
    lines.append("};")
    lines.append(
        "const size_t rakam_cc_overrides_count = "
        "sizeof(rakam_cc_overrides) / sizeof(rakam_cc_overrides[0]);"
    )
    lines.append("")


def emit_formats_into_source(regions: list[Region], lines: list[str]) -> None:
    """
    Emit:
      rakam_leading_prefixes[]        — flat pool of leading-digit prefixes
      rakam_format_specs[]            — one entry per numberFormat across all regions
      rakam_format_pool[]             — interned template strings (null-separated)
      rakam_region_formats[]          — parallel to rakam_regions[], slices into specs
    """
    # intern templates
    pool_offsets: dict[str, int] = {}
    pool_bytes = bytearray(b"\0")  # reserve offset 0 for "" / sentinel

    def intern(s: str) -> int:
        if s in pool_offsets:
            return pool_offsets[s]
        off = len(pool_bytes)
        pool_offsets[s] = off
        pool_bytes.extend(s.encode("utf-8"))
        pool_bytes.append(0)
        return off

    # gather prefixes and specs
    leading_entries: list[tuple[str, int]] = []  # (prefix, len)
    specs: list[tuple[Region, NumberFormat, int, int, int, int]] = []
    # per region, collected slice
    region_slices: list[tuple[int, int]] = []  # (start, count) matching rakam_regions order

    for r in regions:
        start = len(specs)
        for nf in r.formats:
            leading_idx = len(leading_entries)
            for p in nf.leading_prefixes:
                leading_entries.append((p, len(p)))
            leading_count = len(nf.leading_prefixes)
            nat_tmpl = _apply_np_rule(nf.format, nf.np_rule)
            intl_raw = nf.intl_format
            if intl_raw == "NA":
                intl_tmpl = ""
                intl_disabled = 1
            elif intl_raw:
                intl_tmpl = intl_raw
                intl_disabled = 0
            else:
                intl_tmpl = nf.format
                intl_disabled = 0
            nat_off = intern(nat_tmpl)
            intl_off = intern(intl_tmpl) if intl_tmpl else 0
            specs.append((r, nf, leading_idx, leading_count, nat_off, intl_off, intl_disabled))
        count = len(specs) - start
        region_slices.append((start, count))

    # emit leading prefixes
    lines.append("const rakam_leading_prefix_t rakam_leading_prefixes[] = {")
    for p, l in leading_entries:
        safe = c_escape(p)
        lines.append(f'    {{ .chars = "{safe}", .length = {l} }},')
    # tail entry to make zero-sized arrays legal
    if not leading_entries:
        lines.append('    { .chars = "", .length = 0 },')
    lines.append("};")
    lines.append("const size_t rakam_leading_prefixes_count ="
                 " sizeof(rakam_leading_prefixes) / sizeof(rakam_leading_prefixes[0]);")
    lines.append("")

    # emit format specs
    lines.append("const rakam_format_spec_t rakam_format_specs[] = {")
    for (_r, nf, lidx, lcount, nat_off, intl_off, intl_disabled) in specs:
        mins = [lo for (lo, _hi) in nf.group_shape] + [0] * RAKAM_FORMAT_MAX_GROUPS
        maxs = [hi for (_lo, hi) in nf.group_shape] + [0] * RAKAM_FORMAT_MAX_GROUPS
        mins = mins[:RAKAM_FORMAT_MAX_GROUPS]
        maxs = maxs[:RAKAM_FORMAT_MAX_GROUPS]
        mins_s = ", ".join(str(x) for x in mins)
        maxs_s = ", ".join(str(x) for x in maxs)
        lines.append("    {")
        lines.append(f"        .leading_idx = {lidx}, .leading_count = {lcount},")
        lines.append(f"        .num_groups = {len(nf.group_shape)},")
        lines.append(f"        .group_min = {{ {mins_s} }},")
        lines.append(f"        .group_max = {{ {maxs_s} }},")
        lines.append(f"        .nat_template_off = {nat_off},")
        lines.append(f"        .intl_template_off = {intl_off},")
        lines.append(f"        .intl_disabled = {intl_disabled},")
        lines.append("    },")
    if not specs:
        lines.append("    {0},")
    lines.append("};")
    lines.append("const size_t rakam_format_specs_count ="
                 " sizeof(rakam_format_specs) / sizeof(rakam_format_specs[0]);")
    lines.append("")

    # emit pool
    lines.append("const char rakam_format_pool[] = {")
    row = []
    for byte in pool_bytes:
        row.append(f"{byte}")
        if len(row) == 16:
            lines.append("    " + ", ".join(row) + ",")
            row = []
    if row:
        lines.append("    " + ", ".join(row) + ",")
    lines.append("};")
    lines.append("const size_t rakam_format_pool_size = "
                 "sizeof(rakam_format_pool) / sizeof(rakam_format_pool[0]);")
    lines.append("")

    # emit region -> format slice map (parallel to rakam_regions[])
    lines.append("const rakam_region_formats_t rakam_region_formats[] = {")
    for start, count in region_slices:
        lines.append(f"    {{ .format_idx = {start}, .format_count = {count} }},")
    if not region_slices:
        lines.append("    {0,0},")
    lines.append("};")
    lines.append("")


RAKAM_FORMAT_MAX_GROUPS = 6
RAKAM_VALIDATE_PREFIX_MAX = 8


# Keep in sync with rakam_type_t in include/parser.h
TYPE_TAG = {
    "generalDesc":     0,
    "fixedLine":       1,    # RAKAM_TYPE_FIXED_LINE
    "mobile":          2,    # RAKAM_TYPE_MOBILE
    # 3 = RAKAM_TYPE_FIXED_OR_MOBILE (computed at match time)
    "tollFree":        4,    # RAKAM_TYPE_TOLL_FREE
    "premiumRate":     5,    # RAKAM_TYPE_PREMIUM_RATE
    "sharedCost":      6,    # RAKAM_TYPE_SHARED_COST
    "voip":            7,    # RAKAM_TYPE_VOIP
    "personalNumber":  8,    # RAKAM_TYPE_PERSONAL
    "pager":           9,    # RAKAM_TYPE_PAGER
    "uan":            10,    # RAKAM_TYPE_UAN
    "voicemail":      11,    # RAKAM_TYPE_VOICEMAIL
}


def emit_short_rules_into_source(regions: list[Region],
                                  lines: list[str]) -> None:
    """Emit rakam_short_rules[] + parallel rakam_region_short[] slices."""
    all_rules: list[ShortRule] = []
    slices: list[tuple[int, int]] = []
    for r in regions:
        start = len(all_rules)
        seen: set[tuple[str, int, int, bool]] = set()
        for sr in r.short_rules:
            key = (sr.prefix[:RAKAM_VALIDATE_PREFIX_MAX],
                   sr.min_len, sr.max_len, sr.is_emergency)
            if key in seen:
                continue
            seen.add(key)
            all_rules.append(ShortRule(*key))
        slices.append((start, len(all_rules) - start))

    lines.append("const rakam_short_rule_t rakam_short_rules[] = {")
    for rule in all_rules:
        nibbles = 0
        for i, ch in enumerate(rule.prefix[:RAKAM_VALIDATE_PREFIX_MAX]):
            nib = 0xF if ch == "." else int(ch)
            nibbles |= nib << (4 * i)
        for i in range(len(rule.prefix), RAKAM_VALIDATE_PREFIX_MAX):
            nibbles |= 0xF << (4 * i)
        lines.append(
            f"    {{ .prefix_nibbles = 0x{nibbles:08x}u, "
            f".prefix_len = {len(rule.prefix)}, "
            f".min_len = {rule.min_len}, .max_len = {rule.max_len}, "
            f".is_emergency = {1 if rule.is_emergency else 0} }},"
        )
    if not all_rules:
        lines.append("    { .prefix_nibbles = 0, .prefix_len = 0, "
                     ".min_len = 0, .max_len = 0, .is_emergency = 0 },")
    lines.append("};")
    lines.append("const size_t rakam_short_rules_count ="
                 " sizeof(rakam_short_rules) / sizeof(rakam_short_rules[0]);")
    lines.append("")

    lines.append("const rakam_region_short_t rakam_region_short[] = {")
    for (start, count) in slices:
        lines.append(f"    {{ .rule_idx = {start}, .rule_count = {count} }},")
    if not slices:
        lines.append("    {0,0},")
    lines.append("};")
    lines.append("")


def emit_examples_into_source(regions: list[Region], lines: list[str]) -> None:
    """
    Emit rakam_examples[] — one row per region/type/example. Mirrors what
    gets written to examples.inc but lives in the shared library so
    rakam_get_example_number() can consume it at runtime.
    """
    type_tag = {
        "fixedLine": 1, "mobile": 2, "tollFree": 4,
        "premiumRate": 5, "sharedCost": 6, "voip": 7,
        "personalNumber": 8, "pager": 9, "uan": 10, "voicemail": 11,
    }
    lines.append("const rakam_example_entry_t rakam_examples[] = {")
    any_emitted = False
    for r in regions:
        if len(r.region_id) != 2:
            continue
        for typ, digits in r.examples.items():
            if typ not in type_tag:
                continue
            if not digits.isascii() or not digits.isdigit():
                continue
            tag = type_tag[typ]
            lines.append(
                f'    {{ .region = "{r.region_id}", '
                f'.country_code = {r.country_code}, '
                f'.type = {tag}, '
                f'.national = "{digits}" }},'
            )
            any_emitted = True
    if not any_emitted:
        lines.append('    { .region = "", .country_code = 0, '
                     '.type = 0, .national = "" },')
    lines.append("};")
    lines.append("const size_t rakam_examples_count ="
                 " sizeof(rakam_examples) / sizeof(rakam_examples[0]);")
    lines.append("")


def emit_np_rules_into_source(regions: list[Region], lines: list[str],
                               intern) -> None:
    """
    Emit flat rakam_np_rules[] + parallel rakam_region_np[] slice index,
    built by compile_np_pattern() over each region's nationalPrefixForParsing
    + nationalPrefixTransformRule.
    """
    all_rules: list[NPRule] = []
    slices: list[tuple[int, int]] = []

    for r in regions:
        start = len(all_rules)
        if r.national_prefix_for_parsing:
            try:
                rules = compile_np_pattern(
                    r.national_prefix_for_parsing,
                    r.national_prefix_transform_rule,
                )
            except ValueError as exc:
                print(f"[warn] {r.region_id}: np pattern unparsable: {exc}",
                      file=sys.stderr)
                rules = []
            for rule in rules:
                if len(rule.match) > RAKAM_VALIDATE_PREFIX_MAX:
                    continue  # nibble-pack cap; unlikely in practice
                all_rules.append(rule)
        slices.append((start, len(all_rules) - start))

    lines.append("const rakam_np_rule_t rakam_np_rules[] = {")
    for rule in all_rules:
        nibbles = 0
        for i, ch in enumerate(rule.match):
            nib = 0xF if ch == "." else int(ch)
            nibbles |= nib << (4 * i)
        for i in range(len(rule.match), 8):
            nibbles |= 0xF << (4 * i)
        prepend_off = intern(rule.prepend)
        lines.append(
            f"    {{ .match_nibbles = 0x{nibbles:08x}u, "
            f".match_len = {len(rule.match)}, "
            f".exact_length = {rule.exact_length}, "
            f".prepend_off = {prepend_off}, "
            f".prepend_len = {len(rule.prepend)}, "
            f".copy_from = {rule.copy_from}, "
            f".copy_len = {rule.copy_len}, "
            f".skip_len = {rule.skip_len} }},"
        )
    if not all_rules:
        lines.append("    { .match_nibbles = 0, .match_len = 0, .exact_length = 0, "
                     ".prepend_off = 0, .prepend_len = 0, .copy_from = 0, "
                     ".copy_len = 0, .skip_len = 0 },")
    lines.append("};")
    lines.append("const size_t rakam_np_rules_count ="
                 " sizeof(rakam_np_rules) / sizeof(rakam_np_rules[0]);")
    lines.append("")

    lines.append("const rakam_region_np_t rakam_region_np[] = {")
    for (start, count) in slices:
        lines.append(f"    {{ .rule_idx = {start}, .rule_count = {count} }},")
    if not slices:
        lines.append("    {0,0},")
    lines.append("};")
    lines.append("")


def emit_validation_into_source(regions: list[Region], lines: list[str]) -> None:
    """
    Build three tables:
      - rakam_validate_rules[]       — unique (prefix, min, max, tag) rules
      - rakam_region_rule_idx[]      — per-region uint16 indices into above
      - rakam_region_validate[]      — (offset, count) slices into idx table

    The rule bodies are globally deduplicated; only uint16 indices are
    repeated per region. Each region's index slice is contiguous.
    """
    rule_pool: dict[tuple[str, int, int, int], int] = {}  # key -> global index
    region_index_lists: list[list[int]] = []

    for r in regions:
        seen: set[tuple[str, int, int, int]] = set()
        idxs: list[int] = []
        for vr in r.validate_rules:
            tag = TYPE_TAG.get(vr.type_name, 0)
            pfx = vr.prefix[:RAKAM_VALIDATE_PREFIX_MAX]
            key = (pfx, vr.min_len, vr.max_len, tag)
            if key in seen:
                continue
            seen.add(key)
            if key not in rule_pool:
                rule_pool[key] = len(rule_pool)
            idxs.append(rule_pool[key])
        region_index_lists.append(idxs)

    if len(rule_pool) > 0xFFFF:
        raise SystemExit(
            f"unique rule count {len(rule_pool)} exceeds uint16_t; "
            "bump the index type.")

    lines.append("const rakam_validate_rule_t rakam_validate_rules[] = {")
    for (pfx, mn, mx, tag), _idx in sorted(rule_pool.items(), key=lambda kv: kv[1]):
        nibbles = 0
        for i, ch in enumerate(pfx[:RAKAM_VALIDATE_PREFIX_MAX]):
            nib = 0xF if ch == "." else int(ch)
            nibbles |= nib << (4 * i)
        for i in range(len(pfx), RAKAM_VALIDATE_PREFIX_MAX):
            nibbles |= 0xF << (4 * i)
        lines.append(
            f"    {{ .prefix_nibbles = 0x{nibbles:08x}u, "
            f".prefix_len = {len(pfx)}, "
            f".min_len = {mn}, .max_len = {mx}, .type_tag = {tag} }},"
        )
    if not rule_pool:
        lines.append('    { .prefix_nibbles = 0xFFFFFFFFu, .prefix_len = 0, '
                     '.min_len = 0, .max_len = 0, .type_tag = 0 },')
    lines.append("};")
    lines.append("const size_t rakam_validate_rules_count ="
                 " sizeof(rakam_validate_rules) / sizeof(rakam_validate_rules[0]);")
    lines.append("")

    # Flatten index lists + compute slices
    flat: list[int] = []
    slices: list[tuple[int, int]] = []
    for ixl in region_index_lists:
        slices.append((len(flat), len(ixl)))
        flat.extend(ixl)

    lines.append("const uint16_t rakam_region_rule_idx[] = {")
    row: list[str] = []
    for v in flat:
        row.append(f"{v}")
        if len(row) == 16:
            lines.append("    " + ", ".join(row) + ",")
            row = []
    if row:
        lines.append("    " + ", ".join(row) + ",")
    if not flat:
        lines.append("    0,")
    lines.append("};")
    lines.append("const size_t rakam_region_rule_idx_count ="
                 " sizeof(rakam_region_rule_idx) / sizeof(rakam_region_rule_idx[0]);")
    lines.append("")

    lines.append("const rakam_region_validate_t rakam_region_validate[] = {")
    for (start, count) in slices:
        lines.append(f"    {{ .rule_idx = {start}, .rule_count = {count} }},")
    if not slices:
        lines.append("    {0,0},")
    lines.append("};")
    lines.append("")


def emit_examples(regions: list[Region], out_path: Path) -> None:
    """
    Emit a table of (region, type, example_digits) for test harnesses.
    Only includes geographic regions (not cc=800/888/... non-geo entities)
    so default_region-based parsing is meaningful.
    """
    lines: list[str] = []
    lines.append("/* AUTO-GENERATED by tools/gen_metadata.py — DO NOT EDIT */")
    lines.append("/* include once inside a test file; defines RAKAM_EXAMPLES[] */")
    lines.append("")
    lines.append("typedef struct {")
    lines.append("    const char *region;")
    lines.append("    uint16_t    country_code;")
    lines.append("    const char *type;")
    lines.append("    const char *national;")
    lines.append("} rakam_example_t;")
    lines.append("")
    lines.append("static const rakam_example_t RAKAM_EXAMPLES[] = {")
    for r in regions:
        if len(r.region_id) != 2:
            continue  # skip "001" non-geo
        for typ, digits in r.examples.items():
            if not digits.isascii() or not digits.isdigit():
                continue
            lines.append(
                f'    {{ "{r.region_id}", {r.country_code}, '
                f'"{typ}", "{digits}" }},'
            )
    lines.append("};")
    lines.append("")
    lines.append("static const size_t RAKAM_EXAMPLES_COUNT ="
                 " sizeof(RAKAM_EXAMPLES) / sizeof(RAKAM_EXAMPLES[0]);")
    lines.append("")
    out_path.write_text("\n".join(lines))


# ── cli ────────────────────────────────────────────────────────────────────

def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--xml", required=True, type=Path,
                    help="PhoneNumberMetadata.xml")
    ap.add_argument("--out-dir", required=True, type=Path,
                    help="directory for metadata.h / metadata.c")
    ap.add_argument("--only", nargs="*",
                    help="restrict to region IDs (e.g. TR US GB)")
    args = ap.parse_args()

    regions = parse_xml(args.xml)
    alt_merged = parse_alt_formats_xml(
        args.xml.parent / "PhoneNumberAlternateFormats.xml", regions)
    if alt_merged:
        print(f"merged {alt_merged} alternate format entries",
              file=sys.stderr)
    short_rules = parse_short_numbers_xml(
        args.xml.parent / "ShortNumberMetadata.xml", regions)
    if short_rules:
        print(f"loaded {short_rules} short-number rules",
              file=sys.stderr)
    if args.only:
        keep = set(args.only)
        regions = [r for r in regions if r.region_id in keep]
    regions.sort(key=lambda r: (r.country_code, 0 if r.main_for_code else 1, r.region_id))

    args.out_dir.mkdir(parents=True, exist_ok=True)
    emit_header(args.out_dir / "metadata.h")
    emit_source(regions, "metadata.h", args.out_dir / "metadata.c",
                args.xml.parent)
    emit_examples(regions, args.out_dir / "examples.inc")

    print(f"wrote {len(regions)} regions -> {args.out_dir}/metadata.{{h,c}} + examples.inc",
          file=sys.stderr)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
