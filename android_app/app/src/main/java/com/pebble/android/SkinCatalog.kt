package com.pebble.android

/**
 * Built-in player skins. Every skin ID is synced verbatim over LAN UDP so
 * other players see your exact chosen character skin in 3D.
 */
data class PlayerSkin(
    val id: Int,
    val name: String,
    val head: FloatArray,
    val body: FloatArray,
    val arms: FloatArray,
    val legs: FloatArray,
    val previewColor: Int
)

object SkinCatalog {
    val skins = listOf(
        PlayerSkin(
            id = 0, name = "Classic",
            head = floatArrayOf(0.87f, 0.70f, 0.54f),
            body = floatArrayOf(0.10f, 0.62f, 0.68f),
            arms = floatArrayOf(0.87f, 0.70f, 0.54f),
            legs = floatArrayOf(0.24f, 0.28f, 0.68f),
            previewColor = 0xFF1A9EAD.toInt()
        ),
        PlayerSkin(
            id = 1, name = "Alex",
            head = floatArrayOf(0.95f, 0.78f, 0.62f),
            body = floatArrayOf(0.32f, 0.64f, 0.26f),
            arms = floatArrayOf(0.95f, 0.78f, 0.62f),
            legs = floatArrayOf(0.36f, 0.26f, 0.16f),
            previewColor = 0xFF52A342.toInt()
        ),
        PlayerSkin(
            id = 2, name = "Knight",
            head = floatArrayOf(0.75f, 0.78f, 0.82f),
            body = floatArrayOf(0.60f, 0.64f, 0.70f),
            arms = floatArrayOf(0.68f, 0.72f, 0.76f),
            legs = floatArrayOf(0.42f, 0.45f, 0.50f),
            previewColor = 0xFF9AA3B0.toInt()
        ),
        PlayerSkin(
            id = 3, name = "Ninja",
            head = floatArrayOf(0.16f, 0.16f, 0.20f),
            body = floatArrayOf(0.12f, 0.12f, 0.16f),
            arms = floatArrayOf(0.78f, 0.18f, 0.18f),
            legs = floatArrayOf(0.14f, 0.14f, 0.18f),
            previewColor = 0xFFC72E2E.toInt()
        ),
        PlayerSkin(
            id = 4, name = "Explorer",
            head = floatArrayOf(0.80f, 0.60f, 0.42f),
            body = floatArrayOf(0.84f, 0.62f, 0.24f),
            arms = floatArrayOf(0.80f, 0.60f, 0.42f),
            legs = floatArrayOf(0.30f, 0.40f, 0.22f),
            previewColor = 0xFFD69E3D.toInt()
        ),
        PlayerSkin(
            id = 5, name = "Robot",
            head = floatArrayOf(0.30f, 0.82f, 0.96f),
            body = floatArrayOf(0.48f, 0.52f, 0.58f),
            arms = floatArrayOf(0.28f, 0.78f, 0.92f),
            legs = floatArrayOf(0.36f, 0.40f, 0.46f),
            previewColor = 0xFF4DD1F5.toInt()
        )
    )

    fun byId(id: Int): PlayerSkin = skins.firstOrNull { it.id == id } ?: skins[0]
}
