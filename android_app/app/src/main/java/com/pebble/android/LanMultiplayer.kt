package com.pebble.android

import java.net.DatagramPacket
import java.net.DatagramSocket
import java.net.Inet4Address
import java.net.InetAddress
import java.net.NetworkInterface
import java.util.concurrent.ConcurrentHashMap
import java.util.concurrent.ConcurrentLinkedQueue
import kotlin.concurrent.thread

/**
 * Real Offline LAN UDP Multiplayer with:
 * - JOIN / WELCOME handshake syncing host's EXACT seed, mode, dayTime, and spawn coordinates
 * - Direct unicast reply tracking (works even on mobile hotspots where broadcast is blocked!)
 * - Live player position/yaw/skin sync
 * - Live block edit sync (B|x|y|z|blockName)
 */
class LanMultiplayer(val port: Int = 19132) {

    data class RemotePlayer(
        val id: String,
        val x: Float,
        val y: Float,
        val z: Float,
        val yaw: Float,
        val skinId: Int,
        val lastSeenMs: Long,
        val addr: InetAddress
    )

    data class WelcomeInfo(
        val seed: Int,
        val mode: Int,
        val dayTime: Int,
        val x: Float,
        val y: Float,
        val z: Float
    )

    data class BlockEdit(val x: Int, val y: Int, val z: Int, val blockName: String)

    @Volatile var running = false
        private set
    @Volatile var isHost = false
        private set
    @Volatile var targetHost = "255.255.255.255"
        private set
    @Volatile var hostSyncInfoProvider: (() -> WelcomeInfo?)? = null
    @Volatile var onWelcome: ((WelcomeInfo) -> Unit)? = null

    private var socket: DatagramSocket? = null
    private val peers = ConcurrentHashMap<String, RemotePlayer>()
    private val peerAddrs = ConcurrentHashMap<String, InetAddress>()
    val incomingBlockEdits = ConcurrentLinkedQueue<BlockEdit>()
    val selfId = "P${(1000..9999).random()}"

    fun peerList(): List<RemotePlayer> {
        val now = System.currentTimeMillis()
        peers.entries.removeIf { now - it.value.lastSeenMs > 10000L }
        return peers.values.toList()
    }

    fun peerCount(): Int = peerList().size

    fun hostLan() {
        isHost = true
        targetHost = "255.255.255.255"
        startSocket()
    }

    fun joinHost(hostIp: String) {
        isHost = false
        targetHost = hostIp.trim().ifEmpty { "255.255.255.255" }
        startSocket()
        sendJoinRequest()
    }

    fun sendJoinRequest() {
        val dest = targetHost
        sendRaw("JOIN|$selfId", dest)
    }

    private fun startSocket() {
        if (running) return
        running = true
        thread(isDaemon = true, name = "PebbleLAN") {
            try {
                val s = DatagramSocket(port)
                s.broadcast = true
                socket = s
                val buf = ByteArray(512)
                while (running) {
                    val pkt = DatagramPacket(buf, buf.size)
                    s.receive(pkt)
                    val msg = String(pkt.data, 0, pkt.length).trim()
                    handlePacket(msg, pkt.address)
                }
            } catch (_: Exception) {
            } finally {
                stop()
            }
        }
    }

    private fun sendRaw(msg: String, host: String) {
        val s = socket ?: return
        thread(isDaemon = true) {
            try {
                val data = msg.toByteArray()
                s.send(DatagramPacket(data, data.size, InetAddress.getByName(host), port))
            } catch (_: Exception) {
            }
        }
    }

    private fun broadcastToAll(msg: String) {
        val s = socket ?: return
        val data = msg.toByteArray()
        val targets = HashSet<String>()
        if (isHost) {
            for (addr in peerAddrs.values) {
                addr.hostAddress?.let { targets.add(it) }
            }
        } else {
            targets.add(targetHost)
        }
        if (targets.isEmpty()) targets.add(targetHost)
        thread(isDaemon = true) {
            for (h in targets) {
                try {
                    s.send(DatagramPacket(data, data.size, InetAddress.getByName(h), port))
                } catch (_: Exception) {
                }
            }
        }
    }

    fun broadcastState(x: Float, y: Float, z: Float, yaw: Float, skinId: Int) {
        val msg = "P|$selfId|${"%.2f".format(x)}|${"%.2f".format(y)}|${"%.2f".format(z)}|${"%.2f".format(yaw)}|$skinId"
        broadcastToAll(msg)
    }

    fun broadcastBlockEdit(x: Int, y: Int, z: Int, blockName: String) {
        val msg = "B|$selfId|$x|$y|$z|$blockName"
        broadcastToAll(msg)
    }

    private fun handlePacket(msg: String, sender: InetAddress) {
        val p = msg.split("|")
        if (p.isEmpty()) return
        when (p[0]) {
            "JOIN" -> {
                if (p.size >= 2 && p[1] != selfId) {
                    peerAddrs[p[1]] = sender
                    if (isHost) {
                        val info = hostSyncInfoProvider?.invoke()
                        if (info != null) {
                            val reply = "WELCOME|${info.seed}|${info.mode}|${info.dayTime}|${"%.2f".format(info.x)}|${"%.2f".format(info.y)}|${"%.2f".format(info.z)}"
                            sender.hostAddress?.let { sendRaw(reply, it) }
                        }
                    }
                }
            }
            "WELCOME" -> {
                if (!isHost && p.size >= 7) {
                    val info = WelcomeInfo(
                        seed = p[1].toIntOrNull() ?: return,
                        mode = p[2].toIntOrNull() ?: 0,
                        dayTime = p[3].toIntOrNull() ?: 1000,
                        x = p[4].toFloatOrNull() ?: 0f,
                        y = p[5].toFloatOrNull() ?: 80f,
                        z = p[6].toFloatOrNull() ?: 0f
                    )
                    onWelcome?.invoke(info)
                }
            }
            "P" -> {
                if (p.size == 7 && p[1] != selfId) {
                    val id = p[1]
                    peerAddrs[id] = sender
                    val x = p[2].toFloatOrNull() ?: return
                    val y = p[3].toFloatOrNull() ?: return
                    val z = p[4].toFloatOrNull() ?: return
                    val yaw = p[5].toFloatOrNull() ?: return
                    val skinId = p[6].toIntOrNull() ?: 0
                    peers[id] = RemotePlayer(id, x, y, z, yaw, skinId, System.currentTimeMillis(), sender)
                }
            }
            "B" -> {
                if (p.size >= 6 && p[1] != selfId) {
                    val x = p[2].toIntOrNull() ?: return
                    val y = p[3].toIntOrNull() ?: return
                    val z = p[4].toIntOrNull() ?: return
                    val name = p[5]
                    if (incomingBlockEdits.size < 128) {
                        incomingBlockEdits.add(BlockEdit(x, y, z, name))
                    }
                }
            }
        }
    }

    fun stop() {
        running = false
        try { socket?.close() } catch (_: Exception) {}
        socket = null
        peers.clear()
        peerAddrs.clear()
        incomingBlockEdits.clear()
    }

    companion object {
        fun getLocalIp(): String {
            return try {
                NetworkInterface.getNetworkInterfaces().toList()
                    .flatMap { it.inetAddresses.toList() }
                    .firstOrNull { !it.isLoopbackAddress && it is Inet4Address }
                    ?.hostAddress ?: "Not on Wi-Fi"
            } catch (_: Exception) { "Unknown" }
        }
    }
}
