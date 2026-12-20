#!/usr/bin/env python3
"""Generate THIRD_PARTY_NOTICES.md from pinned PDFium sources and build output."""

from __future__ import annotations

import argparse
import collections
import hashlib
import re
import shutil
import subprocess
import sys
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parent.parent

LICENSED_COMPONENTS = [
    {
        "name": "PDFium",
        "license_summary": "BSD-3-Clause and Apache-2.0",
        "source_label": "PDFium and its bundled build configuration",
        "license_files": ["LICENSE"],
        "object_prefixes": ["obj/core/", "obj/fpdfsdk/", "obj/fxjs/"],
    },
    {
        "name": "Abseil",
        "license_summary": "Apache-2.0",
        "source_label": "third_party/abseil-cpp",
        "license_files": ["third_party/abseil-cpp/LICENSE"],
        "object_prefixes": ["obj/third_party/abseil-cpp/"],
    },
    {
        "name": "Anti-Grain Geometry",
        "license_summary": "Anti-Grain Geometry 2.3 permissive license",
        "source_label": "third_party/agg23",
        "license_files": ["third_party/agg23/copying"],
        "object_prefixes": ["obj/third_party/fx_agg/"],
    },
    {
        "name": "fast_float",
        "license_summary": "MIT",
        "source_label": "third_party/fast_float/src (header-only)",
        "license_files": ["third_party/fast_float/src/LICENSE-MIT"],
        "object_prefixes": [],
        "header_only_note": (
            "Header-only; included by compiled PDFium sources in "
            "core/fxcrt/fx_extension.cpp and core/fxcrt/fx_string.cpp."
        ),
    },
    {
        "name": "FreeType",
        "license_summary": "FreeType License (FTL)",
        "source_label": "third_party/freetype/src",
        "license_files": [
            "third_party/freetype/src/docs/FTL.TXT",
            "third_party/freetype/src/LICENSE.TXT",
        ],
        "object_prefixes": ["obj/third_party/fx_freetype/"],
    },
    {
        "name": "HarfBuzz",
        "license_summary": "HarfBuzz Old MIT license and Microsoft USE data license",
        "source_label": "third_party/harfbuzz/src",
        "license_files": [
            "third_party/harfbuzz/src/COPYING",
            "third_party/harfbuzz/src/src/ms-use/COPYING",
        ],
        "object_prefixes": ["obj/third_party/harfbuzz/"],
    },
    {
        "name": "ICU",
        "license_summary": "Unicode License V3",
        "source_label": "third_party/icu",
        "license_files": ["third_party/icu/LICENSE"],
        "object_prefixes": ["obj/third_party/icu/"],
    },
    {
        "name": "Little CMS",
        "license_summary": "MIT",
        "source_label": "third_party/lcms",
        "license_files": ["third_party/lcms/LICENSE"],
        "object_prefixes": ["obj/third_party/fx_lcms2/"],
    },
    {
        "name": "libjpeg-turbo",
        "license_summary": "IJG License and BSD-3-Clause License",
        "source_label": "third_party/libjpeg_turbo",
        "license_files": ["third_party/libjpeg_turbo/LICENSE.md.chromium"],
        "object_prefixes": ["obj/third_party/libjpeg_turbo/"],
    },
    {
        "name": "OpenJPEG",
        "license_summary": "BSD-2-Clause",
        "source_label": "third_party/libopenjpeg",
        "license_files": ["third_party/libopenjpeg/LICENSE"],
        "object_prefixes": ["obj/third_party/fx_libopenjpeg/"],
    },
    {
        "name": "zlib",
        "license_summary": "zlib License",
        "source_label": "third_party/zlib",
        "license_files": ["third_party/zlib/LICENSE"],
        "object_prefixes": ["obj/third_party/zlib/"],
    },
]

REQUIRED_GN_ARGS = {
    "is_debug": "false",
    "use_remoteexec": "false",
    "pdf_is_standalone": "true",
    "pdf_is_complete_lib": "true",
    "is_component_build": "false",
    "pdf_enable_v8": "false",
    "pdf_enable_xfa": "false",
    "pdf_use_skia": "false",
    "pdf_enable_fontations": "false",
    "pdf_enable_brotli": "false",
    "use_sysroot": "false",
    "clang_use_chrome_plugins": "false",
    "use_custom_libcxx": "false",
    "use_custom_libcxx_for_host": "false",
    "use_lld": "false",
    "use_glib": "false",
    "pdf_use_partition_alloc": "false",
    "use_safe_libstdcxx": "false",
}


def fail(message: str) -> "NoReturn":
    raise SystemExit(f"error: {message}")


def read_pinned_revision() -> str:
    pin_file = REPO_ROOT / "scripts" / "pdfium-pin.sh"
    text = pin_file.read_text(encoding="utf-8")
    match = re.search(r'^PDFIUM_REVISION="([0-9a-f]{40})"$', text, re.MULTILINE)
    if not match:
        fail(f"could not read PDFIUM_REVISION from {pin_file}")
    return match.group(1)


def check_source_checkout(pdfium_root: Path, pinned_revision: str) -> None:
    if not (pdfium_root / ".git").exists():
        fail(f"{pdfium_root} is not a PDFium git checkout; run scripts/build-pdfium.sh")

    actual = subprocess.check_output(
        ["git", "-C", str(pdfium_root), "rev-parse", "HEAD"], text=True
    ).strip()
    if actual != pinned_revision:
        fail(
            f"PDFium checkout is at {actual}, expected pinned revision {pinned_revision}"
        )

    status = subprocess.check_output(
        ["git", "-C", str(pdfium_root), "status", "--porcelain"], text=True
    ).strip()
    if status:
        fail(
            "PDFium checkout has local changes; notices must come from the pinned source"
        )


def parse_gn_args(args_file: Path) -> dict[str, str]:
    if not args_file.is_file():
        fail(f"missing build arguments file: {args_file}")
    result: dict[str, str] = {}
    for raw_line in args_file.read_text(encoding="utf-8").splitlines():
        line = raw_line.split("#", 1)[0].strip()
        if not line or "=" not in line:
            continue
        key, value = line.split("=", 1)
        result[key.strip()] = value.strip()
    return result


def check_gn_args(out_dir: Path) -> None:
    actual = parse_gn_args(out_dir / "args.gn")
    for key, expected in REQUIRED_GN_ARGS.items():
        if actual.get(key) != expected:
            fail(
                f"unexpected GN argument {key}={actual.get(key)!r}; "
                f"expected {expected!r} in {out_dir / 'args.gn'}"
            )


def archive_objects(ninja_file: Path) -> list[str]:
    if not ninja_file.is_file():
        fail(f"missing PDFium Ninja file: {ninja_file}")
    text = ninja_file.read_text(encoding="utf-8")
    text = re.sub(r"\$\r?\n", "", text)
    match = re.search(r"^build obj/libpdfium\.a: alink (.+)$", text, re.MULTILINE)
    if not match:
        fail(f"could not find obj/libpdfium.a inputs in {ninja_file}")
    inputs = match.group(1).split("|", 1)[0]
    objects = [
        token
        for token in inputs.split()
        if token.startswith("obj/") and token.endswith(".o")
    ]
    if not objects:
        fail(f"no object files listed for obj/libpdfium.a in {ninja_file}")
    return objects


def verify_compiled_inventory(
    out_dir: Path, objects: list[str], pdfium_root: Path
) -> tuple[dict[str, int], list[tuple[str, int]]]:
    counts: collections.Counter[str] = collections.Counter()
    unmatched: list[str] = []

    for obj in objects:
        for component in LICENSED_COMPONENTS:
            if any(obj.startswith(prefix) for prefix in component["object_prefixes"]):
                counts[component["name"]] += 1
                break
        else:
            unmatched.append(obj)

    if unmatched:
        sample = ", ".join(unmatched[:5])
        fail(f"unaccounted compiled objects in libpdfium.a: {sample}")

    archive = out_dir / "obj" / "libpdfium.a"
    if not archive.is_file():
        fail(f"missing built PDFium archive: {archive}")

    ar_tool = shutil.which("ar")
    if ar_tool is None:
        fail("the 'ar' tool is required to audit libpdfium.a")

    members = subprocess.check_output([ar_tool, "t", str(archive)], text=True).splitlines()
    expected_members = collections.Counter(Path(obj).name for obj in objects)
    actual_members = collections.Counter(members)
    if expected_members != actual_members:
        fail(f"archive members in {archive} do not match the GN link inputs")

    fast_float_sources = [
        pdfium_root / "core" / "fxcrt" / "fx_extension.cpp",
        pdfium_root / "core" / "fxcrt" / "fx_string.cpp",
    ]
    for source in fast_float_sources:
        if "third_party/fast_float/" not in source.read_text(encoding="utf-8"):
            fail(
                f"fast_float inventory assumption changed; {source} no longer includes it"
            )

    header_only = [
        (component["name"], 0)
        for component in LICENSED_COMPONENTS
        if component.get("header_only_note")
    ]
    return dict(counts), header_only


def verify_staged_archive(out_dir: Path) -> None:
    staged = REPO_ROOT / "build" / "pdfium" / "lib" / "libpdfium.a"
    built = out_dir / "obj" / "libpdfium.a"
    if not staged.is_file():
        return

    def digest(path: Path) -> str:
        hasher = hashlib.sha256()
        with path.open("rb") as stream:
            for chunk in iter(lambda: stream.read(1024 * 1024), b""):
                hasher.update(chunk)
        return hasher.hexdigest()

    if digest(staged) != digest(built):
        fail(
            f"{staged} differs from {built}; rerun scripts/build-pdfium.sh before "
            "generating notices"
        )


def fenced_text(text: str) -> str:
    tilde_runs = [len(match.group(0)) for match in re.finditer(r"~+", text)]
    fence = "~" * max(4, (max(tilde_runs) + 1) if tilde_runs else 4)
    return f"{fence}text\n{text.rstrip()}\n{fence}"


def render_notices(
    pdfium_root: Path,
    pinned_revision: str,
    counts: dict[str, int],
    header_only: list[tuple[str, int]],
) -> str:
    lines: list[str] = [
        "# Third-Party Notices",
        "",
        "This file is generated by `scripts/generate-third-party-notices.py` from the",
        "pinned PDFium source checkout and the object inventory of the built",
        "`libpdfium.a` that is linked into `offline-pdf-worker`. Do not edit it by hand.",
        "",
        "## PDFium build",
        "",
        f"- PDFium revision: `{pinned_revision}`",
        "- Compiled configuration: V8 disabled, XFA disabled, Skia disabled,",
        "  Fontations disabled, Brotli disabled, custom libc++ disabled, GLib disabled,",
        "  PartitionAlloc disabled, safe libstdc++ disabled, sysroot disabled, and LLD",
        "  disabled.",
        "- Source checkout location during build: `build/pdfium-src/pdfium` (ignored by",
        "  Git; reproducible with `scripts/build-pdfium.sh`).",
        "- The build tools (GN, Ninja, Clang) and test-only dependencies are not",
        "  compiled into the static library or distributed worker.",
        "",
        "## Required notices",
        "",
        "- FreeType: portions of this software are based in part on the work of the",
        "  FreeType Team (https://freetype.org).",
        "- libjpeg-turbo: this software is based in part on the work of the Independent",
        "  JPEG Group.",
        "- Qt 6 is linked dynamically under LGPLv3; packaged distributions must include",
        "  the applicable Qt notices and relinking information.",
        "",
        "## Compiled components",
        "",
        "| Component | License | Compiled objects | Source |",
        "|---|---|---:|---|",
    ]

    for component in LICENSED_COMPONENTS:
        name = component["name"]
        if component.get("header_only_note"):
            object_text = "header-only"
        else:
            object_text = str(counts[name])
        lines.append(
            f"| {name} | {component['license_summary']} | {object_text} | "
            f"`{component['source_label']}` |"
        )

    lines.extend(["", "## License texts", ""])

    for component in LICENSED_COMPONENTS:
        lines.extend(
            [
                f"### {component['name']}",
                "",
                f"License: {component['license_summary']}",
                "",
            ]
        )
        if component.get("header_only_note"):
            lines.extend([component["header_only_note"], ""])

        for license_rel in component["license_files"]:
            license_path = pdfium_root / license_rel
            if not license_path.is_file():
                fail(f"missing license file in pinned source: {license_path}")
            license_text = license_path.read_text(encoding="utf-8")
            lines.extend(
                [
                    f"Source file: `{license_rel}`",
                    "",
                    fenced_text(license_text),
                    "",
                ]
            )

    lines.extend(
        [
            "## Dynamic dependencies",
            "",
            "Qt 6 is linked dynamically by the application and is not part of the",
            "PDFium notice set above. Packaged distributions must include the",
            "applicable Qt LGPLv3 notices and relinking information.",
            "",
        ]
    )
    return "\n".join(lines)


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument(
        "--pdfium-root",
        type=Path,
        default=REPO_ROOT / "build" / "pdfium-src" / "pdfium",
        help="path to the pinned PDFium source checkout",
    )
    parser.add_argument(
        "--out-dir",
        type=Path,
        default=None,
        help="GN output directory (default: <pdfium-root>/out/offlinepdf)",
    )
    parser.add_argument(
        "--output",
        type=Path,
        default=REPO_ROOT / "THIRD_PARTY_NOTICES.md",
        help="path of the generated notice file",
    )
    parser.add_argument(
        "--check",
        action="store_true",
        help="verify the output is up to date instead of writing it",
    )
    args = parser.parse_args()

    pdfium_root = args.pdfium_root.resolve()
    out_dir = (
        args.out_dir.resolve()
        if args.out_dir is not None
        else pdfium_root / "out" / "offlinepdf"
    )
    output = args.output.resolve()

    pinned_revision = read_pinned_revision()
    check_source_checkout(pdfium_root, pinned_revision)
    check_gn_args(out_dir)
    objects = archive_objects(out_dir / "obj" / "pdfium.ninja")
    counts, header_only = verify_compiled_inventory(out_dir, objects, pdfium_root)
    verify_staged_archive(out_dir)

    rendered = render_notices(pdfium_root, pinned_revision, counts, header_only)

    if args.check:
        if not output.is_file() or output.read_text(encoding="utf-8") != rendered:
            print(
                f"{output} is out of date; run scripts/generate-third-party-notices.py",
                file=sys.stderr,
            )
            return 1
        print(f"{output} is up to date")
        return 0

    with output.open("w", encoding="utf-8", newline="\n") as stream:
        stream.write(rendered)
    print(f"Wrote {output}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
