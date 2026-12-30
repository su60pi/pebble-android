package com.pebble.android

import android.content.Context
import android.graphics.Bitmap
import android.graphics.BitmapFactory
import android.graphics.Color
import android.graphics.drawable.GradientDrawable
import android.opengl.GLSurfaceView
import android.os.Bundle
import android.os.Handler
import android.os.Looper
import android.os.SystemClock
import android.text.Editable
import android.text.TextUtils
import android.text.TextWatcher
import android.view.Gravity
import android.view.KeyEvent
import android.view.MotionEvent
import android.view.View
import android.widget.Button
import android.widget.EditText
import android.widget.FrameLayout
import android.widget.HorizontalScrollView
import android.widget.ImageView
import android.widget.LinearLayout
import android.widget.ProgressBar
import android.widget.ScrollView
import android.widget.TextView
import android.widget.Toast
import androidx.appcompat.app.AlertDialog
import androidx.appcompat.app.AppCompatActivity
import java.nio.ByteBuffer
import java.util.concurrent.atomic.AtomicBoolean
import javax.microedition.khronos.egl.EGLConfig
import javax.microedition.khronos.opengles.GL10
import kotlin.math.abs

class MainActivity : AppCompatActivity() {

    private data class ItemEntry(val id: Int, val name: String, val isFood: Boolean, val isBlock: Boolean, val category: Int)

    private val multiplayer = LanMultiplayer()
    private val handler = Handler(Looper.getMainLooper())
    private var glView: GLSurfaceView? = null
    private var inWorld = false
    private var paused = false
    private var bedDialog: AlertDialog? = null

    private var currentWorldId: String? = null
    private var currentSeed = "20261229"
    private var currentWorldName = "Pebble World"
    private var currentMode = 0
    private var currentDifficulty = 2
    private var pendingLanJoin: LanMultiplayer.WelcomeInfo? = null
    private var selectedSkinId = 0
    private var selectedSlotIdx = 0
    private var renderDist = 4 // Smooth default for low-end Android phones
    private var fovDeg = 70
    private var autoJump = true
    private var gamma = 0.65f
    private var lookSens = 0.55f

    private var downX = 0f; private var downY = 0f
    private var lastX = 0f; private var lastY = 0f
    private var touchMoved = false
    private var breakingHeld = false

    private val iconCache = HashMap<Int, Bitmap>()
    private val emptyIcon = Bitmap.createBitmap(1, 1, Bitmap.Config.ARGB_8888)
    private var allItemsCache: List<ItemEntry>? = null

    private val holdBreakRunnable = Runnable {
        if (!touchMoved && !paused && inWorld) {
            breakingHeld = true
            PebbleNative.nativeMouseDown(0)
        }
    }

    private fun dp(v: Int): Int = (v * resources.displayMetrics.density).toInt()

    private fun roundedBg(color: Int, strokeColor: Int = 0x55FFFFFF, radiusDp: Int = 8, strokeDp: Int = 1): GradientDrawable =
        GradientDrawable().apply {
            setColor(color)
            cornerRadius = dp(radiusDp).toFloat()
            setStroke(dp(strokeDp), strokeColor)
        }

    @Synchronized
    private fun itemIcon(itemId: Int): Bitmap? {
        if (itemId <= 0) return null
        val cached = iconCache[itemId]
        if (cached != null) return if (cached === emptyIcon) null else cached
        val bytes = PebbleNative.nativeGetItemIcon(itemId)
        if (bytes == null || bytes.size < 1024) {
            iconCache[itemId] = emptyIcon
            return null
        }
        val raw = Bitmap.createBitmap(16, 16, Bitmap.Config.ARGB_8888)
        raw.copyPixelsFromBuffer(ByteBuffer.wrap(bytes))
        val scaled = Bitmap.createScaledBitmap(raw, 64, 64, false)
        iconCache[itemId] = scaled
        return scaled
    }

    private fun ensureAllItems(): List<ItemEntry> {
        allItemsCache?.let { return it }
        val count = PebbleNative.nativeGetAllItemCount()
        val list = ArrayList<ItemEntry>(count)
        for (id in 1 until count) {
            val raw = PebbleNative.nativeGetItemMeta(id)
            if (raw.isEmpty()) continue
            val parts = raw.split("\t")
            if (parts.size >= 4) {
                list.add(ItemEntry(id, parts[2], parts[0] == "1", parts[1] == "1", parts[3].toIntOrNull() ?: 12))
            }
        }
        allItemsCache = list
        return list
    }

    private fun makeItemSlotView(itemId: Int, count: Int, sizeDp: Int, bg: Int, stroke: Int = 0x66FFFFFF, onClick: () -> Unit): FrameLayout {
        val box = FrameLayout(this).apply {
            background = roundedBg(bg, stroke, 4, if (stroke == 0xFFFFD54F.toInt()) 2 else 1)
            setOnClickListener { onClick() }
        }
        if (itemId > 0) {
            val bmp = itemIcon(itemId)
            if (bmp != null) {
                box.addView(ImageView(this).apply {
                    setImageBitmap(bmp)
                    scaleType = ImageView.ScaleType.FIT_CENTER
                }, FrameLayout.LayoutParams(FrameLayout.LayoutParams.MATCH_PARENT, FrameLayout.LayoutParams.MATCH_PARENT).apply {
                    setMargins(dp(3), dp(3), dp(3), dp(3))
                })
            }
            if (count > 1) {
                box.addView(TextView(this).apply {
                    text = "$count"; textSize = 8f; setTextColor(Color.WHITE)
                    setShadowLayer(2f, 1f, 1f, Color.BLACK)
                }, FrameLayout.LayoutParams(FrameLayout.LayoutParams.WRAP_CONTENT, FrameLayout.LayoutParams.WRAP_CONTENT, Gravity.BOTTOM or Gravity.END).apply {
                    rightMargin = dp(2); bottomMargin = dp(1)
                })
            }
        }
        box.layoutParams = LinearLayout.LayoutParams(dp(sizeDp), dp(sizeDp))
        return box
    }

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        @Suppress("DEPRECATION")
        window.decorView.systemUiVisibility = (
            View.SYSTEM_UI_FLAG_IMMERSIVE_STICKY
                or View.SYSTEM_UI_FLAG_FULLSCREEN
                or View.SYSTEM_UI_FLAG_HIDE_NAVIGATION
                or View.SYSTEM_UI_FLAG_LAYOUT_STABLE
                or View.SYSTEM_UI_FLAG_LAYOUT_HIDE_NAVIGATION
                or View.SYSTEM_UI_FLAG_LAYOUT_FULLSCREEN
            )

        PebbleNative.nativeInit(filesDir.absolutePath)

        // Provide host world sync info whenever a friend sends JOIN
        multiplayer.hostSyncInfoProvider = {
            val arr = PebbleNative.nativeGetWorldSyncInfo()
            if (arr.size >= 6) {
                LanMultiplayer.WelcomeInfo(arr[0], arr[1], arr[2], arr[3] / 100f, arr[4] / 100f, arr[5] / 100f)
            } else null
        }

        val prefs = getSharedPreferences("pebble_prefs", Context.MODE_PRIVATE)
        selectedSkinId = prefs.getInt("skin", 0)
        renderDist = prefs.getInt("renderDist", 4).coerceIn(3, 8)
        fovDeg = prefs.getInt("fov", 70)
        autoJump = prefs.getBoolean("autoJump", true)

        PebbleNative.nativeSetSettings(renderDist, fovDeg, autoJump, gamma, lookSens)
        showStartMenu()
    }

    // ---- Full Physical Keyboard Support ----
    private fun mapKeyCode(keyCode: Int): String? = when (keyCode) {
        KeyEvent.KEYCODE_W -> "KeyW"
        KeyEvent.KEYCODE_A -> "KeyA"
        KeyEvent.KEYCODE_S -> "KeyS"
        KeyEvent.KEYCODE_D -> "KeyD"
        KeyEvent.KEYCODE_SPACE -> "Space"
        KeyEvent.KEYCODE_SHIFT_LEFT, KeyEvent.KEYCODE_SHIFT_RIGHT -> "ShiftLeft"
        KeyEvent.KEYCODE_CTRL_LEFT, KeyEvent.KEYCODE_CTRL_RIGHT -> "ControlLeft"
        KeyEvent.KEYCODE_Q -> "KeyQ"
        KeyEvent.KEYCODE_F -> "KeyF"
        else -> null
    }

    override fun onKeyDown(keyCode: Int, event: KeyEvent?): Boolean {
        if (!inWorld || paused) return super.onKeyDown(keyCode, event)
        if (event?.repeatCount == 0) {
            when (keyCode) {
                KeyEvent.KEYCODE_E -> { showInventoryDialog(0); return true }
                KeyEvent.KEYCODE_T -> { showChatDialog(""); return true }
                KeyEvent.KEYCODE_SLASH -> { showChatDialog("/"); return true }
                KeyEvent.KEYCODE_ESCAPE -> { showPauseMenu(); return true }
                in KeyEvent.KEYCODE_1..KeyEvent.KEYCODE_9 -> { PebbleNative.nativeSelectSlot(keyCode - KeyEvent.KEYCODE_1); return true }
            }
        }
        when (keyCode) {
            KeyEvent.KEYCODE_DPAD_LEFT -> { PebbleNative.nativeMouseDelta(-28.0, 0.0); return true }
            KeyEvent.KEYCODE_DPAD_RIGHT -> { PebbleNative.nativeMouseDelta(28.0, 0.0); return true }
            KeyEvent.KEYCODE_DPAD_UP -> { PebbleNative.nativeMouseDelta(0.0, -22.0); return true }
            KeyEvent.KEYCODE_DPAD_DOWN -> { PebbleNative.nativeMouseDelta(0.0, 22.0); return true }
        }
        val mapped = mapKeyCode(keyCode)
        if (mapped != null) { PebbleNative.nativeKeyDown(mapped, SystemClock.uptimeMillis().toDouble()); return true }
        return super.onKeyDown(keyCode, event)
    }

    override fun onKeyUp(keyCode: Int, event: KeyEvent?): Boolean {
        if (!inWorld) return super.onKeyUp(keyCode, event)
        val mapped = mapKeyCode(keyCode)
        if (mapped != null) { PebbleNative.nativeKeyUp(mapped); return true }
        return super.onKeyUp(keyCode, event)
    }

    private fun savedWorldsList(): List<Triple<String, String, Pair<Int, String>>> {
        val count = PebbleNative.nativeGetWorldCount()
        val list = mutableListOf<Triple<String, String, Pair<Int, String>>>()
        for (i in 0 until count) {
            val raw = PebbleNative.nativeGetWorldInfo(i)
            if (raw.isEmpty()) continue
            val parts = raw.split("\t")
            if (parts.size >= 4) list.add(Triple(parts[0], parts[1], (parts[2].toIntOrNull() ?: 0) to parts[3]))
        }
        return list
    }

    private fun showStartMenu() {
        inWorld = false; paused = false; pendingLanJoin = null
        PebbleNative.nativeSetScreenOpen(true, true)

        val root = FrameLayout(this)
        try {
            assets.open("title-bg.jpg").use { s ->
                root.addView(ImageView(this).apply {
                    setImageBitmap(BitmapFactory.decodeStream(s))
                    scaleType = ImageView.ScaleType.CENTER_CROP
                }, FrameLayout.LayoutParams(FrameLayout.LayoutParams.MATCH_PARENT, FrameLayout.LayoutParams.MATCH_PARENT))
            }
        } catch (_: Exception) { root.setBackgroundColor(0xFF1A222E.toInt()) }

        root.addView(View(this).apply { setBackgroundColor(0x77000000) },
            FrameLayout.LayoutParams(FrameLayout.LayoutParams.MATCH_PARENT, FrameLayout.LayoutParams.MATCH_PARENT))

        val col = LinearLayout(this).apply { orientation = LinearLayout.HORIZONTAL; gravity = Gravity.CENTER; setPadding(dp(18), dp(14), dp(18), dp(14)) }
        val left = LinearLayout(this).apply { orientation = LinearLayout.VERTICAL; gravity = Gravity.CENTER; setPadding(0, 0, dp(16), 0) }
        var logoAdded = false
        try {
            assets.open("logo.png").use { s ->
                left.addView(ImageView(this).apply {
                    setImageBitmap(BitmapFactory.decodeStream(s)); scaleType = ImageView.ScaleType.FIT_CENTER
                }, LinearLayout.LayoutParams(dp(230), dp(68)).apply { bottomMargin = dp(6) })
                logoAdded = true
            }
        } catch (_: Exception) {}
        if (!logoAdded) {
            left.addView(TextView(this).apply { text = "PEBBLE 1.2"; textSize = 28f; setTextColor(Color.WHITE); gravity = Gravity.CENTER })
        }

        val skin = SkinCatalog.byId(selectedSkinId)
        left.addView(TextView(this).apply {
            text = "Skin: ${skin.name}  •  IP: ${LanMultiplayer.getLocalIp()}"
            textSize = 11f; setTextColor(0xFFE0F2FE.toInt()); gravity = Gravity.CENTER; setPadding(0, 0, 0, dp(8))
        })

        fun menuBtn(label: String, bg: Int = 0xCC263238.toInt(), onClick: () -> Unit): Button =
            Button(this).apply {
                text = label; textSize = 12f; isAllCaps = false; setTextColor(Color.WHITE)
                background = roundedBg(bg, 0x88FFFFFF.toInt(), 6)
                setPadding(dp(10), dp(4), dp(10), dp(4)); minHeight = 0; minimumHeight = 0
                setOnClickListener { onClick() }
            }

        val btnLp = LinearLayout.LayoutParams(dp(220), dp(34)).apply { bottomMargin = dp(5) }
        left.addView(menuBtn("+  Create New World", 0xDD2E7D32.toInt()) { showCreateWorldDialog() }, btnLp)
        left.addView(menuBtn("Join LAN World (IP)") { showJoinLanDialog() }, btnLp)
        left.addView(menuBtn("Change Skin (${skin.name})") { showSkinPicker() }, btnLp)
        left.addView(menuBtn("Settings (RD: $renderDist)") { showSettingsDialog() }, btnLp)
        left.addView(menuBtn("Exit Game", 0xCC7F1D1D.toInt()) { finish() }, LinearLayout.LayoutParams(dp(220), dp(34)))
        col.addView(left)

        val right = LinearLayout(this).apply { orientation = LinearLayout.VERTICAL; background = roundedBg(0xAA161B22.toInt(), 0x55FFFFFF, 8); setPadding(dp(12), dp(10), dp(12), dp(10)) }
        val worlds = savedWorldsList()
        right.addView(TextView(this).apply { text = "SAVED WORLDS (${worlds.size})"; textSize = 12f; setTextColor(0xFF8BE9FD.toInt()); setPadding(0, 0, 0, dp(6)) })

        val scrollList = LinearLayout(this).apply { orientation = LinearLayout.VERTICAL }
        if (worlds.isEmpty()) {
            scrollList.addView(TextView(this).apply {
                text = "No saved worlds yet.\nTap '+ Create New World' to start!"
                textSize = 11f; setTextColor(0xFF9E9E9E.toInt()); setPadding(dp(8), dp(24), dp(8), dp(24)); gravity = Gravity.CENTER
            })
        } else {
            for ((wId, wName, modeSeed) in worlds) {
                val (wMode, wSeed) = modeSeed
                val card = LinearLayout(this).apply { orientation = LinearLayout.HORIZONTAL; gravity = Gravity.CENTER_VERTICAL; background = roundedBg(0xCC242C38.toInt(), 0x55FFFFFF, 6); setPadding(dp(8), dp(6), dp(6), dp(6)) }
                val info = LinearLayout(this).apply { orientation = LinearLayout.VERTICAL }
                info.addView(TextView(this).apply { text = wName; textSize = 13f; setTextColor(Color.WHITE) })
                info.addView(TextView(this).apply {
                    text = "${if (wMode == 1) "Creative" else "Survival"}  •  Seed: $wSeed"
                    textSize = 10f; setTextColor(if (wMode == 1) 0xFF81D4FA.toInt() else 0xFFA5D6A7.toInt())
                })
                card.addView(info, LinearLayout.LayoutParams(0, LinearLayout.LayoutParams.WRAP_CONTENT, 1f))
                card.addView(menuBtn("Play", 0xDD2E7D32.toInt()) {
                    currentWorldId = wId; currentWorldName = wName; currentMode = wMode; currentSeed = wSeed; pendingLanJoin = null
                    launchWorld(isNew = false)
                }, LinearLayout.LayoutParams(dp(54), dp(30)).apply { rightMargin = dp(4) })
                card.addView(menuBtn("✕", 0xBB7F1D1D.toInt()) {
                    AlertDialog.Builder(this).setTitle("Delete '$wName'?")
                        .setPositiveButton("Delete") { _, _ -> PebbleNative.nativeDeleteWorld(wId); showStartMenu() }
                        .setNegativeButton("Cancel", null).show()
                }, LinearLayout.LayoutParams(dp(34), dp(30)))
                scrollList.addView(card, LinearLayout.LayoutParams(LinearLayout.LayoutParams.MATCH_PARENT, LinearLayout.LayoutParams.WRAP_CONTENT).apply { bottomMargin = dp(5) })
            }
        }
        right.addView(ScrollView(this).apply { addView(scrollList) }, LinearLayout.LayoutParams(dp(260), dp(215)))
        col.addView(right)
        root.addView(col, FrameLayout.LayoutParams(FrameLayout.LayoutParams.MATCH_PARENT, FrameLayout.LayoutParams.MATCH_PARENT))
        setContentView(root)
    }

    private fun showCreateWorldDialog() {
        val box = LinearLayout(this).apply { orientation = LinearLayout.VERTICAL; setPadding(dp(18), dp(12), dp(18), dp(6)) }
        val nameInput = EditText(this).apply { hint = "World name"; setText("My World") }
        val seedInput = EditText(this).apply { hint = "Seed (blank = random)" }
        var modeSel = 0
        val modeRow = LinearLayout(this).apply { orientation = LinearLayout.HORIZONTAL; setPadding(0, dp(8), 0, dp(4)) }
        lateinit var survBtn: Button; lateinit var creaBtn: Button
        fun refreshModes() {
            survBtn.background = roundedBg(if (modeSel == 0) 0xDD2E7D32.toInt() else 0xFF37474F.toInt(), Color.WHITE, 6)
            creaBtn.background = roundedBg(if (modeSel == 1) 0xDD1565C0.toInt() else 0xFF37474F.toInt(), Color.WHITE, 6)
        }
        survBtn = Button(this).apply { text = "Survival"; setTextColor(Color.WHITE); isAllCaps = false; setOnClickListener { modeSel = 0; refreshModes() } }
        creaBtn = Button(this).apply { text = "Creative"; setTextColor(Color.WHITE); isAllCaps = false; setOnClickListener { modeSel = 1; refreshModes() } }
        refreshModes()
        modeRow.addView(survBtn, LinearLayout.LayoutParams(0, dp(40), 1f).apply { rightMargin = dp(6) })
        modeRow.addView(creaBtn, LinearLayout.LayoutParams(0, dp(40), 1f))
        box.addView(nameInput); box.addView(seedInput); box.addView(modeRow)
        AlertDialog.Builder(this).setTitle("Create New Pebble World").setView(box)
            .setPositiveButton("Create & Play") { _, _ ->
                currentWorldId = null; pendingLanJoin = null
                currentWorldName = nameInput.text.toString().ifBlank { "New World" }
                currentSeed = seedInput.text.toString().ifBlank { (1000..999999).random().toString() }
                currentMode = modeSel
                launchWorld(isNew = true)
            }.setNegativeButton("Cancel", null).show()
    }

    // Real LAN Handshake: waits for host's WELCOME seed/mode/pos so BOTH devices enter the EXACT SAME world!
    private fun showJoinLanDialog() {
        val input = EditText(this).apply { hint = "Host IP (e.g. 192.168.1.5)" }
        AlertDialog.Builder(this).setTitle("Join Host World (Port 19132)").setView(input)
            .setPositiveButton("Connect") { _, _ ->
                val ip = input.text.toString().trim()
                val done = AtomicBoolean(false)
                val waitDlg = AlertDialog.Builder(this)
                    .setTitle("Joining $ip...")
                    .setMessage("Syncing host world seed & coordinates...")
                    .setNegativeButton("Cancel") { _, _ ->
                        done.set(true)
                        multiplayer.onWelcome = null
                        multiplayer.stop()
                    }.create()
                waitDlg.show()

                multiplayer.onWelcome = { info ->
                    if (done.compareAndSet(false, true)) {
                        runOnUiThread {
                            waitDlg.dismiss()
                            pendingLanJoin = info
                            currentMode = info.mode
                            currentSeed = info.seed.toString()
                            Toast.makeText(this, "Synced to host world! Seed ${info.seed}", Toast.LENGTH_SHORT).show()
                            launchWorld(isNew = true)
                        }
                    }
                }
                multiplayer.joinHost(ip)
                var tries = 0
                val retry = object : Runnable {
                    override fun run() {
                        if (done.get()) return
                        tries++
                        if (tries < 6) {
                            multiplayer.sendJoinRequest()
                            handler.postDelayed(this, 600L)
                        } else if (done.compareAndSet(false, true)) {
                            multiplayer.onWelcome = null
                            waitDlg.dismiss()
                            Toast.makeText(this@MainActivity, "Host did not respond! Make sure Host tapped 'Host LAN' on same Wi-Fi.", Toast.LENGTH_LONG).show()
                        }
                    }
                }
                handler.postDelayed(retry, 500L)
            }.setNegativeButton("Cancel", null).show()
    }

    private fun showSkinPicker() {
        val names = SkinCatalog.skins.map { it.name }.toTypedArray()
        AlertDialog.Builder(this).setTitle("Choose Player Skin").setItems(names) { _, which ->
            selectedSkinId = SkinCatalog.skins[which].id
            getSharedPreferences("pebble_prefs", Context.MODE_PRIVATE).edit().putInt("skin", selectedSkinId).apply()
            Toast.makeText(this, "Skin: ${SkinCatalog.skins[which].name}", Toast.LENGTH_SHORT).show()
            if (!inWorld) showStartMenu()
        }.setNegativeButton("Close", null).show()
    }

    private fun showSettingsDialog() {
        val opts = arrayOf(
            "Render Distance: $renderDist chunks (3=Fastest, 8=Far)",
            "FOV: $fovDeg°",
            "Auto Jump: ${if (autoJump) "ON" else "OFF"}",
            "Look Sensitivity: ${(lookSens * 100).toInt()}%"
        )
        AlertDialog.Builder(this).setTitle("Pebble Settings").setItems(opts) { _, which ->
            when (which) {
                0 -> renderDist = when (renderDist) { 3 -> 4; 4 -> 5; 5 -> 6; 6 -> 8; else -> 3 }
                1 -> fovDeg = when (fovDeg) { 65 -> 70; 70 -> 82; else -> 65 }
                2 -> autoJump = !autoJump
                3 -> lookSens = when { lookSens < 0.45f -> 0.55f; lookSens < 0.70f -> 0.80f; else -> 0.35f }
            }
            PebbleNative.nativeSetSettings(renderDist, fovDeg, autoJump, gamma, lookSens)
            getSharedPreferences("pebble_prefs", Context.MODE_PRIVATE).edit()
                .putInt("renderDist", renderDist).putInt("fov", fovDeg).putBoolean("autoJump", autoJump).apply()
            showSettingsDialog()
        }.setNegativeButton("Done", null).show()
    }

    private fun updateBar(container: LinearLayout, value: Int, maxVal: Int, fullColor: Int, emptyColor: Int, sizeDp: Int = 8) {
        if (container.childCount != 10) {
            container.removeAllViews()
            for (i in 0 until 10) {
                container.addView(View(this), LinearLayout.LayoutParams(dp(sizeDp), dp(sizeDp)).apply { rightMargin = dp(2) })
            }
        }
        val filled = ((value.toFloat() / maxVal.coerceAtLeast(1)) * 10f).toInt().coerceIn(0, 10)
        for (i in 0 until 10) {
            container.getChildAt(i).background = roundedBg(if (i < filled) fullColor else emptyColor, 0x88000000.toInt(), sizeDp / 2)
        }
    }

    // ---- Real Bed Sleeping Screen ----
    private fun showBedScreen() {
        if (bedDialog?.isShowing == true) return
        val box = LinearLayout(this).apply {
            orientation = LinearLayout.VERTICAL
            gravity = Gravity.CENTER
            setBackgroundColor(0xEE101626.toInt())
            setPadding(dp(24), dp(22), dp(24), dp(22))
        }
        box.addView(TextView(this).apply { text = "☽"; textSize = 42f; setTextColor(0xFFFFF59D.toInt()); gravity = Gravity.CENTER })
        box.addView(TextView(this).apply {
            text = "Sleeping through the night..."
            textSize = 16f; setTextColor(Color.WHITE); gravity = Gravity.CENTER
            setPadding(0, dp(6), 0, dp(14))
        })
        val row = LinearLayout(this).apply { orientation = LinearLayout.HORIZONTAL; gravity = Gravity.CENTER }
        row.addView(Button(this).apply {
            text = "☀ Wake Up (Morning)"; isAllCaps = false; setTextColor(Color.WHITE)
            background = roundedBg(0xDD2E7D32.toInt(), Color.WHITE, 6)
            setOnClickListener {
                PebbleNative.nativeSleepSkipMorning()
                bedDialog?.dismiss(); bedDialog = null
                Toast.makeText(this@MainActivity, "Good morning! Spawn set.", Toast.LENGTH_SHORT).show()
            }
        }, LinearLayout.LayoutParams(0, dp(38), 1f).apply { rightMargin = dp(6) })
        row.addView(Button(this).apply {
            text = "Leave Bed"; isAllCaps = false; setTextColor(Color.WHITE)
            background = roundedBg(0xCC455A64.toInt(), 0x88FFFFFF.toInt(), 6)
            setOnClickListener {
                PebbleNative.nativeLeaveBed()
                bedDialog?.dismiss(); bedDialog = null
            }
        }, LinearLayout.LayoutParams(0, dp(38), 1f))
        box.addView(row, LinearLayout.LayoutParams(LinearLayout.LayoutParams.MATCH_PARENT, LinearLayout.LayoutParams.WRAP_CONTENT))

        bedDialog = AlertDialog.Builder(this).setView(box).setCancelable(false).create()
        bedDialog?.show()
    }

    // ---- Visual Chat & Cheat Commands Dialog ----
    private fun showChatDialog(prefix: String = "") {
        paused = true
        PebbleNative.nativeSetScreenOpen(true, true)

        val root = LinearLayout(this).apply { orientation = LinearLayout.VERTICAL; setBackgroundColor(0xFF1A2029.toInt()); setPadding(dp(10), dp(8), dp(10), dp(8)) }
        val resultView = TextView(this).apply {
            text = "💬 /locate, /dim nether, /tp, /give, /summon, /time, /weather, /gamemode, /heal"
            textSize = 11f; setTextColor(0xFF8BE9FD.toInt()); setPadding(dp(4), dp(2), dp(4), dp(6))
        }
        val tpRow = LinearLayout(this).apply { orientation = LinearLayout.HORIZONTAL; visibility = View.GONE }
        val input = EditText(this).apply {
            setText(prefix); setSelection(prefix.length)
            hint = "/locate village  or  /dim nether"
            setTextColor(Color.WHITE); setHintTextColor(0xFF8899AA.toInt())
            background = roundedBg(0xFF28313E.toInt(), 0x88FFFFFF.toInt(), 6)
            setPadding(dp(8), dp(6), dp(8), dp(6)); textSize = 12f
        }

        fun execCmd(cmdText: String) {
            val clean = cmdText.trim()
            if (clean.isEmpty()) return
            val reply = PebbleNative.nativeRunCommand(clean)
            resultView.text = reply
            tpRow.removeAllViews()
            val m = Regex("at (-?\\d+) (-?\\d+) (-?\\d+)").find(reply)
            if (m != null) {
                val (tx, ty, tz) = m.destructured
                tpRow.visibility = View.VISIBLE
                tpRow.addView(Button(this).apply {
                    text = "⚡ Teleport to $tx, $ty, $tz"; textSize = 11f; isAllCaps = false; setTextColor(Color.WHITE)
                    background = roundedBg(0xDD2E7D32.toInt(), Color.WHITE, 6); minHeight = 0; minimumHeight = 0
                    setOnClickListener {
                        resultView.text = PebbleNative.nativeRunCommand("/tp $tx $ty $tz")
                        tpRow.visibility = View.GONE
                    }
                }, LinearLayout.LayoutParams(LinearLayout.LayoutParams.MATCH_PARENT, dp(32)).apply { bottomMargin = dp(4) })
            } else { tpRow.visibility = View.GONE }
        }

        val inputRow = LinearLayout(this).apply { orientation = LinearLayout.HORIZONTAL; gravity = Gravity.CENTER_VERTICAL }
        inputRow.addView(input, LinearLayout.LayoutParams(0, dp(36), 1f).apply { rightMargin = dp(6) })
        inputRow.addView(Button(this).apply {
            text = "▶"; textSize = 14f; setTextColor(Color.WHITE)
            background = roundedBg(0xDD1565C0.toInt(), 0x88FFFFFF.toInt(), 6); minWidth = 0; minimumWidth = 0; minHeight = 0; minimumHeight = 0
            setOnClickListener { execCmd(input.text.toString()); input.setText("/"); input.setSelection(1) }
        }, LinearLayout.LayoutParams(dp(44), dp(36)))

        val chips = listOf(
            "🏘 Village" to "/locate village",
            "🌀 Ruined Portal" to "/locate ruined_portal",
            "🏰 Stronghold" to "/locate stronghold",
            "🏜 Temple" to "/locate desert_temple",
            "🔥 Nether" to "/dim nether",
            "🌍 Overworld" to "/dim overworld",
            "☀ Day" to "/time set day",
            "☽ Night" to "/time set night",
            "🌧 Rain" to "/weather rain",
            "🌤 Clear" to "/weather clear",
            "🛏 Red Bed" to "/give red_bed 1",
            "🚪 Oak Door" to "/give oak_door 3",
            "❤ Heal" to "/heal",
            "★ Creative" to "/gamemode creative",
            "⛏ Survival" to "/gamemode survival",
            "💎 Diamond" to "/give diamond 64",
            "🦑 Squid" to "/summon squid",
            "🦇 Bat" to "/summon bat",
            "👤 Villager" to "/summon villager",
            "🌸 Cherry" to "/locate biome cherry_grove",
            "🧭 Biome" to "/biome"
        )
        val chipGrid = LinearLayout(this).apply { orientation = LinearLayout.VERTICAL; setPadding(0, dp(6), 0, 0) }
        for (i in chips.indices step 3) {
            val row = LinearLayout(this).apply { orientation = LinearLayout.HORIZONTAL }
            for (j in 0..2) {
                if (i + j >= chips.size) break
                val (label, cmd) = chips[i + j]
                row.addView(Button(this).apply {
                    text = label; textSize = 9.5f; isAllCaps = false; setTextColor(Color.WHITE)
                    background = roundedBg(0xFF2B3544.toInt(), 0x55FFFFFF, 5)
                    minWidth = 0; minimumWidth = 0; minHeight = 0; minimumHeight = 0; setPadding(dp(4), dp(3), dp(4), dp(3))
                    setOnClickListener { execCmd(cmd) }
                }, LinearLayout.LayoutParams(0, dp(29), 1f).apply { leftMargin = dp(2); rightMargin = dp(2); bottomMargin = dp(3) })
            }
            chipGrid.addView(row)
        }
        root.addView(resultView); root.addView(tpRow); root.addView(inputRow)
        root.addView(ScrollView(this).apply { addView(chipGrid) }, LinearLayout.LayoutParams(LinearLayout.LayoutParams.MATCH_PARENT, dp(140)))
        AlertDialog.Builder(this).setView(root)
            .setPositiveButton("Close") { _, _ -> paused = false; PebbleNative.nativeSetScreenOpen(false, false) }
            .setOnCancelListener { paused = false; PebbleNative.nativeSetScreenOpen(false, false) }
            .show()
    }

    // ---- Minecraft-Style Visual Inventory, 2x2/3x3 Crafting, Recipes & FULL Categorized 1000+ Items! ----
    private fun showInventoryDialog(initialTab: Int = 0) {
        paused = true
        PebbleNative.nativeSetScreenOpen(true, true)

        val root = LinearLayout(this).apply { orientation = LinearLayout.VERTICAL; setBackgroundColor(0xFF232831.toInt()); setPadding(dp(8), dp(6), dp(8), dp(6)) }
        val tabRow = LinearLayout(this).apply { orientation = LinearLayout.HORIZONTAL; setPadding(0, 0, 0, dp(5)) }
        val contentHost = FrameLayout(this)
        var pickedInvSlot = -1
        var activeTab = initialTab
        var activeCat = 0 // 0=All
        var searchQuery = ""
        val tabBtns = mutableListOf<Button>()

        val categories = listOf(
            0 to "All", 1 to "Blocks", 2 to "Beds", 3 to "Doors",
            4 to "Tools", 5 to "Weapons", 6 to "Armor", 7 to "Food",
            8 to "Redstone", 9 to "Decor", 10 to "Potions", 11 to "Eggs", 12 to "Misc"
        )

        fun refreshTabs() {
            for ((i, b) in tabBtns.withIndex()) {
                b.background = roundedBg(if (i == activeTab) 0xFF1565C0.toInt() else 0xFF37474F.toInt(), 0x77FFFFFF, 5)
            }
        }

        fun renderTab(tab: Int) {
            activeTab = tab
            refreshTabs()
            contentHost.removeAllViews()
            val outer = LinearLayout(this).apply { orientation = LinearLayout.VERTICAL }

            if (tab == 0 || tab == 1) {
                val gw = if (tab == 1) 3 else 2
                val craftBar = LinearLayout(this).apply {
                    orientation = LinearLayout.HORIZONTAL; gravity = Gravity.CENTER
                    background = roundedBg(0xFF2D3440.toInt(), 0x55FFFFFF, 6); setPadding(dp(6), dp(4), dp(6), dp(4))
                }
                val gridCol = LinearLayout(this).apply { orientation = LinearLayout.VERTICAL }
                val cellSz = if (gw == 3) 30 else 34
                for (r in 0 until gw) {
                    val row = LinearLayout(this).apply { orientation = LinearLayout.HORIZONTAL }
                    for (c in 0 until gw) {
                        val cellIdx = r * 3 + c
                        val info = PebbleNative.nativeCraftGetCell(cellIdx)
                        row.addView(makeItemSlotView(info[0], info[1], cellSz, 0xFF424B59.toInt(), 0x88FFFFFF.toInt()) {
                            if (pickedInvSlot >= 0) {
                                PebbleNative.nativeCraftPutFromInv(cellIdx, pickedInvSlot)
                                if (PebbleNative.nativeGetSlotCount(pickedInvSlot) <= 0) pickedInvSlot = -1
                            } else if (info[0] > 0) PebbleNative.nativeCraftTakeCell(cellIdx)
                            renderTab(tab)
                        }, LinearLayout.LayoutParams(dp(cellSz), dp(cellSz)).apply { setMargins(dp(1), dp(1), dp(1), dp(1)) })
                    }
                    gridCol.addView(row)
                }
                craftBar.addView(gridCol)
                craftBar.addView(TextView(this).apply { text = " ➔ "; textSize = 18f; setTextColor(0xFFFFD54F.toInt()) })
                val match = PebbleNative.nativeCraftMatch(gw, gw)
                craftBar.addView(makeItemSlotView(
                    match[0], match[1], 40,
                    if (match[0] > 0) 0xFF2E7D32.toInt() else 0xFF39414E.toInt(),
                    if (match[0] > 0) 0xFFFFD54F.toInt() else 0x66FFFFFF
                ) {
                    if (match[0] > 0) { PebbleNative.nativeCraftExecute(gw, gw); renderTab(tab) }
                }, LinearLayout.LayoutParams(dp(40), dp(40)).apply { rightMargin = dp(8) })
                craftBar.addView(Button(this).apply {
                    text = "↺"; textSize = 14f; setTextColor(Color.WHITE)
                    background = roundedBg(0xFF455A64.toInt(), 0x66FFFFFF, 5); minWidth = 0; minimumWidth = 0; minHeight = 0; minimumHeight = 0
                    setOnClickListener { PebbleNative.nativeCraftClearGrid(); renderTab(tab) }
                }, LinearLayout.LayoutParams(dp(34), dp(34)))
                outer.addView(craftBar, LinearLayout.LayoutParams(LinearLayout.LayoutParams.MATCH_PARENT, LinearLayout.LayoutParams.WRAP_CONTENT).apply { bottomMargin = dp(4) })

                for (r in 0..3) {
                    val row = LinearLayout(this).apply { orientation = LinearLayout.HORIZONTAL; gravity = Gravity.CENTER }
                    for (c in 0..8) {
                        val slot = r * 9 + c
                        val id = PebbleNative.nativeGetSlotItemId(slot)
                        val cnt = PebbleNative.nativeGetSlotCount(slot)
                        val isPicked = slot == pickedInvSlot
                        val isSel = slot == selectedSlotIdx
                        row.addView(makeItemSlotView(
                            id, cnt, 31,
                            when { isPicked -> 0xFF5D4037.toInt(); isSel -> 0xFF2E7D32.toInt(); slot < 9 -> 0xFF3B4654.toInt(); else -> 0xFF2B313B.toInt() },
                            when { isPicked -> 0xFFFFD54F.toInt(); isSel -> Color.WHITE; else -> 0x55FFFFFF }
                        ) {
                            if (pickedInvSlot == slot) {
                                if (slot != selectedSlotIdx) PebbleNative.nativeSwapSlots(slot, selectedSlotIdx)
                                pickedInvSlot = -1
                            } else if (id > 0) pickedInvSlot = slot
                            else if (pickedInvSlot >= 0) { PebbleNative.nativeSwapSlots(pickedInvSlot, slot); pickedInvSlot = -1 }
                            renderTab(tab)
                        }, LinearLayout.LayoutParams(0, dp(31), 1f).apply { setMargins(dp(1), dp(1), dp(1), dp(1)) })
                    }
                    outer.addView(row)
                }
                contentHost.addView(outer, FrameLayout.LayoutParams(FrameLayout.LayoutParams.MATCH_PARENT, dp(248)))
            } else if (tab == 2) {
                val total = PebbleNative.nativeRecipeCount()
                val scroll = ScrollView(this)
                val listCol = LinearLayout(this).apply { orientation = LinearLayout.VERTICAL }
                var idx = 0
                while (idx < total) {
                    val row = LinearLayout(this).apply { orientation = LinearLayout.HORIZONTAL; gravity = Gravity.CENTER_VERTICAL }
                    var added = 0
                    while (added < 5 && idx < total) {
                        val rIdx = idx++
                        val info = PebbleNative.nativeRecipeInfo(rIdx)
                        if (info[0] <= 0) continue
                        val card = LinearLayout(this).apply {
                            orientation = LinearLayout.HORIZONTAL; gravity = Gravity.CENTER
                            background = roundedBg(0xFF2E3642.toInt(), 0x66FFFFFF, 5); setPadding(dp(3), dp(3), dp(3), dp(3))
                            setOnClickListener {
                                val res = PebbleNative.nativeRecipeAutofill(rIdx, 3, 3)
                                when (res) {
                                    1 -> renderTab(1)
                                    0 -> Toast.makeText(this@MainActivity, "Missing ingredients!", Toast.LENGTH_SHORT).show()
                                    else -> Toast.makeText(this@MainActivity, "Use 3×3 Crafting Table", Toast.LENGTH_SHORT).show()
                                }
                            }
                        }
                        val mini = LinearLayout(this).apply { orientation = LinearLayout.VERTICAL }
                        for (rr in 0..2) {
                            val mr = LinearLayout(this).apply { orientation = LinearLayout.HORIZONTAL }
                            for (cc in 0..2) {
                                val gid = info[2 + rr * 3 + cc]
                                mr.addView(ImageView(this).apply {
                                    if (gid > 0) setImageBitmap(itemIcon(gid))
                                    setBackgroundColor(0x44000000)
                                }, LinearLayout.LayoutParams(dp(9), dp(9)).apply { setMargins(0, 0, 1, 1) })
                            }
                            mini.addView(mr)
                        }
                        card.addView(mini)
                        card.addView(makeItemSlotView(info[0], info[1], 28, 0xFF394657.toInt(), 0x66FFFFFF) {
                            if (PebbleNative.nativeRecipeAutofill(rIdx, 3, 3) == 1) renderTab(1)
                            else Toast.makeText(this@MainActivity, "Missing ingredients!", Toast.LENGTH_SHORT).show()
                        }, LinearLayout.LayoutParams(dp(28), dp(28)).apply { leftMargin = dp(2) })
                        row.addView(card, LinearLayout.LayoutParams(0, dp(38), 1f).apply { setMargins(dp(1), dp(1), dp(1), dp(1)) })
                        added++
                    }
                    listCol.addView(row)
                }
                scroll.addView(listCol)
                contentHost.addView(scroll, FrameLayout.LayoutParams(FrameLayout.LayoutParams.MATCH_PARENT, dp(248)))
            } else {
                // ALL 1000+ ITEMS grouped into categories (Beds, Doors, Tools, Weapons, Armor, Food, Redstone, Decor, Potions, Eggs, Blocks, Misc) with NO truncation!
                val catScroll = HorizontalScrollView(this).apply { isHorizontalScrollBarEnabled = false }
                val catRow = LinearLayout(this).apply { orientation = LinearLayout.HORIZONTAL; setPadding(0, 0, 0, dp(4)) }
                val search = EditText(this).apply {
                    hint = "Search ALL items (bed, door, diamond, sword...)"
                    setText(searchQuery); setTextColor(Color.WHITE); setHintTextColor(0xFF8899AA.toInt())
                    background = roundedBg(0xFF2E3642.toInt(), 0x66FFFFFF, 5)
                    setPadding(dp(8), dp(3), dp(8), dp(3)); textSize = 11f
                }
                val countTv = TextView(this).apply { textSize = 9.5f; setTextColor(0xFF8BE9FD.toInt()); setPadding(dp(2), 0, 0, dp(2)) }
                val gridScroll = ScrollView(this)
                val gridCol = LinearLayout(this).apply { orientation = LinearLayout.VERTICAL }
                val catButtons = mutableListOf<Pair<Int, Button>>()

                fun fillItems() {
                    gridCol.removeAllViews()
                    for ((cid, b) in catButtons) {
                        b.background = roundedBg(if (cid == activeCat) 0xFF2E7D32.toInt() else 0xFF344050.toInt(), 0x66FFFFFF, 5)
                    }
                    val q = searchQuery.trim().lowercase().replace(' ', '_')
                    val filtered = ensureAllItems().filter {
                        (activeCat == 0 || it.category == activeCat) && (q.isEmpty() || it.name.contains(q))
                    }
                    countTv.text = "${filtered.size} items"
                    val cols = 7
                    for (i in filtered.indices step cols) {
                        val row = LinearLayout(this).apply { orientation = LinearLayout.HORIZONTAL }
                        for (j in 0 until cols) {
                            if (i + j >= filtered.size) {
                                row.addView(View(this), LinearLayout.LayoutParams(0, dp(46), 1f))
                                continue
                            }
                            val entry = filtered[i + j]
                            val qty = if (entry.category in listOf(2, 4, 5, 6, 10) || entry.name.contains("bucket") || entry.name == "bow") 1 else 64
                            val cellBox = LinearLayout(this).apply {
                                orientation = LinearLayout.VERTICAL; gravity = Gravity.CENTER
                                background = roundedBg(if (entry.category == 7) 0xFF3D3024.toInt() else if (entry.category == 2) 0xFF422835.toInt() else 0xFF2C3542.toInt(), 0x55FFFFFF, 4)
                                setPadding(dp(2), dp(2), dp(2), dp(1))
                                setOnClickListener {
                                    val ok = PebbleNative.nativeGiveItem(entry.name, qty)
                                    Toast.makeText(this@MainActivity, if (ok) "Equipped ${entry.name.replace('_', ' ')} ×$qty" else "Unavailable", Toast.LENGTH_SHORT).show()
                                }
                            }
                            cellBox.addView(ImageView(this).apply {
                                itemIcon(entry.id)?.let { bmp -> setImageBitmap(bmp) }
                                scaleType = ImageView.ScaleType.FIT_CENTER
                            }, LinearLayout.LayoutParams(dp(26), dp(26)))
                            cellBox.addView(TextView(this).apply {
                                text = entry.name.replace('_', ' ')
                                textSize = 7.2f; setTextColor(0xFFE0E6EE.toInt()); gravity = Gravity.CENTER
                                maxLines = 1; ellipsize = TextUtils.TruncateAt.END
                            }, LinearLayout.LayoutParams(LinearLayout.LayoutParams.MATCH_PARENT, LinearLayout.LayoutParams.WRAP_CONTENT))
                            row.addView(cellBox, LinearLayout.LayoutParams(0, dp(46), 1f).apply { setMargins(dp(1), dp(1), dp(1), dp(1)) })
                        }
                        gridCol.addView(row)
                    }
                }

                for ((cid, label) in categories) {
                    val cb = Button(this).apply {
                        text = label; textSize = 9.5f; isAllCaps = false; setTextColor(Color.WHITE)
                        minWidth = 0; minimumWidth = 0; minHeight = 0; minimumHeight = 0
                        setPadding(dp(8), dp(2), dp(8), dp(2))
                        setOnClickListener { activeCat = cid; fillItems() }
                    }
                    catButtons.add(cid to cb)
                    catRow.addView(cb, LinearLayout.LayoutParams(LinearLayout.LayoutParams.WRAP_CONTENT, dp(26)).apply { rightMargin = dp(3) })
                }
                catScroll.addView(catRow)
                search.addTextChangedListener(object : TextWatcher {
                    override fun beforeTextChanged(s: CharSequence?, st: Int, c: Int, a: Int) {}
                    override fun onTextChanged(s: CharSequence?, st: Int, b: Int, c: Int) { searchQuery = s?.toString() ?: ""; fillItems() }
                    override fun afterTextChanged(s: Editable?) {}
                })
                fillItems()
                outer.addView(catScroll)
                outer.addView(search, LinearLayout.LayoutParams(LinearLayout.LayoutParams.MATCH_PARENT, dp(30)).apply { bottomMargin = dp(2) })
                outer.addView(countTv)
                gridScroll.addView(gridCol)
                outer.addView(gridScroll, LinearLayout.LayoutParams(LinearLayout.LayoutParams.MATCH_PARENT, dp(170)))
                contentHost.addView(outer, FrameLayout.LayoutParams(FrameLayout.LayoutParams.MATCH_PARENT, dp(248)))
            }
        }

        val tabs = listOf("2×2 Inv", "3×3 Craft", "Recipes", "All Items")
        for ((idx, label) in tabs.withIndex()) {
            val tb = Button(this).apply {
                text = label; textSize = 10.5f; isAllCaps = false; setTextColor(Color.WHITE)
                minWidth = 0; minimumWidth = 0; minHeight = 0; minimumHeight = 0; setPadding(dp(4), dp(2), dp(4), dp(2))
                setOnClickListener { renderTab(idx) }
            }
            tabBtns.add(tb)
            tabRow.addView(tb, LinearLayout.LayoutParams(0, dp(30), 1f).apply { rightMargin = dp(3) })
        }
        root.addView(tabRow); root.addView(contentHost)
        renderTab(initialTab)

        AlertDialog.Builder(this).setView(root).setCancelable(true)
            .setPositiveButton("Close") { _, _ -> PebbleNative.nativeCraftClearGrid(); paused = false; PebbleNative.nativeSetScreenOpen(false, false) }
            .setOnCancelListener { PebbleNative.nativeCraftClearGrid(); paused = false; PebbleNative.nativeSetScreenOpen(false, false) }
            .show()
    }

    private fun launchWorld(isNew: Boolean) {
        inWorld = true; paused = false
        PebbleNative.nativeSetSettings(renderDist, fovDeg, autoJump, gamma, lookSens)
        val lanInfo = pendingLanJoin
        pendingLanJoin = null
        if (lanInfo != null) {
            PebbleNative.nativeJoinSyncedWorld(lanInfo.seed, lanInfo.mode, lanInfo.dayTime, lanInfo.x, lanInfo.y, lanInfo.z)
        } else if (!isNew && currentWorldId != null) {
            PebbleNative.nativeLoadWorld(currentWorldId!!)
        } else {
            PebbleNative.nativeCreateWorld(currentWorldName, currentSeed, currentMode, currentDifficulty)
        }
        PebbleNative.nativeSetScreenOpen(false, false)

        val root = FrameLayout(this)
        lateinit var coordText: TextView
        lateinit var hpBar: LinearLayout
        lateinit var foodBar: LinearLayout
        lateinit var airBar: LinearLayout
        lateinit var breakBar: ProgressBar
        val hotbarSlots = mutableListOf<FrameLayout>()
        val hotbarIcons = mutableListOf<ImageView>()
        val hotbarCounts = mutableListOf<TextView>()

        val camBuf = FloatArray(18)
        val hudBuf = IntArray(16)
        var frameCount = 0

        // UI state cache to eliminate per-frame GradientDrawable GC lag on low-end phones!
        var lastHp = -1; var lastFood = -1; var lastAir = -1; var lastSel = -1; var lastBp = -1
        var lastCoordStr = ""
        val lastIds = IntArray(9) { -1 }
        val lastCnts = IntArray(9) { -1 }

        glView = GLSurfaceView(this).apply {
            setEGLContextClientVersion(3)
            setRenderer(object : GLSurfaceView.Renderer {
                private var lastNs = System.nanoTime()
                override fun onSurfaceCreated(gl: GL10?, config: EGLConfig?) { PebbleNative.nativeSurfaceCreated() }
                override fun onSurfaceChanged(gl: GL10?, width: Int, height: Int) { PebbleNative.nativeSurfaceChanged(width, height) }
                override fun onDrawFrame(gl: GL10?) {
                    val now = System.nanoTime()
                    val dtMs = ((now - lastNs) / 1_000_000.0).toFloat().coerceIn(1f, 50f)
                    lastNs = now

                    // Apply remote LAN block edits straight into PebbleCore
                    if (multiplayer.running) {
                        var applied = 0
                        while (applied < 8) {
                            val be = multiplayer.incomingBlockEdits.poll() ?: break
                            PebbleNative.nativeApplyRemoteBlock(be.x, be.y, be.z, be.blockName)
                            applied++
                        }
                        PebbleNative.nativeClearRemotePlayers()
                        for (peer in multiplayer.peerList()) {
                            val sk = SkinCatalog.byId(peer.skinId)
                            PebbleNative.nativeAddRemotePlayer(
                                peer.x, peer.y, peer.z, peer.yaw,
                                sk.head[0], sk.head[1], sk.head[2],
                                sk.body[0], sk.body[1], sk.body[2],
                                sk.arms[0], sk.arms[1], sk.arms[2],
                                sk.legs[0], sk.legs[1], sk.legs[2]
                            )
                        }
                    }

                    PebbleNative.nativeDrawFrame(dtMs, camBuf, hudBuf)

                    if (multiplayer.running) {
                        // Broadcast local block edits
                        var sent = 0
                        while (sent < 6) {
                            val edit = PebbleNative.nativePopLocalBlockEdit()
                            if (edit.isEmpty()) break
                            val ep = edit.split("\t")
                            if (ep.size >= 4) {
                                multiplayer.broadcastBlockEdit(ep[0].toInt(), ep[1].toInt(), ep[2].toInt(), ep[3])
                            }
                            sent++
                        }
                        if (frameCount % 8 == 0) {
                            multiplayer.broadcastState(camBuf[0], camBuf[1] - 1.62f, camBuf[2], camBuf[3], selectedSkinId)
                        }
                    }
                    frameCount++

                    // Throttled HUD update (every 10 frames + cached diffs = zero GC stutter!)
                    if (frameCount % 10 == 0) {
                        val screenReq = PebbleNative.nativePopScreen()
                        val sleepTicks = PebbleNative.nativeIsSleeping()
                        val ids = IntArray(9) { i -> PebbleNative.nativeGetSlotItemId(i) }
                        val cnts = IntArray(9) { i -> PebbleNative.nativeGetSlotCount(i) }
                        runOnUiThread {
                            if (!inWorld) return@runOnUiThread
                            val hp = hudBuf[0]; val maxHp = hudBuf[1]
                            val food = hudBuf[2]; val air = hudBuf[3]
                            val sel = hudBuf[4]; val bp = hudBuf[10]
                            val dayTime = hudBuf[15]
                            selectedSlotIdx = sel
                            currentMode = hudBuf[11]
                            val dayGlyph = if (dayTime in 0..12500) "☀" else "☽"
                            val mp = if (multiplayer.running) " • LAN:${multiplayer.peerCount()}" else ""
                            val cs = "$dayGlyph  ${camBuf[0].toInt()}  ${camBuf[1].toInt()}  ${camBuf[2].toInt()}$mp"
                            if (cs != lastCoordStr) { coordText.text = cs; lastCoordStr = cs }
                            if (hp != lastHp) { updateBar(hpBar, hp, maxHp, 0xFFE53935.toInt(), 0x883B1212.toInt(), 9); lastHp = hp }
                            if (food != lastFood) { updateBar(foodBar, food, 20, 0xFFFF9800.toInt(), 0x883B280D.toInt(), 9); lastFood = food }
                            if (air != lastAir) {
                                if (camBuf[6] > 0.5f || air < 10) {
                                    airBar.visibility = View.VISIBLE
                                    updateBar(airBar, air, 10, 0xFF29B6F6.toInt(), 0x88102A3B.toInt(), 7)
                                } else airBar.visibility = View.GONE
                                lastAir = air
                            }
                            if (bp != lastBp) {
                                breakBar.visibility = if (bp in 1..99) View.VISIBLE else View.GONE
                                breakBar.progress = bp; lastBp = bp
                            }
                            val selChanged = sel != lastSel
                            for (i in 0 until 9) {
                                if (ids[i] != lastIds[i]) {
                                    val bmp = if (ids[i] > 0) itemIcon(ids[i]) else null
                                    if (bmp != null) { hotbarIcons[i].setImageBitmap(bmp); hotbarIcons[i].visibility = View.VISIBLE }
                                    else { hotbarIcons[i].setImageDrawable(null); hotbarIcons[i].visibility = View.INVISIBLE }
                                    lastIds[i] = ids[i]
                                }
                                if (cnts[i] != lastCnts[i]) {
                                    hotbarCounts[i].text = if (cnts[i] > 1) "${cnts[i]}" else ""
                                    lastCnts[i] = cnts[i]
                                }
                                if (selChanged) {
                                    hotbarSlots[i].background = roundedBg(
                                        if (i == sel) 0xCC4CAF50.toInt() else 0x99202630.toInt(),
                                        if (i == sel) Color.WHITE else 0x66FFFFFF, 4, if (i == sel) 2 else 1
                                    )
                                }
                            }
                            lastSel = sel

                            if (sleepTicks > 0) showBedScreen()
                            else if (bedDialog?.isShowing == true) { bedDialog?.dismiss(); bedDialog = null }

                            if (screenReq == 2) showDeathDialog()
                            else if (screenReq == 1 && !paused) showPauseMenu()
                            else if (screenReq == 4 && !paused) showInventoryDialog(initialTab = 1)
                            else if (screenReq == 3 && !paused) showInventoryDialog(initialTab = 0)
                            else if (screenReq == 7 && !paused) showChatDialog("")
                        }
                    }
                }
            })
            renderMode = GLSurfaceView.RENDERMODE_CONTINUOUSLY
            setOnTouchListener { _, ev -> handleWorldTouch(ev) }
        }
        root.addView(glView)

        root.addView(TextView(this).apply { text = "+"; textSize = 22f; setTextColor(0xDDFFFFFF.toInt()) },
            FrameLayout.LayoutParams(FrameLayout.LayoutParams.WRAP_CONTENT, FrameLayout.LayoutParams.WRAP_CONTENT, Gravity.CENTER))
        breakBar = ProgressBar(this, null, android.R.attr.progressBarStyleHorizontal).apply { max = 100; visibility = View.GONE }
        root.addView(breakBar, FrameLayout.LayoutParams(dp(90), dp(8), Gravity.CENTER).apply { topMargin = dp(24) })

        val topHud = LinearLayout(this).apply { orientation = LinearLayout.VERTICAL; background = roundedBg(0x77000000, 0x33FFFFFF, 6); setPadding(dp(8), dp(6), dp(8), dp(6)) }
        val hpRow = LinearLayout(this).apply { orientation = LinearLayout.HORIZONTAL; gravity = Gravity.CENTER_VERTICAL }
        hpRow.addView(TextView(this).apply { text = "❤ "; textSize = 11f; setTextColor(0xFFFF5252.toInt()) })
        hpBar = LinearLayout(this).apply { orientation = LinearLayout.HORIZONTAL }; hpRow.addView(hpBar); topHud.addView(hpRow)
        val foodRow = LinearLayout(this).apply { orientation = LinearLayout.HORIZONTAL; gravity = Gravity.CENTER_VERTICAL; setPadding(0, dp(3), 0, 0) }
        foodRow.addView(TextView(this).apply { text = "🍗 "; textSize = 10f; setTextColor(0xFFFFB74D.toInt()) })
        foodBar = LinearLayout(this).apply { orientation = LinearLayout.HORIZONTAL }; foodRow.addView(foodBar); topHud.addView(foodRow)
        val airRow = LinearLayout(this).apply { orientation = LinearLayout.HORIZONTAL; gravity = Gravity.CENTER_VERTICAL; setPadding(0, dp(3), 0, 0) }
        airBar = LinearLayout(this).apply { orientation = LinearLayout.HORIZONTAL; visibility = View.GONE }; airRow.addView(airBar); topHud.addView(airRow)
        coordText = TextView(this).apply { textSize = 10f; setTextColor(0xFFE0E0E0.toInt()); setPadding(0, dp(2), 0, 0); text = "☀ ..." }
        topHud.addView(coordText)
        root.addView(topHud, FrameLayout.LayoutParams(FrameLayout.LayoutParams.WRAP_CONTENT, FrameLayout.LayoutParams.WRAP_CONTENT, Gravity.TOP or Gravity.START).apply { setMargins(dp(8), dp(8), 0, 0) })

        val topRight = LinearLayout(this).apply { orientation = LinearLayout.HORIZONTAL }
        fun topIconBtn(glyph: String, bg: Int, onClick: () -> Unit): Button = Button(this).apply {
            text = glyph; textSize = 15f; setTextColor(Color.WHITE); background = roundedBg(bg, 0x77FFFFFF, 6)
            minWidth = 0; minimumWidth = 0; minHeight = 0; minimumHeight = 0; setPadding(dp(10), dp(4), dp(10), dp(4))
            setOnClickListener { onClick() }
        }
        topRight.addView(topIconBtn("💬", 0xAA1565C0.toInt()) { showChatDialog("/") }, LinearLayout.LayoutParams(dp(40), dp(34)).apply { rightMargin = dp(5) })
        topRight.addView(topIconBtn("▦", 0xBB2E7D32.toInt()) { showInventoryDialog(0) }, LinearLayout.LayoutParams(dp(40), dp(34)).apply { rightMargin = dp(5) })
        topRight.addView(topIconBtn("⏸", 0xAA202630.toInt()) { showPauseMenu() }, LinearLayout.LayoutParams(dp(40), dp(34)))
        root.addView(topRight, FrameLayout.LayoutParams(FrameLayout.LayoutParams.WRAP_CONTENT, FrameLayout.LayoutParams.WRAP_CONTENT, Gravity.TOP or Gravity.END).apply { setMargins(0, dp(8), dp(8), 0) })

        val dpadBox = FrameLayout(this); val bSz = dp(44)
        fun keyBtn(label: String, keyCode: String, leftDp: Int, topDp: Int) {
            dpadBox.addView(Button(this).apply {
                text = label; textSize = 15f; setTextColor(Color.WHITE); background = roundedBg(0x99202630.toInt(), 0x88FFFFFF.toInt(), 8)
                minWidth = 0; minimumWidth = 0; minHeight = 0; minimumHeight = 0; setPadding(0, 0, 0, 0); alpha = 0.85f
                setOnTouchListener { _: View, e: MotionEvent ->
                    val now = SystemClock.uptimeMillis().toDouble()
                    when (e.action) { MotionEvent.ACTION_DOWN -> { alpha = 1f; PebbleNative.nativeKeyDown(keyCode, now) }; MotionEvent.ACTION_UP, MotionEvent.ACTION_CANCEL -> { alpha = 0.85f; PebbleNative.nativeKeyUp(keyCode) } }
                    true
                }
            }, FrameLayout.LayoutParams(bSz, bSz, Gravity.TOP or Gravity.START).apply { leftMargin = dp(leftDp); topMargin = dp(topDp) })
        }
        keyBtn("▲", "KeyW", 48, 0); keyBtn("◄", "KeyA", 0, 48); keyBtn("▼", "KeyS", 48, 48); keyBtn("►", "KeyD", 96, 48)
        root.addView(dpadBox, FrameLayout.LayoutParams(dp(144), dp(96), Gravity.BOTTOM or Gravity.START).apply { leftMargin = dp(10); bottomMargin = dp(10) })

        val hotbar = LinearLayout(this).apply { orientation = LinearLayout.HORIZONTAL; gravity = Gravity.CENTER; background = roundedBg(0x88000000.toInt(), 0x44FFFFFF, 6); setPadding(dp(3), dp(3), dp(3), dp(3)) }
        for (i in 0 until 9) {
            val slotBox = FrameLayout(this).apply { background = roundedBg(if (i == 0) 0xCC4CAF50.toInt() else 0x99202630.toInt(), 0x66FFFFFF, 4); setOnClickListener { PebbleNative.nativeSelectSlot(i) } }
            val iv = ImageView(this).apply { scaleType = ImageView.ScaleType.FIT_CENTER; visibility = View.INVISIBLE }
            val tv = TextView(this).apply { textSize = 8f; setTextColor(Color.WHITE); setShadowLayer(2f, 1f, 1f, Color.BLACK) }
            slotBox.addView(iv, FrameLayout.LayoutParams(FrameLayout.LayoutParams.MATCH_PARENT, FrameLayout.LayoutParams.MATCH_PARENT).apply { setMargins(dp(3), dp(3), dp(3), dp(3)) })
            slotBox.addView(tv, FrameLayout.LayoutParams(FrameLayout.LayoutParams.WRAP_CONTENT, FrameLayout.LayoutParams.WRAP_CONTENT, Gravity.BOTTOM or Gravity.END).apply { rightMargin = dp(2); bottomMargin = dp(1) })
            hotbarSlots.add(slotBox); hotbarIcons.add(iv); hotbarCounts.add(tv)
            hotbar.addView(slotBox, LinearLayout.LayoutParams(dp(34), dp(34)).apply { leftMargin = dp(1); rightMargin = dp(1) })
        }
        hotbar.addView(Button(this).apply {
            text = "•••"; textSize = 11f; isAllCaps = false; setTextColor(Color.WHITE); minWidth = 0; minimumWidth = 0; minHeight = 0; minimumHeight = 0
            setPadding(dp(4), dp(2), dp(4), dp(2)); background = roundedBg(0xCC37474F.toInt(), 0x88FFFFFF.toInt(), 4)
            setOnClickListener { showInventoryDialog(3) }
        }, LinearLayout.LayoutParams(dp(32), dp(34)).apply { leftMargin = dp(2) })
        root.addView(hotbar, FrameLayout.LayoutParams(FrameLayout.LayoutParams.WRAP_CONTENT, FrameLayout.LayoutParams.WRAP_CONTENT, Gravity.BOTTOM or Gravity.CENTER_HORIZONTAL).apply { bottomMargin = dp(8) })

        val rightBox = FrameLayout(this)
        fun actionBtn(label: String, bg: Int, leftDp: Int, topDp: Int, wDp: Int, hDp: Int, onDown: () -> Unit, onUp: () -> Unit) {
            rightBox.addView(Button(this).apply {
                text = label; textSize = 16f; setTextColor(Color.WHITE); background = roundedBg(bg, 0x88FFFFFF.toInt(), 8)
                minWidth = 0; minimumWidth = 0; minHeight = 0; minimumHeight = 0; setPadding(0, 0, 0, 0); alpha = 0.85f
                setOnTouchListener { _: View, e: MotionEvent ->
                    when (e.action) { MotionEvent.ACTION_DOWN -> { alpha = 1f; onDown() }; MotionEvent.ACTION_UP, MotionEvent.ACTION_CANCEL -> { alpha = 0.85f; onUp() } }
                    true
                }
            }, FrameLayout.LayoutParams(dp(wDp), dp(hDp), Gravity.TOP or Gravity.START).apply { leftMargin = dp(leftDp); topMargin = dp(topDp) })
        }
        actionBtn("⛏", 0xBB8D4E2A.toInt(), 0, 0, 50, 42, { PebbleNative.nativeMouseDown(0) }, { PebbleNative.nativeMouseUp(0) })
        actionBtn("▣", 0xBB2E7D32.toInt(), 56, 0, 50, 42, { PebbleNative.nativeMouseDown(2) }, { PebbleNative.nativeMouseUp(2) })
        actionBtn("⤓", 0xAA37474F.toInt(), 0, 48, 50, 42, { PebbleNative.nativeKeyDown("ShiftLeft", SystemClock.uptimeMillis().toDouble()) }, { PebbleNative.nativeKeyUp("ShiftLeft") })
        actionBtn("⇪", 0xBB1565C0.toInt(), 56, 48, 50, 42, { PebbleNative.nativeKeyDown("Space", SystemClock.uptimeMillis().toDouble()) }, { PebbleNative.nativeKeyUp("Space") })
        root.addView(rightBox, FrameLayout.LayoutParams(dp(108), dp(92), Gravity.BOTTOM or Gravity.END).apply { rightMargin = dp(10); bottomMargin = dp(10) })

        setContentView(root)
    }

    private fun handleWorldTouch(e: MotionEvent): Boolean {
        if (paused || !inWorld) return false
        when (e.action) {
            MotionEvent.ACTION_DOWN -> {
                downX = e.x; downY = e.y; lastX = e.x; lastY = e.y; touchMoved = false; breakingHeld = false
                handler.postDelayed(holdBreakRunnable, 260L)
            }
            MotionEvent.ACTION_MOVE -> {
                val dx = (e.x - lastX).toDouble(); val dy = (e.y - lastY).toDouble()
                if (abs(e.x - downX) > 14f || abs(e.y - downY) > 14f) { touchMoved = true; if (!breakingHeld) handler.removeCallbacks(holdBreakRunnable) }
                PebbleNative.nativeMouseDelta(dx * 1.6, dy * 1.6); lastX = e.x; lastY = e.y
            }
            MotionEvent.ACTION_UP, MotionEvent.ACTION_CANCEL -> {
                handler.removeCallbacks(holdBreakRunnable)
                if (breakingHeld) { PebbleNative.nativeMouseUp(0); breakingHeld = false }
                else if (!touchMoved) { PebbleNative.nativeMouseDown(2); handler.postDelayed({ PebbleNative.nativeMouseUp(2) }, 60L) }
            }
        }
        return true
    }

    private fun showDeathDialog() {
        paused = true; PebbleNative.nativeSetScreenOpen(true, true)
        AlertDialog.Builder(this).setTitle("You Died!").setCancelable(false)
            .setPositiveButton("Respawn") { _, _ -> PebbleNative.nativeRespawn(); paused = false }
            .setNegativeButton("Save & Exit") { _, _ -> PebbleNative.nativeSaveExit(); showStartMenu() }.show()
    }

    private fun showPauseMenu() {
        paused = true; PebbleNative.nativeSetScreenOpen(true, true)
        val ip = LanMultiplayer.getLocalIp()
        val opts = arrayOf(
            "Resume Game",
            "Save World",
            "Inventory & Crafting",
            "All 1000+ Items (Beds, Doors, Food...)",
            "Chat & Commands",
            if (currentMode == 1) "Switch to Survival" else "Switch to Creative",
            if (multiplayer.running && multiplayer.isHost) "Stop Host ($ip:19132)" else "Host LAN ($ip:19132)",
            "Join Host by IP",
            "Change Skin (${SkinCatalog.byId(selectedSkinId).name})",
            "Settings (RD: $renderDist)",
            "Save & Exit to Title"
        )
        AlertDialog.Builder(this).setTitle("Game Paused  •  IP: $ip").setCancelable(false)
            .setItems(opts) { _, which ->
                when (which) {
                    0 -> { paused = false; PebbleNative.nativeSetScreenOpen(false, false) }
                    1 -> { PebbleNative.nativeSaveWorld(); Toast.makeText(this, "World saved!", Toast.LENGTH_SHORT).show(); paused = false; PebbleNative.nativeSetScreenOpen(false, false) }
                    2 -> showInventoryDialog(0)
                    3 -> showInventoryDialog(3)
                    4 -> showChatDialog("/")
                    5 -> { currentMode = if (currentMode == 0) 1 else 0; PebbleNative.nativeSetGameMode(currentMode); paused = false; PebbleNative.nativeSetScreenOpen(false, false) }
                    6 -> {
                        if (multiplayer.running && multiplayer.isHost) multiplayer.stop() else multiplayer.hostLan()
                        Toast.makeText(this, if (multiplayer.running) "Hosting $ip:19132 — share this IP!" else "LAN stopped", Toast.LENGTH_LONG).show()
                        paused = false; PebbleNative.nativeSetScreenOpen(false, false)
                    }
                    7 -> { paused = false; PebbleNative.nativeSetScreenOpen(false, false); showJoinLanDialog() }
                    8 -> { showSkinPicker(); paused = false; PebbleNative.nativeSetScreenOpen(false, false) }
                    9 -> { showSettingsDialog(); paused = false; PebbleNative.nativeSetScreenOpen(false, false) }
                    10 -> { PebbleNative.nativeSaveExit(); showStartMenu() }
                }
            }.show()
    }

    override fun onDestroy() {
        super.onDestroy()
        if (inWorld) PebbleNative.nativeSaveWorld()
        multiplayer.stop()
    }
}
