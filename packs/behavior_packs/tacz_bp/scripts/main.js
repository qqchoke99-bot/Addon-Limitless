// Android gameplay fallback while native TaCZ server integration is unavailable.
// Server-side, hitscan approximation: not a port of the upstream Lua shooter.
// Native gameplay and this fallback must not both be enabled for the same gun.
import { EntityDamageCause, GameMode, system, world } from "@minecraft/server";
import { GUNS } from "./gun_stats.js";

const AMMO = "tacz:script_magazine";
const TOKEN = "tacz:script_stack_token";
const cooldowns = new Map();
const heldTriggers = new Map();

function tell(player, text) {
    try { player.onScreenDisplay.setActionBar(text); } catch (_) { /* HUD is optional */ }
}

function held(player, expectedType, expectedSlot) {
    if (!player || !player.isValid || player.typeId !== "minecraft:player") return undefined;
    const slot = player.selectedSlotIndex;
    if (expectedSlot !== undefined && slot !== expectedSlot) return undefined;
    const container = player.getComponent("minecraft:inventory")?.container;
    const item = container?.getItem(slot);
    if (!item || (expectedType && item.typeId !== expectedType)) return undefined;
    const stats = GUNS[item.typeId];
    return stats ? { container, item, slot, stats } : undefined;
}

function magazine(item, stats) {
    const value = item.getDynamicProperty(AMMO);
    return typeof value === "number" && Number.isInteger(value) && value >= 0 && value <= stats.capacity
        ? value : stats.capacity;
}

function stackToken(item, player) {
    let token = item.getDynamicProperty(TOKEN);
    if (typeof token !== "string" || !token) {
        token = `${player.id}:${system.currentTick}:${Math.random().toString(36).slice(2)}`;
        item.setDynamicProperty(TOKEN, token);
    }
    return token;
}

// Mutations happen synchronously on the server. Preserve original slots so a
// thrown inventory write is rolled back instead of silently consuming reserves.
function takeAmmo(container, ammoId, count, skipSlot, finish) {
    if (!ammoId || count <= 0) return 0;
    let remaining = count;
    const changes = [];
    for (let i = 0; i < container.size && remaining > 0; ++i) {
        if (i === skipSlot) continue;
        const original = container.getItem(i);
        if (!original || original.typeId !== ammoId) continue;
        const take = Math.min(remaining, original.amount);
        const after = original.clone();
        if (take < after.amount) after.amount -= take;
        changes.push({ slot: i, original, after: take === original.amount ? undefined : after });
        remaining -= take;
    }
    const taken = count - remaining;
    if (!taken) return 0;
    const applied = [];
    try {
        for (const change of changes) {
            container.setItem(change.slot, change.after);
            applied.push(change);
        }
        finish(taken);
    } catch (error) {
        for (const change of applied.reverse()) {
            try { container.setItem(change.slot, change.original); }
            catch (rollbackError) { console.warn(`[TaCZ script] ammo rollback failed: ${rollbackError}`); }
        }
        throw error;
    }
    return taken;
}

function reload(player, h) {
    if (h.stats.feed === "inventory") {
        tell(player, "Inventory-fed gun");
        return;
    }
    const before = magazine(h.item, h.stats);
    if (before >= h.stats.capacity) {
        tell(player, `Magazine ${before}/${h.stats.capacity}`);
        return;
    }
    const need = h.stats.capacity - before;
    if (player.getGameMode() === GameMode.Creative) {
        h.item.setDynamicProperty(AMMO, h.stats.capacity);
        h.container.setItem(h.slot, h.item);
        tell(player, `Reloaded ${h.stats.capacity}/${h.stats.capacity}`);
        return;
    }
    const filled = takeAmmo(h.container, h.stats.ammo, need, h.slot, (taken) => {
        h.item.setDynamicProperty(AMMO, before + taken);
        h.container.setItem(h.slot, h.item);
    });
    tell(player, filled ? `Reloaded ${before + filled}/${h.stats.capacity}` : "No matching TaCZ ammo");
}

function damageAtDistance(stats, distance) {
    if (!stats.damageTable.length) return stats.damage;
    for (const [limit, damage] of stats.damageTable) if (distance < limit) return damage;
    return 0;
}

function shotDirection(direction, inaccuracy) {
    const spread = 0.0172275 * inaccuracy;
    const tri = () => (Math.random() - Math.random()) * spread;
    const x = direction.x + tri(), y = direction.y + tri(), z = direction.z + tri();
    const length = Math.hypot(x, y, z);
    return length ? { x: x / length, y: y / length, z: z / length } : direction;
}

function hitScan(player, stats) {
    const origin = player.getHeadLocation();
    const direction = player.getViewDirection();
    // Aggregate pellets per target: Bedrock's damage immunity can otherwise
    // discard all but the first pellet from the same shot.
    const damageByEntity = new Map();
    for (let i = 0; i < stats.pellets; ++i) {
        const ray = shotDirection(direction, stats.spread);
        const hits = player.dimension.getEntitiesFromRay(origin, ray, {
            maxDistance: stats.range,
            ignoreBlockCollision: false,
            includePassableBlocks: false,
        });
        const hit = hits.filter((entry) => entry.entity.id !== player.id)
            .sort((a, b) => a.distance - b.distance)[0];
        if (!hit) continue;
        const amount = damageAtDistance(stats, hit.distance) / stats.pellets;
        const previous = damageByEntity.get(hit.entity.id);
        damageByEntity.set(hit.entity.id, { entity: hit.entity, damage: amount + (previous?.damage ?? 0) });
    }
    for (const hit of damageByEntity.values()) {
        if (hit.damage > 0 && hit.entity.isValid) {
            hit.entity.applyDamage(hit.damage, { cause: EntityDamageCause.projectile, damagingEntity: player });
        }
    }
}

// The selected stack is always re-read in the event/tick that mutates it.
// Returns the persisted stack token so held-fire is canceled on replacement.
function useGun(player, expectedType, expectedSlot, expectedToken) {
    const h = held(player, expectedType, expectedSlot);
    if (!h || player.getGameMode() === GameMode.Spectator) return undefined;
    if (expectedToken !== undefined && h.item.getDynamicProperty(TOKEN) !== expectedToken) return undefined;
    const token = stackToken(h.item, player);
    const now = system.currentTick;
    if ((cooldowns.get(player.id) ?? -1) > now) return token;
    const delay = Math.max(1, Math.ceil(1200 / h.stats.rpm));
    cooldowns.set(player.id, now + delay);
    if (player.isSneaking) {
        heldTriggers.delete(player.id);
        reload(player, h);
        return token;
    }

    const creative = player.getGameMode() === GameMode.Creative;
    let after = magazine(h.item, h.stats);
    if (h.stats.feed === "inventory") {
        if (!creative && !takeAmmo(h.container, h.stats.ammo, 1, h.slot, () => h.container.setItem(h.slot, h.item))) {
            tell(player, "No matching TaCZ ammo");
            return token;
        }
        if (creative) h.container.setItem(h.slot, h.item);
    } else {
        if (!creative && after <= 0) {
            tell(player, "Empty — sneak + use to reload");
            return token;
        }
        if (!creative) --after;
        h.item.setDynamicProperty(AMMO, after);
        h.container.setItem(h.slot, h.item);
    }

    // Consume the shot first; a later sound or target error cannot duplicate it.
    try { hitScan(player, h.stats); }
    catch (error) { console.warn(`[TaCZ script] shot raycast failed: ${error}`); }
    try { player.dimension.playSound("random.bow", player.getHeadLocation(), { volume: 1, pitch: 0.7 }); }
    catch (_) { /* fallback sound is optional */ }
    if (creative) tell(player, "TaCZ shot — creative");
    else if (h.stats.feed !== "inventory") tell(player, `${after}/${h.stats.capacity}`);
    return token;
}

function safelyUse(player, type, slot, token) {
    try { return useGun(player, type, slot, token); }
    catch (error) {
        console.warn(`[TaCZ script] cannot fire: ${error}`);
        if (player?.isValid) tell(player, "TaCZ: firing failed; see content log");
        return undefined;
    }
}

system.beforeEvents.startup.subscribe(({ itemComponentRegistry }) => {
    itemComponentRegistry.registerCustomComponent("tacz:script_fire", {
        onUse(event) {
            const type = event.itemStack?.typeId;
            if (type && GUNS[type]) safelyUse(event.source, type, event.source.selectedSlotIndex);
        },
        onUseOn(event) {
            const type = event.itemStack?.typeId;
            if (event.source.typeId === "minecraft:player" && type && GUNS[type]) {
                const player = /** @type {import('@minecraft/server').Player} */ (event.source);
                safelyUse(player, type, player.selectedSlotIndex);
            }
        },
    });
});

// Cover launchers/control modes where the global event is emitted even if a
// custom-component callback is not. The per-player cooldown deduplicates it
// when both callbacks fire for the same use action.
world.afterEvents.itemUse.subscribe(({ source, itemStack }) => {
    if (itemStack && GUNS[itemStack.typeId])
        safelyUse(source, itemStack.typeId, source.selectedSlotIndex);
});

// Charge start/stop provides automatic fire for guns whose default mode is
// auto. The custom onUse event still handles a single tap and semi-auto guns.
world.afterEvents.itemStartUse.subscribe(({ source, itemStack }) => {
    const stats = GUNS[itemStack.typeId];
    if (!stats?.automatic || source.isSneaking) return;
    const slot = source.selectedSlotIndex;
    const token = safelyUse(source, itemStack.typeId, slot);
    if (token) heldTriggers.set(source.id, { player: source, type: itemStack.typeId, slot, token });
});
world.afterEvents.itemStopUse.subscribe(({ source }) => heldTriggers.delete(source.id));
world.afterEvents.playerLeave.subscribe(({ playerId }) => {
    cooldowns.delete(playerId);
    heldTriggers.delete(playerId);
});
system.runInterval(() => {
    for (const [id, trigger] of heldTriggers) {
        if (!trigger.player.isValid || trigger.player.isSneaking ||
            !safelyUse(trigger.player, trigger.type, trigger.slot, trigger.token)) heldTriggers.delete(id);
    }
}, 1);

// M17-style native -> server script-event transport. The packet contains only
// an action, never client-supplied damage or inventory state. The server checks
// the actual selected item each time and uses the same cooldown/ammo path as
// normal Minecraft use. A short lease bounds auto-fire if UP is lost or a menu
// opens; repeated FIRE events are heartbeats, not repeated semi-auto shots.
const overlayTriggers = new Map();
system.afterEvents.scriptEventReceive.subscribe((event) => {
    if (event.id !== "taczf:f" && event.id !== "taczf:s" &&
        event.id !== "taczf:r") return;
    const source = event.sourceEntity;
    if (!source || !source.isValid || source.typeId !== "minecraft:player") return;
    const player = /** @type {import('@minecraft/server').Player} */ (source);
    try {
        if (event.id === "taczf:s") {
            overlayTriggers.delete(player.id);
            return;
        }
        if (event.id === "taczf:r") {
            overlayTriggers.delete(player.id);
            const h = held(player);
            if (h && player.getGameMode() !== GameMode.Spectator) reload(player, h);
            return;
        }
        const existing = overlayTriggers.get(player.id);
        if (existing && existing.expires >= system.currentTick) {
            existing.expires = system.currentTick + 7;
            return;
        }
        const h = held(player);
        if (!h || player.isSneaking) return;
        const token = safelyUse(player, h.item.typeId, h.slot);
        if (token) overlayTriggers.set(player.id, {
            player, type: h.item.typeId, slot: h.slot, token,
            automatic: h.stats.automatic, expires: system.currentTick + 7,
        });
    } catch (error) {
        console.warn(`[TaCZ script] overlay event failed: ${error}`);
        tell(player, "TaCZ: overlay firing failed; see content log");
    }
});
world.afterEvents.playerLeave.subscribe(({ playerId }) => overlayTriggers.delete(playerId));
system.runInterval(() => {
    for (const [id, trigger] of overlayTriggers) {
        if (trigger.expires < system.currentTick || !trigger.player.isValid || trigger.player.isSneaking) {
            overlayTriggers.delete(id);
            continue;
        }
        // Verify selected slot, item type and token even for semi-auto leases.
        try {
            const h = held(trigger.player, trigger.type, trigger.slot);
            if (!h || h.item.getDynamicProperty(TOKEN) !== trigger.token) {
                overlayTriggers.delete(id);
                continue;
            }
            if (trigger.automatic && !safelyUse(trigger.player, trigger.type, trigger.slot, trigger.token))
                overlayTriggers.delete(id);
        } catch (error) {
            console.warn(`[TaCZ script] overlay tick failed: ${error}`);
            overlayTriggers.delete(id);
        }
    }
}, 1);
