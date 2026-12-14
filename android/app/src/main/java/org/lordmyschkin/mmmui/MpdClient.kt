package org.lordmyschkin.mmmui

import java.net.InetSocketAddress
import java.net.Socket
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.withContext

data class Track(
    val uri: String,
    val title: String,
    val artist: String = "",
    val album: String = "",
    val composer: String = "",
    val duration: Long = 0,
    val id: Int = -1,
    val directory: Boolean = false
)

data class MpdStatus(
    val state: String = "stop",
    val songId: Int = -1,
    val position: Int = -1,
    val elapsed: Long = 0,
    val duration: Long = 0,
    val volume: Int = -1,
    val random: Boolean = false,
    val repeat: Boolean = false,
    val consume: Boolean = false
)

class MpdClient(
    private val host: String,
    private val port: Int,
    private val password: String = ""
) {
    suspend fun outputs(): List<MpdOutput> {
        val lines = request("outputs")
        val commands = runCatching { request("commands").toSet() }.getOrDefault(emptySet())
        val ownTone = "command: outputvolume" in commands
        val records = mutableListOf<MutableList<String>>()
        for (line in lines) {
            if (line.startsWith("outputid: ")) records.add(mutableListOf())
            records.lastOrNull()?.add(line)
        }
        val outputs = records.mapNotNull { record ->
            val values = fields(record)
            val id = values["outputid"]?.toLongOrNull() ?: return@mapNotNull null
            val name = values["outputname"] ?: return@mapNotNull null
            val attribute = record.firstOrNull { it.startsWith("attribute: volume=") }
            val volume = (attribute?.substringAfter("=") ?: values["outputvolume"] ?: values["volume"])
                ?.toIntOrNull()?.takeIf { it in 0..100 }
            val command = when {
                ownTone && values["plugin"] != "httpd" -> "outputvolume $id"
                attribute != null && volume != null && "command: outputset" in commands -> "outputset $id volume"
                else -> null
            }
            MpdOutput(id, name, values["outputenabled"] == "1", volume, command)
        }
        if (!ownTone || outputs.none { it.volume == null && it.volumeCommand != null }) return outputs
        val fallback = ownToneOutputVolumes(host)
        val names = outputs.groupingBy { it.name }.eachCount()
        return outputs.map {
            if (it.volume == null && it.volumeCommand != null && names[it.name] == 1) {
                it.copy(volume = fallback[it.name])
            } else it
        }
    }

    suspend fun request(command: String): List<String> = withContext(Dispatchers.IO) {
        Socket().use { socket ->
            socket.connect(InetSocketAddress(host, port), 5000)
            socket.soTimeout = 8000
            val input = socket.getInputStream().bufferedReader(Charsets.UTF_8)
            val output = socket.getOutputStream().bufferedWriter(Charsets.UTF_8)
            if (input.readLine()?.startsWith("OK MPD ") != true) {
                error("MPD did not accept the connection")
            }
            if (password.isNotEmpty()) {
                output.write("password ${quote(password)}\n")
                output.flush()
                response(input)
            }
            output.write("$command\n")
            output.flush()
            response(input)
        }
    }

    suspend fun status(): MpdStatus {
        val values = fields(request("status"))
        return MpdStatus(
            state = values["state"] ?: "stop",
            songId = values["songid"]?.toIntOrNull() ?: -1,
            position = values["song"]?.toIntOrNull() ?: -1,
            elapsed = values["elapsed"]?.toDoubleOrNull()?.toLong() ?: 0,
            duration = values["duration"]?.toDoubleOrNull()?.toLong() ?: 0,
            volume = values["volume"]?.toIntOrNull() ?: -1,
            random = values["random"] == "1",
            repeat = values["repeat"] == "1",
            consume = values["consume"] == "1"
        )
    }

    suspend fun queue(): List<Track> = tracks(request("playlistinfo"))
    suspend fun browse(path: String): List<Track> = tracks(request("lsinfo ${quote(path)}"))
    suspend fun search(query: String): List<Track> = tracks(request("search any ${quote(query)}"))
    suspend fun allFiles(): List<String> = request("listall")
        .filter { it.startsWith("file: ") }.map { it.removePrefix("file: ") }

    companion object {
        fun quote(value: String): String = "\"" + value.replace("\\", "\\\\").replace("\"", "\\\"") + "\""

        fun fields(lines: List<String>): Map<String, String> = buildMap {
            for (line in lines) {
                val colon = line.indexOf(": ")
                if (colon > 0) put(line.substring(0, colon).lowercase(), line.substring(colon + 2))
            }
        }

        fun tracks(lines: List<String>): List<Track> {
            val result = mutableListOf<Track>()
            var current = mutableMapOf<String, String>()
            fun add() {
                val path = current["file"] ?: current["directory"]
                if (path != null) {
                    result += Track(
                        uri = path,
                        title = current["title"] ?: path.substringAfterLast('/'),
                        artist = current["artist"] ?: "",
                        album = current["album"] ?: "",
                        composer = current["composer"] ?: "",
                        duration = current["duration"]?.toDoubleOrNull()?.toLong()
                            ?: current["time"]?.toLongOrNull() ?: 0,
                        id = current["id"]?.toIntOrNull() ?: -1,
                        directory = current.containsKey("directory")
                    )
                }
                current = mutableMapOf()
            }
            for (line in lines) {
                val colon = line.indexOf(": ")
                if (colon <= 0) continue
                val key = line.substring(0, colon).lowercase()
                if ((key == "file" || key == "directory" || key == "playlist") && current.isNotEmpty()) add()
                current[key] = line.substring(colon + 2)
            }
            add()
            return result
        }

        private fun response(input: java.io.BufferedReader): List<String> {
            val lines = mutableListOf<String>()
            while (true) {
                val line = input.readLine() ?: error("MPD closed the connection")
                if (line == "OK") return lines
                if (line.startsWith("ACK ")) error(line)
                lines += line
            }
        }
    }
}
