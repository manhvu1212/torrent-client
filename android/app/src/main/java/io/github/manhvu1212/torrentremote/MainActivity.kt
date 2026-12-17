package io.github.manhvu1212.torrentremote

import android.annotation.SuppressLint
import android.app.Activity
import android.app.AlertDialog
import android.content.ActivityNotFoundException
import android.content.Intent
import android.graphics.Color
import android.net.Uri
import android.os.Bundle
import android.provider.OpenableColumns
import android.util.Base64
import android.view.Gravity
import android.view.KeyEvent
import android.view.View
import android.view.ViewGroup.LayoutParams.MATCH_PARENT
import android.view.ViewGroup.LayoutParams.WRAP_CONTENT
import android.view.WindowInsets
import android.view.WindowManager
import android.webkit.ValueCallback
import android.webkit.WebChromeClient
import android.webkit.WebResourceError
import android.webkit.WebResourceRequest
import android.webkit.WebView
import android.webkit.WebViewClient
import android.widget.Button
import android.widget.EditText
import android.widget.FrameLayout
import android.widget.LinearLayout
import android.widget.TextView
import android.widget.Toast
import org.json.JSONArray
import org.json.JSONObject

/**
 * Shows the user interface that torrent-core serves, and adds what a browser on a phone cannot do: it takes magnet links
 * and .torrent files from other apps and opens films in a media player. The page talks to it as to the desktop shell, see
 * ui/src/shell.ts.
 */
class MainActivity : Activity() {
    private val saved by lazy { getSharedPreferences("server", MODE_PRIVATE) }
    private var server: Server? = null
    private lateinit var frame: FrameLayout
    private var web: WebView? = null
    private var pageReady = false
    private val waiting = JSONArray() // torrents that the page has not received yet
    private var chooser: ValueCallback<Array<Uri>>? = null
    private var fullScreen: View? = null

    override fun onCreate(state: Bundle?) {
        super.onCreate(state)
        frame = FrameLayout(this)
        frame.setOnApplyWindowInsetsListener { v, insets ->
            if (android.os.Build.VERSION.SDK_INT >= 30) {
                val b = insets.getInsets(WindowInsets.Type.systemBars() or WindowInsets.Type.displayCutout() or WindowInsets.Type.ime())
                if (fullScreen == null) v.setPadding(b.left, b.top, b.right, b.bottom) else v.setPadding(0, 0, 0, 0)
                WindowInsets.CONSUMED
            } else {
                v.onApplyWindowInsets(insets)
            }
        }
        setContentView(frame)
        server = Server.parse(saved.getString("link", "")!!)
        take(intent)
        if (web == null) show()
    }

    override fun onNewIntent(intent: Intent) {
        super.onNewIntent(intent)
        take(intent)
        if (web == null && waiting.length() > 0) show() // the computer may answer by now
    }

    override fun onDestroy() {
        web?.destroy()
        super.onDestroy()
    }

    private fun show() = server?.let(::showPage) ?: showConnect()

    // ---- What other apps send ----

    private fun take(intent: Intent) {
        val data = intent.data
        when {
            data?.scheme == "tcremote" -> {
                val link = Server.parse(data.getQueryParameter("link").orEmpty())
                if (link == null) return toast(R.string.bad_link)
                // Any web page can open such an address.
                AlertDialog.Builder(this).setMessage(getString(R.string.connect_to, link.origin))
                    .setPositiveButton(R.string.connect) { _, _ -> connect(link) }
                    .setNegativeButton(android.R.string.cancel, null).show()
            }
            data?.scheme == "magnet" -> waiting.put(JSONObject().put("magnet", data.toString()))
            intent.action == Intent.ACTION_VIEW && data != null -> takeFile(data)
            intent.action == Intent.ACTION_SEND -> {
                @Suppress("DEPRECATION")
                val file = intent.getParcelableExtra<Uri>(Intent.EXTRA_STREAM)
                if (file != null) takeFile(file) else takeText(intent.getStringExtra(Intent.EXTRA_TEXT).orEmpty())
            }
        }
        intent.action = null // not again when the activity is created anew
        intent.data = null
        deliver()
    }

    private fun takeText(text: String) {
        val links = Regex("(magnet:\\?|https?://)\\S+").findAll(text).map { it.value }.toList()
        if (links.isEmpty()) toast(R.string.no_link)
        for (link in links) waiting.put(JSONObject().put(if (link.startsWith("magnet:")) "magnet" else "url", link))
    }

    private fun takeFile(uri: Uri) {
        try {
            val bytes = contentResolver.openInputStream(uri)!!.use { it.readNBytesUpTo(MAX_TORRENT + 1) }
            require(bytes.size <= MAX_TORRENT && bytes.firstOrNull() == 'd'.code.toByte()) // a bencoded dictionary
            waiting.put(JSONObject().put("torrent", Base64.encodeToString(bytes, Base64.NO_WRAP)).put("name", nameOf(uri)))
        } catch (e: Exception) {
            toast(R.string.bad_file)
        }
    }

    private fun java.io.InputStream.readNBytesUpTo(limit: Int): ByteArray {
        val out = java.io.ByteArrayOutputStream()
        val buffer = ByteArray(64 * 1024)
        while (out.size() < limit) {
            val n = read(buffer, 0, minOf(buffer.size, limit - out.size()))
            if (n < 0) break
            out.write(buffer, 0, n)
        }
        return out.toByteArray()
    }

    private fun nameOf(uri: Uri): String {
        if (uri.scheme == "content") {
            contentResolver.query(uri, arrayOf(OpenableColumns.DISPLAY_NAME), null, null, null)?.use {
                if (it.moveToFirst() && !it.isNull(0)) return it.getString(0)
            }
        }
        return uri.lastPathSegment ?: "torrent"
    }

    private fun deliver() {
        if (!pageReady || waiting.length() == 0) return
        // JSON is valid JavaScript, also with U+2028 in it.
        web?.evaluateJavascript("window.shell.open($waiting)", null)
        while (waiting.length() > 0) waiting.remove(0)
    }

    // ---- Connecting ----

    private fun connect(to: Server) {
        saved.edit().putString("link", to.link).apply()
        server = to
        showPage(to)
    }

    private fun clear() {
        pageReady = false
        web?.let { frame.removeView(it); it.destroy() }
        web = null
        frame.removeAllViews()
    }

    private fun column(vararg children: View) {
        clear()
        val edge = (24 * resources.displayMetrics.density).toInt()
        val column = LinearLayout(this).apply {
            orientation = LinearLayout.VERTICAL
            gravity = Gravity.CENTER
            setPadding(edge, edge, edge, edge)
        }
        for (c in children) column.addView(c, LinearLayout.LayoutParams(MATCH_PARENT, WRAP_CONTENT).apply { bottomMargin = edge / 2 })
        frame.addView(column, FrameLayout.LayoutParams(MATCH_PARENT, MATCH_PARENT))
    }

    private fun label(text: String, size: Float = 16f) = TextView(this).apply { this.text = text; textSize = size }
    private fun button(text: Int, action: () -> Unit) = Button(this).apply { setText(text); setOnClickListener { action() } }

    private fun showConnect() {
        val link = EditText(this).apply {
            hint = "http://192.168.1.20:7117/#token=…"
            inputType = android.text.InputType.TYPE_CLASS_TEXT or android.text.InputType.TYPE_TEXT_VARIATION_URI
        }
        column(
            label(getString(R.string.connect_title), 22f), label(getString(R.string.connect_help)), link,
            button(R.string.connect) { Server.parse(link.text.toString())?.let(::connect) ?: toast(R.string.bad_link) },
        )
    }

    private fun showProblem(what: String) = column(
        label(getString(R.string.no_answer), 22f), label(getString(R.string.no_answer_help, server?.origin, what)),
        button(R.string.retry) { show() }, button(R.string.other_server) { forget() },
    )

    private fun forget() {
        saved.edit().clear().apply()
        server = null
        showConnect()
    }

    // ---- The page ----

    @SuppressLint("SetJavaScriptEnabled")
    private fun showPage(to: Server) {
        clear()
        val view = WebView(this)
        web = view
        view.setBackgroundColor(Color.TRANSPARENT)
        view.settings.apply {
            javaScriptEnabled = true
            domStorageEnabled = true
            allowFileAccess = false
            allowContentAccess = false
            mediaPlaybackRequiresUserGesture = false
        }
        view.webViewClient = object : WebViewClient() {
            override fun shouldOverrideUrlLoading(v: WebView, request: WebResourceRequest): Boolean {
                val url = request.url
                if (url.scheme == "tcshell") serve(to, url)
                // The window shows the user interface and nothing else.
                return !to.owns(url)
            }

            override fun onPageFinished(v: WebView, url: String) {
                if (v !== web || !to.owns(Uri.parse(url))) return
                pageReady = true
                deliver()
            }

            override fun onReceivedError(v: WebView, request: WebResourceRequest, error: WebResourceError) {
                if (v === web && request.isForMainFrame) v.post { showProblem(error.description.toString()) }
            }
        }
        view.webChromeClient = object : WebChromeClient() {
            override fun onShowFileChooser(v: WebView, callback: ValueCallback<Array<Uri>>, params: FileChooserParams): Boolean {
                chooser?.onReceiveValue(null)
                chooser = callback
                val pick = Intent(Intent.ACTION_OPEN_DOCUMENT).addCategory(Intent.CATEGORY_OPENABLE).setType("*/*").putExtra(Intent.EXTRA_ALLOW_MULTIPLE, true)
                return try {
                    @Suppress("DEPRECATION")
                    startActivityForResult(pick, 1)
                    true
                } catch (e: ActivityNotFoundException) {
                    chooser = null
                    false
                }
            }

            override fun onShowCustomView(v: View, callback: CustomViewCallback) {
                fullScreen = v
                view.visibility = View.GONE
                frame.addView(v, FrameLayout.LayoutParams(MATCH_PARENT, MATCH_PARENT))
                bars(false)
            }

            override fun onHideCustomView() {
                fullScreen?.let(frame::removeView)
                fullScreen = null
                view.visibility = View.VISIBLE
                bars(true)
            }
        }
        frame.addView(view, FrameLayout.LayoutParams(MATCH_PARENT, MATCH_PARENT))
        view.loadUrl("${to.link}&shell=android")
    }

    @Suppress("DEPRECATION")
    private fun bars(visible: Boolean) {
        frame.setBackgroundColor(if (visible) Color.TRANSPARENT else Color.BLACK)
        if (visible) window.clearFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON) else window.addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON)
        window.decorView.systemUiVisibility = if (visible) 0 else
            View.SYSTEM_UI_FLAG_FULLSCREEN or View.SYSTEM_UI_FLAG_HIDE_NAVIGATION or View.SYSTEM_UI_FLAG_IMMERSIVE_STICKY
        frame.requestApplyInsets()
    }

    /** A request of the page: tcshell:<command>?<argument> */
    private fun serve(from: Server, request: Uri) {
        val whole = request.schemeSpecificPart // decoded
        val argument = whole.substringAfter('?', "")
        when (whole.substringBefore('?')) {
            "play" -> {
                val film = Uri.parse(argument)
                if (!from.owns(film) || film.path?.startsWith("/stream/") != true) return
                val kind = if (Regex("\\.(mp3|m4a|aac|flac|ogg|opus|wav|wma)$", RegexOption.IGNORE_CASE).containsMatchIn(film.path!!)) "audio/*" else "video/*"
                try {
                    startActivity(Intent(Intent.ACTION_VIEW).setDataAndType(film, kind))
                } catch (e: ActivityNotFoundException) {
                    toast(R.string.no_player)
                }
            }
            "disconnect" -> forget()
        }
    }

    @Deprecated("The replacement needs a library")
    override fun onActivityResult(requestCode: Int, resultCode: Int, data: Intent?) {
        val clip = data?.clipData
        val files = when {
            resultCode != RESULT_OK || data == null -> null
            clip != null -> Array(clip.itemCount) { clip.getItemAt(it).uri }
            else -> data.data?.let { arrayOf(it) }
        }
        chooser?.onReceiveValue(files)
        chooser = null
    }

    /** Back closes the open dialog of the page first. */
    override fun onKeyUp(code: Int, event: KeyEvent): Boolean {
        val view = web
        if (code != KeyEvent.KEYCODE_BACK || event.isCanceled || view == null) return super.onKeyUp(code, event)
        if (fullScreen != null) {
            view.webChromeClient?.onHideCustomView()
            return true
        }
        val close = "(() => { const d = document.querySelector('dialog[open]'); return !!d && (d.dispatchEvent(new Event('cancel', { cancelable: true })), true) })()"
        view.evaluateJavascript(close) { closed -> if (closed != "true") moveTaskToBack(true) }
        return true
    }

    private fun toast(text: Int) = Toast.makeText(this, text, Toast.LENGTH_LONG).show()

    private companion object { const val MAX_TORRENT = 24 * 1024 * 1024 }
}

/** The link from the settings of the client: http://address:port/#token=... */
class Server private constructor(val origin: String, token: String) {
    val link = "$origin/#token=$token"

    fun owns(url: Uri) = originOf(url) == origin

    companion object {
        private fun originOf(url: Uri) = "${url.scheme}://${url.encodedAuthority}"

        fun parse(text: String): Server? {
            val url = Uri.parse(text.trim())
            val token = Regex("(?:^|&)token=([0-9A-Za-z._~-]{16,})(?:&|$)").find(url.encodedFragment.orEmpty())?.groupValues?.get(1)
            if (token == null || (url.scheme != "http" && url.scheme != "https") || url.host.isNullOrEmpty() || url.userInfo != null) return null
            return Server(originOf(url), token)
        }
    }
}
