package com.pebble.android

object PebbleNative {
    init {
        System.loadLibrary("c++_shared")
        System.loadLibrary("PebbleAndroid")
        System.loadLibrary("pebble_gl")
    }

    external fun nativeInit(supportDir: String)
    external fun nativeCreateWorld(name: String, seed: String, mode: Int, difficulty: Int)
    external fun nativeSetSettings(renderDist: Int, fov: Int, autoJump: Boolean, gamma: Float, sens: Float)
    external fun nativeSetScreenOpen(open: Boolean, pauses: Boolean)

    external fun nativeSurfaceCreated()
    external fun nativeSurfaceChanged(width: Int, height: Int)
    external fun nativeDrawFrame(dtMs: Float, outCam18: FloatArray, outHud16: IntArray)

    external fun nativeClearRemotePlayers()
    external fun nativeAddRemotePlayer(
        x: Float, y: Float, z: Float, yaw: Float,
        hr: Float, hg: Float, hb: Float,
        br: Float, bg: Float, bb: Float,
        ar: Float, ag: Float, ab: Float,
        lr: Float, lg: Float, lb: Float
    )

    external fun nativeGetItemIcon(itemId: Int): ByteArray?
    external fun nativeGetAllItemCount(): Int
    external fun nativeGetItemMeta(itemId: Int): String // "isFood\tisBlock\tname\tcategory"
    external fun nativeGetSlotItemId(slot: Int): Int
    external fun nativeGetSlotCount(slot: Int): Int

    external fun nativeCraftClearGrid()
    external fun nativeCraftPutFromInv(cell: Int, invSlot: Int): Boolean
    external fun nativeCraftTakeCell(cell: Int)
    external fun nativeCraftGetCell(cell: Int): IntArray
    external fun nativeCraftMatch(gw: Int, gh: Int): IntArray
    external fun nativeCraftExecute(gw: Int, gh: Int): Int
    external fun nativeRecipeCount(): Int
    external fun nativeRecipeInfo(idx: Int): IntArray
    external fun nativeRecipeAutofill(idx: Int, gw: Int, gh: Int): Int

    external fun nativeIsSleeping(): Int
    external fun nativeLeaveBed()
    external fun nativeSleepSkipMorning()

    external fun nativeGetWorldSyncInfo(): IntArray // [seed, mode, dayTime, px*100, py*100, pz*100]
    external fun nativeJoinSyncedWorld(seed: Int, mode: Int, dayTime: Int, x: Float, y: Float, z: Float)
    external fun nativePopLocalBlockEdit(): String // "x\ty\tz\tblockName"
    external fun nativeApplyRemoteBlock(x: Int, y: Int, z: Int, blockName: String)

    external fun nativeRunCommand(cmd: String): String

    external fun nativeKeyDown(code: String, nowMs: Double)
    external fun nativeKeyUp(code: String)
    external fun nativeMouseDown(btn: Int)
    external fun nativeMouseUp(btn: Int)
    external fun nativeMouseDelta(dx: Double, dy: Double)
    external fun nativeSelectSlot(slot: Int)
    external fun nativeRespawn()
    external fun nativeSaveExit()
    external fun nativeSaveWorld()
    external fun nativeGetWorldCount(): Int
    external fun nativeGetWorldInfo(index: Int): String
    external fun nativeLoadWorld(id: String)
    external fun nativeDeleteWorld(id: String)
    external fun nativeSwapSlots(a: Int, b: Int)
    external fun nativeGiveItem(name: String, count: Int): Boolean
    external fun nativeSetGameMode(mode: Int)
    external fun nativePopScreen(): Int
    external fun nativeGetSlotLabel(slot: Int): String
}
