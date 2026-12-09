// TaCZ Bedrock Android - Authoritative Server Ballistics, Workbenches (199 recipes),
// Ammo Box Storage UI, Shooting Target / Target Minecart Telemetry, Survival Attachment Swap,
// Contextual Refit HUD Hiding & Config Sync (v1.6.0 M12)
// Uses stable @minecraft/server 1.16.0 + @minecraft/server-ui 1.3.0 (no Beta APIs toggle required).
import * as MC from "@minecraft/server";
const { world, system, EntityDamageCause, ItemStack } = MC;
import { ActionFormData, ModalFormData, FormCancelationReason } from "@minecraft/server-ui";
import { TACZ_RECIPES } from "./recipes.js";

// M12: Hide all vanilla HUD elements EXCEPT Hotbar (and top perspective/emotes/chat/pause menu,
// which Bedrock preserves automatically when hiding touch_controls).
function applyRefitVanillaHud(player, hide) {
    if (!isEntityValid(player)) return;
    const osd = player.onScreenDisplay;
    if (!hide) {
        try {
            if (osd && typeof osd.resetHudElements === "function") {
                osd.resetHudElements();
                return;
            }
        } catch {
            // Fall through to /hud command
        }
        try { player.runCommand("hud @s reset all"); } catch {}
        return;
    }
    const keys = [
        "Crosshair", "Health", "Hunger", "Armor", "AirBubbles",
        "HorseHealth", "ItemText", "PaperDoll", "ProgressBar",
        "StatusEffects", "ToolTips", "TouchControls",
    ];
    try {
        const hv = MC.HudVisibility;
        const he = MC.HudElement;
        if (osd && typeof osd.setHudVisibility === "function" && hv && he) {
            const elems = [];
            for (const k of keys) {
                if (he[k] !== undefined) elems.push(he[k]);
            }
            if (elems.length > 0) {
                osd.setHudVisibility(hv.Hide, elems);
                return;
            }
        }
    } catch {
        // Fall through to /hud command
    }
    const cmdNames = [
        "crosshair", "health", "hunger", "armor", "air_bubbles",
        "horse_health", "item_text", "paperdoll", "progress_bar",
        "status_effects", "tooltips", "touch_controls",
    ];
    for (const el of cmdNames) {
        try { player.runCommand(`hud @s hide ${el}`); } catch {}
    }
}

try {
    world.afterEvents.playerSpawn.subscribe((ev) => {
        if (ev?.player) {
            system.runTimeout(() => applyRefitVanillaHud(ev.player, false), 5);
        }
    });
} catch {}

const MAX_ACTIVE_BULLETS = 160;
const TICK_DT = 0.05; // 20 TPS -> 50 ms per server tick
const MAX_FLIGHT_TICKS = 60; // 3.0 seconds
const DEG_TO_RAD = Math.PI / 180.0;

// Live server config synced from native ModMenu V2 via `/scriptevent tacz:cfg ...`
const cfg = {
    destroyGlass: true,
    explosiveBreaksBlocks: false,
    igniteBlock: true,
    igniteEntity: true,
    creativeConsumeAmmo: false,
    soundAlertDistance: 64,
    targetSoundDistance: 128,
    damageCounterResetSec: 5,
    hitMarkerEnable: true,
    killAmountEnable: true,
};

/** @type {Array<any>} */
const bullets = [];
/** @type {Set<string>} */
const greetedPlayers = new Set();
/** @type {Map<string, number>} */
const lastInteractTick = new Map();
/** @type {Map<string, {total:number, hits:number, firstTick:number, lastTick:number, bullseyes:number}>} */
const targetStats = new Map();

// ---------------------------------------------------------------------------
// Tag & Direct Item Resolution for ALL 199 upstream gunpack recipes
// ---------------------------------------------------------------------------
const TAG_ITEMS = {
    "forge:dusts/glowstone": ["minecraft:glowstone_dust"],
    "forge:dusts/redstone": ["minecraft:redstone"],
    "forge:gems/amethyst": ["minecraft:amethyst_shard"],
    "forge:gems/diamond": ["minecraft:diamond"],
    "forge:gems/lapis": ["minecraft:lapis_lazuli"],
    "forge:gems/quartz": ["minecraft:quartz"],
    "forge:gunpowder": ["minecraft:gunpowder"],
    "forge:ingots/copper": ["minecraft:copper_ingot"],
    "forge:ingots/gold": ["minecraft:gold_ingot"],
    "forge:ingots/iron": ["minecraft:iron_ingot"],
    "forge:ingots/netherite": ["minecraft:netherite_ingot"],
    "forge:leather": ["minecraft:leather"],
    "forge:nuggets/iron": ["minecraft:iron_nugget"],
    "forge:rods/blaze": ["minecraft:blaze_rod"],
    "forge:rods/wooden": ["minecraft:stick"],
    "forge:glass": [
        "minecraft:glass", "minecraft:tinted_glass", "minecraft:glass_pane",
        "minecraft:white_stained_glass", "minecraft:light_gray_stained_glass", "minecraft:gray_stained_glass",
        "minecraft:black_stained_glass", "minecraft:brown_stained_glass", "minecraft:red_stained_glass",
        "minecraft:orange_stained_glass", "minecraft:yellow_stained_glass", "minecraft:lime_stained_glass",
        "minecraft:green_stained_glass", "minecraft:cyan_stained_glass", "minecraft:light_blue_stained_glass",
        "minecraft:blue_stained_glass", "minecraft:purple_stained_glass", "minecraft:magenta_stained_glass",
        "minecraft:pink_stained_glass", "minecraft:stained_glass",
    ],
    "minecraft:logs": [
        "minecraft:oak_log", "minecraft:spruce_log", "minecraft:birch_log", "minecraft:jungle_log",
        "minecraft:acacia_log", "minecraft:dark_oak_log", "minecraft:mangrove_log", "minecraft:cherry_log",
        "minecraft:pale_oak_log", "minecraft:crimson_stem", "minecraft:warped_stem",
        "minecraft:stripped_oak_log", "minecraft:stripped_spruce_log", "minecraft:stripped_birch_log",
        "minecraft:stripped_jungle_log", "minecraft:stripped_acacia_log", "minecraft:stripped_dark_oak_log",
        "minecraft:stripped_mangrove_log", "minecraft:stripped_cherry_log", "minecraft:stripped_pale_oak_log",
        "minecraft:stripped_crimson_stem", "minecraft:stripped_warped_stem",
        "minecraft:oak_wood", "minecraft:spruce_wood", "minecraft:birch_wood", "minecraft:jungle_wood",
        "minecraft:acacia_wood", "minecraft:dark_oak_wood", "minecraft:mangrove_wood", "minecraft:cherry_wood",
        "minecraft:pale_oak_wood", "minecraft:crimson_hyphae", "minecraft:warped_hyphae",
        "minecraft:log", "minecraft:log2", "minecraft:bamboo_block",
    ],
    "minecraft:planks": [
        "minecraft:oak_planks", "minecraft:spruce_planks", "minecraft:birch_planks", "minecraft:jungle_planks",
        "minecraft:acacia_planks", "minecraft:dark_oak_planks", "minecraft:mangrove_planks",
        "minecraft:cherry_planks", "minecraft:pale_oak_planks", "minecraft:bamboo_planks",
        "minecraft:crimson_planks", "minecraft:warped_planks", "minecraft:planks",
    ],
    "minecraft:wool": [
        "minecraft:white_wool", "minecraft:light_gray_wool", "minecraft:gray_wool", "minecraft:black_wool",
        "minecraft:brown_wool", "minecraft:red_wool", "minecraft:orange_wool", "minecraft:yellow_wool",
        "minecraft:lime_wool", "minecraft:green_wool", "minecraft:cyan_wool", "minecraft:light_blue_wool",
        "minecraft:blue_wool", "minecraft:purple_wool", "minecraft:magenta_wool", "minecraft:pink_wool",
        "minecraft:wool",
    ],
};

const TAG_LABELS = {
    "forge:dusts/glowstone": "Glowstone Dust",
    "forge:dusts/redstone": "Redstone",
    "forge:gems/amethyst": "Amethyst Shard",
    "forge:gems/diamond": "Diamond",
    "forge:gems/lapis": "Lapis Lazuli",
    "forge:gems/quartz": "Nether Quartz",
    "forge:glass": "Glass",
    "forge:gunpowder": "Gunpowder",
    "forge:ingots/copper": "Copper Ingot",
    "forge:ingots/gold": "Gold Ingot",
    "forge:ingots/iron": "Iron Ingot",
    "forge:ingots/netherite": "Netherite Ingot",
    "forge:leather": "Leather",
    "forge:nuggets/iron": "Iron Nugget",
    "forge:rods/blaze": "Blaze Rod",
    "forge:rods/wooden": "Stick",
    "minecraft:logs": "Any Log",
    "minecraft:planks": "Any Planks",
    "minecraft:wool": "Any Wool",
};

const CAT_LABELS = {
    // Guns
    rifle: "Assault Rifles",
    pistol: "Pistols",
    sniper: "Sniper Rifles",
    shotgun: "Shotguns",
    smg: "SMGs",
    mg: "Machine Guns (LMG)",
    dmr: "Marksman (DMR)",
    rpg: "Launchers (RPG)",
    // Attachments
    scope: "Optics & Scopes",
    muzzle: "Muzzles & Suppressors",
    stock: "Stocks",
    grip: "Foregrips",
    laser: "Tactical Lasers",
    extended_mag: "Magazines & Ammo Mods",
    // Ammo groups
    rifle_ammo: "Rifle Ammo",
    pistol_ammo: "Pistol Ammo",
    sniper_ammo: "Sniper Ammo",
    shotgun_shells: "Shotgun Shells",
    heavy_ammo: "Heavy & Launcher",
    ammo: "Ammunition",
};

function isEntityValid(e) {
    if (!e) return false;
    try {
        return typeof e.isValid === "function" ? e.isValid() : Boolean(e.isValid);
    } catch {
        return false;
    }
}

function isCreativeOrSpec(player) {
    try {
        const gm = typeof player.getGameMode === "function" ? String(player.getGameMode()).toLowerCase() : "";
        return gm === "creative" || gm === "spectator";
    } catch {
        return false;
    }
}

function isGlassBlock(typeId) {
    if (!typeId) return false;
    return (
        typeId === "minecraft:glass" ||
        typeId === "minecraft:glass_pane" ||
        typeId === "minecraft:tinted_glass" ||
        typeId === "minecraft:stained_glass" ||
        typeId === "minecraft:stained_glass_pane" ||
        typeId.endsWith("_stained_glass") ||
        typeId.endsWith("_stained_glass_pane")
    );
}

function prettyItemName(id) {
    const raw = id.includes(":") ? id.split(":").pop() : id;
    return raw.replace(/_/g, " ").replace(/\b\w/g, (c) => c.toUpperCase());
}

function matLabel(m) {
    if (m.t) return TAG_LABELS[m.t] || prettyItemName(m.t.split("/").pop());
    return prettyItemName(m.i || "unknown");
}

function matMatchesItem(m, item) {
    if (!item || !item.typeId) return false;
    const tid = item.typeId;
    if (m.i) return tid === m.i;
    if (m.t) {
        const list = TAG_ITEMS[m.t];
        if (list && list.includes(tid)) return true;
        // Fallback suffix checks for modded/future wood/wool/glass variants
        if (m.t === "minecraft:logs" && (tid.endsWith("_log") || tid.endsWith("_stem") || tid.endsWith("_wood"))) return true;
        if (m.t === "minecraft:planks" && tid.endsWith("_planks")) return true;
        if (m.t === "minecraft:wool" && tid.endsWith("_wool")) return true;
        if (m.t === "forge:glass" && isGlassBlock(tid)) return true;
        try {
            if (typeof item.hasTag === "function" && item.hasTag(m.t)) return true;
        } catch {
            // Ignore
        }
    }
    return false;
}

function countMaterial(container, m) {
    let total = 0;
    const limit = Math.min(36, container.size);
    for (let s = 0; s < limit; s++) {
        const it = container.getItem(s);
        if (it && matMatchesItem(m, it)) total += it.amount;
    }
    return total;
}

function canCraftRecipe(container, recipe, mult = 1) {
    for (const m of recipe.m) {
        if (countMaterial(container, m) < m.c * mult) return false;
    }
    return true;
}

function maxCraftableBatches(container, recipe, cap = 16) {
    let best = cap;
    for (const m of recipe.m) {
        const have = countMaterial(container, m);
        best = Math.min(best, Math.floor(have / m.c));
        if (best <= 0) return 0;
    }
    return best;
}

function consumeMaterial(container, m, amount) {
    let rem = amount;
    const limit = Math.min(36, container.size);
    for (let s = 0; s < limit && rem > 0; s++) {
        const it = container.getItem(s);
        if (!it || !matMatchesItem(m, it)) continue;
        const take = Math.min(rem, it.amount);
        rem -= take;
        if (it.amount - take <= 0) {
            container.setItem(s, undefined);
        } else {
            it.amount -= take;
            container.setItem(s, it);
        }
    }
    return rem === 0;
}

function giveOrDropItem(player, typeId, totalCount) {
    const inv = player.getComponent("minecraft:inventory")?.container;
    let rem = Math.max(1, Math.trunc(totalCount));
    while (rem > 0) {
        const probe = new ItemStack(typeId, 1);
        const maxStk = Math.max(1, Math.min(64, probe.maxAmount || 64));
        const chunk = Math.min(rem, maxStk);
        rem -= chunk;
        const stk = new ItemStack(typeId, chunk);
        let leftover = stk;
        if (inv) {
            try {
                leftover = inv.addItem(stk);
            } catch {
                leftover = stk;
            }
        }
        if (leftover && isEntityValid(player)) {
            try {
                player.dimension.spawnItem(leftover, player.location);
            } catch {
                // Ignore
            }
        }
    }
}

function normalize(v) {
    const len = Math.sqrt(v.x * v.x + v.y * v.y + v.z * v.z);
    if (!Number.isFinite(len) || len < 1e-6) return { x: 0, y: 0, z: 1 };
    return { x: v.x / len, y: v.y / len, z: v.z / len };
}

function applySpread(dir, spreadDeg) {
    if (!Number.isFinite(spreadDeg) || spreadDeg <= 0.001) return dir;
    const up = Math.abs(dir.y) > 0.96 ? { x: 1, y: 0, z: 0 } : { x: 0, y: 1, z: 0 };
    const right = normalize({
        x: dir.y * up.z - dir.z * up.y,
        y: dir.z * up.x - dir.x * up.z,
        z: dir.x * up.y - dir.y * up.x,
    });
    const orthoUp = {
        x: right.y * dir.z - right.z * dir.y,
        y: right.z * dir.x - right.x * dir.z,
        z: right.x * dir.y - right.y * dir.x,
    };
    const angle = Math.random() * Math.PI * 2.0;
    const radius = Math.tan(((Math.random() + Math.random()) * 0.5) * spreadDeg * DEG_TO_RAD);
    const sx = Math.cos(angle) * radius;
    const sy = Math.sin(angle) * radius;
    return normalize({
        x: dir.x + right.x * sx + orthoUp.x * sy,
        y: dir.y + right.y * sx + orthoUp.y * sy,
        z: dir.z + right.z * sx + orthoUp.z * sy,
    });
}

function safeParticle(dim, id, pos) {
    try {
        dim.spawnParticle(id, pos);
    } catch {
        // Ignore unloaded chunks / invalid bounds
    }
}

function safeActionBar(player, text) {
    if (!isEntityValid(player)) return;
    try {
        player.onScreenDisplay?.setActionBar(text);
    } catch {
        // Ignore
    }
}

function safeKnockback(entity, dirX, dirZ, horiz, vert) {
    if (horiz <= 0.001 && vert <= 0.001) return;
    const hl = Math.sqrt(dirX * dirX + dirZ * dirZ);
    const nx = hl > 1e-4 ? dirX / hl : 0;
    const nz = hl > 1e-4 ? dirZ / hl : 0;
    try {
        entity.applyKnockback(nx, nz, horiz, vert);
    } catch {
        try {
            entity.applyKnockback({ x: nx * horiz, z: nz * horiz }, vert);
        } catch {
            // Non-knockbackable entity
        }
    }
}

function safeHitFeedback(shooter, totalDmg, headshot, killed) {
    if (!isEntityValid(shooter)) return;
    if (killed && !cfg.killAmountEnable && !cfg.hitMarkerEnable) return;
    if (!killed && !cfg.hitMarkerEnable) return;
    try {
        if (killed) {
            shooter.playSound("note.pling", { volume: 0.65, pitch: headshot ? 1.95 : 1.55 });
        } else {
            shooter.playSound("random.orb", { volume: 0.45, pitch: headshot ? 1.85 : 1.25 });
        }
    } catch {
        // Ignore
    }
    // M14: Emit single-token native scriptevent intercepted by libtacz_bedrock.so
    // to drive authentic vanilla TaCZ KillAmount ("☠ x 01") & HitMarker (hit_marker.png).
    // Old actionbar text spam ("§c☠ KILL §e-20") is intentionally removed.
    try {
        const token = killed
            ? (headshot ? "tacz:hf_hskill" : "tacz:hf_kill")
            : (headshot ? "tacz:hf_hs" : "tacz:hf_hit");
        shooter.runCommandAsync(`scriptevent ${token} 1`);
    } catch {
        // Ignore transient command failure
    }
}

// ---------------------------------------------------------------------------
// Shooting Target & Target Minecart Range Telemetry
// ---------------------------------------------------------------------------
function recordTargetHit(key, label, dim, hitPos, shooter, rawDmg, bullseye, hsMult) {
    const nowTick = system.currentTick;
    const resetTicks = Math.max(20, cfg.damageCounterResetSec * 20);
    let st = targetStats.get(key);
    if (!st || (nowTick - st.lastTick) > resetTicks) {
        st = { total: 0, hits: 0, firstTick: nowTick, lastTick: nowTick, bullseyes: 0 };
        targetStats.set(key, st);
    }
    const effDmg = bullseye ? rawDmg * hsMult : rawDmg;
    st.total += effDmg;
    st.hits += 1;
    if (bullseye) st.bullseyes += 1;
    st.lastTick = nowTick;

    // Prune stale target records periodically
    if (targetStats.size > 128) {
        for (const [k, v] of targetStats.entries()) {
            if ((nowTick - v.lastTick) > resetTicks * 2) targetStats.delete(k);
        }
    }

    safeParticle(dim, bullseye ? "minecraft:critical_hit_emitter" : "minecraft:basic_smoke_particle", hitPos);

    let dist = 0;
    if (isEntityValid(shooter)) {
        try {
            const eye = shooter.getHeadLocation();
            const dx = hitPos.x - eye.x;
            const dy = hitPos.y - eye.y;
            const dz = hitPos.z - eye.z;
            dist = Math.sqrt(dx * dx + dy * dy + dz * dz);
        } catch {
            dist = 0;
        }
    }

    // Play authentic metallic TaCZ target hit ring sound!
    const maxDist = Math.max(16, cfg.targetSoundDistance);
    const pitch = bullseye ? 1.28 + Math.random() * 0.12 : 0.90 + Math.random() * 0.15;
    if (isEntityValid(shooter) && dist <= maxDist) {
        const vol = Math.max(0.25, Math.min(1.0, 1.0 - (dist / (maxDist * 1.25))));
        try {
            shooter.playSound("tacz.target_block_hit", { volume: vol, pitch });
        } catch {
            try {
                shooter.playSound("note.bell", { volume: vol * 0.7, pitch: pitch * 1.2 });
            } catch {
                // Ignore
            }
        }
    }

    if (isEntityValid(shooter)) {
        const elapsedSec = Math.max(0.25, (nowTick - st.firstTick) * TICK_DT);
        const dps = st.hits > 1 ? (st.total / elapsedSec) : effDmg;
        const zone = bullseye ? "§6✦ BULLSEYE" : `§b◎ ${label}`;
        safeActionBar(
            shooter,
            `${zone} §7(${dist.toFixed(1)}m) §8| §e+${effDmg.toFixed(1)} §8| §aΣ ${st.total.toFixed(1)} §7(${st.hits}x · ${dps.toFixed(1)} DPS)`
        );
    }
}

function readHealth(entity) {
    try {
        const hp = entity.getComponent("minecraft:health");
        return hp ? hp.currentValue : null;
    } catch {
        return null;
    }
}

function isDamageableTarget(target) {
    if (!isEntityValid(target)) return false;
    const typeId = target.typeId || "";
    if (typeId === "minecraft:item" || typeId === "minecraft:xp_orb" || typeId === "tacz:bullet" || typeId === "minecraft:arrow") {
        return false;
    }
    return true;
}

function applyBulletDamageNow(target, shooter, dmg, armorIgnore, headshot, hitPos, dir, knockback, igniteEnt) {
    if (!isDamageableTarget(target) || dmg <= 0.01) return false;

    const hpBefore = readHealth(target);
    const wasAlive = hpBefore === null || hpBefore > 0;
    const validShooter = isEntityValid(shooter);
    const projOpts = validShooter
        ? { cause: EntityDamageCause.projectile, damagingEntity: shooter }
        : { cause: EntityDamageCause.projectile };
    const ovOpts = validShooter
        ? { cause: EntityDamageCause.override, damagingEntity: shooter }
        : { cause: EntityDamageCause.override };

    let applied = false;
    try {
        if (armorIgnore >= 0.99) {
            applied = target.applyDamage(dmg, ovOpts);
        } else if (armorIgnore > 0.01) {
            const pierceDmg = dmg * armorIgnore;
            const normDmg = dmg - pierceDmg;
            let normOk = false;
            if (normDmg > 0.05) {
                normOk = target.applyDamage(normDmg, projOpts);
                applied = normOk || applied;
            }
            const rem = normOk ? pierceDmg : dmg;
            applied = target.applyDamage(rem, ovOpts) || applied;
        } else {
            applied = target.applyDamage(dmg, projOpts);
            if (!applied && wasAlive && isEntityValid(target)) {
                applied = target.applyDamage(dmg, ovOpts);
            }
        }
    } catch {
        try {
            applied = target.applyDamage(dmg, { cause: EntityDamageCause.override });
        } catch {
            applied = false;
        }
    }

    if (!applied) return false;

    if (igniteEnt && cfg.igniteEntity && isEntityValid(target)) {
        try {
            target.setOnFire(4, true);
        } catch {
            // Ignore
        }
    }

    if (knockback > 0.01) {
        safeKnockback(target, dir.x, dir.z, Math.min(2.2, knockback * 0.42), Math.min(0.42, 0.10 + knockback * 0.07));
    }

    let killed = false;
    if (wasAlive) {
        if (!isEntityValid(target)) {
            killed = true;
        } else {
            const hpAfter = readHealth(target);
            if (hpAfter !== null && hpAfter <= 0) killed = true;
        }
    }

    try {
        safeParticle(target.dimension, headshot ? "minecraft:critical_hit_emitter" : "minecraft:basic_smoke_particle", hitPos);
    } catch {
        // Ignore
    }

    safeHitFeedback(shooter, dmg, headshot, killed);
    return true;
}

function flushHitBatch(batch) {
    if (!batch || batch.size === 0) return;
    for (const entry of batch.values()) {
        const armorIgn = entry.weight > 0 ? (entry.armorIgnSum / entry.weight) : 0;
        applyBulletDamageNow(
            entry.target,
            entry.shooter,
            entry.dmg,
            armorIgn,
            entry.headshot,
            entry.hitPos,
            entry.dir,
            entry.kb,
            entry.igniteEnt
        );
    }
    batch.clear();
}

function queueHit(batch, target, shooter, dmg, armorIgn, headshot, hitPos, dir, kb, igniteEnt) {
    if (!isDamageableTarget(target)) return false;
    const key = `${shooter?.id ?? "_"}:${target.id}`;
    const existing = batch.get(key);
    if (existing) {
        existing.dmg += dmg;
        existing.armorIgnSum += armorIgn * dmg;
        existing.weight += dmg;
        existing.headshot = existing.headshot || headshot;
        existing.igniteEnt = existing.igniteEnt || igniteEnt;
        existing.kb = Math.min(2.5, existing.kb + kb * 0.25);
        return true;
    }
    batch.set(key, {
        target,
        shooter,
        dmg,
        armorIgnSum: armorIgn * dmg,
        weight: dmg,
        headshot,
        hitPos,
        dir,
        kb,
        igniteEnt,
    });
    return true;
}

function triggerExplosion(dim, pos, radius, causesFire, shooter) {
    if (radius <= 0.1) return;
    try {
        dim.createExplosion(pos, radius, {
            causesFire: Boolean(causesFire && cfg.igniteBlock),
            breaksBlocks: Boolean(cfg.explosiveBreaksBlocks),
            source: isEntityValid(shooter) ? shooter : undefined,
        });
    } catch {
        // Ignore
    }
}

function stepBullet(b, hitBatch) {
    if (!b.dim) return false;
    b.age++;
    if (b.age > MAX_FLIGHT_TICKS) return false;

    const stepX = b.vel.x * TICK_DT;
    const stepY = b.vel.y * TICK_DT;
    const stepZ = b.vel.z * TICK_DT;
    const segLen = Math.sqrt(stepX * stepX + stepY * stepY + stepZ * stepZ);
    if (!Number.isFinite(segLen) || segLen < 1e-4) return false;

    const dir = { x: stepX / segLen, y: stepY / segLen, z: stepZ / segLen };
    const start = b.pos;

    // 1. Block collision along swept segment (with multi-pane glass penetration when destroyGlass is ON!)
    let blockDist = segLen + 1.0;
    let blockHitPos = null;
    let hitBlock = null;
    let hitFaceLoc = null;
    try {
        let rayStart = start;
        let rayRemain = segLen;
        let walked = 0.0;
        let glassBroken = 0;
        while (rayRemain > 0.05) {
            const bh = b.dim.getBlockFromRay(rayStart, dir, {
                maxDistance: rayRemain,
                includePassableBlocks: false,
                includeLiquidBlocks: false,
            });
            if (!bh || !bh.block) {
                hitBlock = null;
                blockHitPos = null;
                blockDist = segLen + 1.0;
                break;
            }
            const fl = bh.faceLocation || { x: 0.5, y: 0.5, z: 0.5 };
            const bx = bh.block.location.x + fl.x;
            const by = bh.block.location.y + fl.y;
            const bz = bh.block.location.z + fl.z;
            const dx = bx - rayStart.x;
            const dy = by - rayStart.y;
            const dz = bz - rayStart.z;
            const stepDist = Math.sqrt(dx * dx + dy * dy + dz * dz);
            const btype = bh.block.typeId || "";

            if (cfg.destroyGlass && glassBroken < 4 && isGlassBlock(btype)) {
                try {
                    bh.block.setType("minecraft:air");
                    const gp = { x: bx, y: by, z: bz };
                    b.dim.playSound?.("random.glass", gp, { volume: 0.75, pitch: 0.95 + Math.random() * 0.2 });
                    safeParticle(b.dim, "minecraft:basic_smoke_particle", gp);
                    b.dmg *= 0.92;
                    glassBroken++;
                    const advance = Math.max(0.18, stepDist + 0.14);
                    walked += advance;
                    rayRemain = segLen - walked;
                    rayStart = {
                        x: start.x + dir.x * walked,
                        y: start.y + dir.y * walked,
                        z: start.z + dir.z * walked,
                    };
                    if (b.dmg <= 0.25) return false;
                    continue;
                } catch {
                    // Protected/unloaded block -> treat as solid
                }
            }

            hitBlock = bh.block;
            hitFaceLoc = fl;
            blockDist = walked + stepDist;
            blockHitPos = { x: bx, y: by, z: bz };
            break;
        }
    } catch {
        return false; // Unloaded chunk -> expire cleanly
    }

    // 2. Entity collisions before the wall hit
    const maxEntDist = Math.min(segLen, blockDist);
    let stopped = false;
    try {
        const hits = b.dim.getEntitiesFromRay(start, dir, { maxDistance: maxEntDist });
        if (hits && hits.length > 0) {
            hits.sort((a, c) => a.distance - c.distance);
            for (const h of hits) {
                const ent = h.entity;
                if (!ent || ent.id === b.shooterId || b.hitIds.has(ent.id)) continue;
                const d = Math.max(0, Math.min(maxEntDist, h.distance));
                const hp = {
                    x: start.x + dir.x * d,
                    y: start.y + dir.y * d,
                    z: start.z + dir.z * d,
                };

                // Working Target Minecart hit telemetry!
                if (ent.typeId === "tacz:target_minecart") {
                    b.hitIds.add(ent.id);
                    const relY = hp.y - ent.location.y;
                    const bullseye = relY >= 0.48 && relY <= 0.82;
                    recordTargetHit(`cart:${ent.id}`, "TARGET CART", b.dim, hp, b.shooter, b.dmg, bullseye, b.hsMult);
                    if (b.explRad > 0.1) {
                        triggerExplosion(b.dim, hp, b.explRad, b.explFire, b.shooter);
                        return false;
                    }
                    b.pierceLeft--;
                    b.dmg *= 0.82;
                    if (b.pierceLeft <= 0) {
                        stopped = true;
                        break;
                    }
                    continue;
                }

                let headshot = false;
                try {
                    const head = ent.getHeadLocation();
                    if (head && Math.abs(hp.y - head.y) <= 0.36 && b.hsMult > 1.05) {
                        headshot = true;
                    }
                } catch {
                    headshot = false;
                }
                const dmg = headshot ? b.dmg * b.hsMult : b.dmg;
                b.hitIds.add(ent.id);
                const didHit = hitBatch
                    ? queueHit(hitBatch, ent, b.shooter, dmg, b.armorIgn, headshot, hp, dir, b.kb, b.explFire)
                    : applyBulletDamageNow(ent, b.shooter, dmg, b.armorIgn, headshot, hp, dir, b.kb, b.explFire);
                if (didHit) {
                    if (b.explRad > 0.1) {
                        triggerExplosion(b.dim, hp, b.explRad, b.explFire, b.shooter);
                        return false;
                    }
                    b.pierceLeft--;
                    b.dmg *= 0.82;
                    if (b.pierceLeft <= 0) {
                        stopped = true;
                        break;
                    }
                }
            }
        }
    } catch {
        // Ignore transient ray errors
    }

    if (stopped) return false;

    // 3. M14: White minecraft:endrod particle tracer removed — authentic per-caliber
    // glowing 3D tracer beams now render natively via libtacz_bedrock.so (GunRenderer3D)
    // using each ammo pack's upstream tracer_color and tracer_count_interval.

    // 4. Wall / Target / Glass impact
    if (blockHitPos && blockDist <= segLen && hitBlock) {
        const btype = hitBlock.typeId || "";

        // Working Shooting Target block hit telemetry!
        if (btype === "tacz:target") {
            const bl = hitBlock.location;
            const fy = hitFaceLoc ? hitFaceLoc.y : 0.5;
            const fx = hitFaceLoc ? Math.abs(hitFaceLoc.x - 0.5) : 0.5;
            const fz = hitFaceLoc ? Math.abs(hitFaceLoc.z - 0.5) : 0.5;
            const bullseye = (fy >= 0.92 && fy <= 1.38 && Math.min(fx, fz) <= 0.20) ||
                             (fy >= 0.56 && fy <= 0.86 && Math.max(fx, fz) <= 0.16);
            const tkey = `blk:${b.dim.id}:${bl.x},${bl.y},${bl.z}`;
            recordTargetHit(tkey, "TARGET", b.dim, blockHitPos, b.shooter, b.dmg, bullseye, b.hsMult);
            if (b.explRad > 0.1) {
                triggerExplosion(b.dim, blockHitPos, b.explRad, b.explFire, b.shooter);
            }
            return false;
        }

        // Dynamic glass shattering (controlled by ModMenu `destroy_glass`)
        if (cfg.destroyGlass && isGlassBlock(btype)) {
            try {
                hitBlock.setType("minecraft:air");
                b.dim.playSound?.("random.glass", blockHitPos, { volume: 0.75, pitch: 0.95 + Math.random() * 0.2 });
                safeParticle(b.dim, "minecraft:basic_smoke_particle", blockHitPos);
                b.dmg *= 0.90;
                // Keep bullet flying past the shattered glass pane!
                b.pos = {
                    x: blockHitPos.x + dir.x * 0.18,
                    y: blockHitPos.y + dir.y * 0.18,
                    z: blockHitPos.z + dir.z * 0.18,
                };
                return b.dmg > 0.25;
            } catch {
                // Fall through if protected/unloaded
            }
        }

        if (b.explRad > 0.1) {
            triggerExplosion(b.dim, blockHitPos, b.explRad, b.explFire, b.shooter);
        } else {
            safeParticle(b.dim, "minecraft:basic_smoke_particle", {
                x: blockHitPos.x - dir.x * 0.08,
                y: blockHitPos.y - dir.y * 0.08,
                z: blockHitPos.z - dir.z * 0.08,
            });
        }
        return false;
    }

    // Advance position & apply gravity
    b.pos = { x: start.x + stepX, y: start.y + stepY, z: start.z + stepZ };
    b.vel.x *= 0.992;
    b.vel.y = b.vel.y * 0.992 - b.grav * 20.0 * TICK_DT;
    b.vel.z *= 0.992;
    return true;
}

system.runInterval(() => {
    if (bullets.length === 0) return;
    const batch = new Map();
    let write = 0;
    for (let i = 0; i < bullets.length; i++) {
        const b = bullets[i];
        if (stepBullet(b, batch)) {
            bullets[write++] = b;
        }
    }
    bullets.length = write;
    flushHitBatch(batch);
}, 1);

// ---------------------------------------------------------------------------
// Workbench Crafting UI (@minecraft/server-ui) for ALL 199 upstream recipes!
// ---------------------------------------------------------------------------
const WORKBENCH_META = {
    "tacz:gun_smith_table": {
        key: "gun",
        title: "Gun Smith Table",
        subtitle: "Craft all 70 firearms from upstream TaCZ recipes.",
        batchMax: 1,
    },
    "tacz:ammo_workbench": {
        key: "ammo",
        title: "Ammo Workbench",
        subtitle: "Craft all 25 ammunition calibers (supports batch crafting!).",
        batchMax: 16,
    },
    "tacz:attachment_workbench": {
        key: "attachment",
        title: "Attachment Workbench",
        subtitle: "Craft all 104 optics, suppressors, grips, lasers, stocks & mags.",
        batchMax: 8,
    },
};

async function showFormSafe(player, form, maxTries = 10) {
    for (let attempt = 0; attempt < maxTries; attempt++) {
        if (!isEntityValid(player)) return undefined;
        try {
            const res = await form.show(player);
            if (res && res.canceled && res.cancelationReason === FormCancelationReason.UserBusy) {
                await new Promise((resolve) => system.runTimeout(resolve, 3));
                continue;
            }
            return res;
        } catch {
            return undefined;
        }
    }
    return undefined;
}

async function openWorkbenchRoot(player, wb) {
    if (!isEntityValid(player)) return;
    const list = TACZ_RECIPES[wb.key] || [];
    const inv = player.getComponent("minecraft:inventory")?.container;
    const creative = isCreativeOrSpec(player);

    // Group recipes by category
    const catMap = new Map();
    for (const r of list) {
        let arr = catMap.get(r.cat);
        if (!arr) {
            arr = [];
            catMap.set(r.cat, arr);
        }
        arr.push(r);
    }
    const cats = [...catMap.entries()];

    const form = new ActionFormData()
        .title(`§l${wb.title}`)
        .body(
            `${wb.subtitle}\n§7${list.length} recipes · Mode: ` +
            (creative ? "§bCreative (Free Craft)" : "§eSurvival (Consumes Materials)")
        );

    form.button("§e⌕ Search Recipes", "textures/items/compass_item");
    form.button(`§a✓ Craftable Now`, "textures/items/emerald");
    for (const [cat, arr] of cats) {
        const ready = creative ? arr.length : (inv ? arr.filter((r) => canCraftRecipe(inv, r, 1)).length : 0);
        const badge = ready > 0 ? `§a${ready}/${arr.length} ready` : `§7${arr.length} items`;
        const lbl = CAT_LABELS[cat] || prettyItemName(cat);
        const icon = arr[0]?.icon;
        if (icon) form.button(`${lbl}\n${badge}`, icon);
        else form.button(`${lbl}\n${badge}`);
    }

    const res = await showFormSafe(player, form);
    if (!res || res.canceled || res.selection === undefined) return;

    if (res.selection === 0) {
        const sf = new ModalFormData()
            .title(`Search — ${wb.title}`)
            .textField("Item name or ID:", "e.g. ak47, 556, acog, suppressor", "");
        const sr = await showFormSafe(player, sf);
        if (!sr || sr.canceled) return openWorkbenchRoot(player, wb);
        const q = String(sr.formValues?.[0] || "").trim().toLowerCase();
        const filtered = q
            ? list.filter((r) => r.name.toLowerCase().includes(q) || r.id.toLowerCase().includes(q) || r.cat.toLowerCase().includes(q))
            : list;
        return openRecipeList(player, wb, q ? `Search: "${q}"` : "All Recipes", filtered, () => openWorkbenchRoot(player, wb));
    }

    if (res.selection === 1) {
        const readyList = creative ? list : (inv ? list.filter((r) => canCraftRecipe(inv, r, 1)) : []);
        return openRecipeList(player, wb, "Craftable Now", readyList, () => openWorkbenchRoot(player, wb));
    }

    const [cat, arr] = cats[res.selection - 2];
    const lbl = CAT_LABELS[cat] || prettyItemName(cat);
    return openRecipeList(player, wb, lbl, arr, () => openWorkbenchRoot(player, wb));
}

async function openRecipeList(player, wb, heading, recipes, onBack) {
    if (!isEntityValid(player)) return;
    const inv = player.getComponent("minecraft:inventory")?.container;
    const creative = isCreativeOrSpec(player);

    // Sort craftable recipes first in Survival for snappy mobile crafting!
    const ordered = [...recipes];
    if (!creative && inv) {
        ordered.sort((a, b) => {
            const ca = canCraftRecipe(inv, a, 1) ? 0 : 1;
            const cb = canCraftRecipe(inv, b, 1) ? 0 : 1;
            return ca !== cb ? ca - cb : a.name.localeCompare(b.name);
        });
    }

    const form = new ActionFormData()
        .title(`§l${heading}`)
        .body(ordered.length === 0 ? "§cNo matching recipes found." : `§7Tap an item to inspect materials & craft (${ordered.length} items).`);

    form.button("§7← Back");
    for (const r of ordered) {
        const ok = creative || (inv ? canCraftRecipe(inv, r, 1) : false);
        const qty = r.cnt > 1 ? ` §7x${r.cnt}` : "";
        const st = creative ? "§bFREE" : (ok ? "§a✓ READY" : "§c✗ NEED MATS");
        if (r.icon) form.button(`${r.name}${qty}\n${st}`, r.icon);
        else form.button(`${r.name}${qty}\n${st}`);
    }

    const res = await showFormSafe(player, form);
    if (!res || res.canceled || res.selection === undefined) return;
    if (res.selection === 0) return onBack();

    const chosen = ordered[res.selection - 1];
    if (!chosen) return;
    return openRecipeDetail(player, wb, chosen, () => openRecipeList(player, wb, heading, recipes, onBack));
}

async function openRecipeDetail(player, wb, recipe, onBack) {
    if (!isEntityValid(player)) return;
    const inv = player.getComponent("minecraft:inventory")?.container;
    const creative = isCreativeOrSpec(player);

    const lines = [
        `§fOutput: §e${recipe.name} §7x${recipe.cnt}`,
        `§fID: §8${recipe.id}`,
        "",
        "§lRequired Materials:",
    ];
    for (const m of recipe.m) {
        const have = inv ? countMaterial(inv, m) : 0;
        const ok = creative || have >= m.c;
        const mark = ok ? "§a✓" : "§c✗";
        lines.push(`${mark} §f${matLabel(m)}: ${ok ? "§a" : "§c"}${have}§7 / §f${m.c}`);
    }
    const maxBatch = creative ? wb.batchMax : (inv ? maxCraftableBatches(inv, recipe, wb.batchMax) : 0);
    if (!creative && maxBatch === 0) {
        lines.push("", "§cMissing materials — gather items in Survival to craft.");
    } else if (creative) {
        lines.push("", "§bCreative mode: crafting is free!");
    }

    const form = new ActionFormData()
        .title(`§l${recipe.name}`)
        .body(lines.join("\n"));

    if (maxBatch >= 1) {
        form.button(`§a⚒ Craft x${recipe.cnt}`, recipe.icon);
    }
    if (wb.batchMax > 1 && maxBatch >= 2) {
        form.button(`§2⚒ Craft Batch (up to ${maxBatch}x = ${maxBatch * recipe.cnt})`, recipe.icon);
    }
    form.button("§7← Back");

    const res = await showFormSafe(player, form);
    if (!res || res.canceled || res.selection === undefined) return;

    let idx = 0;
    const craftOneIdx = maxBatch >= 1 ? idx++ : -1;
    const craftBatchIdx = (wb.batchMax > 1 && maxBatch >= 2) ? idx++ : -1;
    const backIdx = idx;

    if (res.selection === backIdx) return onBack();

    let batches = 1;
    if (res.selection === craftBatchIdx) {
        const bf = new ModalFormData()
            .title(`Batch Craft — ${recipe.name}`)
            .slider(`Batches (each = ${recipe.cnt} items)`, 1, maxBatch, 1, Math.min(4, maxBatch));
        const br = await showFormSafe(player, bf);
        if (!br || br.canceled) return openRecipeDetail(player, wb, recipe, onBack);
        batches = Math.max(1, Math.min(maxBatch, Math.trunc(Number(br.formValues?.[0]) || 1)));
    } else if (res.selection !== craftOneIdx) {
        return;
    }

    // Re-verify inventory right before consuming (prevents race/drop exploits)
    const invNow = player.getComponent("minecraft:inventory")?.container;
    if (!creative) {
        if (!invNow || !canCraftRecipe(invNow, recipe, batches)) {
            safeActionBar(player, "§cNot enough materials!");
            return openRecipeDetail(player, wb, recipe, onBack);
        }
        for (const m of recipe.m) {
            consumeMaterial(invNow, m, m.c * batches);
        }
    }

    const totalGiven = recipe.cnt * batches;
    giveOrDropItem(player, recipe.id, totalGiven);
    try {
        player.playSound("smithing_table.use", { volume: 0.85, pitch: 1.0 + Math.random() * 0.1 });
    } catch {
        try {
            player.playSound("random.anvil_use", { volume: 0.55, pitch: 1.25 });
        } catch {
            // Ignore
        }
    }
    safeActionBar(player, `§a⚒ Crafted §e${recipe.name} §fx${totalGiven}`);
    return openRecipeDetail(player, wb, recipe, onBack);
}

// ---------------------------------------------------------------------------
// Working Ammo Box Storage UI (persistent per-player dynamic property)
// ---------------------------------------------------------------------------
const AMMO_BOX_PROP = "tacz:ammo_box_v1";
const AMMO_BOX_MAX_PER_TYPE = 960;

function readAmmoBox(player) {
    try {
        const raw = player.getDynamicProperty(AMMO_BOX_PROP);
        if (typeof raw === "string" && raw.length > 0) {
            const parsed = JSON.parse(raw);
            if (parsed && typeof parsed === "object" && !Array.isArray(parsed)) {
                return parsed;
            }
        }
    } catch {
        // Ignore corrupt/missing property
    }
    return {};
}

function writeAmmoBox(player, data) {
    try {
        const cleaned = {};
        for (const [k, v] of Object.entries(data)) {
            const n = Math.max(0, Math.min(AMMO_BOX_MAX_PER_TYPE, Math.trunc(Number(v) || 0)));
            if (n > 0 && k.startsWith("tacz:ammo_")) cleaned[k] = n;
        }
        player.setDynamicProperty(AMMO_BOX_PROP, JSON.stringify(cleaned));
    } catch {
        // Ignore dynamic property cap errors
    }
}

function findAmmoMeta(typeId) {
    const list = TACZ_RECIPES.ammo || [];
    for (const r of list) {
        if (r.id === typeId) return r;
    }
    return { id: typeId, name: prettyItemName(typeId.replace(/^tacz:ammo_/, "")), icon: undefined };
}

async function openAmmoBoxMenu(player) {
    if (!isEntityValid(player)) return;
    const store = readAmmoBox(player);
    const inv = player.getComponent("minecraft:inventory")?.container;
    const creative = isCreativeOrSpec(player);
    const storedEntries = Object.entries(store)
        .filter(([, c]) => Number(c) > 0)
        .sort((a, b) => a[0].localeCompare(b[0]));

    let totalStored = 0;
    for (const [, c] of storedEntries) totalStored += Number(c) || 0;

    let invAmmoTotal = 0;
    if (inv) {
        for (let s = 0; s < Math.min(36, inv.size); s++) {
            const it = inv.getItem(s);
            if (it && typeof it.typeId === "string" && it.typeId.startsWith("tacz:ammo_")) {
                invAmmoTotal += it.amount;
            }
        }
    }

    const form = new ActionFormData()
        .title("§lTaCZ Ammo Box")
        .body(
            `§fStored: §e${totalStored} §7rounds across §f${storedEntries.length} §7caliber(s)\n` +
            `§fInventory ammo: §a${invAmmoTotal} §7rounds · Cap: §f${AMMO_BOX_MAX_PER_TYPE}/caliber`
        );

    const actions = [];
    if (invAmmoTotal > 0) {
        form.button(`§a⬇ Deposit All Ammo\n§7Store ${invAmmoTotal} rounds from inventory`, "textures/items/hopper");
        actions.push({ kind: "deposit_all" });
    }
    if (creative) {
        form.button("§b✦ Creative Ammo Dispenser\n§7Grab x64 of any caliber", "textures/items/nether_star");
        actions.push({ kind: "creative_refill" });
    }
    for (const [id, cnt] of storedEntries) {
        const meta = findAmmoMeta(id);
        const take = Math.min(64, Number(cnt));
        if (meta.icon) form.button(`${meta.name}\n§e${cnt} stored §7· tap for x${take}`, meta.icon);
        else form.button(`${meta.name}\n§e${cnt} stored §7· tap for x${take}`);
        actions.push({ kind: "withdraw", id, cnt: Number(cnt) });
    }
    if (actions.length === 0) {
        form.button("§7Empty — carry TaCZ ammo to deposit");
        actions.push({ kind: "noop" });
    }

    const res = await showFormSafe(player, form);
    if (!res || res.canceled || res.selection === undefined) return;
    const act = actions[res.selection];
    if (!act || act.kind === "noop") return;

    if (act.kind === "deposit_all" && inv) {
        let moved = 0;
        for (let s = 0; s < Math.min(36, inv.size); s++) {
            const it = inv.getItem(s);
            if (!it || typeof it.typeId !== "string" || !it.typeId.startsWith("tacz:ammo_")) continue;
            const cur = Number(store[it.typeId]) || 0;
            const room = Math.max(0, AMMO_BOX_MAX_PER_TYPE - cur);
            if (room <= 0) continue;
            const take = Math.min(room, it.amount);
            store[it.typeId] = cur + take;
            moved += take;
            if (it.amount - take <= 0) inv.setItem(s, undefined);
            else {
                it.amount -= take;
                inv.setItem(s, it);
            }
        }
        writeAmmoBox(player, store);
        safeActionBar(player, moved > 0 ? `§a⬇ Stored §e${moved} §arounds in Ammo Box` : "§eAmmo Box is full for carried calibers");
        try { player.playSound("random.pop", { volume: 0.7, pitch: 1.15 }); } catch {}
        return openAmmoBoxMenu(player);
    }

    if (act.kind === "creative_refill") {
        const list = TACZ_RECIPES.ammo || [];
        const cf = new ActionFormData()
            .title("§lCreative Ammo Dispenser")
            .body("§7Select any caliber to receive x64 rounds:");
        cf.button("§7← Back");
        for (const r of list) {
            if (r.icon) cf.button(`${r.name}\n§b+64 rounds`, r.icon);
            else cf.button(`${r.name}\n§b+64 rounds`);
        }
        const cr = await showFormSafe(player, cf);
        if (!cr || cr.canceled || cr.selection === undefined) return;
        if (cr.selection === 0) return openAmmoBoxMenu(player);
        const picked = list[cr.selection - 1];
        if (picked) {
            giveOrDropItem(player, picked.id, 64);
            safeActionBar(player, `§b+64 §f${picked.name}`);
            try { player.playSound("random.pop", { volume: 0.7, pitch: 1.3 }); } catch {}
        }
        return openAmmoBoxMenu(player);
    }

    if (act.kind === "withdraw") {
        const cur = Number(store[act.id]) || 0;
        if (cur <= 0) return openAmmoBoxMenu(player);
        const take = Math.min(64, cur);
        store[act.id] = cur - take;
        writeAmmoBox(player, store);
        giveOrDropItem(player, act.id, take);
        const meta = findAmmoMeta(act.id);
        safeActionBar(player, `§e⬆ Withdrew §fx${take} ${meta.name} §7(${cur - take} left)`);
        try { player.playSound("random.pop", { volume: 0.7, pitch: 0.95 }); } catch {}
        return openAmmoBoxMenu(player);
    }
}

function handleBlockInteract(player, block) {
    if (!isEntityValid(player) || !block) return false;
    const tid = block.typeId;
    const wb = WORKBENCH_META[tid];
    if (wb) {
        if (player.isSneaking) return false; // Allow sneak-placing adjacent blocks
        const now = system.currentTick;
        const prev = lastInteractTick.get(player.id) ?? -100;
        if (now - prev < 6) return true;
        lastInteractTick.set(player.id, now);
        system.run(() => {
            if (!isEntityValid(player)) return;
            // M13: Single-token scriptevent IDs intercepted reliably by native ScriptEventCommand::execute detour
            // (avoids CommandMessage arg layout issues in M12).
            const evId = wb.key === "gun"
                ? "tacz:wb_open_gun"
                : (wb.key === "ammo" ? "tacz:wb_open_ammo" : "tacz:wb_open_att");
            try {
                player.runCommand(`scriptevent ${evId} 1`);
                player.playSound("random.click", { volume: 0.45, pitch: 1.15 });
            } catch {
                void openWorkbenchRoot(player, wb);
            }
        });
        return true;
    }

    if (tid === "tacz:target") {
        const now = system.currentTick;
        const prev = lastInteractTick.get(player.id) ?? -100;
        if (now - prev < 6) return true;
        lastInteractTick.set(player.id, now);
        const bl = block.location;
        const tkey = `blk:${block.dimension.id}:${bl.x},${bl.y},${bl.z}`;
        targetStats.delete(tkey);
        system.run(() => {
            if (!isEntityValid(player)) return;
            safeActionBar(player, "§b◎ Target damage counter reset.");
            try { player.playSound("random.click", { volume: 0.5, pitch: 1.4 }); } catch {}
        });
        return true;
    }
    return false;
}

function handleAmmoBoxUse(player) {
    if (!isEntityValid(player)) return;
    const now = system.currentTick;
    const prev = lastInteractTick.get(player.id) ?? -100;
    if (now - prev < 6) return;
    lastInteractTick.set(player.id, now);
    system.run(() => {
        void openAmmoBoxMenu(player);
    });
}

// ---------------------------------------------------------------------------
// Custom Component Registration (Bedrock 1.21.80+ / 1.26.66 Android Touch!)
// ---------------------------------------------------------------------------
try {
    world.beforeEvents.worldInitialize.subscribe((ev) => {
        try {
            ev.blockComponentRegistry?.registerCustomComponent("tacz:workbench", {
                onPlayerInteract(e) {
                    handleBlockInteract(e.player, e.block);
                },
            });
            ev.blockComponentRegistry?.registerCustomComponent("tacz:target", {
                onPlayerInteract(e) {
                    handleBlockInteract(e.player, e.block);
                },
            });
        } catch {
            // Covered by beforeEvents/afterEvents fallbacks below
        }
        try {
            ev.itemComponentRegistry?.registerCustomComponent("tacz:ammo_box_item", {
                onUse(e) {
                    handleAmmoBoxUse(e.source);
                },
            });
        } catch {
            // Covered by itemUse fallback below
        }
    });
} catch {
    // Ignore on API variants without worldInitialize
}

// ---------------------------------------------------------------------------
// Block & Item Interaction Listeners (beforeEvents cancel + debounced afterEvents)
// ---------------------------------------------------------------------------
try {
    world.beforeEvents.playerInteractWithBlock.subscribe((ev) => {
        const player = ev.player;
        const block = ev.block;
        if (!isEntityValid(player) || !block) return;
        const tid = block.typeId;
        if (WORKBENCH_META[tid] && !player.isSneaking) {
            ev.cancel = true;
            handleBlockInteract(player, block);
        } else if (tid === "tacz:target" && !player.isSneaking) {
            ev.cancel = true;
            handleBlockInteract(player, block);
        }
    });
} catch {
    // Ignore if unavailable
}

try {
    world.afterEvents.playerInteractWithBlock.subscribe((ev) => {
        handleBlockInteract(ev.player, ev.block);
    });
} catch {
    // Ignore if unavailable
}

try {
    world.afterEvents.itemUse.subscribe((ev) => {
        if (ev.itemStack?.typeId === "tacz:ammo_box") {
            handleAmmoBoxUse(ev.source);
        }
    });
} catch {
    // Ignore if unavailable
}

// Note: tacz:target_minecart placement uses native minecraft:entity_placer in items/target_minecart.json
// so Android touch shows the crisp "Place Target Cart" button and spawns accurately on rails & ground!

// Crouch-interact with tacz:target_minecart to pick it up cleanly!
try {
    world.afterEvents.playerInteractWithEntity.subscribe((ev) => {
        const player = ev.player;
        const target = ev.target;
        if (!isEntityValid(player) || !isEntityValid(target) || target.typeId !== "tacz:target_minecart") return;
        if (!player.isSneaking) {
            targetStats.delete(`cart:${target.id}`);
            safeActionBar(player, "§b◎ Target Cart counter reset §7(Sneak + Tap to pick up)");
            return;
        }
        try {
            targetStats.delete(`cart:${target.id}`);
            target.remove();
            if (!isCreativeOrSpec(player)) {
                giveOrDropItem(player, "tacz:target_minecart", 1);
            }
            player.playSound("random.pop", { volume: 0.7, pitch: 1.2 });
        } catch {
            // Ignore
        }
    });
} catch {
    // Ignore
}

// Clean join greeting (once per player per session)
try {
    world.afterEvents.playerSpawn.subscribe((ev) => {
        const p = ev.player;
        if (!ev.initialSpawn || !isEntityValid(p) || greetedPlayers.has(p.id)) return;
        greetedPlayers.add(p.id);
        system.runTimeout(() => {
            if (!isEntityValid(p)) return;
            safeActionBar(p, "§6[TaCZ] §fM11 Active · 70 Guns · Workbenches · Ammo Box · Targets · Thermal Scopes");
        }, 40);
    });
} catch {
    // Ignore
}

// ---------------------------------------------------------------------------
// Native -> Server ScriptEvent Bridge
// ---------------------------------------------------------------------------
function normalizeAttTypeId(token) {
    if (!token || token === "none") return "";
    const low = token.trim().toLowerCase();
    const path = low.includes(":") ? low.split(":").pop() : low;
    return path.startsWith("att_") ? `tacz:${path}` : `tacz:att_${path}`;
}

system.afterEvents.scriptEventReceive.subscribe((ev) => {
    const shooter = ev.sourceEntity;

    if (ev.id === "tacz:cfg") {
        // 10 ints from native ModMenu V2 (GunRuntime.cpp):
        // [0]destroyGlass [1]explosiveBreaksBlocks [2]igniteBlock [3]igniteEntity [4]creativeConsumeAmmo
        // [5]soundAlertDistance [6]targetSoundDistance [7]damageCounterResetSec [8]hitMarkerEnable [9]killAmountEnable
        const p = (ev.message || "").trim().split(/\s+/);
        if (p.length >= 10) {
            cfg.destroyGlass = Number(p[0]) === 1;
            cfg.explosiveBreaksBlocks = Number(p[1]) === 1;
            cfg.igniteBlock = Number(p[2]) === 1;
            cfg.igniteEntity = Number(p[3]) === 1;
            cfg.creativeConsumeAmmo = Number(p[4]) === 1;
            cfg.soundAlertDistance = Math.max(0, Math.min(128, Math.trunc(Number(p[5]) || 64)));
            cfg.targetSoundDistance = Math.max(16, Math.min(256, Math.trunc(Number(p[6]) || 128)));
            cfg.damageCounterResetSec = Math.max(1, Math.min(30, Math.trunc(Number(p[7]) || 5)));
            cfg.hitMarkerEnable = Number(p[8]) === 1;
            cfg.killAmountEnable = Number(p[9]) === 1;
        }
        return;
    }

    if (!isEntityValid(shooter)) return;
    const dim = shooter.dimension;
    if (!dim) return;

    if (ev.id === "tacz:open_wb") {
        const which = (ev.message || "gun").trim().toLowerCase();
        const wb = which === "ammo"
            ? WORKBENCH_META["tacz:ammo_workbench"]
            : (which === "att" || which === "attachment"
                ? WORKBENCH_META["tacz:attachment_workbench"]
                : WORKBENCH_META["tacz:gun_smith_table"]);
        if (wb) {
            system.run(() => { void openWorkbenchRoot(shooter, wb); });
        }
        return;
    }

    if (ev.id === "tacz:shoot" || ev.id === "tacz:fire") {
        const p = (ev.message || "").trim().split(/\s+/);
        if (p.length < 6) return;
        const dmg = Math.max(0.5, Math.min(500, Number(p[0]) || 5));
        const speed = Math.max(10, Math.min(600, Number(p[1]) || 120));
        const grav = Math.max(0, Math.min(2, Number(p[2]) || 0.1));
        const pierce = Math.max(1, Math.min(12, Math.floor(Number(p[3]) || 1)));
        const pellets = Math.max(1, Math.min(24, Math.floor(Number(p[4]) || 1)));
        const spreadDeg = Math.max(0, Math.min(18, Number(p[5]) || 0.5));
        const hsMult = Math.max(0.5, Math.min(6, Number(p[6]) || 1.5));
        const explRad = Math.max(0, Math.min(8, Number(p[7]) || 0));
        const explFire = Number(p[8]) === 1;
        const armorIgn = Math.max(0, Math.min(1, Number(p[9]) || 0));
        const tracer = Number(p[10]) === 1;
        const kb = Math.max(0, Math.min(3, Number(p[11]) || 0.15));

        const eye = shooter.getHeadLocation();
        const view = normalize(shooter.getViewDirection());
        const perPelletDmg = pellets > 1 ? dmg / pellets : dmg;
        const instantBatch = new Map();

        // Broadcast distant gunshot audio cue to other players within soundAlertDistance
        if (cfg.soundAlertDistance > 0) {
            try {
                const maxD = cfg.soundAlertDistance;
                const maxD2 = maxD * maxD;
                for (const other of dim.getPlayers()) {
                    if (!other || other.id === shooter.id) continue;
                    const ol = other.location;
                    const dx = ol.x - eye.x, dy = ol.y - eye.y, dz = ol.z - eye.z;
                    const d2 = dx * dx + dy * dy + dz * dz;
                    if (d2 <= maxD2) {
                        const atten = Math.max(0.08, 1.0 - Math.sqrt(d2) / maxD);
                        other.playSound("firework.blast", { volume: 0.65 * atten, pitch: 0.65 + Math.random() * 0.15, location: eye });
                    }
                }
            } catch {
                // Ignore multiplayer audio failures
            }
        }

        for (let i = 0; i < pellets; i++) {
            const dir = applySpread(view, spreadDeg);
            const origin = {
                x: eye.x + dir.x * 0.25,
                y: eye.y + dir.y * 0.25,
                z: eye.z + dir.z * 0.25,
            };
            const bullet = {
                dim,
                shooter,
                shooterId: shooter.id,
                pos: origin,
                vel: { x: dir.x * speed, y: dir.y * speed, z: dir.z * speed },
                dmg: perPelletDmg,
                grav,
                pierceLeft: pierce,
                hsMult,
                explRad,
                explFire,
                armorIgn,
                tracer: tracer && (pellets <= 2 || i % 2 === 0),
                kb,
                age: 0,
                hitIds: new Set(),
            };
            if (stepBullet(bullet, instantBatch)) {
                if (bullets.length >= MAX_ACTIVE_BULLETS) {
                    bullets.shift();
                }
                bullets.push(bullet);
            }
        }
        flushHitBatch(instantBatch);
        return;
    }

    if (ev.id === "tacz:melee") {
        const p = (ev.message || "").trim().split(/\s+/);
        const dmg = Math.max(1, Math.min(50, Number(p[0]) || 5.5));
        const range = Math.max(1, Math.min(6, Number(p[1]) || 2.8));
        const kb = Math.max(0, Math.min(3, Number(p[2]) || 0.65));

        const eye = shooter.getHeadLocation();
        const dir = normalize(shooter.getViewDirection());
        try {
            const hits = dim.getEntitiesFromRay(eye, dir, { maxDistance: range });
            if (!hits || hits.length === 0) return;
            hits.sort((a, c) => a.distance - c.distance);
            for (const h of hits) {
                const ent = h.entity;
                if (!ent || ent.id === shooter.id || !isDamageableTarget(ent)) continue;
                const hpPos = {
                    x: eye.x + dir.x * Math.min(range, h.distance),
                    y: eye.y + dir.y * Math.min(range, h.distance),
                    z: eye.z + dir.z * Math.min(range, h.distance),
                };
                if (ent.typeId === "tacz:target_minecart") {
                    recordTargetHit(`cart:${ent.id}`, "TARGET CART", dim, hpPos, shooter, dmg, false, 1.0);
                    break;
                }
                const hpBefore = readHealth(ent);
                let ok = ent.applyDamage(dmg, {
                    cause: EntityDamageCause.entityAttack,
                    damagingEntity: shooter,
                });
                if (!ok && (hpBefore === null || hpBefore > 0) && isEntityValid(ent)) {
                    ok = ent.applyDamage(dmg, {
                        cause: EntityDamageCause.override,
                        damagingEntity: shooter,
                    });
                }
                if (ok) {
                    const hpAfter = readHealth(ent);
                    const killed = !isEntityValid(ent) || (hpAfter !== null && hpAfter <= 0);
                    safeKnockback(ent, dir.x, dir.z, kb, 0.28);
                    safeParticle(dim, "minecraft:critical_hit_emitter", hpPos);
                    safeHitFeedback(shooter, dmg, false, killed);
                    break;
                }
            }
        } catch {
            // Ignore
        }
        return;
    }

    if (ev.id === "tacz:att_swap") {
        // Survival Refit attachment inventory swap: `<takeId|none> <giveId|none>`
        try {
            if (isCreativeOrSpec(shooter)) return;
            const p = (ev.message || "").trim().split(/\s+/);
            if (p.length < 2) return;
            const takeType = normalizeAttTypeId(p[0]);
            const giveType = normalizeAttTypeId(p[1]);
            const inv = shooter.getComponent("minecraft:inventory")?.container;
            if (!inv) return;
            const limit = Math.min(36, inv.size);

            if (takeType) {
                let took = false;
                for (let s = 0; s < limit; s++) {
                    const it = inv.getItem(s);
                    if (!it || it.typeId !== takeType) continue;
                    if (it.amount <= 1) inv.setItem(s, undefined);
                    else {
                        it.amount -= 1;
                        inv.setItem(s, it);
                    }
                    took = true;
                    break;
                }
                // Fallback: legacy tacz:attachment carrier if exact item wasn't found
                if (!took) {
                    for (let s = 0; s < limit; s++) {
                        const it = inv.getItem(s);
                        if (!it || it.typeId !== "tacz:attachment") continue;
                        if (it.amount <= 1) inv.setItem(s, undefined);
                        else {
                            it.amount -= 1;
                            inv.setItem(s, it);
                        }
                        break;
                    }
                }
            }

            if (giveType) {
                giveOrDropItem(shooter, giveType, 1);
            }
        } catch {
            // Ignore transient inventory errors
        }
        return;
    }

    if (ev.id === "tacz:wb_open_gun" || ev.id === "tacz:wb_open_ammo" || ev.id === "tacz:wb_open_att") {
        return;
    }

    if (ev.id === "tacz:refit_hud") {
        const hide = (ev.message || "").trim() === "1";
        applyRefitVanillaHud(shooter, hide);
        return;
    }

    if (ev.id === "tacz:craft") {
        // M12: Native authentic Gun Smith Table crafting execution: "<gun|ammo|attachment> <resultId> <batches>"
        try {
            const p = (ev.message || "").trim().split(/\s+/);
            if (p.length < 2) return;
            const tblKey = p[0].toLowerCase();
            const rawRes = p[1].toLowerCase();
            const resSlug = rawRes.includes(":") ? rawRes.split(":").pop() : rawRes;
            const list = TACZ_RECIPES[tblKey] || [];
            let recipe = null;
            for (const r of list) {
                const rid = String(r.id || "").toLowerCase();
                const rslug = rid.includes(":") ? rid.split(":").pop() : rid;
                if (
                    rid === rawRes ||
                    rslug === resSlug ||
                    rslug === `ammo_${resSlug}` ||
                    rslug === `att_${resSlug}` ||
                    rslug.replace(/^(ammo_|att_)/, "") === resSlug
                ) {
                    recipe = r;
                    break;
                }
            }
            if (!recipe) {
                safeActionBar(shooter, `§cUnknown recipe: ${rawRes}`);
                return;
            }
            const maxB = tblKey === "ammo" ? 16 : (tblKey === "attachment" ? 8 : 1);
            const batches = Math.max(1, Math.min(maxB, Math.trunc(Number(p[2]) || 1)));
            const creative = isCreativeOrSpec(shooter);
            const invNow = shooter.getComponent("minecraft:inventory")?.container;
            if (!creative) {
                if (!invNow || !canCraftRecipe(invNow, recipe, batches)) {
                    safeActionBar(shooter, "§cNot enough materials!");
                    return;
                }
                for (const m of recipe.m) {
                    consumeMaterial(invNow, m, m.c * batches);
                }
            }
            const totalGiven = (recipe.cnt || 1) * batches;
            giveOrDropItem(shooter, recipe.id, totalGiven);
            try {
                shooter.playSound("smithing_table.use", { volume: 0.85, pitch: 1.0 + Math.random() * 0.1 });
            } catch {
                try { shooter.playSound("random.anvil_use", { volume: 0.55, pitch: 1.25 }); } catch {}
            }
            safeActionBar(shooter, `§aCrafted §f${recipe.name || resSlug}${totalGiven > 1 ? ` x${totalGiven}` : ""}`);
        } catch {
            // Ignore transient craft errors
        }
        return;
    }

    if (ev.id === "tacz:consume") {
        // Supports:
        //   1) "<slot> <count>"
        //   2) "<ammoId> <count>" (e.g. "tacz:762x39 30")
        try {
            const gm = typeof shooter.getGameMode === "function" ? String(shooter.getGameMode()).toLowerCase() : "";
            if (gm === "spectator") return;
            if (gm === "creative" && !cfg.creativeConsumeAmmo) return;
            const p = (ev.message || "").trim().split(/\s+/);
            if (p.length < 2) return;
            const container = shooter.getComponent("minecraft:inventory")?.container;
            if (!container) return;

            const isAmmoType = (typeId) => typeId === "tacz:ammo" || (typeof typeId === "string" && typeId.startsWith("tacz:ammo_"));

            if (/^\d+$/.test(p[0])) {
                const slot = Math.trunc(Number(p[0]));
                const count = Math.max(1, Math.min(64, Math.trunc(Number(p[1]) || 0)));
                if (slot < 0 || slot >= Math.min(36, container.size) || count <= 0) return;
                const item = container.getItem(slot);
                if (!item || !isAmmoType(item.typeId)) return;
                const remain = item.amount - count;
                if (remain <= 0) container.setItem(slot, undefined);
                else {
                    item.amount = remain;
                    container.setItem(slot, item);
                }
            } else {
                const rawId = p[0].toLowerCase();
                const path = rawId.includes(":") ? rawId.split(":").pop() : rawId;
                const targetTypeId = path.startsWith("ammo_") ? `tacz:${path}` : `tacz:ammo_${path}`;
                let remaining = Math.max(1, Math.min(512, Math.trunc(Number(p[1]) || 0)));
                const limit = Math.min(36, container.size);
                for (let s = 0; s < limit && remaining > 0; s++) {
                    const item = container.getItem(s);
                    if (!item || item.typeId !== targetTypeId) continue;
                    const take = Math.min(remaining, item.amount);
                    remaining -= take;
                    if (item.amount - take <= 0) container.setItem(s, undefined);
                    else {
                        item.amount -= take;
                        container.setItem(s, item);
                    }
                }
                for (let s = 0; s < limit && remaining > 0; s++) {
                    const item = container.getItem(s);
                    if (!item || item.typeId !== "tacz:ammo") continue;
                    const take = Math.min(remaining, item.amount);
                    remaining -= take;
                    if (item.amount - take <= 0) container.setItem(s, undefined);
                    else {
                        item.amount -= take;
                        container.setItem(s, item);
                    }
                }
            }
        } catch {
            // Ignore transient inventory errors
        }
        return;
    }

    if (ev.id === "tacz:unload") {
        // M14 Bonus (upstream UnloadAmmo.h): refund unloaded magazine+chamber rounds to Survival inventory.
        // Payload: "<ammoId> <count>"
        if (!isEntityValid(shooter)) return;
        try {
            const p = (ev.message || "").trim().split(/\s+/);
            if (p.length < 2) return;
            const rawId = p[0].toLowerCase();
            const path = rawId.includes(":") ? rawId.split(":").pop() : rawId;
            if (!path || !/^[a-z0-9_.-]+$/.test(path)) return;
            const typeId = path.startsWith("ammo_") ? `tacz:${path}` : `tacz:ammo_${path}`;
            let remaining = Math.max(1, Math.min(512, Math.trunc(Number(p[1]) || 0)));
            const container = shooter.getComponent("minecraft:inventory")?.container;
            if (!container) return;
            while (remaining > 0) {
                const stackCount = Math.min(64, remaining);
                const stack = new ItemStack(typeId, stackCount);
                const leftover = container.addItem(stack);
                if (leftover && leftover.amount > 0) {
                    try {
                        shooter.dimension.spawnItem(leftover, shooter.location);
                    } catch {
                        // Ignore drop error
                    }
                }
                remaining -= stackCount;
            }
        } catch {
            // Ignore unknown ammo id or transient error
        }
    }
});
