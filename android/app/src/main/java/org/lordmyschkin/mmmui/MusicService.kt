package org.lordmyschkin.mmmui

import android.content.Intent
import android.view.KeyEvent
import androidx.media3.common.AudioAttributes
import androidx.media3.common.C
import androidx.media3.exoplayer.ExoPlayer
import androidx.media3.session.MediaSession
import androidx.media3.session.MediaSessionService
import androidx.media3.common.util.UnstableApi
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.launch

object MpdRuntime {
    @Volatile var mode = "local"
    @Volatile var host = "127.0.0.1"
    @Volatile var port = 6600
    @Volatile var password = ""
}

class MusicService : MediaSessionService() {
    private var session: MediaSession? = null

    override fun onCreate() {
        super.onCreate()
        val prefs = getSharedPreferences("mmm-ui", MODE_PRIVATE)
        MpdRuntime.mode = prefs.getString("mode", "local") ?: "local"
        MpdRuntime.host = prefs.getString("host", "127.0.0.1") ?: "127.0.0.1"
        MpdRuntime.port = prefs.getInt("port", 6600)
        val player = ExoPlayer.Builder(this)
            .setAudioAttributes(
                AudioAttributes.Builder()
                    .setUsage(C.USAGE_MEDIA)
                    .setContentType(C.AUDIO_CONTENT_TYPE_MUSIC)
                    .build(),
                true
            )
            .build()
        session = MediaSession.Builder(this, player).setCallback(object : MediaSession.Callback {
            @UnstableApi
            override fun onMediaButtonEvent(
                session: MediaSession,
                controllerInfo: MediaSession.ControllerInfo,
                intent: Intent
            ): Boolean {
                if (MpdRuntime.mode != "mpd") return false
                val event = intent.getParcelableExtra<KeyEvent>(Intent.EXTRA_KEY_EVENT) ?: return false
                if (event.action != KeyEvent.ACTION_DOWN) return true
                CoroutineScope(Dispatchers.IO).launch {
                    runCatching {
                        val mpd = MpdClient(MpdRuntime.host, MpdRuntime.port, MpdRuntime.password)
                        val command = when (event.keyCode) {
                            KeyEvent.KEYCODE_MEDIA_PLAY_PAUSE -> when (mpd.status().state) {
                                "play" -> "pause 1"; "pause" -> "pause 0"; else -> "play"
                            }
                            KeyEvent.KEYCODE_MEDIA_PLAY -> "play"
                            KeyEvent.KEYCODE_MEDIA_PAUSE -> "pause 1"
                            KeyEvent.KEYCODE_MEDIA_NEXT -> "next"
                            KeyEvent.KEYCODE_MEDIA_PREVIOUS -> "previous"
                            KeyEvent.KEYCODE_MEDIA_STOP -> "stop"
                            else -> return@launch
                        }
                        mpd.request(command)
                    }
                }
                return true
            }
        }).build()
    }

    override fun onGetSession(controllerInfo: MediaSession.ControllerInfo): MediaSession? = session

    override fun onDestroy() {
        session?.run {
            player.release()
            release()
        }
        session = null
        super.onDestroy()
    }
}
