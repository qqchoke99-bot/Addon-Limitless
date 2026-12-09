#!/usr/bin/env python3
"""Generate the Android script fallback's limited stats from the TaCZ default pack.

This does not run TaCZ's Lua scripts or replace the native port. It supplies a
small authoritative Bedrock Script API fallback until that port is usable.
"""
import argparse
import json
import math
from pathlib import Path


def json_with_comments(path):
    # TaCZ's JSON permits // and /* */ comments. Strip them without altering
    # quoted strings or escapes, then use the standard JSON parser.
    text = path.read_text(encoding="utf-8-sig")
    out = []
    i = 0
    quoted = False
    while i < len(text):
        ch = text[i]
        if quoted:
            out.append(ch)
            if ch == "\\" and i + 1 < len(text):
                i += 1
                out.append(text[i])
            elif ch == '"':
                quoted = False
        elif ch == '"':
            quoted = True
            out.append(ch)
        elif text[i:i + 2] == "//":
            i = text.find("\n", i)
            if i < 0:
                break
            out.append("\n")
        elif text[i:i + 2] == "/*":
            end = text.find("*/", i + 2)
            if end < 0:
                raise ValueError(f"unterminated comment in {path}")
            out.append(" ")
            i = end + 1
        else:
            out.append(ch)
        i += 1
    return json.loads("".join(out))


def finite(value, default, minimum, maximum):
    if not isinstance(value, (int, float)) or isinstance(value, bool) or not math.isfinite(value):
        return default
    return max(minimum, min(maximum, value))


def generate(pack, item_dir):
    result = {}
    for item in sorted(item_dir.glob("tacz_gun_*.json")):
        name = item.stem.removeprefix("tacz_gun_")
        index = json_with_comments(pack / "data/tacz/index/guns" / (name + ".json"))
        data_id = index.get("data", "")
        ns, sep, path = data_id.partition(":")
        if not sep or ns != "tacz" or not path or "/" in path or ".." in path:
            raise ValueError(f"unsupported gun data id {data_id!r} for {name}")
        data = json_with_comments(pack / "data" / ns / "data/guns" / (path + ".json"))
        bullet = data.get("bullet") or {}
        extra = bullet.get("extra_damage") or {}
        table = []
        for pair in extra.get("damage_adjust") or []:
            distance = pair.get("distance")
            if distance == "infinite":
                distance = 1000000
            table.append([finite(distance, 1000000, 0, 1000000),
                          finite(pair.get("damage"), 0, 0, 2048)])
        ammo = data.get("ammo", "")
        if not isinstance(ammo, str) or not ammo.startswith("tacz:"):
            ammo = ""
        elif not all(c.islower() or c.isdigit() or c == "_" for c in ammo[5:]):
            ammo = ""
        reload_data = data.get("reload") or {}
        result["tacz:gun_" + name] = {
            "ammo": "tacz:ammo_" + ammo[5:] if ammo else "",
            "capacity": int(finite(data.get("ammo_amount"), 30, 1, 512)),
            "rpm": finite(data.get("rpm"), 300, 1, 1200),
            "damage": finite(bullet.get("damage"), 5, 0, 2048),
            "damageTable": table,
            "pellets": int(finite(bullet.get("bullet_amount"), 1, 1, 32)),
            "range": finite((bullet.get("speed") or 5) * (bullet.get("life") or 10) * 2, 64, 1, 128),
            "spread": finite((data.get("inaccuracy") or {}).get("stand"), 0, 0, 20),
            "feed": reload_data.get("type", "magazine"),
            "automatic": bool(data.get("fire_mode") and data["fire_mode"][0] == "auto"),
        }
    return result


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--pack", type=Path, required=True)
    parser.add_argument("--items", type=Path, default=Path("packs/behavior_packs/tacz_bp/items"))
    parser.add_argument("--output", type=Path, default=Path("packs/behavior_packs/tacz_bp/scripts/gun_stats.js"))
    args = parser.parse_args()
    stats = generate(args.pack, args.items)
    if not stats:
        raise SystemExit("no generated gun items")
    args.output.parent.mkdir(parents=True, exist_ok=True)
    args.output.write_text("// Generated from TaCZ Bedrock v1.2.0-beta.1 gun data.\nexport const GUNS = " +
                           json.dumps(stats, indent=2, ensure_ascii=False, sort_keys=True) + ";\n", encoding="utf-8")
    print(f"wrote stats for {len(stats)} guns to {args.output}")


if __name__ == "__main__":
    main()
