package org.lordmyschkin.mmmui

import androidx.compose.material3.AlertDialog
import androidx.compose.material3.Slider
import androidx.compose.material3.TextButton
import androidx.compose.runtime.rememberCoroutineScope
import androidx.compose.ui.platform.LocalContext
import kotlinx.coroutines.launch

import android.Manifest
import android.content.pm.PackageManager
import android.os.Build
import android.os.Bundle
import androidx.activity.ComponentActivity
import androidx.activity.compose.setContent
import androidx.activity.compose.rememberLauncherForActivityResult
import androidx.activity.result.contract.ActivityResultContracts
import androidx.compose.foundation.background
import androidx.compose.foundation.clickable
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.navigationBarsPadding
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.statusBarsPadding
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.lazy.LazyColumn
import androidx.compose.foundation.lazy.itemsIndexed
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.filled.Add
import androidx.compose.material.icons.filled.ArrowBack
import androidx.compose.material.icons.filled.ArrowDownward
import androidx.compose.material.icons.filled.ArrowUpward
import androidx.compose.material.icons.filled.Delete
import androidx.compose.material.icons.filled.Folder
import androidx.compose.material.icons.filled.MoreVert
import androidx.compose.material.icons.filled.MusicNote
import androidx.compose.material.icons.filled.Pause
import androidx.compose.material.icons.filled.PlayArrow
import androidx.compose.material.icons.filled.Search
import androidx.compose.material.icons.filled.Settings
import androidx.compose.material.icons.filled.SkipNext
import androidx.compose.material.icons.filled.SkipPrevious
import androidx.compose.material.icons.filled.Stop
import androidx.compose.material3.Button
import androidx.compose.material3.ButtonDefaults
import androidx.compose.material3.Card
import androidx.compose.material3.CardDefaults
import androidx.compose.material3.Checkbox
import androidx.compose.material3.DropdownMenu
import androidx.compose.material3.DropdownMenuItem
import androidx.compose.material3.HorizontalDivider
import androidx.compose.material3.Icon
import androidx.compose.material3.IconButton
import androidx.compose.material3.LinearProgressIndicator
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.OutlinedButton
import androidx.compose.material3.OutlinedTextField
import androidx.compose.material3.Surface
import androidx.compose.material3.Text
import androidx.compose.material3.darkColorScheme
import androidx.compose.runtime.Composable
import androidx.compose.runtime.DisposableEffect
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.text.input.PasswordVisualTransformation
import androidx.compose.ui.unit.dp
import kotlinx.coroutines.delay

private val accent = Color(0xFFB8F36B)
private val muted = Color(0xFF9AABB9)
private val panel = Color(0xFF213246)
private val background = Color(0xFF10151D)

class MainActivity : ComponentActivity() {
    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        setContent {
            val state = remember { PlayerState(applicationContext) }
            DisposableEffect(state) { onDispose { state.close() } }
            val folderPicker = rememberLauncherForActivityResult(ActivityResultContracts.OpenDocumentTree()) {
                if (it != null) state.chooseFolder(it)
            }
            val notificationPermission = rememberLauncherForActivityResult(ActivityResultContracts.RequestPermission()) { }
            LaunchedEffect(Unit) {
                if (Build.VERSION.SDK_INT >= 33 &&
                    checkSelfPermission(Manifest.permission.POST_NOTIFICATIONS) != PackageManager.PERMISSION_GRANTED
                ) notificationPermission.launch(Manifest.permission.POST_NOTIFICATIONS)
            }
            MaterialTheme(colorScheme = darkColorScheme(
                primary = accent, onPrimary = Color(0xFF172316),
                background = background, surface = Color(0xFF1A222E),
                onBackground = Color(0xFFEEF2F5), onSurface = Color(0xFFEEF2F5)
            )) {
                Surface(modifier = Modifier.fillMaxSize(), color = background) {
                    AppScreen(state) { folderPicker.launch(null) }
                }
            }
        }
    }
}

@Composable
private fun AppScreen(state: PlayerState, pickFolder: () -> Unit) {
    var page by remember { mutableStateOf("Queue") }
    var modeMenu by remember { mutableStateOf(false) }
    var showChange by remember { mutableStateOf(false) }
    var lastSong by remember { mutableStateOf("") }
    val song = state.current
    val songKey = if (state.mode == "local") song?.uri.orEmpty() else "${state.mpdStatus.songId}"
    LaunchedEffect(songKey, state.showTitleChange, state.titleDuration) {
        if (songKey.isNotEmpty() && songKey != "-1" && lastSong.isNotEmpty() && songKey != lastSong && state.showTitleChange) {
            showChange = true
            delay((state.titleDuration.toLongOrNull()?.coerceIn(1, 30) ?: 3) * 1000)
            showChange = false
        }
        lastSong = songKey
    }
    Column(Modifier.fillMaxSize().statusBarsPadding().navigationBarsPadding().padding(12.dp),
        verticalArrangement = Arrangement.spacedBy(9.dp)) {
        Row(verticalAlignment = Alignment.CenterVertically, modifier = Modifier.fillMaxWidth()) {
            Text("▶  MMM-UI", color = accent, style = MaterialTheme.typography.titleLarge,
                fontWeight = FontWeight.Bold, modifier = Modifier.weight(1f))
            Box {
                OutlinedButton(onClick = { modeMenu = true }) {
                    Text(if (state.mode == "local") "Local Files ▾" else "MPD Client ▾")
                }
                DropdownMenu(expanded = modeMenu, onDismissRequest = { modeMenu = false }) {
                    DropdownMenuItem(text = { Text("Local Files") }, onClick = { modeMenu = false; state.switchMode("local") })
                    DropdownMenuItem(text = { Text("MPD Client") }, onClick = { modeMenu = false; state.switchMode("mpd") })
                    for (endpoint in state.recentServers.take(5)) {
                        DropdownMenuItem(text = { Text("MPD · $endpoint") },
                            onClick = { modeMenu = false; state.useServer(endpoint) })
                    }
                }
            }
        }
        Card(colors = CardDefaults.cardColors(containerColor = panel), shape = RoundedCornerShape(12.dp)) {
            Column(Modifier.fillMaxWidth().padding(12.dp), verticalArrangement = Arrangement.spacedBy(4.dp)) {
                Text("●  NOW PLAYING", color = accent, style = MaterialTheme.typography.labelMedium)
                Text(song?.title ?: "No track selected", fontWeight = FontWeight.Bold,
                    style = MaterialTheme.typography.titleMedium, maxLines = 2, overflow = TextOverflow.Ellipsis)
                if (!song?.artist.isNullOrBlank() || !song?.album.isNullOrBlank()) {
                    Text(listOfNotNull(song?.artist?.takeIf { it.isNotBlank() }, song?.album?.takeIf { it.isNotBlank() })
                        .joinToString(" · "), color = muted, maxLines = 1)
                }
                if (!song?.composer.isNullOrBlank()) Text("Composed by ${song?.composer}", color = accent)
                if (state.showPath && song != null) Text(song.uri, color = muted,
                    style = MaterialTheme.typography.bodySmall, maxLines = 1, overflow = TextOverflow.Ellipsis)
                Spacer(Modifier.height(2.dp))
                Row(verticalAlignment = Alignment.CenterVertically, modifier = Modifier.fillMaxWidth(),
                    horizontalArrangement = Arrangement.Center) {
                    IconButton(onClick = state::previous) { Icon(Icons.Filled.SkipPrevious, "Previous") }
                    IconButton(onClick = state::stop) { Icon(Icons.Filled.Stop, "Stop") }
                    IconButton(onClick = state::playPause, modifier = Modifier.background(accent, RoundedCornerShape(22.dp))) {
                        Icon(if (state.playing) Icons.Filled.Pause else Icons.Filled.PlayArrow,
                            if (state.playing) "Pause" else "Play", tint = Color(0xFF172316))
                    }
                    IconButton(onClick = state::next) { Icon(Icons.Filled.SkipNext, "Next") }
                    if (state.mode == "mpd") IconButton(onClick = state::toggleStream,
                        enabled = state.streamReachable) {
                        Icon(Icons.Filled.MusicNote, if (state.streamEnabled) "Stop local stream" else "Play stream on this device",
                            tint = if (!state.streamReachable) muted.copy(alpha = 0.4f)
                                else if (state.streamEnabled) accent else muted)
                    }
                }
                val duration = if (state.mode == "mpd") state.mpdStatus.duration else song?.duration ?: 0
                val elapsed = if (state.mode == "mpd") state.mpdStatus.elapsed else state.localElapsed
                LinearProgressIndicator(progress = { if (duration > 0) (elapsed.toFloat() / duration).coerceIn(0f, 1f) else 0f },
                    modifier = Modifier.fillMaxWidth().height(4.dp), color = accent, trackColor = Color(0xFF48576A))
                Text("${clock(elapsed)} / ${clock(duration)}", color = muted, style = MaterialTheme.typography.labelSmall)
            }
        }
        if (showChange && song != null) {
            Text("Now playing: ${song.title}", color = accent, modifier = Modifier.fillMaxWidth()
                .background(Color(0xFF263B31), RoundedCornerShape(8.dp)).padding(8.dp))
        }
        Row(Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.spacedBy(4.dp)) {
            for (item in listOf("Queue", "Library", "Search", "Settings")) {
                val icon = when (item) {
                    "Library" -> Icons.Filled.Folder
                    "Search" -> Icons.Filled.Search
                    "Settings" -> Icons.Filled.Settings
                    else -> Icons.Filled.MoreVert
                }
                Column(Modifier.weight(1f).background(
                    if (page == item) Color(0xFF263B31) else Color(0xFF1A222E),
                    RoundedCornerShape(10.dp)).clickable { page = item }.padding(vertical = 7.dp),
                    horizontalAlignment = Alignment.CenterHorizontally) {
                    Icon(icon, null, Modifier.size(20.dp), tint = if (page == item) accent else muted)
                    Text(item, color = if (page == item) accent else muted,
                        style = MaterialTheme.typography.labelSmall, maxLines = 1)
                }
            }
        }
        when (page) {
            "Queue" -> QueuePage(state, Modifier.weight(1f))
            "Library" -> LibraryPage(state, Modifier.weight(1f), pickFolder)
            "Search" -> SearchPage(state, Modifier.weight(1f))
            else -> SettingsPage(state, Modifier.weight(1f), pickFolder)
        }
        Row(verticalAlignment = Alignment.CenterVertically) {
            Text(state.message, color = muted, style = MaterialTheme.typography.labelSmall,
                modifier = Modifier.weight(1f), maxLines = 1, overflow = TextOverflow.Ellipsis)
            AboutButton()
            if (state.mode == "mpd") OutputsButton(state)
        }
    }
}

@Composable
private fun AboutButton() {
    var open by remember { mutableStateOf(false) }
    val context = LocalContext.current
    val version = remember(context) { context.packageManager.getPackageInfo(context.packageName, 0).versionName }
    TextButton(onClick = { open = true }) { Text("About") }
    if (open) AlertDialog(onDismissRequest = { open = false },
        title = { Text("MMM-UI $version") },
        text = { Text("Native Android player for local folders, MPD and OwnTone. Control server outputs, queue whole folders, and keep the queue topped up with infinite shuffle.") },
        confirmButton = { TextButton(onClick = { open = false }) { Text("Close") } })
}

@Composable
private fun OutputsButton(state: PlayerState) {
    var open by remember { mutableStateOf(false) }
    TextButton(onClick = { open = true }) { Text("Audio Outputs") }
    if (open) OutputsDialog(state) { open = false }
}

@Composable
private fun OutputsDialog(state: PlayerState, close: () -> Unit) {
    val scope = rememberCoroutineScope()
    var rows by remember { mutableStateOf<List<MpdOutput>>(emptyList()) }
    var busy by remember { mutableStateOf(true) }
    var error by remember { mutableStateOf<String?>(null) }
    suspend fun load(command: String? = null) {
        busy = true
        error = null
        try { rows = state.audioOutputs(command) }
        catch (cancelled: kotlinx.coroutines.CancellationException) { throw cancelled }
        catch (failure: Exception) { error = failure.localizedMessage }
        finally { busy = false }
    }
    LaunchedEffect(Unit) { load() }
    AlertDialog(onDismissRequest = close, title = { Text("Audio Outputs") }, text = {
        Column {
            if (busy) Text("Loading outputs…")
            error?.let { Text(it) }
            if (!busy && error == null && rows.isEmpty()) Text("No audio outputs reported.")
            LazyColumn {
                itemsIndexed(rows, key = { _, output -> output.id }) { _, output ->
                    Row(verticalAlignment = Alignment.CenterVertically) {
                        Checkbox(checked = output.enabled, enabled = !busy, onCheckedChange = { enabled ->
                            scope.launch { load("${if (enabled) "enableoutput" else "disableoutput"} ${output.id}") }
                        })
                        Text(output.name)
                    }
                    output.volumeCommand?.let { command ->
                        var draft by remember(output.volume, busy) { mutableStateOf(output.volume?.toFloat()) }
                        Row(verticalAlignment = Alignment.CenterVertically) {
                            Slider(value = draft ?: 50f, enabled = !busy, onValueChange = { draft = it },
                                valueRange = 0f..100f, modifier = Modifier.weight(1f),
                                onValueChangeFinished = {
                                    draft?.toInt()?.takeIf { it != output.volume }?.let { value ->
                                        scope.launch { load("$command $value") }
                                    }
                                })
                            Text(draft?.toInt()?.let { "$it%" } ?: "—")
                        }
                    }
                }
            }
        }
    }, confirmButton = { TextButton(onClick = close) { Text("Close") } },
        dismissButton = { TextButton(enabled = !busy, onClick = { scope.launch { load() } }) { Text("Refresh") } })
}

private fun clock(seconds: Long): String = "${seconds.coerceAtLeast(0) / 60}:${(seconds.coerceAtLeast(0) % 60).toString().padStart(2, '0')}"

@Composable
private fun QueuePage(state: PlayerState, modifier: Modifier) {
    Column(modifier, verticalArrangement = Arrangement.spacedBy(5.dp)) {
        Row(verticalAlignment = Alignment.CenterVertically) {
            Text("Queue · ${state.queue.size} tracks", modifier = Modifier.weight(1f), fontWeight = FontWeight.Bold)
            OutlinedButton(onClick = { state.fillTo(200) }) { Text("Fill 200") }
            IconButton(onClick = state::clearQueue) { Icon(Icons.Filled.Delete, "Clear queue") }
        }
        LazyColumn(verticalArrangement = Arrangement.spacedBy(4.dp)) {
            itemsIndexed(state.queue, key = { index, track -> "${track.uri}-$index" }) { index, track ->
                val selected = if (state.mode == "local") index == state.localIndex else track.id == state.mpdStatus.songId
                Card(colors = CardDefaults.cardColors(containerColor = if (selected) Color(0xFF314B3D) else Color(0xFF1A222E))) {
                    Row(Modifier.fillMaxWidth().clickable { state.play(index) }.padding(start = 9.dp),
                        verticalAlignment = Alignment.CenterVertically) {
                        Text("${index + 1}", color = muted, modifier = Modifier.width(28.dp))
                        Column(Modifier.weight(1f)) {
                            Text(track.title, maxLines = 1, overflow = TextOverflow.Ellipsis)
                            if (track.artist.isNotBlank()) Text(track.artist, color = muted,
                                style = MaterialTheme.typography.bodySmall, maxLines = 1)
                        }
                        IconButton(onClick = { state.move(index, index - 1) }, enabled = index > 0) {
                            Icon(Icons.Filled.ArrowUpward, "Move up", Modifier.size(19.dp))
                        }
                        IconButton(onClick = { state.move(index, index + 1) }, enabled = index < state.queue.lastIndex) {
                            Icon(Icons.Filled.ArrowDownward, "Move down", Modifier.size(19.dp))
                        }
                        IconButton(onClick = { state.remove(index) }) { Icon(Icons.Filled.Delete, "Remove", Modifier.size(19.dp)) }
                    }
                }
            }
        }
    }
}

@Composable
private fun LibraryPage(state: PlayerState, modifier: Modifier, pickFolder: () -> Unit) {
    Column(modifier, verticalArrangement = Arrangement.spacedBy(7.dp)) {
        Row(verticalAlignment = Alignment.CenterVertically) {
            IconButton(onClick = state::back) { Icon(Icons.Filled.ArrowBack, "Back") }
            Text("Library", modifier = Modifier.weight(1f), fontWeight = FontWeight.Bold)
            if (state.mode == "local") OutlinedButton(onClick = pickFolder) { Text("Folder…") }
        }
        if (state.mode == "local" && state.folderUri.isBlank()) {
            Text("Choose a music folder to browse and play files.", color = muted)
            Button(onClick = pickFolder) { Text("Choose folder") }
        } else LazyColumn(verticalArrangement = Arrangement.spacedBy(4.dp)) {
            itemsIndexed(state.library, key = { index, item -> "${item.uri}-$index" }) { _, item ->
                Card(colors = CardDefaults.cardColors(containerColor = Color(0xFF1A222E))) {
                    Row(Modifier.fillMaxWidth().clickable {
                        if (item.directory) state.browse(item.uri) else state.add(item, true)
                    }.padding(start = 9.dp), verticalAlignment = Alignment.CenterVertically) {
                        if (item.directory) Icon(Icons.Filled.Folder, null, tint = accent, modifier = Modifier.size(23.dp))
                        Column(Modifier.weight(1f).padding(7.dp)) {
                            Text(item.title, maxLines = 1, overflow = TextOverflow.Ellipsis)
                            if (item.artist.isNotBlank()) Text(item.artist, color = muted, style = MaterialTheme.typography.bodySmall)
                        }
                        if (item.directory && state.mode == "mpd") {
                            var actions by remember { mutableStateOf(false) }
                            Box {
                                IconButton(onClick = { actions = true }) { Icon(Icons.Filled.MoreVert, "Queue folder") }
                                DropdownMenu(expanded = actions, onDismissRequest = { actions = false }) {
                                    DropdownMenuItem(text = { Text("Play Now") }, onClick = {
                                        actions = false; state.addMpdFolder(item.uri, next = true, play = true)
                                    })
                                    DropdownMenuItem(text = { Text("Queue Next") }, onClick = {
                                        actions = false; state.addMpdFolder(item.uri, next = true)
                                    })
                                    DropdownMenuItem(text = { Text("Add to End") }, onClick = {
                                        actions = false; state.addMpdFolder(item.uri, next = false)
                                    })
                                }
                            }
                        } else {
                            IconButton(onClick = { state.add(item, true) }) { Icon(Icons.Filled.PlayArrow, "Play next") }
                            IconButton(onClick = { state.add(item) }) { Icon(Icons.Filled.Add, "Add to queue") }
                        }
                    }
                }
            }
        }
    }
}

@Composable
private fun SearchPage(state: PlayerState, modifier: Modifier) {
    var query by remember { mutableStateOf("") }
    Column(modifier, verticalArrangement = Arrangement.spacedBy(7.dp)) {
        Row(verticalAlignment = Alignment.CenterVertically) {
            OutlinedTextField(query, { query = it }, label = { Text("Title, artist, album or composer") },
                modifier = Modifier.weight(1f), singleLine = true)
            IconButton(onClick = { state.search(query) }) { Icon(Icons.Filled.Search, "Search") }
        }
        LazyColumn(verticalArrangement = Arrangement.spacedBy(4.dp)) {
            itemsIndexed(state.searchResults, key = { index, item -> "${item.uri}-$index" }) { _, item ->
                Card(colors = CardDefaults.cardColors(containerColor = Color(0xFF1A222E))) {
                    Row(Modifier.fillMaxWidth().clickable { state.add(item, true) }.padding(start = 9.dp),
                        verticalAlignment = Alignment.CenterVertically) {
                        Column(Modifier.weight(1f).padding(7.dp)) {
                            Text(item.title, maxLines = 1)
                            Text(item.artist, color = muted, style = MaterialTheme.typography.bodySmall)
                        }
                        IconButton(onClick = { state.add(item, true) }) { Icon(Icons.Filled.PlayArrow, "Play next") }
                        IconButton(onClick = { state.add(item) }) { Icon(Icons.Filled.Add, "Add to queue") }
                    }
                }
            }
        }
    }
}

@Composable
private fun SettingsPage(state: PlayerState, modifier: Modifier, pickFolder: () -> Unit) {
    var password by remember { mutableStateOf("") }
    var serversMenu by remember { mutableStateOf(false) }
    LazyColumn(modifier, verticalArrangement = Arrangement.spacedBy(5.dp)) {
        item {
            Text("Settings", style = MaterialTheme.typography.titleMedium, fontWeight = FontWeight.Bold)
            if (state.mode == "local") {
                Text("Local music folder", color = muted)
                Text(state.folderUri.ifBlank { "No folder selected" }, style = MaterialTheme.typography.bodySmall)
                OutlinedButton(onClick = pickFolder) { Text("Choose folder…") }
            } else {
                Box {
                    OutlinedButton(onClick = { serversMenu = true }) { Text("Recent MPD servers ▾") }
                    DropdownMenu(expanded = serversMenu, onDismissRequest = { serversMenu = false }) {
                        for (endpoint in state.recentServers) DropdownMenuItem(text = { Text(endpoint) },
                            onClick = { serversMenu = false; state.useServer(endpoint) })
                    }
                }
                OutlinedTextField(state.host, { state.host = it }, label = { Text("MPD host") }, modifier = Modifier.fillMaxWidth())
                OutlinedTextField(state.port, { state.port = it }, label = { Text("MPD port") }, modifier = Modifier.fillMaxWidth())
                OutlinedTextField(password, { password = it; state.setPassword(it) }, label = { Text("Password for this session") },
                    modifier = Modifier.fillMaxWidth(), singleLine = true,
                    visualTransformation = PasswordVisualTransformation())
                OutlinedTextField(state.streamUrl, { state.streamUrl = it },
                    label = { Text("Stream URL for this MPD server") }, modifier = Modifier.fillMaxWidth())
                Text("Leave blank to check MPD :8000 and OwnTone :3689/stream.mp3. A custom HTTP or HTTPS URL is also supported.",
                    color = muted, style = MaterialTheme.typography.bodySmall)
            }
            HorizontalDivider(Modifier.padding(vertical = 8.dp))
            CheckRow("Fill queue with random library tracks", state.autoFill) { state.autoFill = it }
            OutlinedTextField(state.fillTarget, { state.fillTarget = it }, label = { Text("Keep at least (1–500)") },
                modifier = Modifier.fillMaxWidth())
            CheckRow("Random playback", state.random) { state.setFlag("random", it) }
            CheckRow("Repeat queue", state.repeat) { state.setFlag("repeat", it) }
            CheckRow("Consume played tracks", state.consume) { state.setFlag("consume", it) }
            HorizontalDivider(Modifier.padding(vertical = 8.dp))
            CheckRow("Show file path below composer", state.showPath) { state.showPath = it }
            CheckRow("Show title when track changes", state.showTitleChange) { state.showTitleChange = it }
            OutlinedTextField(state.titleDuration, { state.titleDuration = it },
                label = { Text("Title display duration (1–30 seconds)") }, modifier = Modifier.fillMaxWidth())
            Spacer(Modifier.height(10.dp))
            Button(onClick = state::saveSettings, modifier = Modifier.fillMaxWidth()) { Text("Save settings") }
        }
    }
}

@Composable
private fun CheckRow(label: String, checked: Boolean, onChange: (Boolean) -> Unit) {
    Row(verticalAlignment = Alignment.CenterVertically, modifier = Modifier.fillMaxWidth().clickable { onChange(!checked) }) {
        Checkbox(checked, onCheckedChange = onChange)
        Text(label)
    }
}
