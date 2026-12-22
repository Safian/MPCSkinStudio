// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later

package org.synthyboy.synthyboy_skin_studio

import android.content.Intent
import android.net.Uri
import android.os.Bundle
import android.provider.OpenableColumns
import io.flutter.embedding.android.FlutterActivity
import io.flutter.embedding.engine.FlutterEngine
import io.flutter.plugin.common.MethodChannel
import java.io.File
import java.util.ArrayDeque
import java.util.UUID
import java.util.concurrent.Executors

// Studio project sharing
class MainActivity : FlutterActivity() {
    private val work = Executors.newSingleThreadExecutor()
    private val pending = ArrayDeque<Map<String, String>>()
    private val files = mutableMapOf<String, File>()
    private var channel: MethodChannel? = null
    private var staging = 0

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        if (savedInstanceState == null) accept(intent)
    }

    override fun onNewIntent(intent: Intent) {
        super.onNewIntent(intent)
        setIntent(intent)
        accept(intent)
    }

    override fun configureFlutterEngine(flutterEngine: FlutterEngine) {
        super.configureFlutterEngine(flutterEngine)
        channel = MethodChannel(flutterEngine.dartExecutor.binaryMessenger,
            "org.synthyboy.skin_studio/project_share").also {
            it.setMethodCallHandler { call, result ->
                when (call.method) {
                    "take" -> result.success(pending.pollFirst())
                    "release" -> {
                        val folder = files.remove(call.arguments as? String)
                        if (folder != null) work.execute { folder.deleteRecursively() }
                        result.success(null)
                    }
                    else -> result.notImplemented()
                }
            }
        }
    }

    @Suppress("DEPRECATION")
    private fun accept(intent: Intent?) {
        if (intent == null || staging + files.size + pending.size >= 4) return
        val uri: Uri = when (intent.action) {
            Intent.ACTION_SEND -> intent.getParcelableExtra<Uri>(Intent.EXTRA_STREAM)
            Intent.ACTION_VIEW -> intent.data
            else -> null
        } ?: return
        if (uri.scheme != "content") return
        staging++
        work.execute {
            val id = UUID.randomUUID().toString()
            val folder = File(cacheDir, "studio-shared-projects/" + id)
            val item = try {
                val name = contentResolver.query(uri, arrayOf(OpenableColumns.DISPLAY_NAME),
                    null, null, null)?.use { cursor ->
                    if (cursor.moveToFirst()) cursor.getString(0) else null
                } ?: throw IllegalArgumentException()
                if (!name.matches(Regex("^[^/\\\\]+\\.zip$", RegexOption.IGNORE_CASE))) {
                    throw IllegalArgumentException()
                }
                check(folder.mkdirs())
                val target = File(folder, "archive")
                contentResolver.openInputStream(uri)?.use { input ->
                    target.outputStream().use { output ->
                        val buffer = ByteArray(65536)
                        var total = 0L
                        while (true) {
                            val count = input.read(buffer)
                            if (count < 0) break
                            total += count
                            check(total <= 256L * 1024 * 1024)
                            output.write(buffer, 0, count)
                        }
                        check(total > 0)
                    }
                } ?: throw IllegalArgumentException()
                mapOf("id" to id, "name" to name, "path" to target.absolutePath)
            } catch (_: Exception) {
                folder.deleteRecursively()
                mapOf("error" to "Could not read the shared archive. Choose a ZIP up to 256 MB.")
            }
            runOnUiThread {
                staging--
                if (item.containsKey("path")) files[id] = folder
                pending.addLast(item)
                channel?.invokeMethod("available", null)
            }
        }
    }
}
