#!/usr/bin/env python3
"""Generate TaczBuiltinAssets.h from resources/tacz.

This mirrors the `tacz.builtin_assets` xmake rule from the upstream Windows port
so the Android mod embeds exactly the same fallback assets (default animation
state machines, the 20 built-in languages, recipes, block/item textures and
Bedrock models).
"""
import argparse
import os
import re
import sys


def ident(name: str) -> str:
    return re.sub(r"[^0-9A-Za-z_]", "_", name)


def raw_text(text: str) -> str:
    # The upstream rule uses R"tacz_asset(...)tacz_asset"; make sure the payload
    # can never terminate the literal early.
    if ')tacz_asset"' in text:
        raise SystemExit("asset contains the raw-string terminator")
    return 'R"tacz_asset(' + text + ')tacz_asset"'


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--resources", required=True, help="path to resources/tacz")
    ap.add_argument("--output", required=True, help="header to write")
    args = ap.parse_args()

    root = os.path.abspath(args.resources)
    out_dir = os.path.dirname(os.path.abspath(args.output))
    os.makedirs(out_dir, exist_ok=True)

    parts = [
        "#pragma once\n#include <cstddef>\nnamespace tacz::pack::builtin {\n"
    ]

    for name, ext in (
        ("rifle_default", ".animation.json"),
        ("pistol_default", ".animation.json"),
        ("default_state_machine", ".lua"),
    ):
        with open(os.path.join(root, name + ext), "r", encoding="utf-8") as fh:
            parts.append(
                "inline constexpr char %s[] = %s;\n" % (name, raw_text(fh.read()))
            )

    lang_files = sorted(
        os.path.join(root, "lang", f)
        for f in os.listdir(os.path.join(root, "lang"))
        if f.endswith(".json")
    )
    for path in lang_files:
        code = os.path.basename(path)[:-5]
        with open(path, "r", encoding="utf-8") as fh:
            parts.append(
                "inline constexpr char lang_%s[] = %s;\n"
                % (ident(code), raw_text(fh.read()))
            )
    parts.append(
        "struct LangAsset { char const* code; char const* path; char const* text; };\n"
        "inline constexpr LangAsset langs[] = {\n"
    )
    for path in lang_files:
        code = os.path.basename(path)[:-5]
        parts.append(
            '{"%s","assets/tacz/lang/%s.json",lang_%s},\n'
            % (code, code, ident(code))
        )
    parts.append("};\n")

    recipe_root = os.path.join(root, "data", "recipes")
    recipe_files = []
    for dirpath, _dirnames, filenames in os.walk(recipe_root):
        for f in sorted(filenames):
            if f.endswith(".json"):
                recipe_files.append(os.path.join(dirpath, f))
    recipe_files.sort()
    for i, path in enumerate(recipe_files, start=1):
        with open(path, "r", encoding="utf-8") as fh:
            parts.append(
                "inline constexpr char recipe_%d[] = %s;\n" % (i, raw_text(fh.read()))
            )
    parts.append(
        "struct RecipeAsset { char const* ns; char const* idPath; char const* path; char const* text; };\n"
        "inline constexpr RecipeAsset recipes[] = {\n"
    )
    for i, path in enumerate(recipe_files, start=1):
        rel = os.path.relpath(path, recipe_root).replace(os.sep, "/")[:-5]
        parts.append(
            '{"tacz","%s","data/tacz/recipes/%s.json",recipe_%d},\n'
            % (rel, rel, i)
        )
    parts.append("};\n")

    images = []
    tex_root = os.path.join(root, "textures")
    for dirpath, _dirnames, filenames in os.walk(tex_root):
        for f in sorted(filenames):
            if f.endswith(".png"):
                images.append(os.path.join(dirpath, f))
    images.sort()
    for i, path in enumerate(images, start=1):
        with open(path, "rb") as fh:
            data = fh.read()
        parts.append(
            "inline constexpr unsigned char image_%d[] = {%s};\n"
            % (i, ",".join(str(b) for b in data))
        )
    parts.append(
        "struct Image { char const* path; unsigned char const* data; std::size_t size; };\n"
        "inline constexpr Image images[] = {\n"
    )
    for i, path in enumerate(images, start=1):
        rel = os.path.relpath(path, root).replace(os.sep, "/")
        parts.append(
            '{"assets/tacz/%s",image_%d,sizeof(image_%d)},\n' % (rel, i, i)
        )
    parts.append("};\n")

    models = []
    model_root = os.path.join(root, "models")
    for dirpath, _dirnames, filenames in os.walk(model_root):
        for f in sorted(filenames):
            if f.endswith(".json"):
                models.append(os.path.join(dirpath, f))
    models.sort()
    for i, path in enumerate(models, start=1):
        with open(path, "r", encoding="utf-8") as fh:
            parts.append(
                "inline constexpr char model_%d[] = %s;\n" % (i, raw_text(fh.read()))
            )
    parts.append(
        "struct TextAsset { char const* path; char const* text; };\n"
        "inline constexpr TextAsset models[] = {\n"
    )
    for i, path in enumerate(models, start=1):
        rel = os.path.relpath(path, root).replace(os.sep, "/")
        parts.append('{"assets/tacz/%s",model_%d},\n' % (rel, i))
    parts.append("};\n}\n")

    text = "".join(parts)
    # Only rewrite when the content changed so incremental builds stay quiet.
    if os.path.exists(args.output):
        with open(args.output, "r", encoding="utf-8") as fh:
            if fh.read() == text:
                return 0
    with open(args.output, "w", encoding="utf-8", newline="\n") as fh:
        fh.write(text)
    return 0


if __name__ == "__main__":
    sys.exit(main())
