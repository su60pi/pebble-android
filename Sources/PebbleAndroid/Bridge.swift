import Foundation
import PebbleCore

// Full C-ABI bridge exposing real PebbleCore:
// - GameCore, Mesher, AtlasCore (padded 2D atlas)
// - Icons.swift (16x16 pixel-art item/block icons for all 1,188 items!)
// - EntityModels.swift / EntityModels2.swift (articulated 3D mob geometry + painted RGBA8 skins!)
// - Systems/Crafting.swift + Items/Recipes.swift (real 2x2 & 3x3 crafting grid + full Recipe Book!)
// - Chat / Cheat commands (/give, /tp, /locate village/portal/biome, /summon, /time, /weather, /gamemode, /heal, /feed)

private struct PendingMesh {
    let cx: Int32
    let sy: Int32
    let cz: Int32
    let minY: Int32
    let mesh: MeshOutput
}

private struct PendingRemove {
    let cx: Int32
    let cz: Int32
    let sections: Int32
}

private final class AndroidHost: GameHost {
    let lock = NSLock()
    var pendingMeshes: [PendingMesh] = []
    var pendingRemoves: [PendingRemove] = []
    var needClear = false
    var screenOpen = false
    var screenPauses = false
    var pendingScreenCode: Int32 = 0 // 0 none, 1 pause, 2 death, 3 inv, 4 craft, 5 chest, 6 title
    var lastActionBar = ""
    var pendingSounds: [(Int32, Float, Float)] = []

    func hasScreen() -> Bool { screenOpen }
    func screenPausesGame() -> Bool { screenPauses }
    func openScreen(_ kind: String, _ data: ScreenData?) {
        lock.lock()
        switch kind {
        case "inventory", "creative": pendingScreenCode = 3
        case "crafting": pendingScreenCode = 4
        case "furnace", "blast_furnace", "smoker", "chest", "double_chest", "barrel", "shulker_box": pendingScreenCode = 5
        default: pendingScreenCode = 4
        }
        lock.unlock()
    }
    func openTrading(_ villager: Mob) { lock.lock(); pendingScreenCode = 4; lock.unlock() }
    func openVehicleChest(_ kind: String, _ vehicle: Entity) { lock.lock(); pendingScreenCode = 5; lock.unlock() }
    func openChat(_ prefix: String) { lock.lock(); pendingScreenCode = 7; lock.unlock() }
    func openDeathScreen(_ message: String) {
        lock.lock(); lastActionBar = message; pendingScreenCode = 2; lock.unlock()
    }
    func openPauseScreen() { lock.lock(); pendingScreenCode = 1; lock.unlock() }
    func openTitleScreen() { lock.lock(); pendingScreenCode = 6; lock.unlock() }
    func closeAllScreens() { screenOpen = false; screenPauses = false }
    func releasePointer() {}

    func showActionBar(_ text: String, _ time: Int) {
        lock.lock(); lastActionBar = text; lock.unlock()
    }
    func pushChat(_ line: String) {
        lock.lock(); lastActionBar = line; lock.unlock()
    }
    func pushToast(_ adv: AdvancementDef) {
        lock.lock(); lastActionBar = "Achievement: \(adv.title)"; lock.unlock()
    }
    func setBossBars(_ bars: [BossBarInfo]) {}

    func playSound(_ name: String, _ x: Double, _ y: Double, _ z: Double, _ volume: Double, _ pitch: Double) {
        let code: Int32
        if name.contains("dig") || name.contains("break") { code = 0 }
        else if name.contains("place") { code = 1 }
        else if name.contains("splash") || name.contains("swim") { code = 3 }
        else if name.contains("eat") || name.contains("drink") { code = 4 }
        else if name.contains("hurt") || name.contains("attack") || name.contains("hit") { code = 6 }
        else if name.contains("step") { code = 2 }
        else if name.contains("toast") || name.contains("orb") || name.contains("level") { code = 5 }
        else { return }
        lock.lock()
        if pendingSounds.count < 8 { pendingSounds.append((code, Float(volume), Float(pitch))) }
        lock.unlock()
    }
    func playUI(_ name: String) {
        lock.lock()
        if pendingSounds.count < 8 { pendingSounds.append((5, 0.5, 1.0)) }
        lock.unlock()
    }
    func setAudioEnvironment(_ underwater: Bool, _ caveFactor: Double) {}
    func setAudioListener(_ x: Double, _ y: Double, _ z: Double, _ yaw: Double) {}
    func tickMusic(_ mood: String, _ enabled: Bool) {}
    func stopDisc() {}

    func addParticles(_ type: String, _ x: Double, _ y: Double, _ z: Double, _ count: Int, _ spread: Double, _ cell: Int) {}
    func spawnPrecipitation(_ kind: String, _ x: Double, _ y: Double, _ z: Double, _ groundY: Double) {}

    func uploadMesh(_ cx: Int, _ sy: Int, _ cz: Int, _ minY: Int, _ mesh: MeshOutput) {
        lock.lock()
        pendingMeshes.append(PendingMesh(cx: Int32(cx), sy: Int32(sy), cz: Int32(cz), minY: Int32(minY), mesh: mesh))
        lock.unlock()
    }
    func removeChunkMeshes(_ cx: Int, _ cz: Int, _ sections: Int) {
        lock.lock()
        pendingRemoves.append(PendingRemove(cx: Int32(cx), cz: Int32(cz), sections: Int32(sections)))
        lock.unlock()
    }
    func clearAllSections() {
        lock.lock()
        needClear = true
        pendingMeshes.removeAll()
        pendingRemoves.removeAll()
        lock.unlock()
    }
}

private var gCore: GameCore? = nil
private var gHost: AndroidHost? = nil
private var gBuiltAtlas: BuiltAtlas? = nil
private var gAtlasBytes: [UInt8] = []
private var gAtlasCols: Int32 = 32
private var gAtlasRows: Int32 = 1
private var gAtlasCell: Int32 = 18
private var gAtlasCount: Int32 = 0
private var gLastPartial: Double = 0.0
private var gTimeSec: Double = 0.0
private var gActiveMesh: PendingMesh? = nil
private var gTickCount: Int64 = 0

// Interactive 3x3 crafting grid (also used as 2x2 when gw=2, gh=2 using indices 0,1,3,4)
private var gCraftGrid: [ItemStack?] = Array(repeating: nil, count: 9)

// Active mob geometry being copied to C++
private var gActiveMobGeom: EntityGeometry? = nil
private var gMobTypeList: [String] = []
private var gMobTypeMap: [String: Int32] = [:]

private func mobTypeIndex(_ name: String) -> Int32 {
    if let i = gMobTypeMap[name] { return i }
    let idx = Int32(gMobTypeList.count)
    gMobTypeList.append(name)
    gMobTypeMap[name] = idx
    return idx
}

private func buildPackedAtlas2D() {
    if gAtlasCount > 0 { return }
    let atlas = buildAtlas()
    gBuiltAtlas = atlas
    initIcons(atlas)

    let count = atlas.count
    let cols = 32
    let rows = max(1, (count + cols - 1) / cols)
    let cell = TILE + 2
    let imgW = cols * cell
    let imgH = rows * cell
    var buf = [UInt8](repeating: 0, count: imgW * imgH * 4)

    for layer in 0..<count {
        let src = atlas.pixels[layer]
        let ox = (layer % cols) * cell
        let oy = (layer / cols) * cell
        for dy in 0..<cell {
            let sy = min(TILE - 1, max(0, dy - 1))
            for dx in 0..<cell {
                let sx = min(TILE - 1, max(0, dx - 1))
                let si = (sy * TILE + sx) * 4
                let di = ((oy + dy) * imgW + (ox + dx)) * 4
                buf[di]     = src[si]
                buf[di + 1] = src[si + 1]
                buf[di + 2] = src[si + 2]
                buf[di + 3] = src[si + 3]
            }
        }
    }

    gAtlasBytes = buf
    gAtlasCols = Int32(cols)
    gAtlasRows = Int32(rows)
    gAtlasCell = Int32(cell)
    gAtlasCount = Int32(count)
}

private func writeCStr(_ s: String, _ dst: UnsafeMutablePointer<CChar>?, _ maxLen: Int32) {
    guard let dst = dst, maxLen > 1 else { return }
    let bytes = Array(s.utf8.prefix(Int(maxLen) - 1))
    for k in 0..<bytes.count { dst[k] = CChar(bitPattern: bytes[k]) }
    dst[bytes.count] = 0
}

private let gEditLock = NSLock()
private var gLocalBlockEdits: [(Int32, Int32, Int32, String)] = []
private var gSuppressBlockBroadcast = false

@_cdecl("pb_init")
public func pb_init(_ supportDirPtr: UnsafePointer<CChar>?) {
    if let p = supportDirPtr {
        pebbleSetSupportDir(String(cString: p))
    }
    if gCore == nil {
        pebbleOnBlockEdit = { x, y, z, cellV in
            if gSuppressBlockBroadcast { return }
            guard let p = gCore?.player else { return }
            let dx = Double(x) - p.x, dy = Double(y) - p.y, dz = Double(z) - p.z
            if dx * dx + dy * dy + dz * dz > 16.0 * 16.0 { return }
            let bid = cellV >> 4
            if bid == Int(B.water) || bid == Int(B.lava) { return } // avoid flooding LAN with water flow ticks
            let bname = bid == 0 ? "air" : (bid < blockDefs.count ? blockDefs[bid].name : "air")
            gEditLock.lock()
            if gLocalBlockEdits.count < 64 {
                gLocalBlockEdits.append((Int32(x), Int32(y), Int32(z), bname))
            }
            gEditLock.unlock()
        }
        let host = AndroidHost()
        let core = GameCore()
        core.host = host
        core.settings.renderDistance = 4
        core.settings.fancyGraphics = true
        core.settings.smoothLighting = true
        core.settings.shadows = false
        core.settings.clouds = true
        core.settings.autoJump = true
        gHost = host
        gCore = core
        buildPackedAtlas2D()
    }
}

@_cdecl("pb_get_atlas")
public func pb_get_atlas(
    _ outCols: UnsafeMutablePointer<Int32>?,
    _ outRows: UnsafeMutablePointer<Int32>?,
    _ outCell: UnsafeMutablePointer<Int32>?,
    _ outCount: UnsafeMutablePointer<Int32>?
) -> UnsafePointer<UInt8>? {
    buildPackedAtlas2D()
    outCols?.pointee = gAtlasCols
    outRows?.pointee = gAtlasRows
    outCell?.pointee = gAtlasCell
    outCount?.pointee = gAtlasCount
    return gAtlasBytes.withUnsafeBufferPointer { $0.baseAddress }
}

private let gIconLock = NSLock()

// Crisp 16x16 RGBA8 pixel-art item/block icon straight from PebbleCore Icons.swift!
@_cdecl("pb_get_item_icon")
public func pb_get_item_icon(_ itemId: Int32, _ outRgba1024: UnsafeMutablePointer<UInt8>?) -> Int32 {
    guard let out = outRgba1024 else { return 0 }
    let id = Int(itemId)
    guard id > 0 && id < itemDefs.count else { return 0 }
    gIconLock.lock()
    defer { gIconLock.unlock() }
    if gBuiltAtlas == nil { buildPackedAtlas2D() }
    let px = itemIconPixels(id)
    guard px.count >= 1024 else { return 0 }
    px.withUnsafeBufferPointer { out.update(from: $0.baseAddress!, count: 1024) }
    return 1
}

@_cdecl("pb_get_item_id_by_name")
public func pb_get_item_id_by_name(_ namePtr: UnsafePointer<CChar>?) -> Int32 {
    guard let namePtr = namePtr else { return 0 }
    return Int32(iidOpt(String(cString: namePtr)) ?? 0)
}

@_cdecl("pb_get_all_item_count")
public func pb_get_all_item_count() -> Int32 {
    return Int32(itemDefs.count)
}

// Return exact 6 atlas layer indices [down,up,north,south,west,east] + RGB tint for any block item
@_cdecl("pb_get_block_face_layers")
public func pb_get_block_face_layers(
    _ itemId: Int32,
    _ outLayers6: UnsafeMutablePointer<Int32>?,
    _ outTint3: UnsafeMutablePointer<Float>?
) -> Int32 {
    let id = Int(itemId)
    guard id > 0 && id < itemDefs.count, let blk = itemDefs[id].block else { return 0 }
    let bid = Int(blk)
    guard bid > 0 && bid < blockDefs.count else { return 0 }
    let bdef = blockDefs[bid]
    // Only render full 3D cube for solid/cube-like blocks (not flat flowers/doors/torches/beds)
    let sh = bdef.shape
    if sh != .cube && sh != .slab && sh != .stairs && sh != .piston && sh != .chest && sh != .hopper && sh != .cauldron {
        return 0
    }
    for f in 0..<6 {
        let tile = bdef.texFn?(0, f) ?? (bdef.tex.isEmpty ? 0 : Int(bdef.tex[min(f, bdef.tex.count - 1)]))
        outLayers6?[f] = Int32(tile)
    }
    // Tint matching Icons.swift:260
    let t = bdef.tint
    if t == 1 { outTint3?[0] = 0.486; outTint3?[1] = 0.741; outTint3?[2] = 0.310 }
    else if t == 2 { outTint3?[0] = 0.349; outTint3?[1] = 0.671; outTint3?[2] = 0.188 }
    else if t == 3 { outTint3?[0] = 0.247; outTint3?[1] = 0.463; outTint3?[2] = 0.894 }
    else { outTint3?[0] = 1.0; outTint3?[1] = 1.0; outTint3?[2] = 1.0 }
    return 1
}

private func itemCategoryCode(_ def: ItemDef) -> Int32 {
    let n = def.name
    if n.hasSuffix("_bed") { return 2 } // Beds
    if n.hasSuffix("_door") || n.hasSuffix("_trapdoor") || n.hasSuffix("_gate") { return 3 } // Doors & Gates
    if def.food != nil || def.category == "food" { return 7 } // Food
    if def.armor != nil || n.hasSuffix("_helmet") || n.hasSuffix("_chestplate") || n.hasSuffix("_leggings") || n.hasSuffix("_boots") || n == "shield" || n == "elytra" { return 6 } // Armor
    if n.hasSuffix("_sword") || n == "bow" || n == "crossbow" || n == "trident" || n == "arrow" || n == "mace" || def.category == "combat" { return 5 } // Weapons
    if def.tool != nil || n.hasSuffix("_pickaxe") || n.hasSuffix("_axe") || n.hasSuffix("_shovel") || n.hasSuffix("_hoe") || n == "shears" || n == "flint_and_steel" || n == "fishing_rod" || n.hasSuffix("bucket") || def.category == "tools" { return 4 } // Tools
    if n.hasSuffix("_spawn_egg") || def.category == "spawn_eggs" { return 11 } // Spawn Eggs
    if n.contains("potion") || n.contains("bottle") || def.category == "potions" { return 10 } // Potions
    if def.category == "redstone" || n.contains("redstone") || n.contains("repeater") || n.contains("comparator") || n.contains("piston") || n.contains("lever") || n.contains("rail") || n.contains("hopper") || n.contains("observer") || n.contains("dispenser") || n.contains("dropper") || n.contains("button") || n.contains("pressure_plate") { return 8 } // Redstone
    if n.contains("torch") || n.contains("lantern") || n.contains("candle") || n.contains("flower") || n.contains("tulip") || n.contains("sapling") || n.contains("painting") || n.contains("banner") || n.contains("carpet") || n.contains("sign") || n.contains("head") || n.contains("skull") || n.contains("chest") || n.contains("furnace") || n.contains("table") || n.contains("anvil") || n.contains("bookshelf") { return 9 } // Decor & Stations
    if def.block != nil { return 1 } // Blocks
    return 12 // Materials / Misc
}

@_cdecl("pb_get_item_meta")
public func pb_get_item_meta(
    _ itemId: Int32,
    _ outIsFood: UnsafeMutablePointer<Int32>?,
    _ outIsBlock: UnsafeMutablePointer<Int32>?,
    _ outName: UnsafeMutablePointer<CChar>?, _ nameLen: Int32
) -> Int32 {
    let id = Int(itemId)
    guard id > 0 && id < itemDefs.count else { return 0 }
    let def = itemDefs[id]
    outIsFood?.pointee = def.food != nil ? 1 : 0
    outIsBlock?.pointee = def.block != nil ? 1 : 0
    writeCStr(def.name, outName, nameLen)
    return 1
}

@_cdecl("pb_get_item_category")
public func pb_get_item_category(_ itemId: Int32) -> Int32 {
    let id = Int(itemId)
    guard id > 0 && id < itemDefs.count else { return 0 }
    return itemCategoryCode(itemDefs[id])
}

@_cdecl("pb_create_world")
public func pb_create_world(
    _ namePtr: UnsafePointer<CChar>?,
    _ seedPtr: UnsafePointer<CChar>?,
    _ mode: Int32,
    _ difficulty: Int32
) {
    guard let core = gCore else { return }
    let name = namePtr.map { String(cString: $0) } ?? "Pebble World"
    let seed = seedPtr.map { String(cString: $0) } ?? "20261229"
    gHost?.screenOpen = false
    gHost?.screenPauses = false
    core.createWorld(name: name, seedText: seed, mode: Int(mode), difficulty: Int(difficulty))
    for _ in 0..<24 {
        pebblePumpMainQueue()
        _ = core.frame(dtMs: 16.6)
    }
}

@_cdecl("pb_set_settings")
public func pb_set_settings(_ renderDist: Int32, _ fov: Int32, _ autoJump: Int32, _ gamma: Float, _ sensitivity: Float) {
    guard let core = gCore else { return }
    let rd = max(3, min(10, Int(renderDist)))
    let changedDist = core.settings.renderDistance != rd
    core.settings.renderDistance = rd
    core.settings.fov = max(55, min(100, Int(fov)))
    core.settings.autoJump = autoJump != 0
    core.settings.gamma = Double(max(0, min(1, gamma)))
    core.settings.sensitivity = Double(max(0.1, min(1.0, sensitivity)))
    if changedDist && core.hasWorld() {
        core.remeshAllLoaded()
    }
}

@_cdecl("pb_set_screen_open")
public func pb_set_screen_open(_ open: Int32, _ pauses: Int32) {
    gHost?.screenOpen = (open != 0)
    gHost?.screenPauses = (pauses != 0)
    if open != 0 { gCore?.clearInput() }
}

@_cdecl("pb_frame")
public func pb_frame(_ dtMs: Double) -> Double {
    guard let core = gCore else { return 0 }
    pebblePumpMainQueue()
    let clamped = max(1.0, min(50.0, dtMs))
    gTimeSec += clamped / 1000.0
    gTickCount += 1
    let partial = core.frame(dtMs: clamped)
    gLastPartial = partial
    pebblePumpMainQueue()
    return partial
}

@_cdecl("pb_get_cam_and_sky")
public func pb_get_cam_and_sky(_ out: UnsafeMutablePointer<Float>?) {
    guard let out = out, let core = gCore, core.hasWorld() else { return }
    let cam = core.camState(gLastPartial, timeSec: gTimeSec)
    let w = core.world
    let angle = w.sunAngle()
    let sunH = Foundation.cos(angle * .pi * 2)
    let sunX = Foundation.sin(angle * .pi * 2)
    let day = min(1.0, max(0.0, sunH * 2 + 0.5))
    let dusk = min(1.0, max(0.0, 1.0 - abs(sunH) * 3.2))
    let rain = Float(w.rainLevel)

    var zenR: Float = 0.012 + (0.45 - 0.012) * Float(day)
    var zenG: Float = 0.015 + (0.65 - 0.015) * Float(day)
    var zenB: Float = 0.04  + (1.0  - 0.04)  * Float(day)
    var horR: Float = 0.04  + (0.74 - 0.04)  * Float(day)
    var horG: Float = 0.05  + (0.84 - 0.05)  * Float(day)
    var horB: Float = 0.10  + (1.0  - 0.10)  * Float(day)
    // Warm sunset / sunrise glow on horizon
    horR = min(1.0, horR + Float(dusk) * 0.28)
    horG = min(1.0, horG + Float(dusk) * 0.10)

    if w.dim == .nether {
        let f = w.info.fogColor
        horR = Float(f.0); horG = Float(f.1); horB = Float(f.2)
        zenR = horR * 0.55; zenG = horG * 0.5; zenB = horB * 0.5
    } else if w.dim == .end {
        horR = 0.07; horG = 0.06; horB = 0.10
        zenR = 0.03; zenG = 0.025; zenB = 0.05
    }
    var fogR = horR, fogG = horG, fogB = horB
    if cam.underwater {
        fogR = 0.12; fogG = 0.30; fogB = 0.58
    } else if cam.underLava {
        fogR = 0.60; fogG = 0.18; fogB = 0.04
    }
    let gray = (horR + horG + horB) / 3.0
    fogR += (gray * 0.75 - fogR) * rain
    fogG += (gray * 0.75 - fogG) * rain
    fogB += (gray * 0.80 - fogB) * rain
    let dayLight = Float(min(1.0, max(0.08, day + cam.nightVision)))

    out[0] = Float(cam.x)
    out[1] = Float(cam.y)
    out[2] = Float(cam.z)
    out[3] = Float(cam.yaw)
    out[4] = Float(cam.pitch)
    out[5] = Float(cam.fov)
    out[6] = cam.underwater ? 1.0 : 0.0
    out[7] = cam.underLava ? 1.0 : 0.0
    out[8] = dayLight
    out[9] = fogR; out[10] = fogG; out[11] = fogB
    out[12] = zenR; out[13] = zenG; out[14] = zenB
    out[15] = Float(sunX); out[16] = Float(sunH); out[17] = Float(gTimeSec)
}

@_cdecl("pb_get_hud")
public func pb_get_hud(_ out: UnsafeMutablePointer<Int32>?) {
    guard let out = out, let core = gCore, core.hasWorld(), let p = core.player else { return }
    out[0] = Int32(ceil(p.health))
    out[1] = Int32(ceil(p.maxHealth))
    out[2] = Int32(p.hunger)
    out[3] = Int32(max(0, p.airSupply / 30))
    out[4] = Int32(p.selectedSlot)
    out[5] = Int32(p.xpLevel)
    if let tgt = core.targetedBlock {
        out[6] = 1
        out[7] = Int32(tgt.x)
        out[8] = Int32(tgt.y)
        out[9] = Int32(tgt.z)
    } else {
        out[6] = 0; out[7] = 0; out[8] = 0; out[9] = 0
    }
    out[10] = Int32(max(0, min(100, p.breakingProgress * 100.0)))
    out[11] = Int32(p.gameMode)
    out[12] = Int32(core.world.chunks.count)
    out[13] = p.health <= 0 ? 1 : 0
    out[14] = Int32(core.world.entities.count)
    out[15] = Int32(core.world.dayTime)
}

@_cdecl("pb_get_hand_state")
public func pb_get_hand_state(_ out: UnsafeMutablePointer<Float>?) {
    guard let out = out, let core = gCore, core.hasWorld(), let p = core.player else { return }
    let main = p.inventory[p.selectedSlot]
    let off = p.offHand
    out[0] = Float(main?.id ?? 0)
    out[1] = Float(off?.id ?? 0)
    out[2] = Float(p.attackAnim)
    out[3] = p.usingItem ? 1.0 : 0.0
    out[4] = Float(p.limbSwing)
    out[5] = Float(p.limbAmp)
    out[6] = (main.map { itemDef($0.id).block != nil } ?? false) ? 1.0 : 0.0
    out[7] = (off.map { itemDef($0.id).block != nil } ?? false) ? 1.0 : 0.0
}

@_cdecl("pb_pop_screen")
public func pb_pop_screen() -> Int32 {
    guard let h = gHost else { return 0 }
    h.lock.lock()
    let c = h.pendingScreenCode
    h.pendingScreenCode = 0
    h.lock.unlock()
    return c
}

@_cdecl("pb_pop_sound")
public func pb_pop_sound(_ outVol: UnsafeMutablePointer<Float>?, _ outPitch: UnsafeMutablePointer<Float>?) -> Int32 {
    guard let h = gHost else { return -1 }
    h.lock.lock()
    if h.pendingSounds.isEmpty { h.lock.unlock(); return -1 }
    let s = h.pendingSounds.removeFirst()
    h.lock.unlock()
    outVol?.pointee = s.1
    outPitch?.pointee = s.2
    return s.0
}

@_cdecl("pb_pop_clear")
public func pb_pop_clear() -> Int32 {
    guard let h = gHost else { return 0 }
    h.lock.lock()
    let c: Int32 = h.needClear ? 1 : 0
    h.needClear = false
    h.lock.unlock()
    return c
}

@_cdecl("pb_pop_remove")
public func pb_pop_remove(_ outCx: UnsafeMutablePointer<Int32>?, _ outCz: UnsafeMutablePointer<Int32>?, _ outSec: UnsafeMutablePointer<Int32>?) -> Int32 {
    guard let h = gHost else { return 0 }
    h.lock.lock()
    if h.pendingRemoves.isEmpty { h.lock.unlock(); return 0 }
    let r = h.pendingRemoves.removeFirst()
    h.lock.unlock()
    outCx?.pointee = r.cx; outCz?.pointee = r.cz; outSec?.pointee = r.sections
    return 1
}

@_cdecl("pb_pop_mesh")
public func pb_pop_mesh(_ outHeader: UnsafeMutablePointer<Int32>?) -> Int32 {
    guard let h = gHost, let outHeader = outHeader else { return 0 }
    h.lock.lock()
    if h.pendingMeshes.isEmpty { h.lock.unlock(); return 0 }
    let pm = h.pendingMeshes.removeFirst()
    h.lock.unlock()
    gActiveMesh = pm
    outHeader[0] = pm.cx; outHeader[1] = pm.sy; outHeader[2] = pm.cz; outHeader[3] = pm.minY
    outHeader[4] = Int32(pm.mesh.opaque.count); outHeader[5] = Int32(pm.mesh.opaque.idx.count)
    outHeader[6] = Int32(pm.mesh.cutout.count); outHeader[7] = Int32(pm.mesh.cutout.idx.count)
    outHeader[8] = Int32(pm.mesh.translucent.count); outHeader[9] = Int32(pm.mesh.translucent.idx.count)
    return 1
}

@_cdecl("pb_copy_mesh_layer")
public func pb_copy_mesh_layer(_ layerKind: Int32, _ dstData: UnsafeMutablePointer<UInt32>?, _ dstIdx: UnsafeMutablePointer<UInt32>?) {
    guard let pm = gActiveMesh else { return }
    let layer: MeshLayer = layerKind == 0 ? pm.mesh.opaque : (layerKind == 1 ? pm.mesh.cutout : pm.mesh.translucent)
    if let dstData = dstData, !layer.data.isEmpty {
        layer.data.withUnsafeBufferPointer { dstData.update(from: $0.baseAddress!, count: $0.count) }
    }
    if let dstIdx = dstIdx, !layer.idx.isEmpty {
        layer.idx.withUnsafeBufferPointer { dstIdx.update(from: $0.baseAddress!, count: $0.count) }
    }
}

@_cdecl("pb_release_mesh")
public func pb_release_mesh() { gActiveMesh = nil }

// ---- Real Articulated 3D Mob Models & Painted Skins from EntityModels.swift ----
@_cdecl("pb_get_mob_type_name")
public func pb_get_mob_type_name(_ idx: Int32, _ dst: UnsafeMutablePointer<CChar>?, _ maxLen: Int32) -> Int32 {
    let i = Int(idx)
    guard i >= 0 && i < gMobTypeList.count else { return 0 }
    writeCStr(gMobTypeList[i], dst, maxLen)
    return 1
}

private func partRoleCode(_ name: String) -> Int32 {
    switch name {
    case "head", "hat": return 1
    case "armR": return 2
    case "armL": return 3
    case "legR": return 4
    case "legL": return 5
    case "legFR": return 6
    case "legFL": return 7
    case "legBR": return 8
    case "legBL": return 9
    case "wingR": return 10
    case "wingL": return 11
    case "tail": return 12
    default:
        if name.hasPrefix("tent") {
            let ti = Int32(name.dropFirst(4)) ?? 0
            return 20 + min(8, max(0, ti))
        }
        return 0
    }
}

private func animKindCode(_ anim: String) -> Int32 {
    switch anim {
    case "zombie": return 1
    case "skeleton": return 2
    case "biped", "illager", "villager", "fly_biped": return 3
    case "quad", "quadTail", "horse": return 4
    case "creeper": return 5
    case "spider": return 6
    case "chicken": return 7
    case "slime": return 8
    case "squid": return 9
    case "bat": return 10
    case "fish", "dolphin": return 11
    case "bee": return 12
    case "parrot", "phantom": return 13
    case "rabbit", "frog": return 14
    case "ghast": return 15
    case "dragon": return 16
    case "snowman", "strider", "silverfish": return 17
    default: return 0
    }
}

// Header ints (6): vertCount, skinW, skinH, partCount, animKind, scale*1000
@_cdecl("pb_build_mob_model")
public func pb_build_mob_model(_ typeIdx: Int32, _ outHeader: UnsafeMutablePointer<Int32>?) -> Int32 {
    guard let outHeader = outHeader else { return 0 }
    let i = Int(typeIdx)
    let rawName = (i >= 0 && i < gMobTypeList.count) ? gMobTypeList[i] : "pig"
    let resolved = hasModel(rawName) ? rawName : "pig"
    let geom = buildEntityGeometry(resolved)
    gActiveMobGeom = geom
    outHeader[0] = Int32(geom.vertexCount)
    outHeader[1] = Int32(geom.skin.w)
    outHeader[2] = Int32(geom.skin.h)
    outHeader[3] = Int32(min(24, geom.model.parts.count))
    outHeader[4] = animKindCode(geom.model.anim)
    outHeader[5] = Int32(geom.model.scale * 1000.0)
    return 1
}

@_cdecl("pb_copy_mob_model")
public func pb_copy_mob_model(
    _ dstVerts: UnsafeMutablePointer<Float>?,
    _ dstSkin: UnsafeMutablePointer<UInt8>?,
    _ dstPivots: UnsafeMutablePointer<Float>?,
    _ dstRots: UnsafeMutablePointer<Float>?,
    _ dstRoles: UnsafeMutablePointer<Int32>?
) {
    guard let g = gActiveMobGeom else { return }
    if let dstVerts = dstVerts, !g.verts.isEmpty {
        g.verts.withUnsafeBufferPointer { dstVerts.update(from: $0.baseAddress!, count: $0.count) }
    }
    if let dstSkin = dstSkin, !g.skin.data.isEmpty {
        g.skin.data.withUnsafeBufferPointer { dstSkin.update(from: $0.baseAddress!, count: $0.count) }
    }
    let pc = min(24, g.model.parts.count)
    for pi in 0..<24 {
        if pi < pc {
            let p = g.model.parts[pi]
            dstPivots?[pi * 3 + 0] = Float(p.pivot.0 / 16.0)
            dstPivots?[pi * 3 + 1] = Float(p.pivot.1 / 16.0)
            dstPivots?[pi * 3 + 2] = Float(p.pivot.2 / 16.0)
            dstRots?[pi * 3 + 0] = Float(p.rot.0)
            dstRots?[pi * 3 + 1] = Float(p.rot.1)
            dstRots?[pi * 3 + 2] = Float(p.rot.2)
            dstRoles?[pi] = partRoleCode(p.name)
        } else {
            dstPivots?[pi * 3 + 0] = 0; dstPivots?[pi * 3 + 1] = 0; dstPivots?[pi * 3 + 2] = 0
            dstRots?[pi * 3 + 0] = 0; dstRots?[pi * 3 + 1] = 0; dstRots?[pi * 3 + 2] = 0
            dstRoles?[pi] = 0
        }
    }
    gActiveMobGeom = nil
}

// 12 floats per entity: x, y, z, yaw, headYaw, pitch, limbSwing, limbAmp, hurt, itemId, typeIdx, isItem
@_cdecl("pb_get_entities")
public func pb_get_entities(_ out: UnsafeMutablePointer<Float>?, _ maxCount: Int32) -> Int32 {
    guard let out = out, let core = gCore, core.hasWorld(), let p = core.player else { return 0 }
    var n: Int32 = 0
    for ref in core.world.entities {
        if n >= maxCount { break }
        guard let e = ref as? Entity, !e.dead, !e.isPlayer else { continue }
        let dx = e.x - p.x, dz = e.z - p.z
        if dx * dx + dz * dz > 64.0 * 64.0 { continue }
        let base = Int(n) * 12
        out[base + 0] = Float(e.x)
        out[base + 1] = Float(e.y)
        out[base + 2] = Float(e.z)
        out[base + 3] = Float(e.yaw)
        if let ie = e as? ItemEntity {
            out[base + 4] = 0; out[base + 5] = 0
            out[base + 6] = Float(e.age) * 0.1; out[base + 7] = 1
            out[base + 8] = 0
            out[base + 9] = Float(ie.stack.id)
            out[base + 10] = 0
            out[base + 11] = 1.0 // Dropped item miniature!
        } else {
            var hurt: Float = 0
            var swing: Float = 0, amp: Float = 0
            var headYaw: Float = 0
            let pitch: Float = Float(e.pitch)
            if let liv = e as? LivingEntity {
                if liv.hurtTime > 0 { hurt = 1 }
                swing = Float(liv.limbSwing)
                amp = Float(liv.limbAmp)
                out[base + 3] = Float(liv.bodyYaw)
                var dy = (liv.headYaw - liv.bodyYaw).truncatingRemainder(dividingBy: 2.0 * .pi)
                if dy > .pi { dy -= 2.0 * .pi } else if dy < -.pi { dy += 2.0 * .pi }
                headYaw = Float(dy)
            }
            out[base + 4] = headYaw
            out[base + 5] = pitch
            out[base + 6] = swing
            out[base + 7] = amp
            out[base + 8] = hurt
            out[base + 9] = 0
            out[base + 10] = Float(mobTypeIndex(e.type))
            out[base + 11] = 0.0 // Articulated mob!
        }
        n += 1
    }
    return n
}

// ---- Inventory Slots & Real 2x2 / 3x3 Crafting Grid ----
@_cdecl("pb_get_slot_info")
public func pb_get_slot_info(
    _ slot: Int32,
    _ outCount: UnsafeMutablePointer<Int32>?,
    _ outName: UnsafeMutablePointer<CChar>?,
    _ maxLen: Int32
) -> Int32 {
    guard let core = gCore, core.hasWorld(), let p = core.player else {
        outCount?.pointee = 0; return 0
    }
    let idx = Int(slot)
    guard idx >= 0 && idx < p.inventory.count, let st = p.inventory[idx] else {
        outCount?.pointee = 0
        if let outName = outName, maxLen > 0 { outName[0] = 0 }
        return 0
    }
    outCount?.pointee = Int32(st.count)
    writeCStr(itemName(st.id), outName, maxLen)
    return Int32(st.id)
}

private func countItem(_ p: Player, _ id: Int) -> Int {
    var total = 0
    for st in p.inventory { if let s = st, s.id == id { total += s.count } }
    return total
}

private func removeItem(_ p: Player, _ id: Int, _ qty: Int) {
    var rem = qty
    for i in 0..<p.inventory.count where rem > 0 {
        if let s = p.inventory[i], s.id == id {
            let take = min(rem, s.count)
            s.count -= take; rem -= take
            if s.count <= 0 { p.inventory[i] = nil }
        }
    }
}

private func addItem(_ p: Player, _ id: Int, _ qty: Int) {
    var rem = qty
    let maxS = itemDef(id).maxStack
    for i in 0..<p.inventory.count where rem > 0 {
        if let s = p.inventory[i], s.id == id, s.count < maxS {
            let add = min(rem, maxS - s.count)
            s.count += add; rem -= add
        }
    }
    for i in 0..<p.inventory.count where rem > 0 {
        if p.inventory[i] == nil {
            let add = min(rem, maxS)
            p.inventory[i] = ItemStack(id, add)
            rem -= add
        }
    }
}

// Return all placed crafting grid items back to inventory
@_cdecl("pb_craft_clear_grid")
public func pb_craft_clear_grid() {
    guard let p = gCore?.player else { return }
    for i in 0..<9 {
        if let s = gCraftGrid[i] {
            addItem(p, s.id, s.count)
            gCraftGrid[i] = nil
        }
    }
}

// Move 1 item from invSlot into craftCell (0..8)
@_cdecl("pb_craft_put_from_inv")
public func pb_craft_put_from_inv(_ craftCell: Int32, _ invSlot: Int32) -> Int32 {
    guard let p = gCore?.player else { return 0 }
    let ci = Int(craftCell), si = Int(invSlot)
    guard ci >= 0 && ci < 9 && si >= 0 && si < p.inventory.count else { return 0 }
    guard let src = p.inventory[si] else { return 0 }
    if let cur = gCraftGrid[ci] {
        if cur.id == src.id && cur.count < itemDef(cur.id).maxStack {
            cur.count += 1
        } else {
            return 0
        }
    } else {
        gCraftGrid[ci] = ItemStack(src.id, 1)
    }
    if p.gameMode != GameMode.creative {
        src.count -= 1
        if src.count <= 0 { p.inventory[si] = nil }
    }
    return 1
}

// Take stack from craftCell back to player inventory
@_cdecl("pb_craft_take_cell")
public func pb_craft_take_cell(_ craftCell: Int32) {
    guard let p = gCore?.player else { return }
    let ci = Int(craftCell)
    guard ci >= 0 && ci < 9, let s = gCraftGrid[ci] else { return }
    addItem(p, s.id, s.count)
    gCraftGrid[ci] = nil
}

@_cdecl("pb_craft_get_cell")
public func pb_craft_get_cell(_ craftCell: Int32, _ outCount: UnsafeMutablePointer<Int32>?) -> Int32 {
    let ci = Int(craftCell)
    guard ci >= 0 && ci < 9, let s = gCraftGrid[ci] else {
        outCount?.pointee = 0; return 0
    }
    outCount?.pointee = Int32(s.count)
    return Int32(s.id)
}

private func subGrid(_ gw: Int, _ gh: Int) -> [ItemStack?] {
    if gw == 2 && gh == 2 {
        return [gCraftGrid[0], gCraftGrid[1], gCraftGrid[3], gCraftGrid[4]]
    }
    return gCraftGrid
}

@_cdecl("pb_craft_match")
public func pb_craft_match(_ gw: Int32, _ gh: Int32, _ outCount: UnsafeMutablePointer<Int32>?) -> Int32 {
    let g = subGrid(Int(gw), Int(gh))
    guard let m = matchCrafting(g, Int(gw), Int(gh)) else {
        outCount?.pointee = 0; return 0
    }
    outCount?.pointee = Int32(m.out.count)
    return Int32(m.out.id)
}

@_cdecl("pb_craft_execute")
public func pb_craft_execute(_ gw: Int32, _ gh: Int32) -> Int32 {
    guard let p = gCore?.player else { return 0 }
    var g = subGrid(Int(gw), Int(gh))
    guard let m = matchCrafting(g, Int(gw), Int(gh)) else { return 0 }
    let remainders = consumeCraftingGrid(&g)
    if gw == 2 && gh == 2 {
        gCraftGrid[0] = g[0]; gCraftGrid[1] = g[1]
        gCraftGrid[3] = g[2]; gCraftGrid[4] = g[3]
    } else {
        gCraftGrid = g
    }
    addItem(p, m.out.id, m.out.count)
    for rem in remainders { addItem(p, rem.id, rem.count) }
    return Int32(m.out.id)
}

// ---- Full PebbleCore Recipe Book ----
@_cdecl("pb_recipe_count")
public func pb_recipe_count() -> Int32 {
    return Int32(craftingRecipes.count)
}

private func resolveIngredient(_ name: String) -> Int {
    if name.hasPrefix("#") {
        let tag = String(name.dropFirst())
        if let first = TAGS[tag]?.first, let id = iidOpt(first) { return id }
        return 0
    }
    return iidOpt(name) ?? 0
}

// outGrid9 receives 9 itemIds laid out row-major in a 3x3 grid; returns result itemId
@_cdecl("pb_recipe_info")
public func pb_recipe_info(_ idx: Int32, _ outGrid9: UnsafeMutablePointer<Int32>?, _ outCount: UnsafeMutablePointer<Int32>?) -> Int32 {
    let i = Int(idx)
    guard i >= 0 && i < craftingRecipes.count else { return 0 }
    for k in 0..<9 { outGrid9?[k] = 0 }
    switch craftingRecipes[i] {
    case .shaped(let w, let h, let grid, let out, let count):
        for r in 0..<min(3, h) {
            for c in 0..<min(3, w) {
                if let nm = grid[r * w + c] {
                    outGrid9?[r * 3 + c] = Int32(resolveIngredient(nm))
                }
            }
        }
        outCount?.pointee = Int32(count)
        return Int32(iidOpt(out) ?? 0)
    case .shapeless(let inputs, let out, let count):
        for (k, nm) in inputs.prefix(9).enumerated() {
            outGrid9?[k] = Int32(resolveIngredient(nm))
        }
        outCount?.pointee = Int32(count)
        return Int32(iidOpt(out) ?? 0)
    }
}

@_cdecl("pb_recipe_autofill")
public func pb_recipe_autofill(_ idx: Int32, _ gw: Int32, _ gh: Int32) -> Int32 {
    guard let p = gCore?.player else { return 0 }
    let i = Int(idx)
    guard i >= 0 && i < craftingRecipes.count else { return 0 }
    pb_craft_clear_grid()

    var neededCells: [(Int, String)] = []
    switch craftingRecipes[i] {
    case .shaped(let w, let h, let grid, _, _):
        if w > Int(gw) || h > Int(gh) { return -1 } // Needs 3x3 crafting table!
        for r in 0..<h {
            for c in 0..<w {
                if let nm = grid[r * w + c] {
                    neededCells.append((r * 3 + c, nm))
                }
            }
        }
    case .shapeless(let inputs, _, _):
        if inputs.count > Int(gw * gh) { return -1 }
        for (k, nm) in inputs.enumerated() {
            let cell = (gw == 2 && gh == 2) ? [0, 1, 3, 4][k] : k
            neededCells.append((cell, nm))
        }
    }

    // Pull ingredients from inventory (or spawn directly in Creative)
    var taken: [(Int, Int)] = []
    for (cell, nm) in neededCells {
        var foundId: Int? = nil
        if nm.hasPrefix("#") {
            let tag = String(nm.dropFirst())
            if let members = TAGS[tag] {
                if p.gameMode == GameMode.creative {
                    foundId = members.compactMap { iidOpt($0) }.first
                } else {
                    for m in members {
                        if let id = iidOpt(m), countItem(p, id) >= 1 { foundId = id; break }
                    }
                }
            }
        } else if let id = iidOpt(nm) {
            if p.gameMode == GameMode.creative || countItem(p, id) >= 1 { foundId = id }
        }
        guard let fid = foundId else {
            // Rollback
            for (c, id) in taken {
                addItem(p, id, 1)
                gCraftGrid[c] = nil
            }
            return 0
        }
        if p.gameMode != GameMode.creative { removeItem(p, fid, 1) }
        gCraftGrid[cell] = ItemStack(fid, 1)
        taken.append((cell, fid))
    }
    return 1
}

// ---- Chat / Cheat Commands including /give, /tp, /locate village/portal/biome, /summon, /time, /weather ----
@_cdecl("pb_run_command")
public func pb_run_command(_ cmdPtr: UnsafePointer<CChar>?, _ outBuf: UnsafeMutablePointer<CChar>?, _ maxLen: Int32) -> Int32 {
    guard let cmdPtr = cmdPtr, let core = gCore, core.hasWorld(), let p = core.player else {
        writeCStr("No world loaded.", outBuf, maxLen); return 0
    }
    var raw = String(cString: cmdPtr).trimmingCharacters(in: .whitespacesAndNewlines)
    if raw.hasPrefix("/") { raw.removeFirst() }
    let parts = raw.split(separator: " ").map(String.init)
    guard let cmd = parts.first?.lowercased() else { return 0 }
    let w = core.world

    func reply(_ s: String) { writeCStr(s, outBuf, maxLen) }

    switch cmd {
    case "help":
        reply("/give <item> [n] | /tp <x> <y> <z> | /locate <village|ruined_portal|stronghold|desert_temple|biome> | /summon <mob> | /time set <day|night|ticks> | /weather <clear|rain> | /gamemode <survival|creative> | /heal | /feed | /seed | /biome")
    case "seed":
        reply("Seed: \(w.seed)")
    case "biome":
        let bid = w.biomeAt(Int(Foundation.floor(p.x)), Int(Foundation.floor(p.y)), Int(Foundation.floor(p.z)))
        let name = BIOMES[bid]?.name ?? "unknown"
        reply("Biome: \(name) (id \(bid))")
    case "heal":
        p.health = p.maxHealth; p.hunger = 20; p.saturation = 5.0
        reply("Healed to full HP & food!")
    case "feed":
        p.hunger = 20; p.saturation = 5.0
        reply("Hunger restored!")
    case "clear":
        for i in 0..<p.inventory.count { p.inventory[i] = nil }
        reply("Inventory cleared.")
    case "gamemode":
        let m = parts.count > 1 ? parts[1].lowercased() : "creative"
        if m == "creative" || m == "c" || m == "1" {
            p.setGameMode(GameMode.creative); reply("Mode: Creative")
        } else {
            p.setGameMode(GameMode.survival); reply("Mode: Survival")
        }
    case "time":
        if parts.count >= 3 && parts[1].lowercased() == "set" {
            let v = parts[2].lowercased()
            switch v {
            case "day": w.dayTime = 1000
            case "noon": w.dayTime = 6000
            case "sunset": w.dayTime = 12500
            case "night": w.dayTime = 14000
            case "midnight": w.dayTime = 18000
            default: w.dayTime = (Int(v) ?? 1000) % 24000
            }
            reply("Time set to \(w.dayTime)")
        } else {
            reply("Time: \(w.dayTime) / 24000")
        }
    case "weather":
        let kind = parts.count > 1 ? parts[1].lowercased() : "clear"
        if kind == "rain" { w.raining = true; w.thundering = false; reply("Weather: Rain") }
        else if kind == "thunder" { w.raining = true; w.thundering = true; reply("Weather: Thunder") }
        else { w.raining = false; w.thundering = false; reply("Weather: Clear") }
    case "tp":
        guard parts.count >= 4,
              let tx = Double(parts[1]), let ty = Double(parts[2]), let tz = Double(parts[3]) else {
            reply("Usage: /tp <x> <y> <z>"); return 0
        }
        p.x = tx; p.y = ty; p.z = tz; p.prevX = tx; p.prevY = ty; p.prevZ = tz; p.vx = 0; p.vy = 0; p.vz = 0
        reply("Teleported to \(Int(tx)) \(Int(ty)) \(Int(tz))")
    case "give":
        guard parts.count >= 2 else { reply("Usage: /give <item> [count]"); return 0 }
        let name = parts[1].lowercased()
        let qty = parts.count >= 3 ? max(1, min(64, Int(parts[2]) ?? 64)) : 64
        guard let id = iidOpt(name) else { reply("Unknown item: \(name)"); return 0 }
        addItem(p, id, qty)
        reply("Gave \(qty)x \(name)")
    case "dim":
        let d = parts.count > 1 ? parts[1].lowercased() : "nether"
        if d == "nether" {
            core.androidTravelToDimension(.nether)
            reply("Entered the Nether! (\(Int(p.x)) \(Int(p.y)) \(Int(p.z)))")
        } else if d == "end" {
            core.androidTravelToDimension(.end)
            reply("Entered the End! (\(Int(p.x)) \(Int(p.y)) \(Int(p.z)))")
        } else {
            core.androidTravelToDimension(.overworld)
            reply("Returned to Overworld! (\(Int(p.x)) \(Int(p.y)) \(Int(p.z)))")
        }
    case "summon":
        guard parts.count >= 2 else { reply("Usage: /summon <mob>"); return 0 }
        let mob = parts[1].lowercased()
        let sy = (mob == "bat" || mob == "bee" || mob == "parrot" || mob == "phantom") ? p.y + 3.0 : p.y
        if spawnMob(w, mob, p.x + 2, sy, p.z + 2) != nil {
            reply("Summoned \(mob)!")
        } else {
            reply("Unknown mob: \(mob)")
        }
    case "locate":
        guard parts.count >= 2 else { reply("Usage: /locate <village|ruined_portal|stronghold|desert_temple|biome> [name]"); return 0 }
        let target = parts[1].lowercased()
        let gen = overworldGen(w.seed)
        if target == "biome" && parts.count >= 3 {
            let want = parts[2].lowercased()
            let wantOcean = want.contains("ocean") || want.contains("river")
            let px = Int(p.x), pz = Int(p.z)
            for ring in 1...50 {
                let step = ring * 80
                for dir in [(1,0),(-1,0),(0,1),(0,-1),(1,1),(-1,1),(1,-1),(-1,-1)] {
                    let tx = px + dir.0 * step, tz = pz + dir.1 * step
                    let b = gen.surfaceBiomeAt(Double(tx), Double(tz))
                    if !wantOcean && isOceanBiome(Int(b.rawValue)) { continue }
                    let bn = (BIOMES[Int(b.rawValue)]?.name ?? "").lowercased().replacingOccurrences(of: " ", with: "_")
                    if bn.contains(want) {
                        let ty = max(63, gen.heightEstimate(Double(tx), Double(tz)) + 2)
                        reply("BIOME \(bn) at \(tx) \(ty) \(tz)")
                        return 1
                    }
                }
            }
            reply("Biome '\(want)' not found nearby.")
            return 0
        }
        let structName = (target == "portal" || target == "nether_portal") ? "ruined_portal" : (target == "temple" ? "desert_temple" : target)
        // Special handling for stronghold: real ring positions underground at Y=18!
        if structName == "stronghold" {
            let positions = strongholdPositions(w.seed)
            var best: (Int, Int, Int)? = nil
            var bestD = Int.max
            for (scx, scz) in positions {
                let wx = scx * 16 + 8, wz = scz * 16 + 8
                let d2 = (wx - Int(p.x)) * (wx - Int(p.x)) + (wz - Int(p.z)) * (wz - Int(p.z))
                if d2 < bestD { bestD = d2; best = (wx, 18, wz) }
            }
            if let (bx, by, bz) = best {
                reply("FOUND stronghold at \(bx) \(by) \(bz) (underground)")
                return 1
            }
            reply("No stronghold found.")
            return 0
        }
        // Nether structures require Nether dimension
        if structName == "fortress" || structName == "bastion" {
            if w.dim != .nether {
                reply("Use /dim nether first to locate \(structName)!")
                return 0
            }
        }
        guard let def = STRUCTURES.first(where: { $0.id == structName }) else {
            let names = STRUCTURES.map { $0.id }.prefix(8).joined(separator: ", ")
            reply("Try: \(names)"); return 0
        }
        let ctx = GenCtx(
            seed: w.seed,
            heightAt: { x, z in gen.heightEstimate(Double(x), Double(z)) },
            biomeAt: { x, z in Int(gen.surfaceBiomeAt(Double(x), Double(z)).rawValue) },
            dim: w.dim.rawValue
        )
        let pcx = floorDiv(Int(p.x), 16), pcz = floorDiv(Int(p.z), 16)
        let prx = floorDiv(pcx, max(1, def.spacing)), prz = floorDiv(pcz, max(1, def.spacing))
        var best: (Int, Int, Int)? = nil
        var bestD = Int.max
        for r in 0...14 {
            for dz in -r...r {
                for dx in -r...r where max(abs(dx), abs(dz)) == r {
                    let rx = prx + dx, rz = prz + dz
                    let (ocx, ocz) = structureOriginFor(def, w.seed, rx, rz)
                    // Run the REAL PebbleCore biome/placement check so we NEVER return ocean/empty spots!
                    let rng = Rng(hash2(w.seed, rx, rz, def.salt))
                    if !def.check(ctx, ocx, ocz, rng) { continue }
                    let wx = ocx * 16 + 8, wz = ocz * 16 + 8
                    // Also reject underwater surface spots for overworld land structures
                    let bm = Int(gen.surfaceBiomeAt(Double(wx), Double(wz)).rawValue)
                    if structName != "ocean_monument" && structName != "shipwreck" && structName != "ocean_ruin" && structName != "buried_treasure" && isOceanBiome(bm) {
                        continue
                    }
                    let d2 = (wx - Int(p.x)) * (wx - Int(p.x)) + (wz - Int(p.z)) * (wz - Int(p.z))
                    if d2 < bestD {
                        bestD = d2
                        let yVal = structName == "ancient_city" ? -50 : (structName == "fortress" || structName == "bastion" ? 64 : max(63, gen.heightEstimate(Double(wx), Double(wz)) + 2))
                        best = (wx, yVal, wz)
                    }
                }
            }
            if best != nil { break }
        }
        if let (bx, by, bz) = best {
            reply("FOUND \(structName) at \(bx) \(by) \(bz)")
        } else {
            reply("No valid \(structName) found nearby.")
        }
    default:
        reply("Unknown command '/\(cmd)'. Try /help")
    }
    return 1
}

// ---- Standard inputs & save/load ----
@_cdecl("pb_key_down")
public func pb_key_down(_ codePtr: UnsafePointer<CChar>?, _ nowMs: Double) {
    guard let codePtr = codePtr, let core = gCore else { return }
    core.keyDown(String(cString: codePtr), now: nowMs)
}
@_cdecl("pb_key_up")
public func pb_key_up(_ codePtr: UnsafePointer<CChar>?) {
    guard let codePtr = codePtr, let core = gCore else { return }
    core.keyUp(String(cString: codePtr))
}
@_cdecl("pb_mouse_down")
public func pb_mouse_down(_ btn: Int32) { gCore?.mouseDown(Int(btn)) }
@_cdecl("pb_mouse_up")
public func pb_mouse_up(_ btn: Int32) { gCore?.mouseUp(Int(btn)) }
@_cdecl("pb_mouse_delta")
public func pb_mouse_delta(_ dx: Double, _ dy: Double) { gCore?.mouseDelta(dx, dy) }
@_cdecl("pb_select_slot")
public func pb_select_slot(_ slot: Int32) {
    guard let p = gCore?.player else { return }
    p.selectedSlot = max(0, min(8, Int(slot)))
}
@_cdecl("pb_respawn")
public func pb_respawn() {
    gCore?.respawnPlayer()
    gHost?.screenOpen = false; gHost?.screenPauses = false
}
@_cdecl("pb_save_exit")
public func pb_save_exit() {
    gCore?.saveAndFlush(synchronous: true)
    gCore?.exitToTitle()
}
@_cdecl("pb_save_world")
public func pb_save_world() { gCore?.saveAndFlush(synchronous: true) }
@_cdecl("pb_get_world_count")
public func pb_get_world_count() -> Int32 { Int32(gCore?.listWorlds().count ?? 0) }
@_cdecl("pb_get_world_info")
public func pb_get_world_info(
    _ index: Int32,
    _ outId: UnsafeMutablePointer<CChar>?, _ idLen: Int32,
    _ outName: UnsafeMutablePointer<CChar>?, _ nameLen: Int32,
    _ outMode: UnsafeMutablePointer<Int32>?,
    _ outSeed: UnsafeMutablePointer<Int32>?
) -> Int32 {
    guard let core = gCore else { return 0 }
    let list = core.listWorlds()
    let i = Int(index)
    guard i >= 0 && i < list.count else { return 0 }
    let w = list[i]
    writeCStr(w.id, outId, idLen)
    writeCStr(w.name, outName, nameLen)
    outMode?.pointee = Int32(w.gameMode)
    outSeed?.pointee = w.seed
    return 1
}
@_cdecl("pb_load_world")
public func pb_load_world(_ idPtr: UnsafePointer<CChar>?) {
    guard let core = gCore, let idPtr = idPtr else { return }
    gHost?.screenOpen = false; gHost?.screenPauses = false
    core.loadWorld(String(cString: idPtr))
    for _ in 0..<24 { pebblePumpMainQueue(); _ = core.frame(dtMs: 16.6) }
}
@_cdecl("pb_delete_world")
public func pb_delete_world(_ idPtr: UnsafePointer<CChar>?) {
    guard let core = gCore, let idPtr = idPtr else { return }
    core.deleteWorld(String(cString: idPtr))
}
@_cdecl("pb_swap_slots")
public func pb_swap_slots(_ slotA: Int32, _ slotB: Int32) {
    guard let p = gCore?.player else { return }
    let a = Int(slotA), b = Int(slotB)
    guard a >= 0 && a < p.inventory.count && b >= 0 && b < p.inventory.count else { return }
    let tmp = p.inventory[a]; p.inventory[a] = p.inventory[b]; p.inventory[b] = tmp
}
@_cdecl("pb_give_item")
public func pb_give_item(_ namePtr: UnsafePointer<CChar>?, _ count: Int32) -> Int32 {
    guard let core = gCore, core.hasWorld(), let p = core.player, let namePtr = namePtr else { return 0 }
    guard let id = iidOpt(String(cString: namePtr)) else { return 0 }
    p.inventory[p.selectedSlot] = ItemStack(id, max(1, min(64, Int(count))))
    return 1
}
@_cdecl("pb_set_gamemode")
public func pb_set_gamemode(_ mode: Int32) { gCore?.player?.setGameMode(Int(mode)) }
// ---- Bed Sleeping Screen APIs ----
@_cdecl("pb_is_sleeping")
public func pb_is_sleeping() -> Int32 {
    return Int32(gCore?.player?.sleepTicks ?? 0)
}
@_cdecl("pb_leave_bed")
public func pb_leave_bed() {
    gCore?.player?.sleepTicks = 0
}
@_cdecl("pb_sleep_skip_morning")
public func pb_sleep_skip_morning() {
    guard let core = gCore, core.hasWorld(), let p = core.player else { return }
    p.sleepTicks = 0
    core.world.dayTime = 1000
    core.world.raining = false
    core.world.thundering = false
    p.spawnPoint = (Int(Foundation.floor(p.x)), Int(Foundation.floor(p.y)), Int(Foundation.floor(p.z)))
}

// ---- LAN Multiplayer World Seed & Block Sync ----
@_cdecl("pb_get_world_sync_info")
public func pb_get_world_sync_info(
    _ outInts3: UnsafeMutablePointer<Int32>?,
    _ outPos3: UnsafeMutablePointer<Float>?
) -> Int32 {
    guard let core = gCore, core.hasWorld(), let p = core.player else { return 0 }
    outInts3?[0] = Int32(bitPattern: core.world.seed)
    outInts3?[1] = Int32(p.gameMode)
    outInts3?[2] = Int32(core.world.dayTime)
    outPos3?[0] = Float(p.x)
    outPos3?[1] = Float(p.y)
    outPos3?[2] = Float(p.z)
    return 1
}

@_cdecl("pb_join_synced_world")
public func pb_join_synced_world(_ seedInt: Int32, _ mode: Int32, _ dayTime: Int32, _ x: Float, _ y: Float, _ z: Float) {
    guard let core = gCore else { return }
    gHost?.screenOpen = false
    gHost?.screenPauses = false
    gEditLock.lock(); gLocalBlockEdits.removeAll(); gEditLock.unlock()
    core.createWorld(name: "LAN World", seedText: String(seedInt), mode: Int(mode), difficulty: 2)
    core.world.dayTime = Int(dayTime) % 24000
    if let p = core.player {
        p.x = Double(x); p.y = Double(y); p.z = Double(z)
        p.prevX = p.x; p.prevY = p.y; p.prevZ = p.z
        p.vx = 0; p.vy = 0; p.vz = 0
    }
    for _ in 0..<20 { pebblePumpMainQueue(); _ = core.frame(dtMs: 16.6) }
}

@_cdecl("pb_pop_local_block_edit")
public func pb_pop_local_block_edit(_ outXYZ3: UnsafeMutablePointer<Int32>?, _ outName: UnsafeMutablePointer<CChar>?, _ maxLen: Int32) -> Int32 {
    gEditLock.lock()
    if gLocalBlockEdits.isEmpty { gEditLock.unlock(); return 0 }
    let e = gLocalBlockEdits.removeFirst()
    gEditLock.unlock()
    outXYZ3?[0] = e.0; outXYZ3?[1] = e.1; outXYZ3?[2] = e.2
    writeCStr(e.3, outName, maxLen)
    return 1
}

@_cdecl("pb_apply_remote_block")
public func pb_apply_remote_block(_ x: Int32, _ y: Int32, _ z: Int32, _ namePtr: UnsafePointer<CChar>?) {
    guard let core = gCore, core.hasWorld(), let namePtr = namePtr else { return }
    let nm = String(cString: namePtr)
    gSuppressBlockBroadcast = true
    defer { gSuppressBlockBroadcast = false }
    if nm == "air" {
        core.world.setBlock(Int(x), Int(y), Int(z), 0)
    } else if let bid = blockDefs.firstIndex(where: { $0.name == nm }) {
        core.world.setBlock(Int(x), Int(y), Int(z), Int(cell(UInt16(bid), 0)))
    }
}

@_cdecl("Java_com_pebble_android_PebbleNative_nativeGetBlockCount")
public func nativeGetBlockCount(_ env: UnsafeMutableRawPointer?, _ clazz: UnsafeMutableRawPointer?) -> Int32 { 879 }
@_cdecl("Java_com_pebble_android_PebbleNative_nativeGetItemCount")
public func nativeGetItemCount(_ env: UnsafeMutableRawPointer?, _ clazz: UnsafeMutableRawPointer?) -> Int32 { Int32(itemDefs.count) }
@_cdecl("Java_com_pebble_android_PebbleNative_nativeGetBiomeCount")
public func nativeGetBiomeCount(_ env: UnsafeMutableRawPointer?, _ clazz: UnsafeMutableRawPointer?) -> Int32 { Int32(BIOMES.count) }
