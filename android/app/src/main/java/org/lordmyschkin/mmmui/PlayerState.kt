package org.lordmyschkin.mmmui

import android.content.ComponentName
import android.content.Context
import android.content.Intent
import android.media.MediaMetadataRetriever
import android.net.Uri
import android.os.Handler
import android.os.Looper
import androidx.documentfile.provider.DocumentFile
import androidx.media3.common.MediaItem
import androidx.media3.common.MediaMetadata
import androidx.media3.common.Player
import androidx.media3.session.MediaController
import androidx.media3.session.SessionToken
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateListOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.setValue
import java.util.concurrent.Executor
import java.net.HttpURLConnection
import java.net.URL
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.Job
import kotlinx.coroutines.SupervisorJob
import kotlinx.coroutines.delay
import kotlinx.coroutines.isActive
import kotlinx.coroutines.launch
import kotlinx.coroutines.withContext
import org.json.JSONArray
import org.json.JSONObject

class PlayerState(private val context: Context) {
    private val prefs = context.getSharedPreferences("mmm-ui", Context.MODE_PRIVATE)
    private val scope = CoroutineScope(SupervisorJob() + Dispatchers.Main.immediate)
    private var media: MediaController? = null
    private var filling = false
    private var polling: Job? = null
    private var password = ""
    private var streamAddress = ""
    private var streamSongId = -1
    private val streamUrls = runCatching { JSONObject(prefs.getString("streamUrls", "{}") ?: "{}") }.getOrDefault(JSONObject())
    private var lastStreamProbe = 0L
    private var streamProbeKey = ""
    private var lastStreamDiscovery = 0L
    private var streamDiscoveryKey = ""
    private val folderRefs = mutableMapOf<String, DocumentFile>()
    private val folderParents = mutableMapOf<String, String>()

    var mode by mutableStateOf(prefs.getString("mode", "local") ?: "local")
        private set
    var host by mutableStateOf(prefs.getString("host", "127.0.0.1") ?: "127.0.0.1")
    var port by mutableStateOf(prefs.getInt("port", 6600).toString())
    var streamEnabled by mutableStateOf(prefs.getBoolean("streamEnabled", false))
    var streamUrl by mutableStateOf(streamUrls.optString("${host}:${port}", prefs.getString("streamUrl", "") ?: ""))
    var streamReachable by mutableStateOf(false)
        private set
    var autoFill by mutableStateOf(prefs.getBoolean("autoFill", false))
    var fillTarget by mutableStateOf(prefs.getInt("fillTarget", 20).toString())
    var showPath by mutableStateOf(prefs.getBoolean("showPath", false))
    var showTitleChange by mutableStateOf(prefs.getBoolean("showTitleChange", true))
    var titleDuration by mutableStateOf(prefs.getInt("titleDuration", 3).toString())
    var random by mutableStateOf(prefs.getBoolean("random", false))
    var repeat by mutableStateOf(prefs.getBoolean("repeat", false))
    var consume by mutableStateOf(prefs.getBoolean("consume", false))
    var folderUri by mutableStateOf(prefs.getString("folderUri", "") ?: "")
        private set
    var browserUri by mutableStateOf(folderUri)
        private set
    var message by mutableStateOf("Ready")
        private set
    var mpdStatus by mutableStateOf(MpdStatus())
        private set
    var localIndex by mutableStateOf(prefs.getInt("localIndex", -1))
        private set
    var localPlaying by mutableStateOf(false)
        private set
    var localElapsed by mutableStateOf(0L)
        private set
    var mediaReady by mutableStateOf(false)
        private set
    val localQueue = mutableStateListOf<Track>()
    val mpdQueue = mutableStateListOf<Track>()
    val library = mutableStateListOf<Track>()
    val searchResults = mutableStateListOf<Track>()
    val recentServers = mutableStateListOf<String>()
    var browserPath by mutableStateOf("")
        private set

    val queue: List<Track> get() = if (mode == "local") localQueue else mpdQueue
    val current: Track? get() = if (mode == "local") localQueue.getOrNull(localIndex)
        else mpdQueue.firstOrNull { it.id == mpdStatus.songId }
    val playing: Boolean get() = if (mode == "local") localPlaying else mpdStatus.state == "play"

    init {
        updateRuntime()
        restoreQueue()
        val saved = prefs.getString("recentServers", "") ?: ""
        recentServers.addAll(saved.split('|').filter { it.isNotBlank() }.distinct().take(5))
        connectMedia()
        probeStream(true)
        if (mode == "local") {
            browseLocal(folderUri)
            fillLocalQueueIfNeeded()
        } else browseMpd("")
        polling = scope.launch {
            while (isActive) {
                if (mode == "mpd") refreshMpd()
                else fillLocalQueueIfNeeded()
                delay(3000)
            }
        }
        scope.launch {
            while (isActive) {
                if (mode == "local") localElapsed = ((media?.currentPosition ?: 0) / 1000).coerceAtLeast(0)
                delay(500)
            }
        }
    }

    fun close() {
        polling?.cancel()
        saveLocalQueue()
        controllerFuture?.let { MediaController.releaseFuture(it) }
        media = null
        scope.coroutineContext[Job]?.cancel()
    }

    private var controllerFuture: com.google.common.util.concurrent.ListenableFuture<MediaController>? = null
    private fun connectMedia() {
        val token = SessionToken(context, ComponentName(context, MusicService::class.java))
        val future = MediaController.Builder(context, token).buildAsync()
        controllerFuture = future
        val executor = Executor { command -> Handler(Looper.getMainLooper()).post(command) }
        future.addListener({
            try {
                media = future.get()
                mediaReady = true
                media?.addListener(object : Player.Listener {
                    override fun onIsPlayingChanged(isPlaying: Boolean) {
                        if (mode == "local") localPlaying = isPlaying
                    }
                    override fun onMediaItemTransition(mediaItem: MediaItem?, reason: Int) {
                        if (mode == "local" && mediaItem != null) {
                            val index = media?.currentMediaItemIndex ?: -1
                            val previous = localIndex
                            if (consume && previous in localQueue.indices && index >= 0 && index != previous) {
                                localQueue.removeAt(previous)
                                media?.removeMediaItem(previous)
                                localIndex = if (previous < index) index - 1 else index
                            } else localIndex = index
                            saveLocalQueue()
                        }
                    }
                    override fun onPlayerError(error: androidx.media3.common.PlaybackException) {
                        message = "Audio: ${error.errorCodeName}"
                        if (mode == "mpd") { streamReachable = false; stopStream() }
                    }
                })
                if (mode == "mpd") syncStream()
            } catch (error: Exception) {
                message = "Audio service: ${error.message}"
            }
        }, executor)
    }

    private fun client() = MpdClient(host.trim(), port.toIntOrNull()?.coerceIn(1, 65535) ?: 6600, password)
    private fun target() = fillTarget.toIntOrNull()?.coerceIn(1, 500) ?: 20

    private fun updateRuntime() {
        MpdRuntime.mode = mode
        MpdRuntime.host = host.trim()
        MpdRuntime.port = port.toIntOrNull()?.coerceIn(1, 65535) ?: 6600
        MpdRuntime.password = password
    }

    fun setPassword(value: String) { password = value; updateRuntime() }

    fun saveSettings() {
        port = (port.toIntOrNull()?.coerceIn(1, 65535) ?: 6600).toString()
        fillTarget = target().toString()
        titleDuration = (titleDuration.toIntOrNull()?.coerceIn(1, 30) ?: 3).toString()
        saveCurrentStream()
        val endpoint = "${host.trim()}:$port"
        val savedEndpoint = "${prefs.getString("host", "127.0.0.1")}:${prefs.getInt("port", 6600)}"
        if (mode == "mpd" && endpoint != savedEndpoint) {
            mpdStatus = MpdStatus()
            mpdQueue.clear()
        }
        recentServers.remove(endpoint)
        recentServers.add(0, endpoint)
        while (recentServers.size > 5) recentServers.removeAt(recentServers.lastIndex)
        prefs.edit()
            .putString("host", host.trim()).putInt("port", port.toInt())
            .putBoolean("streamEnabled", streamEnabled).putString("streamUrl", streamUrl.trim())
            .putString("streamUrls", streamUrls.toString())
            .putBoolean("autoFill", autoFill).putInt("fillTarget", target())
            .putBoolean("showPath", showPath).putBoolean("showTitleChange", showTitleChange)
            .putInt("titleDuration", titleDuration.toInt())
            .putString("recentServers", recentServers.joinToString("|"))
            .apply()
        updateRuntime()
        stopStream()
        probeStream(true)
        message = "Settings saved"
        if (mode == "mpd") { refreshMpd(); browseMpd(browserPath) }
    }

    fun useServer(endpoint: String) {
        val separator = endpoint.lastIndexOf(':')
        if (separator <= 0) return
        saveCurrentStream()
        stopStream()
        host = endpoint.substring(0, separator)
        port = endpoint.substring(separator + 1)
        streamUrl = streamUrls.optString(endpoint, "")
        streamReachable = false
        val savedEndpoint = "${prefs.getString("host", "127.0.0.1")}:${prefs.getInt("port", 6600)}"
        if (endpoint != savedEndpoint) password = ""
        if (mode == "local") {
            saveLocalQueue()
            media?.stop()
            media?.clearMediaItems()
        }
        mode = "mpd"
        mpdStatus = MpdStatus()
        mpdQueue.clear()
        library.clear()
        searchResults.clear()
        browserPath = ""
        prefs.edit().putString("mode", mode).apply()
        saveSettings()
    }

    fun switchMode(next: String) {
        if (next == mode) return
        if (mode == "local") { saveLocalQueue(); media?.stop() }
        else stopStream()
        mode = next
        updateRuntime()
        prefs.edit().putString("mode", mode).apply()
        searchResults.clear()
        if (mode == "local") {
            browseLocal(folderUri)
            fillLocalQueueIfNeeded()
        }
        else { browseMpd(""); probeStream(true); refreshMpd() }
    }

    private fun saveCurrentStream() {
        val endpoint = "${host.trim()}:${port.toIntOrNull() ?: 6600}"
        streamUrls.put(endpoint, streamUrl.trim())
        prefs.edit().putString("streamUrls", streamUrls.toString()).apply()
    }

    fun toggleStream() {
        if (mode != "mpd" || !streamReachable) return
        streamEnabled = !streamEnabled
        prefs.edit().putBoolean("streamEnabled", streamEnabled).apply()
        if (streamEnabled) syncStream() else stopStream()
    }

    private fun probeStream(force: Boolean = false) {
        val address = streamUrl.trim()
        val key = "${host.trim()}:$port|$address"
        if (mode != "mpd") { streamReachable = false; stopStream(); return }
        if (address.isEmpty()) { streamReachable = false; stopStream(); discoverStream(); return }
        val now = System.currentTimeMillis()
        if (!force && key == streamProbeKey && now - lastStreamProbe < 15_000) return
        if (key != streamProbeKey) streamReachable = false
        streamProbeKey = key; lastStreamProbe = now
        scope.launch {
            val reachable = withContext(Dispatchers.IO) { isStreamAvailable(address) }
            if (mode == "mpd" && key == streamProbeKey) {
                streamReachable = reachable
                if (reachable) syncStream() else stopStream()
            }
        }
    }

    private fun discoverStream() {
        val endpoint = "${host.trim()}:$port"
        val now = System.currentTimeMillis()
        if (endpoint == streamDiscoveryKey && now - lastStreamDiscovery < 60_000) return
        streamDiscoveryKey = endpoint; lastStreamDiscovery = now
        scope.launch {
            val candidates = listOf("http://${host.trim()}:8000/", "http://${host.trim()}:3689/stream.mp3")
            val found = withContext(Dispatchers.IO) { candidates.firstOrNull(::isStreamAvailable) }
            if (found != null && mode == "mpd" && streamUrl.isBlank() &&
                endpoint == "${host.trim()}:$port") {
                streamUrl = found
                saveCurrentStream()
                prefs.edit().putString("streamUrl", found).apply()
                message = "Found stream: $found"
                probeStream(true)
            }
        }
    }

    private fun isStreamAvailable(address: String): Boolean = runCatching {
        val url = URL(address)
        require(url.protocol == "http" || url.protocol == "https")
        val connection = url.openConnection() as HttpURLConnection
        connection.connectTimeout = 2500; connection.readTimeout = 2500
        try {
            val status = connection.responseCode
            val type = connection.contentType?.lowercase().orEmpty()
            status in 200..299 && !type.startsWith("text/") &&
                !type.contains("html") && !type.contains("json")
        } finally { connection.disconnect() }
    }.getOrDefault(false)

    fun chooseFolder(uri: Uri) {
        context.contentResolver.takePersistableUriPermission(uri, Intent.FLAG_GRANT_READ_URI_PERMISSION)
        folderUri = uri.toString()
        folderRefs.clear(); folderParents.clear()
        prefs.edit().putString("folderUri", folderUri).apply()
        browseLocal(folderUri)
    }

    fun browse(path: String) {
        if (mode == "local") browseLocal(path) else browseMpd(path)
    }

    private fun browseLocal(path: String) {
        browserUri = path
        browserPath = path
        if (path.isBlank()) { library.clear(); return }
        scope.launch {
            try {
                val items = withContext(Dispatchers.IO) {
                    val root = folderRefs[path] ?: DocumentFile.fromTreeUri(context, Uri.parse(folderUri))
                    if (root != null) folderRefs[root.uri.toString()] = root
                    root?.listFiles()?.filter { it.isDirectory || isAudio(it) }
                        ?.sortedWith(compareBy<DocumentFile> { !it.isDirectory }.thenBy { it.name?.lowercase() })
                        ?.map { file ->
                            if (file.isDirectory) {
                                folderRefs[file.uri.toString()] = file
                                folderParents[file.uri.toString()] = path
                                Track(file.uri.toString(), file.name ?: "Folder", directory = true)
                            }
                            else localTrack(file)
                        } ?: emptyList()
                }
                if (mode == "local" && browserUri == path) { library.clear(); library.addAll(items) }
            } catch (error: Exception) { message = error.message ?: "Cannot open folder" }
        }
    }

    private fun browseMpd(path: String) {
        browserPath = path
        scope.launch {
            try {
                val items = client().browse(path)
                if (mode == "mpd" && browserPath == path) { library.clear(); library.addAll(items) }
            } catch (error: Exception) { message = "MPD library: ${error.message}" }
        }
    }

    fun back() {
        if (mode == "mpd") browseMpd(browserPath.substringBeforeLast('/', ""))
        else if (browserUri != folderUri) browseLocal(folderParents[browserUri] ?: folderUri)
    }

    fun search(query: String) {
        if (query.isBlank()) { searchResults.clear(); return }
        if (mode == "local") {
            scope.launch {
                val found = withContext(Dispatchers.IO) {
                    val root = DocumentFile.fromTreeUri(context, Uri.parse(folderUri))
                    walk(root).map(::localTrack).filter {
                        listOf(it.title, it.artist, it.album, it.composer).any { value ->
                            value.contains(query, ignoreCase = true)
                        }
                    }
                }
                searchResults.clear(); searchResults.addAll(found)
            }
        } else scope.launch {
            try { val found = client().search(query); searchResults.clear(); searchResults.addAll(found) }
            catch (error: Exception) { message = "Search: ${error.message}" }
        }
    }

    fun add(item: Track, next: Boolean = false) {
        if (mode == "mpd" && item.directory) {
            addMpdFolder(item.uri, next)
            return
        }
        if (mode == "local") scope.launch {
            val songs = withContext(Dispatchers.IO) {
                if (item.directory) walk(folderRefs[item.uri]).map(::localTrack)
                else listOf(item)
            }
            val position = if (next && localIndex >= 0) localIndex + 1 else localQueue.size
            localQueue.addAll(position.coerceAtMost(localQueue.size), songs)
            if ((media?.mediaItemCount ?: 0) > 0) media?.addMediaItems(position, songs.map(::mediaItem))
            saveLocalQueue()
            message = "Added ${songs.size} track(s)"
            if (autoFill && localQueue.size < target()) fillTo(target())
        } else scope.launch {
            try {
                val mpd = client()
                val position = if (next && mpdStatus.position >= 0) " ${mpdStatus.position + 1}" else ""
                mpd.request("addid ${MpdClient.quote(item.uri)}$position")
                message = "Added ${item.title}"
                refreshMpd()
            } catch (error: Exception) { message = "Queue: ${error.message}" }
        }
    }

    fun addMpdFolder(path: String, next: Boolean, play: Boolean = false) {
        if (mode != "mpd" || path.isBlank() || addingMpdFolder) return
        val mpd = client()
        val endpoint = host.trim() to port
        addingMpdFolder = true
        scope.launch {
            var writing = false
            try {
                val files = mpd.request("listall ${MpdClient.quote(path)}")
                    .filter { it.startsWith("file: ") }.map { it.removePrefix("file: ") }
                if (files.isEmpty()) { message = "No tracks in this folder"; return@launch }
                val position = if (next || play) mpd.status().position.takeIf { it >= 0 }?.plus(1) else null
                var firstId: Long? = null
                for ((batch, tracks) in files.chunked(64).withIndex()) {
                    if (mode != "mpd" || endpoint != (host.trim() to port)) return@launch
                    writing = true
                    val commands = tracks.mapIndexed { index, file ->
                        val destination = position?.let { " ${it + batch * 64 + index}" }.orEmpty()
                        "addid ${MpdClient.quote(file)}$destination"
                    }
                    val result = mpd.request((listOf("command_list_ok_begin") + commands + "command_list_end").joinToString("\n"))
                    if (batch == 0) firstId = MpdClient.fields(result.takeWhile { it != "list_OK" })["id"]?.toLongOrNull()
                }
                if (mode != "mpd" || endpoint != (host.trim() to port)) return@launch
                if (play) {
                    stopStream()
                    mpd.request("playid ${firstId ?: error("No queue ID returned")}")
                }
                message = "Added ${files.size} tracks"
                refreshMpd()
            } catch (error: Exception) {
                if (mode == "mpd" && endpoint == (host.trim() to port)) {
                    if (writing) refreshMpd()
                    message = (if (writing) "Folder may be partly queued: " else "Queue: ") + error.message
                }
            } finally { addingMpdFolder = false }
        }
    }

    private var addingMpdFolder = false

    suspend fun audioOutputs(command: String? = null): List<MpdOutput> {
        check(mode == "mpd")
        val mpd = client()
        if (command != null) mpd.request(command)
        return mpd.outputs()
    }

    fun play(index: Int) {
        if (mode == "local") playLocal(index)
        else mpdCommand("playid ${mpdQueue.getOrNull(index)?.id ?: return}", restartStream = true)
    }

    private fun playLocal(index: Int) {
        val player = media ?: run { message = "Audio service is starting"; return }
        if (index !in localQueue.indices) return
        localIndex = index
        val items = localQueue.map(::mediaItem)
        player.setMediaItems(items, index, 0)
        player.prepare(); player.play(); saveLocalQueue()
    }

    private fun mediaItem(track: Track): MediaItem = MediaItem.Builder().setUri(track.uri)
        .setMediaId("local:${track.uri}")
        .setMediaMetadata(MediaMetadata.Builder().setTitle(track.title)
            .setArtist(track.artist).setAlbumTitle(track.album).build()).build()

    fun playPause() {
        if (mode == "mpd") mpdCommand(if (mpdStatus.state == "play") "pause 1" else if (mpdStatus.state == "pause") "pause 0" else "play")
        else {
            val player = media ?: return
            if (player.mediaItemCount == 0) playLocal(if (localIndex in localQueue.indices) localIndex else 0)
            else if (player.isPlaying) player.pause() else player.play()
        }
    }

    fun next() { if (mode == "mpd") mpdCommand("next", true) else media?.seekToNextMediaItem() }
    fun previous() { if (mode == "mpd") mpdCommand("previous", true) else media?.seekToPreviousMediaItem() }
    fun stop() { if (mode == "mpd") mpdCommand("stop") else media?.stop() }
    fun seek(seconds: Long) {
        if (mode == "mpd") mpdCommand("seekcur $seconds", true)
        else media?.seekTo(seconds * 1000)
    }

    fun setFlag(name: String, enabled: Boolean) {
        if (mode == "mpd") mpdCommand("$name ${if (enabled) 1 else 0}")
        else {
            when (name) {
                "random" -> { random = enabled; media?.shuffleModeEnabled = enabled }
                "repeat" -> { repeat = enabled; media?.repeatMode = if (enabled) Player.REPEAT_MODE_ALL else Player.REPEAT_MODE_OFF }
                "consume" -> consume = enabled
            }
            prefs.edit().putBoolean(name, enabled).apply()
        }
    }

    fun move(from: Int, to: Int) {
        if (from !in queue.indices || to !in queue.indices || from == to) return
        if (mode == "mpd") mpdCommand("moveid ${mpdQueue[from].id} $to")
        else {
            val track = localQueue.removeAt(from)
            localQueue.add(to, track)
            if ((media?.mediaItemCount ?: 0) == localQueue.size) media?.moveMediaItem(from, to)
            if (localIndex == from) localIndex = to
            else if (from < localIndex && to >= localIndex) localIndex--
            else if (from > localIndex && to <= localIndex) localIndex++
            saveLocalQueue()
        }
    }

    fun remove(index: Int) {
        if (index !in queue.indices) return
        if (mode == "mpd") mpdCommand("deleteid ${mpdQueue[index].id}")
        else {
            localQueue.removeAt(index)
            if ((media?.mediaItemCount ?: 0) > index) media?.removeMediaItem(index)
            if (index < localIndex) localIndex-- else if (index == localIndex) localIndex = -1
            saveLocalQueue()
        }
    }

    fun clearQueue() {
        autoFill = false
        saveSettings()
        if (mode == "mpd") mpdCommand("clear")
        else { media?.stop(); localQueue.clear(); localIndex = -1; saveLocalQueue() }
    }

    private fun fillLocalQueueIfNeeded() {
        if (mode == "local" && autoFill && folderUri.isNotBlank() && localQueue.size < target()) {
            fillTo(target(), autoStart = false)
        }
    }

    fun fillTo(count: Int, autoStart: Boolean = true) {
        if (filling) return
        filling = true
        scope.launch {
            try {
                if (mode == "mpd") {
                    val mpd = client()
                    val paths = mpd.allFiles()
                    val needed = (count - mpdQueue.size).coerceAtLeast(0)
                    if (paths.isNotEmpty()) repeat(needed) { mpd.request("addid ${MpdClient.quote(paths.random())}") }
                    if (mpdQueue.isEmpty() && needed > 0 && mpdStatus.state == "stop") mpd.request("play")
                    refreshMpd()
                } else {
                    val folder = folderUri
                    if (folder.isBlank()) return@launch
                    val root = DocumentFile.fromTreeUri(context, Uri.parse(folder))
                    val files = withContext(Dispatchers.IO) { walk(root) }
                    if (mode != "local" || folderUri != folder) return@launch
                    val needed = (count - localQueue.size).coerceAtLeast(0)
                    val tracks = withContext(Dispatchers.IO) {
                        if (files.isEmpty()) emptyList() else List(needed) { localTrack(files.random()) }
                    }
                    if (mode != "local" || folderUri != folder) return@launch
                    val wasEmpty = localQueue.isEmpty()
                    for (track in tracks.take((count - localQueue.size).coerceAtLeast(0))) {
                        localQueue.add(track)
                        if ((media?.mediaItemCount ?: 0) > 0) media?.addMediaItem(mediaItem(track))
                    }
                    saveLocalQueue()
                    if (autoStart && wasEmpty && localQueue.isNotEmpty()) playLocal(0)
                }
                message = "Queue filled to ${queue.size} tracks"
            } catch (error: Exception) { message = "Fill queue: ${error.message}" }
            finally { filling = false }
        }
    }

    private fun mpdCommand(command: String, restartStream: Boolean = false) {
        if (restartStream) stopStream()
        scope.launch {
            try { client().request(command); refreshMpd() }
            catch (error: Exception) { message = "MPD: ${error.message}" }
        }
    }

    fun refreshMpd() {
        if (mode != "mpd") return
        val endpoint = host.trim() to port
        scope.launch {
            try {
                val mpd = client()
                val status = mpd.status()
                val songs = mpd.queue()
                if (mode != "mpd" || endpoint != (host.trim() to port)) return@launch
                mpdStatus = status
                mpdQueue.clear(); mpdQueue.addAll(songs)
                random = status.random; repeat = status.repeat; consume = status.consume
                probeStream()
                syncStream()
                if (autoFill && songs.size < target() && !filling) fillTo(target())
            } catch (error: Exception) {
                if (mode == "mpd" && endpoint == (host.trim() to port)) {
                    stopStream()
                    message = "MPD: ${error.message}"
                }
            }
        }
    }

    private fun syncStream() {
        val player = media ?: return
        if (mode != "mpd" || !streamEnabled || !streamReachable || mpdStatus.state != "play") { stopStream(); return }
        val address = streamUrl.trim()
        val uri = runCatching { Uri.parse(address) }.getOrNull()
        if (uri == null || uri.scheme !in listOf("http", "https") || uri.host.isNullOrBlank()) {
            stopStream(); message = "Enter a valid MPD stream URL in Settings"; return
        }
        if (streamAddress != address || streamSongId != mpdStatus.songId ||
            player.playbackState == Player.STATE_ENDED || player.playbackState == Player.STATE_IDLE) {
            val title = current?.title ?: "MPD stream"
            val item = MediaItem.Builder().setUri(uri).setMediaId("stream:$address")
                .setMediaMetadata(MediaMetadata.Builder().setTitle(title).setArtist(current?.artist).build()).build()
            player.setMediaItem(item); player.prepare(); player.play()
            streamAddress = address
            streamSongId = mpdStatus.songId
        } else if (!player.isPlaying) player.play()
    }

    private fun stopStream() {
        if (streamAddress.isNotEmpty()) {
            media?.stop(); media?.clearMediaItems(); streamAddress = ""; streamSongId = -1
        }
    }

    private fun isAudio(file: DocumentFile): Boolean = !file.isDirectory && (
        file.type?.startsWith("audio/") == true ||
            (file.name ?: "").substringAfterLast('.', "").lowercase() in setOf("mp3", "flac", "ogg", "opus", "m4a", "aac", "wav")
        )

    private fun walk(root: DocumentFile?): List<DocumentFile> {
        if (root == null) return emptyList()
        val result = mutableListOf<DocumentFile>()
        val stack = ArrayDeque<DocumentFile>()
        stack.add(root)
        while (stack.isNotEmpty()) {
            val current = stack.removeLast()
            for (file in current.listFiles()) {
                if (file.isDirectory) stack.add(file) else if (isAudio(file)) result += file
            }
        }
        return result
    }

    private fun localTrack(file: DocumentFile): Track {
        val fallback = file.name?.substringBeforeLast('.') ?: "Track"
        val retriever = MediaMetadataRetriever()
        return try {
            retriever.setDataSource(context, file.uri)
            Track(
                uri = file.uri.toString(),
                title = retriever.extractMetadata(MediaMetadataRetriever.METADATA_KEY_TITLE) ?: fallback,
                artist = retriever.extractMetadata(MediaMetadataRetriever.METADATA_KEY_ARTIST) ?: "",
                album = retriever.extractMetadata(MediaMetadataRetriever.METADATA_KEY_ALBUM) ?: "",
                composer = retriever.extractMetadata(MediaMetadataRetriever.METADATA_KEY_COMPOSER) ?: "",
                duration = (retriever.extractMetadata(MediaMetadataRetriever.METADATA_KEY_DURATION)?.toLongOrNull() ?: 0) / 1000
            )
        } catch (_: Exception) { Track(file.uri.toString(), fallback) }
        finally { retriever.release() }
    }

    private fun restoreQueue() {
        val array = runCatching { JSONArray(prefs.getString("localQueue", "[]")) }.getOrDefault(JSONArray())
        for (index in 0 until array.length()) {
            val item = array.optJSONObject(index) ?: continue
            localQueue += Track(item.optString("uri"), item.optString("title"), item.optString("artist"),
                item.optString("album"), item.optString("composer"), item.optLong("duration"))
        }
    }

    private fun saveLocalQueue() {
        val array = JSONArray()
        for (track in localQueue) array.put(JSONObject().put("uri", track.uri).put("title", track.title)
            .put("artist", track.artist).put("album", track.album).put("composer", track.composer)
            .put("duration", track.duration))
        prefs.edit().putString("localQueue", array.toString()).putInt("localIndex", localIndex).apply()
    }
}
