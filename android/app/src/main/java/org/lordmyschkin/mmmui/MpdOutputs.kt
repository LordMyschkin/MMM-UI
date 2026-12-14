package org.lordmyschkin.mmmui

import java.net.HttpURLConnection
import java.net.URI
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.withContext
import org.json.JSONObject

data class MpdOutput(val id: Long, val name: String, val enabled: Boolean,
    val volume: Int?, val volumeCommand: String?)

internal suspend fun ownToneOutputVolumes(host: String): Map<String, Int> = withContext(Dispatchers.IO) {
    runCatching {
        val url = URI("http", null, host.removeSurrounding("[", "]"), 3689, "/api/outputs", null, null).toURL()
        val connection = url.openConnection() as HttpURLConnection
        connection.connectTimeout = 2500
        connection.readTimeout = 2500
        connection.instanceFollowRedirects = false
        try {
            val outputs = connection.inputStream.bufferedReader().use {
                JSONObject(it.readText()).getJSONArray("outputs")
            }
            (0 until outputs.length()).map { outputs.getJSONObject(it) }
                .groupBy { it.optString("name") }
                .mapNotNull { (name, rows) ->
                    rows.singleOrNull()?.optInt("volume", -1)?.takeIf { it in 0..100 }?.let { name to it }
                }.toMap()
        } finally { connection.disconnect() }
    }.getOrDefault(emptyMap())
}
