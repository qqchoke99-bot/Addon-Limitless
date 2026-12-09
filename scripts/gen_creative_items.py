#!/usr/bin/env python3
"""Generate one Bedrock item definition per TaCZ pack entry.

The Windows port shares three item definitions (`tacz:modern_kinetic_gun`,
`tacz:ammo`, `tacz:attachment`) and injects every gun as a separate creative
entry from native code (`CreativeItemInitializer::initializeFromCraftingItemCatalog`).
Bedrock on Android has no such injection point available to a preload-native mod,
so this script does the same job declaratively: every non-hidden pack entry gets
its own `minecraft:item` definition, its own icon in the resource pack atlas and
its own display-name key.

The generated identifier is `tacz:<kind>_<pack path>` (e.g. `tacz:gun_ak47`),
which keeps Bedrock's identifier rules happy even for ammo whose path starts
with a digit (`tacz:ammo_762x39`). The Android layer maps the identifier back to
the pack identity by stripping the kind prefix.

Inputs come from `tacz_catalog_dump`, so the generated pack can never drift from
what the native layer resolves.

Display names are written as literal strings instead of lang keys. A
`minecraft:display_name` that points at a lang key (`tacz.gun.ak47.name`) only
resolves while the resource pack is loaded; when it is not, Bedrock falls back to
`item.<identifier>` (`item.tacz:ak47`) — which is exactly the raw key that showed
up on device. A literal name has no such dependency, and the `texts/*.lang`
entries stay in the pack for the resource-pack path we want to work anyway.
"""

import argparse
import json
import os
import shutil
import sys

FORMAT_VERSION = "1.21.80"
# Script API v2 custom components require item format 1.21.90.
SCRIPT_ITEM_FORMAT_VERSION = "1.21.90"

# catalog "kind" -> (identifier prefix, texture prefix)
KINDS = {
    "tacz:modern_kinetic_gun": ("gun", "tacz_gun"),
    "tacz:ammo": ("ammo", "tacz_ammo"),
    "tacz:attachment": ("attachment", "tacz_attachment"),
}

STACK_SIZES = {
    "tacz:modern_kinetic_gun": 1,
    "tacz:ammo": 64,
    "tacz:attachment": 1,
}

CREATIVE_CATEGORY = "equipment"


def bedrock_identifier(kind, path):
    return "tacz:%s_%s" % (KINDS[kind][0], path)


def texture_name(kind, path):
    return "%s_%s" % (KINDS[kind][1], path)


def safe_file_stem(identifier):
    return identifier.replace(":", "_")


def load_catalog(path):
    with open(path, "r", encoding="utf-8") as handle:
        document = json.load(handle)
    items = document.get("items")
    if not isinstance(items, list):
        raise SystemExit("catalog %s has no 'items' array" % path)
    return items


def read_lang(path):
    entries = []
    with open(path, "r", encoding="utf-8") as handle:
        for line in handle:
            stripped = line.rstrip("\n")
            if not stripped or stripped.startswith("#"):
                entries.append(stripped)
                continue
            if "=" in stripped:
                key, value = stripped.split("=", 1)
                entries.append([key, value])
            else:
                entries.append(stripped)
    return entries


def write_lang(path, entries):
    with open(path, "w", encoding="utf-8") as handle:
        for entry in entries:
            if isinstance(entry, list):
                handle.write("%s=%s\n" % (entry[0], entry[1]))
            else:
                handle.write("%s\n" % entry)


def lang_keys(entries):
    return set(entry[0] for entry in entries if isinstance(entry, list))


def ensure_lang_key(entries, key, value):
    if key in lang_keys(entries):
        return False
    # keep the file sortable: insert before the first key that sorts after `key`
    index = len(entries)
    for position, entry in enumerate(entries):
        if isinstance(entry, list) and entry[0] > key:
            index = position
            break
    entries.insert(index, [key, value])
    return True


def literal_display_name(name):
    """Make a pack display name usable as a literal Bedrock display name."""
    text = " ".join(str(name).split())
    # Legacy colour codes are client-side formatting; they mean nothing in a
    # literal name and would be shown verbatim.
    return text.replace("\u00a7", "").strip()


def build_item_document(identifier, texture, display_name, max_stack, creative_group):
    document = {
        "format_version": FORMAT_VERSION,
        "minecraft:item": {
            "description": {
                "identifier": identifier,
                # `group` is the Bedrock creative group name (an itemGroup.name.*
                # lang key); it is what puts the entry in its own tab section.
                "menu_category": {"category": CREATIVE_CATEGORY, "group": creative_group},
            },
            "components": {
                "minecraft:max_stack_size": max_stack,
                "minecraft:allow_off_hand": True,
                "minecraft:icon": {"textures": {"default": texture}},
                "minecraft:display_name": {"value": display_name},
            },
        },
    }
    if identifier.startswith("tacz:gun_"):
        document["format_version"] = SCRIPT_ITEM_FORMAT_VERSION
        components = document["minecraft:item"]["components"]
        components["minecraft:use_modifiers"] = {"use_duration": 72000, "movement_modifier": 1.0}
        components["minecraft:use_animation"] = "none"
        # Bedrock's own touch use button can appear while looking at an entity.
        # This is separate from the native TaCZ overlay, which is not bridged yet.
        components["minecraft:interact_button"] = True
        components["tacz:script_fire"] = {}
    return document


GENERIC_CARRIER_ITEMS = ("modern_kinetic_gun", "ammo", "attachment")


def hideGenericCarrierItems(bp_items):
    """Keep the three generic carrier items out of the creative inventory.

    Every pack entry now has its own item definition (see `KINDS`); the generic
    `tacz:modern_kinetic_gun` / `tacz:ammo` / `tacz:attachment` definitions are
    what the native layer materialises a stack from, and showing them would add
    three nameless "TACZ Gun"-style entries next to the 206 real ones.
    """
    for stem in GENERIC_CARRIER_ITEMS:
        path = os.path.join(bp_items, stem + ".json")
        if not os.path.isfile(path):
            continue
        with open(path, "r", encoding="utf-8") as handle:
            document = json.load(handle)
        document["minecraft:item"]["description"]["menu_category"] = {"category": "none"}
        with open(path, "w", encoding="utf-8") as handle:
            json.dump(document, handle, indent=2, ensure_ascii=False)
            handle.write("\n")


def main():
    repository = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--catalog", required=True, help="tacz_catalog_dump JSON")
    parser.add_argument("--pack-dir", default=os.path.join(repository, "packs/gunpacks/tacz_default_gun"))
    parser.add_argument("--bp-items", default=os.path.join(repository, "packs/behavior_packs/tacz_bp/items"))
    parser.add_argument("--rp-textures", default=os.path.join(repository, "packs/resource_packs/tacz_rp/textures"))
    parser.add_argument("--rp-texts", default=os.path.join(repository, "packs/resource_packs/tacz_rp/texts"))
    parser.add_argument("--write", action="store_true", help="write files (default: report only)")
    args = parser.parse_args()

    items = load_catalog(args.catalog)
    atlas_path = os.path.join(args.rp_textures, "item_texture.json")
    with open(atlas_path, "r", encoding="utf-8") as handle:
        atlas = json.load(handle)
    texture_data = atlas.setdefault("texture_data", {})

    locales = sorted(
        name for name in os.listdir(args.rp_texts) if name.endswith(".lang")
    )
    langs = {name: read_lang(os.path.join(args.rp_texts, name)) for name in locales}

    generated = 0
    skipped_hidden = 0
    missing_icons = []
    for entry in items:
        kind = entry["kind"]
        if kind not in KINDS:
            continue
        if entry.get("hidden"):
            skipped_hidden += 1
            continue
        identity = entry["id"].split(":", 1)[1]
        identifier = bedrock_identifier(kind, identity)
        texture = texture_name(kind, identity)
        name_key = entry["name_key"]
        display_name = entry.get("name") or name_key

        source_icon = os.path.join(args.pack_dir, entry["icon"])
        if not os.path.isfile(source_icon):
            missing_icons.append(entry["icon"])
            continue
        target_icon = os.path.join(args.rp_textures, "items", texture + ".png")

        document = build_item_document(
            identifier, texture, literal_display_name(display_name),
            STACK_SIZES[kind], entry["creative_group"])
        item_path = os.path.join(args.bp_items, safe_file_stem(identifier) + ".json")
        if args.write:
            os.makedirs(os.path.dirname(item_path), exist_ok=True)
            with open(item_path, "w", encoding="utf-8") as handle:
                json.dump(document, handle, indent=2, ensure_ascii=False)
                handle.write("\n")
            os.makedirs(os.path.dirname(target_icon), exist_ok=True)
            shutil.copyfile(source_icon, target_icon)
            texture_data[texture] = {"textures": "textures/items/%s" % texture}
            for name in locales:
                ensure_lang_key(langs[name], name_key, display_name)
        generated += 1

    if args.write:
        hideGenericCarrierItems(args.bp_items)
        with open(atlas_path, "w", encoding="utf-8") as handle:
            json.dump(atlas, handle, indent=2, ensure_ascii=False)
            handle.write("\n")
        for name in locales:
            write_lang(os.path.join(args.rp_texts, name), langs[name])

    print(
        "creative items: %d generated, %d hidden skipped, %d missing icons, %d locales"
        % (generated, skipped_hidden, len(missing_icons), len(locales))
    )
    for icon in missing_icons:
        print("  missing icon: %s" % icon)
    return 1 if missing_icons else 0


if __name__ == "__main__":
    sys.exit(main())
