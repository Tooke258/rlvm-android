package org.rlvm.android

import android.app.Activity
import android.app.AlertDialog
import android.content.BroadcastReceiver
import android.content.Context
import android.content.Intent
import android.content.IntentFilter
import android.content.pm.ActivityInfo
import android.content.res.Configuration
import android.view.KeyEvent
import android.net.Uri
import android.os.Bundle
import android.graphics.drawable.GradientDrawable
import android.opengl.GLSurfaceView
import android.os.Handler
import android.os.Looper
import android.view.Gravity
import android.view.MotionEvent
import android.view.ViewGroup
import android.view.WindowInsets
import android.view.WindowInsetsController
import android.widget.Button
import android.widget.FrameLayout
import android.widget.HorizontalScrollView
import android.widget.LinearLayout
import android.widget.ScrollView
import android.widget.SeekBar
import android.widget.TextView
import java.io.File
import kotlin.concurrent.thread

/**
 * T2.2 阶段的最小壳层：
 *   「选择游戏目录」走 ACTION_OPEN_DOCUMENT_TREE 并持久化授权；
 *   「运行 SAF 引擎」通过 JNI 回调 Kotlin 读文件，全程不需要存储权限；
 *   「运行本机探针」保留应用专属目录的普通路径路径，便于不依赖用户操作的自动化迭代。
 *
 * 真正的 Compose + Material 3 界面在 T3.2 落地。
 */
class MainActivity : Activity() {

    private companion object {
        const val REQUEST_PICK_TREE = 1001
        const val PREFS = "rlvm"
        const val KEY_TREE_URI = "saf_tree_uri"
        // 文本容器：相对游戏目录树内的路径（不再用 document URI——系统文件选择器在
        // 部分机型上会崩，而且容器本来就应该放在游戏目录里）。
        const val KEY_CONTAINER_PATH = "text_container_path"
        const val KEY_CONTAINER_ON = "text_container_on"
        // 浮动按键栏（v0.2.1 T7.2）：默认关闭。
        const val KEY_INPUT_PAD_ON = "input_pad_on"
        // 方向键是**独立开关**（v0.2.6 体验项）：很多人只要右边的动作键，
        // 不想让左下角的山寨十字键占地方；反过来只想要方向键的也一样。
        // 默认开（= 按键栏打开时的原有行为）。
        const val KEY_DPAD_ON = "dpad_on"
        const val KEY_LANDSCAPE = "landscape"
        const val KEY_FIT_MODE = "fit_mode"
        // 长按呼出右键的显式开关（v0.2.4 体验项）：默认沿用旧行为（开）。
        const val KEY_LONG_PRESS_RIGHT = "long_press_right"
        // 「事件牌：屏蔽/恢复」（2026-10-07）：卡住的公告/事件牌一键洗掉，默认关。
        const val KEY_MUTE_EVE = "mute_eve_display"
        // UI「音频」面板的六项状态（三个量 + 三个开关）。
        const val KEY_AUDIO_VOICE_ON = "audio_voice_on"
        const val KEY_AUDIO_VOICE_PCT = "audio_voice_pct"
        const val KEY_AUDIO_BGM_ON = "audio_bgm_on"
        const val KEY_AUDIO_BGM_PCT = "audio_bgm_pct"
        const val KEY_AUDIO_DUCK_ON = "audio_duck_on"
        const val KEY_AUDIO_DUCK_PCT = "audio_duck_pct"
        // 引擎默认不限时运行（见 rlvm-diag.txt 的 time_budget_ms），
        // 指令上限也放宽到实际达不到的值，由「停止引擎」按钮负责收尾。
        const val MAX_INSTRUCTIONS = Int.MAX_VALUE

        // 触摸动作码，必须与 native-bridge.cpp 的 kTouch* 常量一致。
        const val TOUCH_DOWN = 0
        const val TOUCH_MOVE = 1
        const val TOUCH_UP = 2

        // 上游 systems/base/event_listener.h 的 RLKEY_*（按键栏目前用得到的几个）。
        const val RLKEY_LSHIFT = 304
        const val RLKEY_LCTRL = 306
        // 方向键（v0.2.6）：这是**运动命令**，值取自
        // systems/base/event_listener.h 的 RLKEY_UP/DOWN/RIGHT/LEFT。
        const val RLKEY_UP = 273
        const val RLKEY_DOWN = 274
        const val RLKEY_RIGHT = 275
        const val RLKEY_LEFT = 276

        // 引擎是否处于「挂起」（黑屏/后台）状态。
        //
        // 必须是**进程级**状态而不是 Activity 的字段：native 那台引擎活在进程里，
        // 而 Activity 可能被系统回收后重建（MIUI 上很常见）。若标志跟着 Activity 走，
        // 重建出来的实例以为"当前没挂起"，于是永远不去通知 native 恢复——引擎就
        // 一直卡在挂起里。放在 companion 里，谁读到都是同一份真相。
        @Volatile
        private var engineSuspended = false

        // 两个入口共用进程内唯一的 native 引擎。状态只在主线程读写，跨 Activity 重建保留。
        private var engineRunning = false
        private var visibleActivity: java.lang.ref.WeakReference<MainActivity>? = null
        private var temporaryTreeUri: Uri? = null
    }

    private lateinit var output: TextView
    private lateinit var glView: GLSurfaceView
    private lateinit var renderer: RlvmRenderer
    // 悬浮球 + 侧边栏：游戏画面占满屏幕，控制项与日志收进侧栏，
    // 由右上角的小球（可拖动）展开/收起。
    private lateinit var panel: LinearLayout
    /** 面板的滚动容器：按钮越加越多，竖屏放不下，用 ScrollView 包一层。 */
    private lateinit var panelScroll: ScrollView
    private lateinit var ball: TextView
    private lateinit var rootView: FrameLayout
    private var panelWidth = 0
    private var panelOpen = false
    // 「文本容器」开关按钮：标签要随状态变化，所以留一个引用。
    private lateinit var containerButton: Button
    // 浮动按键栏（v0.2.1 T7.2）：默认隐藏的输入层 + 它的开关按钮。
    private lateinit var inputOverlay: FrameLayout
    private lateinit var inputPadButton: Button
    private lateinit var dpadButton: Button
    private lateinit var dpadView: LinearLayout
    // ---- 日志与「影片自测」开关（v0.2.3）----------------------------------
    // 面板里的日志区太小、而且重启就没了；现在日志同时落盘到
    // <外部文件目录>/rlvm-log.txt，启动时读回来，点「日志」是全屏可复制的视图。
    // native 侧（影片起播/结束等）也写同一个文件，见 android/app_log.h。
    private lateinit var logOverlay: LinearLayout
    private lateinit var logFile: File
    private lateinit var movTestButton: Button
    private var movTestEnabled = false
    // ---- v0.2.4 体验项 ------------------------------------------------------
    // 运行/停止一体化（引擎只有一个，不能并行）；长按呼出右键的显式开关。
    private lateinit var engineToggleButton: Button
    private lateinit var longPressButton: Button
    // 「事件牌：屏蔽/恢复」按钮（标签随状态变，留引用）。
    private lateinit var eveDisplayButton: Button
    private var muteEveDisplay = false
    // ---- UI「音频」面板（v0.3.1+）：分组增益 + 人声鸭子 --------------------------
    // 三个量各自一个开关：关掉即"不干预"（voice/bgm→100、duck→100）。
    private lateinit var audioSection: LinearLayout
    private lateinit var audioToggleButton: Button
    private var audioVoiceOn = true
    private var audioVoicePct = 100
    private var audioBgmOn = true
    private var audioBgmPct = 100
    private var audioDuckOn = false
    private var audioDuckPct = 40
    private var listingContainers = false
    private var longPressRightClick = true
    // 虚拟光标位置（游戏帧坐标）；由方向键推动，-1 表示还没初始化。
    private var cursorX = -1f
    private var cursorY = -1f
    private val padHandler = Handler(Looper.getMainLooper())
    private var padRepeat: Runnable? = null

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)

        // 让 native 侧知道诊断文件（rlvm-diag.txt）放在哪里：应用的外部文件目录，
        // 可以用 adb push 直接改，不需要重新构建。
        getExternalFilesDir(null)?.let { dir ->
            runCatching { NativeBridge.setDiagnosticsDir(dir.absolutePath) }
        }

        output = TextView(this).apply {
            textSize = 11f
            setTextIsSelectable(true)
            setPadding(24, 24, 24, 24)
        }
        // 日志落盘：写 <外部文件目录>/rlvm-log.txt（native 侧也写这个文件），
        // 启动时把末尾读回面板，避免「重启就看不到刚才发生了什么」。
        logFile = File(getExternalFilesDir(null) ?: filesDir, "rlvm-log.txt")
        restoreLogFromFile()
        movTestEnabled = readDiagSwitch("mov_test").isNotEmpty()

        val pickButton = Button(this).apply {
            text = getString(R.string.pick_directory)
            setOnClickListener { pickDirectory() }
        }
        val safButton = Button(this).apply {
            text = getString(R.string.run_saf)
            setOnClickListener { runSafScenario() }
        }
        val pathButton = Button(this).apply {
            text = getString(R.string.run_app_dir)
            setOnClickListener { runAppDirScenario() }
        }
        // 引擎默认一直跑（停在标题/正文上，BGM 才会持续），所以需要一个喊停的入口。
        // requestStop 只置标志，native 在下一轮循环收尾；不必放到后台线程。
        val stopButton = Button(this).apply {
            text = getString(R.string.stop_engine)
            setOnClickListener {
                NativeBridge.requestStop()
                log("已请求停止引擎。")
            }
        }
        // 横竖屏切换：选择会持久化，重启后保持。
        val orientationButton = Button(this).apply {
            text = getString(R.string.toggle_orientation)
            setOnClickListener { toggleOrientation() }
        }
        // 画面适配：循环切换（适配黑边 → 左右贴边 → 上下贴边 → 拉伸铺满）。
        val fitButton = Button(this).apply {
            text = getString(R.string.cycle_fit)
            setOnClickListener {
                val mode = renderer.cycleFitMode()
                getSharedPreferences(PREFS, MODE_PRIVATE).edit()
                    .putString(KEY_FIT_MODE, mode.name).apply()
                log("画面适配：${fitModeLabel(mode)}")
            }
        }
        // 文本容器（语言）切换：汉化容器是另一个文件，用显式开关切换，不去覆盖游戏目录的
        // SEEN.TXT。开关状态与所选文件都持久化，引擎在「运行 SAF 引擎」时按它选归档。
        val pickContainerButton = Button(this).apply {
            text = getString(R.string.pick_text_container)
            setOnClickListener { pickTextContainer() }
        }
        containerButton = Button(this).apply {
            setOnClickListener { setTextContainerEnabled(!textContainerEnabled) }
        }
        updateContainerButtonLabel()
        // 浮动按键栏（v0.2.1 T7.2）：默认关。开启后显示方向键 + 击打 + 右键（+ Ctrl）。
        inputPadButton = Button(this).apply {
            setOnClickListener { setInputPadEnabled(!inputPadEnabled) }
        }
        updateInputPadButtonLabel()
        // 方向键独立开关（v0.2.6）：与「按键栏」解耦，可单独关掉/留着动作键。
        dpadButton = Button(this).apply {
            setOnClickListener { setDpadEnabled(!dpadEnabled) }
        }
        updateDpadButtonLabel()

        // 画面区：native 在引擎线程上合成帧，这里只负责显示。
        renderer = RlvmRenderer()
        // 恢复上次选择：横竖屏 + 画面适配方式。
        val prefs = getSharedPreferences(PREFS, MODE_PRIVATE)
        requestedOrientation = if (prefs.getBoolean(KEY_LANDSCAPE, false)) {
            ActivityInfo.SCREEN_ORIENTATION_LANDSCAPE
        } else {
            ActivityInfo.SCREEN_ORIENTATION_UNSPECIFIED
        }
        renderer.fitMode = RlvmRenderer.FitMode.valueOf(
            prefs.getString(KEY_FIT_MODE, RlvmRenderer.FitMode.FIT.name)
                ?: RlvmRenderer.FitMode.FIT.name
        )
        glView = GLSurfaceView(this).apply {
            setEGLContextClientVersion(3)
            setRenderer(renderer)
            renderMode = GLSurfaceView.RENDERMODE_CONTINUOUSLY
            // 触摸输入（T2.3）：把视图坐标换算成游戏帧坐标后交给引擎。
            // 在 renderer 里注入，引擎线程取走并广播给按钮对象。
            setOnTouchListener { _, event -> handleTouch(event) }
        }

        // ---- 悬浮球 + 侧边栏 -------------------------------------------------
        // 游戏画面应当占满屏幕；控制项与日志收进可滑出的侧栏，由小球开关。
        // ---- v0.2.4 体验项：按钮复用与显式开关 ---------------------------------
        // ① 运行/停止一体化：引擎只有一个、不能并行，合成一个按钮（复用 safButton）。
        engineToggleButton = safButton
        safButton.setOnClickListener { toggleEngine() }
        updateEngineButtonLabel()
        // ② 长按呼出右键做成显式开关（复用 stopButton 的位置）。
        longPressButton = stopButton
        longPressRightClick = prefs.getBoolean(KEY_LONG_PRESS_RIGHT, true)
        stopButton.setOnClickListener { toggleLongPressRightClick() }
        updateLongPressButtonLabel()
        // ③ 「事件牌：屏蔽/恢复」：卡住的公告牌（PT_ANN*/PT_CALL* 那类）一键洗掉。
        //    它挡的是 objEveDisplay 的"显示"请求 —— 脚本每帧重申显示，单纯隐藏一帧没用。
        //    （先做过 1 秒自动恢复的脉冲版，实测"失效"——1 秒窗口对脚本的重发节奏太短，
        //     已按用户意见回滚成常开开关；代价是屏蔽期间菜单元素也会被一起压掉。）
        muteEveDisplay = prefs.getBoolean(KEY_MUTE_EVE, false)
        eveDisplayButton = Button(this).apply {
            setOnClickListener { toggleMuteEveDisplay() }
        }
        updateEveDisplayButtonLabel()

        val density = resources.displayMetrics.density
        fun dp(value: Int) = (value * density).toInt()
        // 球与侧栏的尺寸要在创建视图之前算好：球的拖动/贴边逻辑会用到它们。
        val ballSize = dp(52)
        panelWidth = (resources.displayMetrics.widthPixels * 0.72f).toInt()

        fun buttonRow(vararg views: android.view.View) = LinearLayout(this).apply {
            orientation = LinearLayout.HORIZONTAL
            for (v in views) {
                addView(v, LinearLayout.LayoutParams(0,
                    ViewGroup.LayoutParams.WRAP_CONTENT, 1f))
            }
        }

        panel = LinearLayout(this).apply {
            orientation = LinearLayout.VERTICAL
            setBackgroundColor(0xF0101010.toInt())
            setPadding(dp(8), dp(8), dp(8), dp(8))
            // 面板内也要有收起入口：球虽然始终在最上层（见下方添加顺序），
            // 但多一个明确的「收起」按钮更符合直觉。
            addView(Button(this@MainActivity).apply {
                text = "收起面板"
                setOnClickListener { togglePanel() }
            })
            addView(buttonRow(pickButton, safButton))
            addView(buttonRow(stopButton, orientationButton))
            addView(buttonRow(pathButton, fitButton))
            addView(buttonRow(pickContainerButton, containerButton))
            val logButton = Button(this@MainActivity).apply {
                text = "日志"
                setOnClickListener { showLogOverlay(true) }
            }
            addView(buttonRow(inputPadButton, dpadButton, logButton))
            movTestButton = Button(this@MainActivity).apply {
                setOnClickListener { toggleMovTest() }
            }
            updateMovTestButtonLabel()
            // 「导出渲染树」：抓一次性画面的图层结构（选项图标那类问题的判据）。
            val dumpTreeButton = Button(this@MainActivity).apply {
                text = "导出渲染树"
                setOnClickListener {
                    runCatching { NativeBridge.requestGraphicsDump() }
                    log("已请求导出渲染树（引擎线程导出后写入日志，点「日志」查看）")
                }
            }
            addView(buttonRow(movTestButton, dumpTreeButton))
            // 「事件牌」一键洗掉（见 toggleMuteEveDisplay 的注释）。
            addView(buttonRow(eveDisplayButton))
            // ---- 「音频」可展开控制项（v0.3.1+）-------------------------------
            // 三个量 + 三个开关：语音增益 / BGM 增益 / 人声播放时把 BGM 降到的百分比。
            // 都乘在游戏自身音量之上（类似系统混音器），不改变游戏内 Config 语义。
            audioVoiceOn = prefs.getBoolean(KEY_AUDIO_VOICE_ON, true)
            audioVoicePct = prefs.getInt(KEY_AUDIO_VOICE_PCT, 100)
            audioBgmOn = prefs.getBoolean(KEY_AUDIO_BGM_ON, true)
            audioBgmPct = prefs.getInt(KEY_AUDIO_BGM_PCT, 100)
            audioDuckOn = prefs.getBoolean(KEY_AUDIO_DUCK_ON, false)
            audioDuckPct = prefs.getInt(KEY_AUDIO_DUCK_PCT, 40)
            audioSection = LinearLayout(this@MainActivity).apply {
                orientation = LinearLayout.VERTICAL
                visibility = android.view.View.GONE
            }
            audioToggleButton = Button(this@MainActivity).apply {
                setOnClickListener { toggleAudioSection() }
            }
            updateAudioToggleLabel()
            rebuildAudioSection()
            addView(buttonRow(audioToggleButton))
            addView(audioSection)
        }

        // ---- 全屏日志层：面板里放不下日志，这里给它整屏 + 复制/清空 --------------
        logOverlay = LinearLayout(this).apply {
            orientation = LinearLayout.VERTICAL
            setBackgroundColor(0xF0000000.toInt())
            setPadding(dp(6), dp(6), dp(6), dp(6))
            addView(buttonRow(
                Button(this@MainActivity).apply {
                    text = "复制日志"
                    setOnClickListener { copyLogToClipboard() }
                },
                Button(this@MainActivity).apply {
                    text = "清空"
                    setOnClickListener { clearLog() }
                },
                Button(this@MainActivity).apply {
                    text = "关闭"
                    setOnClickListener { showLogOverlay(false) }
                }
            ))
            addView(
                ScrollView(this@MainActivity).apply { addView(output) },
                LinearLayout.LayoutParams(
                    ViewGroup.LayoutParams.MATCH_PARENT, 0, 1f)
            )
            visibility = android.view.View.GONE
        }

        // ---- 浮动按键栏（v0.2.1 T7.2）：默认关闭的输入层 --------------------
        //
        // 给"方向 + 按住键 + 鼠标键"这类小游戏（LBEX 那种）补输入。三条通路：
        //   · 四向方向键 → 移动**鼠标光标**（RealLive 脚本今天唯一读得到的方向输入）；
        //   · 击打       → 鼠标左键按下/抬起；
        //   · 右键       → 鼠标右键按下/抬起（与长按等价，显式按钮更方便）。
        // （原「加速」按钮＝按 SHIFT，已在 v0.3.1 移除：它与「Ctrl」功能重复，而 Ctrl 走的是
        //   引擎 `ShouldFastForward` 里那条真正的快进路，SHIFT 只是给脚本预留、没有消费者。）
        // 整层默认 GONE；除按钮本身外不拦截触摸（未命中按钮时事件照旧落到游戏画面）。
        // 动作键保持原尺寸；**方向键单独放大**（真机反馈：54dp 的手指落点太窄，
        // 按方向键经常滑出去）。按钮本身是圆形背景，放大只影响可点区域。
        val padSize = dp(54)
        val dpadSize = dp(78)
        fun padButton(label: String,
                      onPress: () -> Unit,
                      onRelease: () -> Unit,
                      textPx: Float = 17f): TextView = TextView(this@MainActivity).apply {
            text = label
            textSize = textPx
            gravity = Gravity.CENTER
            setTextColor(0xFFFFFFFF.toInt())
            background = GradientDrawable().apply {
                shape = GradientDrawable.OVAL
                setColor(0x55101010.toInt())
                setStroke(dp(1), 0x55FFFFFF.toInt())
            }
            setOnTouchListener { v, e ->
                when (e.actionMasked) {
                    MotionEvent.ACTION_DOWN -> {
                        onPress()
                        v.isPressed = true
                        true
                    }
                    MotionEvent.ACTION_UP, MotionEvent.ACTION_CANCEL -> {
                        onRelease()
                        v.isPressed = false
                        true
                    }
                    // 必须把整段手势都吃掉：以前 MOVE 返回 false，手指在按钮上稍微一滑，
                    // 事件就漏给父视图/游戏视图 —— 游戏那边会把它当成「在游戏里点了一下」，
                    // 于是按方向键看起来像按了鼠标左键（真机反馈 + 日志里成对的
                    // touch action=0/2 都印证了）。这里一律返回 true。
                    else -> true
                }
            }
        }

        fun padRow(cellSize: Int, vararg cells: android.view.View?): LinearLayout {
            val row = LinearLayout(this@MainActivity)
            row.orientation = LinearLayout.HORIZONTAL
            for (cell in cells) {
                if (cell == null) {
                    row.addView(android.view.View(this@MainActivity),
                        LinearLayout.LayoutParams(cellSize, cellSize))
                } else {
                    row.addView(cell, LinearLayout.LayoutParams(cellSize, cellSize))
                }
            }
            return row
        }

        val dpad = LinearLayout(this@MainActivity).apply {
            orientation = LinearLayout.VERTICAL
            // 关键：把整块方向键区域"吃掉"。否则点在按钮之间的空隙（或按钮边缘）
            // 会穿透到下面的游戏视图 → 游戏当成"在游戏里点了一下"（真机表现就是
            // 「按方向键像按了鼠标左键」）。isClickable = true 让 ViewGroup 自己
            // 消费没有被子按钮处理的触摸，同时不影响屏幕其它区域的点击。
            isClickable = true
            addView(padRow(dpadSize,
                null,
                padButton("\u2191", { startPadMove(RLKEY_UP, 0f, -8f) }, { stopPadMove() }, 30f),
                null))
            addView(padRow(dpadSize,
                padButton("\u2190", { startPadMove(RLKEY_LEFT, -8f, 0f) }, { stopPadMove() }, 30f),
                null,
                padButton("\u2192", { startPadMove(RLKEY_RIGHT, 8f, 0f) }, { stopPadMove() }, 30f)
            ))
            addView(padRow(dpadSize,
                null,
                padButton("\u2193", { startPadMove(RLKEY_DOWN, 0f, 8f) }, { stopPadMove() }, 30f),
                null))
        }

        val actionPad = LinearLayout(this@MainActivity).apply {
            orientation = LinearLayout.VERTICAL
            isClickable = true   // 同上：右侧按键栏区域也不许把触摸漏进游戏
            // log（回想）：原生引擎里由鼠标滚轮触发（WHEELUP=BackPage / WHEELDOWN=ForwardPage），
            // 而 Android 端此前没有滚轮通路 —— 这两个按钮补上。
            addView(padButton("\u56de\u6eaf", { sendWheel(1) }, {}),
                LinearLayout.LayoutParams(padSize, padSize))
            addView(padButton("\u524d\u7ffb", { sendWheel(-1) }, {}),
                LinearLayout.LayoutParams(padSize, padSize))
            addView(padButton("击打", { sendMouseButton(1, true) }, { sendMouseButton(1, false) }),
                LinearLayout.LayoutParams(padSize, padSize))
            addView(padButton("右键", { sendMouseButton(2, true) }, { sendMouseButton(2, false) }),
                LinearLayout.LayoutParams(padSize, padSize))
        }

        // 「Ctrl」按钮（v0.2.5）：按住 = 引擎的强制快进（ShouldFastForward 里 Ctrl
        // 那条路，原版"按住 Ctrl 跳过"就是这个）。「加」保持 Shift 不动——LB 的小游戏
        // 脚本读的是 Shift。
        actionPad.addView(
            padButton("Ctrl", { sendKey(RLKEY_LCTRL, true) },
                { sendKey(RLKEY_LCTRL, false) }),
            LinearLayout.LayoutParams(padSize, padSize))

        dpadView = dpad
        dpad.visibility =
            if (dpadEnabled) android.view.View.VISIBLE else android.view.View.GONE
        inputOverlay = FrameLayout(this@MainActivity).apply {
            addView(dpad, FrameLayout.LayoutParams(
                ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT,
                Gravity.START or Gravity.BOTTOM).apply {
                leftMargin = dp(12)
                bottomMargin = dp(12)
            })
            addView(actionPad, FrameLayout.LayoutParams(
                ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT,
                Gravity.END or Gravity.BOTTOM).apply {
                rightMargin = dp(12)
                bottomMargin = dp(12)
            })
        }
        updateInputPadButtonLabel()
        updateDpadButtonLabel()
        updateInputOverlayVisibility()

        // 悬浮球：可拖动（免得挡住游戏 UI），点击则展开/收起侧栏。
        // 拖动有两条规则：
        //   限位——球必须完整留在屏幕内，不允许被拖出去；
        //   贴边——松手后就近吸附到左/右边缘（悬浮球的标准交互）。
        var dragStartX = 0f
        var dragStartY = 0f
        var dragStartTx = 0f
        var dragStartTy = 0f
        var dragged = false
        ball = TextView(this).apply {
            text = "≡"
            textSize = 22f
            gravity = Gravity.CENTER
            setTextColor(0xFFFFFFFF.toInt())
            background = GradientDrawable().apply {
                shape = GradientDrawable.OVAL
                setColor(0xCC202020.toInt())
                setStroke(dp(2), 0x88FFFFFF.toInt())
            }
            setOnTouchListener { v, event ->
                val parentView = v.parent as? ViewGroup
                when (event.actionMasked) {
                    MotionEvent.ACTION_DOWN -> {
                        dragStartX = event.rawX
                        dragStartY = event.rawY
                        dragStartTx = v.translationX
                        dragStartTy = v.translationY
                        dragged = false
                        true
                    }
                    MotionEvent.ACTION_MOVE -> {
                        val dx = event.rawX - dragStartX
                        val dy = event.rawY - dragStartY
                        if (Math.abs(dx) > dp(6) || Math.abs(dy) > dp(6)) dragged = true
                        if (dragged) {
                            // 拖动范围按"球完整留在父容器内"计算：
                            // 水平方向从贴左到贴右，垂直方向以居中为基准上下对称。
                            val margin = dp(6)
                            val spanX = (parentView?.width ?: 0) - ballSize - 2 * margin
                            val spanY = ((parentView?.height ?: 0) / 2f) -
                                ballSize / 2f - margin
                            v.translationX = (dragStartTx + dx).coerceIn(-spanX.toFloat(), 0f)
                            v.translationY = (dragStartTy + dy)
                                .coerceIn(-spanY, spanY)
                        }
                        true
                    }
                    MotionEvent.ACTION_UP -> {
                        if (!dragged) {
                            togglePanel()
                        } else {
                            // 贴边：按球的中心落在左半还是右半，吸附到对应边缘。
                            val margin = dp(6)
                            val parentWidth = parentView?.width ?: 0
                            val baseLeft = parentWidth - ballSize - margin
                            val centerX = baseLeft + v.translationX + ballSize / 2f
                            val snapTx = if (centerX > parentWidth / 2f) {
                                0f
                            } else {
                                -(parentWidth - ballSize - 2 * margin).toFloat()
                            }
                            v.animate().translationX(snapTx).setDuration(150).start()
                        }
                        true
                    }
                    else -> false
                }
            }
        }

        val root = FrameLayout(this)
        rootView = root
        root.addView(glView, FrameLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT))
        // 按键栏压在游戏画面之上、控制面板之下（FrameLayout 里后加的在上层）。
        root.addView(inputOverlay, FrameLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT))
        // 先加侧栏、后加球：FrameLayout 里后添加的在上层，
        // 否则面板一展开就把球盖住，用户再也点不到它（无法收起）。
        // 面板内容会随按钮增多超过一屏 ⇒ 外面套一层 ScrollView（可竖滚）。
        // 开合/可见性一律挂在这层 ScrollView 上：否则 panel 被 GONE 掉时
        // ScrollView 仍占着右侧那条竖带、会把游戏触摸吃掉。
        panelScroll = ScrollView(this).apply {
            isFillViewport = true
            addView(panel, LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT,
                ViewGroup.LayoutParams.WRAP_CONTENT))
        }
        root.addView(panelScroll, FrameLayout.LayoutParams(
            panelWidth, ViewGroup.LayoutParams.MATCH_PARENT, Gravity.END))
        val ballParams = FrameLayout.LayoutParams(
            ballSize, ballSize, Gravity.END or Gravity.CENTER_VERTICAL)
        ballParams.rightMargin = dp(6)
        root.addView(ball, ballParams)
        // 日志层最后加 = 在最上层（需要时盖住面板与游戏）。
        root.addView(logOverlay, FrameLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT))
        // 初始状态明确为「收起」：直接 GONE，连布局都不参与。
        panelOpen = false
        panelScroll.visibility = android.view.View.GONE
        setContentView(root)

        log(buildString {
            appendLine(runCatching {
                "${NativeBridge.versionString()} / native ABI ${NativeBridge.probeAbi()}-bit"
            }.getOrElse { "native bridge unavailable: ${it.message}" })
            val saved = savedTreeUri()
            append(if (saved == null) "尚未授权任何目录，请点“选择游戏目录”。" else "已授权目录：$saved")
        })
        // 把持久化的文本容器开关推给 native（默认关 = 用游戏目录里的 Seen.txt）。
        applyTextContainer()
    }

    override fun onResume() {
        super.onResume()
        if (::glView.isInitialized) glView.onResume()
        applySystemUi()
    }

    // -- 黑屏 / 进后台 ⇄ 引擎挂起 -------------------------------------------
    // -- 浮动按键栏（v0.2.1 T7.2）--------------------------------------------
    //
    // 全部走已有的事件通道：方向键 = 移动鼠标光标；击打/右键 = 鼠标左右键；
    // 加速 = 键盘键（今天没有脚本级消费者，留给将来小游戏的 DLL 模拟）。

    private val inputPadEnabled: Boolean
        get() = getSharedPreferences(PREFS, MODE_PRIVATE)
            .getBoolean(KEY_INPUT_PAD_ON, false)

    private fun updateInputPadButtonLabel() {
        if (::inputPadButton.isInitialized) {
            inputPadButton.text = getString(
                if (inputPadEnabled) R.string.toggle_input_pad_on
                else R.string.toggle_input_pad_off)
        }
    }

    private fun setInputPadEnabled(enabled: Boolean) {
        getSharedPreferences(PREFS, MODE_PRIVATE).edit()
            .putBoolean(KEY_INPUT_PAD_ON, enabled).apply()
        updateInputOverlayVisibility()
        updateInputPadButtonLabel()
        if (!enabled) stopPadMove()
        log(
            if (enabled) "按键栏：开（方向键 = 上下左右 + 光标微推 / 击打 / 右键 / Ctrl）"
            else "按键栏：关"
        )
    }

    /**
     * 方向键的独立开关（v0.2.6）。
     *
     * 与「按键栏」解耦：关掉方向键之后右侧的动作键照旧可用（反之亦然）。
     * 但**打开方向键时会顺带打开按键栏** —— 否则浮层整体 GONE，按了开关屏幕上
     * 什么也不会出现，容易被当成"开关坏了"。
     */
    private fun setDpadEnabled(enabled: Boolean) {
        getSharedPreferences(PREFS, MODE_PRIVATE).edit()
            .putBoolean(KEY_DPAD_ON, enabled).apply()
        if (enabled && !inputPadEnabled) setInputPadEnabled(true)
        updateDpadButtonLabel()
        updateInputOverlayVisibility()
        if (!enabled) stopPadMove()
        log(
            if (enabled) "方向键：开（左下角十字键，按住持续移动）"
            else "方向键：关（右侧动作键不受影响）"
        )
    }

    /** 按键栏总开关与方向键开关叠加决定浮层/十字键的可见性。 */
    private fun updateInputOverlayVisibility() {
        if (::inputOverlay.isInitialized) {
            inputOverlay.visibility =
                if (inputPadEnabled) android.view.View.VISIBLE else android.view.View.GONE
        }
        if (::dpadView.isInitialized) {
            dpadView.visibility =
                if (dpadEnabled) android.view.View.VISIBLE else android.view.View.GONE
        }
    }

    private val dpadEnabled: Boolean
        get() = getSharedPreferences(PREFS, MODE_PRIVATE)
            .getBoolean(KEY_DPAD_ON, true)

    private fun updateDpadButtonLabel() {
        if (::dpadButton.isInitialized) {
            dpadButton.text = getString(
                if (dpadEnabled) R.string.toggle_dpad_on else R.string.toggle_dpad_off)
        }
    }

    /** 当前画面尺寸（宽, 高），来自 native 已呈现的帧。 */
    private fun frameSize(): Pair<Int, Int> {
        val packed = runCatching { NativeBridge.getFrameSize() }.getOrDefault(0)
        return (packed ushr 16).coerceAtLeast(1) to (packed and 0xFFFF).coerceAtLeast(1)
    }

    /** 虚拟光标：首次使用时从画面中心开始（RealLive 脚本读到的就是它的位置）。 */
    private fun ensureCursor() {
        if (cursorX >= 0f && cursorY >= 0f) return
        val (w, h) = frameSize()
        cursorX = w / 2f
        cursorY = h / 2f
    }

    /** 当前按住的方向键（0 = 没按住）。 */
    private var padRepeatKey = 0

    /**
     * 方向键 = 运动命令（v0.2.6）。按下同时做两件事：
     *   1) 发 RLKEY_UP/DOWN/LEFT/RIGHT —— 脚本与引擎的菜单导航读的是它
     *      （见 long_operations/pause_long_operation.cc 的上下选择）；
     *   2) 微推虚拟光标 —— 纯鼠标驱动的场面仍然要能用。
     * 按住每 60ms 重复一次；抬手补一个 key up，脚本才看得到边界。
     */
    private fun startPadMove(rlKey: Int, dx: Float, dy: Float) {
        stopPadMove()
        padRepeatKey = rlKey
        sendKey(rlKey, true)
        nudgeCursor(dx, dy)
        val step = object : Runnable {
            override fun run() {
                if (padRepeatKey != rlKey) return
                sendKey(rlKey, true)
                nudgeCursor(dx, dy)
                padRepeat = this
                padHandler.postDelayed(this, 60)
            }
        }
        padRepeat = step
        padHandler.postDelayed(step, 60)
    }

    private fun stopPadMove() {
        padRepeat?.let { padHandler.removeCallbacks(it) }
        padRepeat = null
        if (padRepeatKey != 0) {
            sendKey(padRepeatKey, false)
            padRepeatKey = 0
        }
    }

    /** 虚拟光标推一格（RealLive 脚本读到的鼠标位置）。 */
    private fun nudgeCursor(dx: Float, dy: Float) {
        ensureCursor()
        val (w, h) = frameSize()
        cursorX = (cursorX + dx).coerceIn(0f, (w - 1).toFloat())
        cursorY = (cursorY + dy).coerceIn(0f, (h - 1).toFloat())
        // 纯移动：buttons 必须是 0（以前传 1，等于告诉引擎"左键按着在移动"，
        // 日志里也会显示成 mouse=1 —— 与"方向键像左键"的观感一致）。
        runCatching { NativeBridge.touchEvent(TOUCH_MOVE, cursorX, cursorY, 0) }
    }

    /** 鼠标键：mask 1=左键 2=右键。按下/抬起分别投递，脚本才能看到"按住"这个状态。 */
    private fun sendMouseButton(mask: Int, pressed: Boolean) {
        ensureCursor()
        runCatching {
            NativeBridge.touchEvent(
                if (pressed) TOUCH_DOWN else TOUCH_UP, cursorX, cursorY, mask)
        }
    }

    private fun sendKey(rlKeyCode: Int, pressed: Boolean) {
        runCatching { NativeBridge.keyEvent(rlKeyCode, pressed) }
    }

    /** 滚轮：log（回想）在原生引擎里就是鼠标滚轮触发的，Android 端此前没有这条通路。 */
    private fun sendWheel(delta: Int) {
        runCatching { NativeBridge.wheelEvent(delta) }
    }

    //
    // 之前只有 onPause 停掉 GL 线程，引擎线程照样按 10ms 时间片推进字节码、音频也照样
    // 出声——表现就是「黑屏之后游戏还在跑」。现在屏幕熄灭或应用进后台就把引擎挂起
    // （不推进、不合成、不出声），回到前台原地继续。
    //
    // 两道保障：onStop/onStart 覆盖「应用被切走」，ACTION_SCREEN_OFF/ON 覆盖 MIUI 这类
    // 「Activity 仍然 started 但屏幕已熄灭」的厂商差异。
    private val screenReceiver = object : BroadcastReceiver() {
        override fun onReceive(context: Context?, intent: Intent?) {
            when (intent?.action) {
                Intent.ACTION_SCREEN_OFF -> setEngineSuspended(true)
                Intent.ACTION_SCREEN_ON -> setEngineSuspended(false)
            }
        }
    }

    override fun onStart() {
        super.onStart()
        visibleActivity = java.lang.ref.WeakReference(this)
        updateEngineButtonLabel()
        registerReceiver(screenReceiver, IntentFilter().apply {
            addAction(Intent.ACTION_SCREEN_OFF)
            addAction(Intent.ACTION_SCREEN_ON)
        })
        setEngineSuspended(false)
    }

    override fun onStop() {
        if (visibleActivity?.get() === this) visibleActivity = null
        setEngineSuspended(true)
        runCatching { unregisterReceiver(screenReceiver) }
        super.onStop()
    }

    /** 只在状态真的变化时过桥：onStop 与屏幕广播会重复报告同一件事。 */
    private fun setEngineSuspended(suspended: Boolean) {
        if (engineSuspended == suspended) return
        engineSuspended = suspended
        runCatching { NativeBridge.setEngineSuspended(suspended) }
            .onFailure { log("引擎挂起切换失败：${it.message}") }
    }

    override fun onPause() {
        if (::glView.isInitialized) glView.onPause()
        super.onPause()
    }

    // -- SAF 目录授权 ------------------------------------------------------

    // -- 文本容器（语言）开关 ----------------------------------------------
    //
    // 汉化容器是**另一个文件**（合并后的 Seen 归档），不能要求用户覆盖游戏目录里的
    // SEEN.TXT——那样就没法切回原版了。所以这里给一个显式开关 + 文件选择：
    // 开 = 引擎读用户指定的容器；关 = 读游戏目录里的 Seen.txt。
    // 注意：游戏目录里的 Seen####.txt 覆盖文件仍然优先于容器（补丁机制的既有语义）。

    /** 当前是否使用「指定文本容器」。 */
    private val textContainerEnabled: Boolean
        get() = getSharedPreferences(PREFS, MODE_PRIVATE)
            .getBoolean(KEY_CONTAINER_ON, false) && savedContainerPath() != null

    /** 所选容器在游戏目录里的相对路径（例如 "Seen-CN.TXT"）。 */
    private fun savedContainerPath(): String? =
        getSharedPreferences(PREFS, MODE_PRIVATE).getString(KEY_CONTAINER_PATH, null)

    private fun updateContainerButtonLabel() {
        if (::containerButton.isInitialized) {
            containerButton.text = getString(
                if (textContainerEnabled) R.string.toggle_text_container_on
                else R.string.toggle_text_container_off
            )
        }
    }

    /** 把当前开关状态推给 native：关 → 空串（用游戏目录 Seen.txt）。 */
    private fun applyTextContainer() {
        val path = if (textContainerEnabled) savedContainerPath() ?: "" else ""
        runCatching { NativeBridge.setTextContainerPath(path) }
            .onFailure { log("文本容器设置失败：${it.message}") }
        updateContainerButtonLabel()
    }

    private fun setTextContainerEnabled(enabled: Boolean) {
        if (enabled && savedContainerPath() == null) {
            log("还没有选择文本容器文件，先点「选择文本容器」。")
            return
        }
        getSharedPreferences(PREFS, MODE_PRIVATE).edit()
            .putBoolean(KEY_CONTAINER_ON, enabled).apply()
        applyTextContainer()
        log(
            if (enabled) "文本容器：开（${savedContainerPath()}）"
            else "文本容器：关（用游戏目录里的 Seen.txt）"
        )
    }

    /**
     * 选择文本容器：**不**调用系统文件选择器，直接在应用内列出游戏目录里的候选文件。
     *
     * 为什么不用 ACTION_OPEN_DOCUMENT：部分机型（本机 MIUI）在选择大文件时会把
     * 系统文件界面搞崩，而容器本来就应该和游戏数据放在一起。列目录走的是已经授权
     * 的 SAF 目录树（一次跨进程查询拿到全部条目），只有候选文件才去问一次大小。
     */
    private fun pickTextContainer() {
        if (listingContainers) return
        val treeUri = savedTreeUri()
        if (treeUri == null) {
            log("请先点“选择游戏目录”完成授权，才能列出候选容器。")
            return
        }
        // 列目录和查询大小都可能跨进程，慢速 provider 不应卡住游戏界面。
        listingContainers = true
        thread(name = "rlvm-containers") {
            val result = runCatching {
                val saf = SafFileSystem(applicationContext, treeUri)
                saf.listDirectory("").asSequence()
                    .filter { it.startsWith("F\t") }
                    .map { it.substring(2) }
                    .filter { isCandidateContainer(it) }
                    .map { it to saf.size(it) }
                    .sortedByDescending { it.second }
                    .toList()
            }
            runOnUiThread {
                listingContainers = false
                if (isFinishing || isDestroyed || visibleActivity?.get() !== this ||
                    treeUri != savedTreeUri()) return@runOnUiThread
                result.onSuccess { showContainers(it) }
                    .onFailure { log("读取文本容器失败：${it.message}") }
            }
        }
    }

    private fun showContainers(entries: List<Pair<String, Long>>) {
        if (entries.isEmpty()) {
            log("游戏目录里没有找到候选容器（*.TXT / *.BIN / *.DAT / *.EXE / Seen*）。")
            return
        }
        val labels = entries.map { (name, size) ->
            if (size > 0) "%s   (%.2f MB)".format(name, size / 1048576.0) else name
        }.toTypedArray()
        AlertDialog.Builder(this)
            .setTitle("选择文本容器")
            .setItems(labels) { _, which ->
                val name = entries[which].first
                getSharedPreferences(PREFS, MODE_PRIVATE).edit()
                    .putString(KEY_CONTAINER_PATH, name)
                    .putBoolean(KEY_CONTAINER_ON, true)
                    .apply()
                applyTextContainer()
                log("已选择文本容器：$name（已开启）")
            }
            .setNegativeButton("取消", null)
            .show()
    }

    /** 候选容器的名字规则：RL 的文本归档通常叫 Seen*.txt，或藏在这些扩展名里。 */
    private fun isCandidateContainer(name: String): Boolean {
        val lower = name.lowercase()
        return lower.startsWith("seen") ||
            lower.endsWith(".txt") || lower.endsWith(".bin") ||
            lower.endsWith(".dat") || lower.endsWith(".exe")
    }

    private fun engineBusy(): Boolean {
        if (!engineRunning) return false
        android.widget.Toast.makeText(this, "请先停止当前引擎，再切换游戏", android.widget.Toast.LENGTH_SHORT).show()
        return true
    }

    private fun pickDirectory() {
        if (engineBusy()) return
        val intent = Intent(Intent.ACTION_OPEN_DOCUMENT_TREE).apply {
            addFlags(
                Intent.FLAG_GRANT_READ_URI_PERMISSION or
                    Intent.FLAG_GRANT_WRITE_URI_PERMISSION or
                    Intent.FLAG_GRANT_PERSISTABLE_URI_PERMISSION
            )
        }
        @Suppress("DEPRECATION")
        startActivityForResult(intent, REQUEST_PICK_TREE)
    }

    @Deprecated("用 startActivityForResult 换取不引入 androidx 依赖（骨架刻意保持零第三方依赖）")
    override fun onActivityResult(requestCode: Int, resultCode: Int, data: Intent?) {
        super.onActivityResult(requestCode, resultCode, data)

        if (requestCode != REQUEST_PICK_TREE || engineBusy()) return

        val uri = data?.data
        if (resultCode != RESULT_OK || uri == null) {
            log("用户取消了目录选择。")
            return
        }

        // 持久化授权，应用重启后仍可访问（task.md T3.1 的要求）。
        val takeFlags = (data.flags and
            (Intent.FLAG_GRANT_READ_URI_PERMISSION or Intent.FLAG_GRANT_WRITE_URI_PERMISSION))
        if (takeFlags and Intent.FLAG_GRANT_READ_URI_PERMISSION == 0) {
            log("未获得目录读取权限，已保留原目录。")
            return
        }
        try {
            contentResolver.takePersistableUriPermission(uri, takeFlags)
        } catch (e: SecurityException) {
            log("无法持久化授权，本进程内临时使用该目录：${e.message}")
            temporaryTreeUri = uri
            runSafScenario()
            return
        }

        temporaryTreeUri = null
        getSharedPreferences(PREFS, MODE_PRIVATE).edit()
            .putString(KEY_TREE_URI, uri.toString())
            .apply()

        log("已授权目录：$uri")
        runSafScenario()
    }

    private fun savedTreeUri(): Uri? = temporaryTreeUri
        ?: getSharedPreferences(PREFS, MODE_PRIVATE).getString(KEY_TREE_URI, null)?.let(Uri::parse)

    // -- 三种运行方式 ------------------------------------------------------

    /** 通过 SAF 运行：需要先授权目录。 */
    private fun runSafScenario() {
        if (engineBusy()) return
        val treeUri = savedTreeUri()
        if (treeUri == null) {
            log("请先点“选择游戏目录”完成授权。")
            return
        }
        log("--- SAF 运行 ---")
        // 每次开引擎都同步一次文本容器设置：开关可能刚被切过。
        applyTextContainer()
        // 同理：把「事件牌：屏蔽/恢复」的当前状态同步给引擎（它是进程内的开关）。
        runCatching { NativeBridge.setMuteEveDisplay(muteEveDisplay) }
        // 音频分组增益也是进程内状态：每次开引擎同步一次。
        applyAudioMix()
        startEngine {
            val report = runCatching {
                NativeBridge.setSafBackend(SafFileSystem(applicationContext, treeUri))
                NativeBridge.runScenarioSaf(MAX_INSTRUCTIONS)
            }.getOrElse { "SAF run failed: ${it.stackTraceToString()}" }
            log(report)
        }
    }

    /** 走应用专属外部目录的普通路径，便于不依赖用户操作的自动化迭代。 */
    private fun runAppDirScenario() {
        if (engineBusy()) return
        val probeDir = File(getExternalFilesDir(null), "probe")
        log("--- 应用目录运行 (${probeDir.absolutePath}) ---")
        startEngine {
            val report = runCatching {
                buildString {
                    appendLine(NativeBridge.probeGameDir(probeDir.absolutePath))
                    append(NativeBridge.runScenario(probeDir.absolutePath, MAX_INSTRUCTIONS))
                }
            }.getOrElse { "probe failed: ${it.stackTraceToString()}" }
            log(report)
        }
    }

    // -- 辅助 --------------------------------------------------------------

    private fun startEngine(block: () -> Unit) {
        if (engineBusy()) return
        engineRunning = true
        updateEngineButtonLabel()
        thread(name = "rlvm-task") {
            try {
                block()
            } finally {
                runOnUiThread {
                    engineRunning = false
                    visibleActivity?.get()?.updateEngineButtonLabel()
                }
            }
        }
    }

    /** 展开/收起右侧栏（滑入滑出，不重建任何视图）。 */
    private fun togglePanel() {
        panelOpen = !panelOpen
        // 这里**不做** translationX 滑动动画：GLSurfaceView 是 SurfaceView，
        // 占的是独立 surface 层，用变换动画把普通视图移到它上面时窗口不会重新
        // 计算那块区域的绘制——真机表现就是"第一次展开时上面一半不渲染，点一下
        // 才画出来"（已复现并截图确认）。
        // 用 VISIBLE/GONE 会让视图树重新布局并完整重绘，彻底避免残留区域。
        panelScroll.visibility =
            if (panelOpen) android.view.View.VISIBLE else android.view.View.GONE
        rootView.requestLayout()
        rootView.invalidate()
    }

    /** 当前是否横屏（按实际配置判断，避免与持久化的期望值不一致）。 */
    private fun isLandscapeNow(): Boolean =
        resources.configuration.orientation == Configuration.ORIENTATION_LANDSCAPE

    /**
     * 横竖屏切换并持久化。
     *
     * 注意用 LANDSCAPE / PORTRAIT 而不是 SENSOR：明确指定方向才能让"按钮切换"
     * 与系统自动旋转不打架。想要跟随重力感应时，把 UNSPECIFIED 作为第三种状态。
     */
    private fun toggleOrientation() {
        val toLandscape = !isLandscapeNow()
        requestedOrientation = if (toLandscape) {
            ActivityInfo.SCREEN_ORIENTATION_LANDSCAPE
        } else {
            ActivityInfo.SCREEN_ORIENTATION_PORTRAIT
        }
        getSharedPreferences(PREFS, MODE_PRIVATE).edit()
            .putBoolean(KEY_LANDSCAPE, toLandscape).apply()
        log(if (toLandscape) "已切到横屏（隐藏状态栏）。" else "已切到竖屏。")
    }

    /**
     * 横屏时隐藏系统状态栏（沉浸式），竖屏恢复。
     *
     * 用 BEHAVIOR_SHOW_TRANSIENT_BARS_BY_SWIPE：从边缘下滑仍能临时唤出状态栏，
     * 避免用户被困在全屏里。
     */
    private fun applySystemUi() {
        val controller = window.insetsController ?: return
        if (isLandscapeNow()) {
            controller.hide(WindowInsets.Type.statusBars())
            controller.systemBarsBehavior =
                WindowInsetsController.BEHAVIOR_SHOW_TRANSIENT_BARS_BY_SWIPE
        } else {
            controller.show(WindowInsets.Type.statusBars())
        }
    }

    private fun fitModeLabel(mode: RlvmRenderer.FitMode): String = when (mode) {
        RlvmRenderer.FitMode.FIT -> "适配（黑边）"
        RlvmRenderer.FitMode.FILL_WIDTH -> "左右贴边"
        RlvmRenderer.FitMode.FILL_HEIGHT -> "上下贴边"
        RlvmRenderer.FitMode.STRETCH -> "拉伸铺满"
    }

    override fun onConfigurationChanged(newConfig: Configuration) {
        super.onConfigurationChanged(newConfig)
        // 横竖屏切换后重新应用沉浸式设置。
        applySystemUi()
    }

    /**
     * 把触摸事件换算成游戏帧坐标后投递给引擎。
     *
     * 返回 false（落在黑边上）时事件交给系统，避免把黑边内的触摸也当成游戏输入。
     */
    /** 硬件键盘转发（v0.2.5）：Android keycode → RLKEY_*（值取自
     *  systems/base/event_listener.h），走与触摸同一条 NativeBridge.keyEvent 通道。
     *  物理键盘/蓝牙键盘由此可用：Ctrl 按住 = 引擎的强制快进（原版 Ctrl 跳过），
     *  方向键 = 移动光标，Enter/Space = 推进，Esc = 菜单。 */
    override fun onKeyDown(keyCode: Int, event: KeyEvent): Boolean {
        val rl = rlKeyOf(keyCode)
        if (rl == 0) return super.onKeyDown(keyCode, event)
        if (event.repeatCount > 0) return true  // 自动重复不重发
        sendKey(rl, true)
        return true
    }

    override fun onKeyUp(keyCode: Int, event: KeyEvent): Boolean {
        val rl = rlKeyOf(keyCode)
        if (rl == 0) return super.onKeyUp(keyCode, event)
        sendKey(rl, false)
        return true
    }

    /** Android KeyEvent → RLVM 的 RLKEY_*。注意 RLVM/SDL 的方向键顺序：
     *  上273 下274 右275 左276；Shift 304/303、Ctrl 306/305。 */
    private fun rlKeyOf(keyCode: Int): Int = when (keyCode) {
        KeyEvent.KEYCODE_ESCAPE -> 27
        KeyEvent.KEYCODE_ENTER, KeyEvent.KEYCODE_NUMPAD_ENTER -> 13
        KeyEvent.KEYCODE_SPACE -> 32
        KeyEvent.KEYCODE_TAB -> 9
        KeyEvent.KEYCODE_DEL -> 8
        KeyEvent.KEYCODE_DPAD_UP -> 273
        KeyEvent.KEYCODE_DPAD_DOWN -> 274
        KeyEvent.KEYCODE_DPAD_RIGHT -> 275
        KeyEvent.KEYCODE_DPAD_LEFT -> 276
        KeyEvent.KEYCODE_CTRL_LEFT -> 306
        KeyEvent.KEYCODE_CTRL_RIGHT -> 305
        KeyEvent.KEYCODE_SHIFT_LEFT -> 304
        KeyEvent.KEYCODE_SHIFT_RIGHT -> 303
        else -> 0
    }

    private fun handleTouch(event: MotionEvent): Boolean {
        val action = when (event.actionMasked) {
            MotionEvent.ACTION_DOWN -> {
                downTimeMs = System.currentTimeMillis()
                longPress = false
                TOUCH_DOWN
            }
            MotionEvent.ACTION_MOVE -> TOUCH_MOVE
            MotionEvent.ACTION_UP -> {
                // 长按=右键 只有在开关打开时生效（v0.2.4：改成显式开关）。
                longPress = longPressRightClick &&
                    System.currentTimeMillis() - downTimeMs >= 400
                TOUCH_UP
            }
            MotionEvent.ACTION_CANCEL -> TOUCH_UP
            MotionEvent.ACTION_POINTER_DOWN, MotionEvent.ACTION_POINTER_UP -> return false
            else -> return false
        }

        val point = renderer.mapToFrame(event.x, event.y) ?: return false
        // 长按 = 鼠标右键（用来打开游戏菜单/退出），短按 = 左键。
        // 长按 = 右键（打开游戏菜单/退出），短按 = 左键（推进文字）。
        val buttons = if (action == TOUCH_UP && longPress) 2 else 1
        runCatching { NativeBridge.touchEvent(action, point.x, point.y, buttons) }
        return true
    }

    private var longPress = false
    private var downTimeMs = 0L

    // ---- v0.2.4 体验项：运行/停止一体化 + 长按右键开关 ------------------------

    /** 运行/停止按钮文案：引擎只有一个，不能并行，所以合成一个按钮。 */
    private fun updateEngineButtonLabel() {
        if (::engineToggleButton.isInitialized) {
            engineToggleButton.text = if (engineRunning) "停止引擎" else "运行引擎"
        }
    }

    private fun toggleEngine() {
        if (engineRunning) {
            NativeBridge.requestStop()
            log("已请求停止引擎（引擎线程会在循环尾部收尾）")
        } else {
            runSafScenario()
        }
    }

    private fun updateLongPressButtonLabel() {
        if (::longPressButton.isInitialized) {
            longPressButton.text = if (longPressRightClick) "长按右键：开" else "长按右键：关"
        }
    }

    /** 长按呼出右键的显式开关（持久化）。关掉后长按也只发左键，右键走按键栏。 */
    private fun toggleLongPressRightClick() {
        longPressRightClick = !longPressRightClick
        getSharedPreferences(PREFS, MODE_PRIVATE).edit()
            .putBoolean(KEY_LONG_PRESS_RIGHT, longPressRightClick).apply()
        updateLongPressButtonLabel()
        log(
            if (longPressRightClick) "长按=右键：开（短按仍是左键）"
            else "长按=右键：关（长按也只发左键；右键可用按键栏的「右键」按钮）"
        )
    }

    /**
     * 「事件牌：屏蔽/恢复」开关。
     *
     * 做什么：让引擎忽略 `objEveDisplay(…, display=1, …)` —— 也就是"事件牌/公告牌"的显示请求。
     *
     * 为什么要它：`PT_ANN01/02`、`PT_CALL00` 这类牌子由 `objEveDisplay` 驱动的
     * `DisplayMutator` 控制显示/隐藏；一旦触发它的脚本条件卡住（例如练习模式
     * `intD[72]=15..19 && intD[73]==0` 一直成立），脚本会**每帧重新显示**一次，
     * 于是"隐藏一帧"不管用 —— 只有从引擎侧屏蔽"显示"请求才洗得掉。
     * 见 app/src/main/cpp/android/app_log.h 的 SetLbMuteEveDisplay()。
     *
     * 形态：**常开开关**（持久化）。试过"1 秒自动恢复"的脉冲版，实测对脚本的重发节奏
     * 来说窗口太短、清不掉，按用户意见回滚成开关。
     * 代价：屏蔽期间不会再有新的公告/事件牌出现，菜单元素也会被一起压掉 —— 用完记得关。
     */
    private fun toggleMuteEveDisplay() {
        muteEveDisplay = !muteEveDisplay
        getSharedPreferences(PREFS, MODE_PRIVATE).edit()
            .putBoolean(KEY_MUTE_EVE, muteEveDisplay).apply()
        runCatching { NativeBridge.setMuteEveDisplay(muteEveDisplay) }
            .onFailure { log("事件牌屏蔽写入失败：${it.message}") }
        updateEveDisplayButtonLabel()
        log(
            if (muteEveDisplay) "事件牌：屏蔽（卡住的公告/事件牌会被洗掉，期间不再出现新的，菜单也会被压掉）"
            else "事件牌：恢复显示"
        )
    }

    private fun updateEveDisplayButtonLabel() {
        if (::eveDisplayButton.isInitialized) {
            eveDisplayButton.text =
                if (muteEveDisplay) "事件牌：屏蔽" else "事件牌：显示"
        }
    }

    // ---- UI「音频」面板 -------------------------------------------------------

    /** 展开/收起「音频」区（只是可见性切换；不重建视图）。 */
    private fun toggleAudioSection() {
        if (!::audioSection.isInitialized) return
        val show = audioSection.visibility != android.view.View.VISIBLE
        audioSection.visibility =
            if (show) android.view.View.VISIBLE else android.view.View.GONE
        updateAudioToggleLabel()
        rootView.requestLayout()
    }

    private fun updateAudioToggleLabel() {
        if (!::audioToggleButton.isInitialized) return
        val expanded = ::audioSection.isInitialized &&
            audioSection.visibility == android.view.View.VISIBLE
        audioToggleButton.text = if (expanded) "音频 ▾" else "音频 ▸"
    }

    /** 把三个量按当前开关折算成实际生效值（关 = 不干预）后交给引擎。 */
    private fun applyAudioMix() {
        val voice = if (audioVoiceOn) audioVoicePct else 100
        val bgm = if (audioBgmOn) audioBgmPct else 100
        val duck = if (audioDuckOn) audioDuckPct else 100
        runCatching { NativeBridge.setAudioMix(voice, bgm, duck) }
    }

    private fun persistAudioMix() {
        getSharedPreferences(PREFS, MODE_PRIVATE).edit()
            .putBoolean(KEY_AUDIO_VOICE_ON, audioVoiceOn)
            .putInt(KEY_AUDIO_VOICE_PCT, audioVoicePct)
            .putBoolean(KEY_AUDIO_BGM_ON, audioBgmOn)
            .putInt(KEY_AUDIO_BGM_PCT, audioBgmPct)
            .putBoolean(KEY_AUDIO_DUCK_ON, audioDuckOn)
            .putInt(KEY_AUDIO_DUCK_PCT, audioDuckPct)
            .apply()
    }

    /**
     * 重建「音频」区的三行。每行 = 名称 + 开关按钮 + 滑杆。
     *
     * 直接整段重建（而不是维持一堆控件引用）是因为它最多三行、交互频率很低，
     * 开关与数值的联动逻辑也就只有一份。
     */
    private fun rebuildAudioSection() {
        if (!::audioSection.isInitialized) return
        audioSection.removeAllViews()
        fun addRow(label: String, pct: Int, on: Boolean,
                   onToggle: (Boolean) -> Unit, onPct: (Int) -> Unit) {
            val head = LinearLayout(this@MainActivity).apply {
                orientation = LinearLayout.HORIZONTAL
            }
            head.addView(
                TextView(this@MainActivity).apply {
                    text = "$label　${if (on) pct else 0}%"
                    setTextColor(0xFFFFFFFF.toInt())
                },
                LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f))
            head.addView(Button(this@MainActivity).apply {
                text = if (on) "开" else "关"
                setOnClickListener { onToggle(!on) }
            })
            val bar = SeekBar(this@MainActivity).apply {
                max = 100
                progress = pct
                setOnSeekBarChangeListener(object : SeekBar.OnSeekBarChangeListener {
                    override fun onProgressChanged(sb: SeekBar?, p: Int, fromUser: Boolean) {
                        if (fromUser) onPct(p)
                    }
                    override fun onStartTrackingTouch(sb: SeekBar?) {}
                    override fun onStopTrackingTouch(sb: SeekBar?) {}
                })
            }
            audioSection.addView(head)
            audioSection.addView(bar)
        }
        addRow("语音", audioVoicePct, audioVoiceOn, { audioVoiceOn = it; audioChanged() },
               { audioVoicePct = it; audioChanged() })
        addRow("BGM", audioBgmPct, audioBgmOn, { audioBgmOn = it; audioChanged() },
               { audioBgmPct = it; audioChanged() })
        addRow("人声时 BGM 降到", audioDuckPct, audioDuckOn,
               { audioDuckOn = it; audioChanged() }, { audioDuckPct = it; audioChanged() })
    }

    /** 任何一项变化：持久化 → 立刻生效 → 刷新那一行的显示。 */
    private fun audioChanged() {
        persistAudioMix()
        applyAudioMix()
        rebuildAudioSection()
    }

    private fun log(text: String) {
        val stamp = java.text.SimpleDateFormat("HH:mm:ss", java.util.Locale.US)
            .format(java.util.Date())
        val line = "[$stamp] $text"
        runOnUiThread {
            output.text = "${output.text}\n$line"
        }
        runCatching { logFile.appendText("$line\n") }
    }

    /** 启动时把日志文件末尾读回面板（重启后还能看到刚才发生了什么）。 */
    private fun restoreLogFromFile() {
        val tail = runCatching {
            if (logFile.exists()) logFile.readText().takeLast(64 * 1024) else ""
        }.getOrDefault("")
        if (tail.isNotEmpty()) {
            output.text = "……（上次运行留下的日志）\n$tail"
        }
    }

    private fun showLogOverlay(show: Boolean) {
        logOverlay.visibility = if (show) android.view.View.VISIBLE else android.view.View.GONE
    }

    private fun copyLogToClipboard() {
        runCatching {
            val cm = getSystemService(Context.CLIPBOARD_SERVICE)
                as android.content.ClipboardManager
            cm.setPrimaryClip(android.content.ClipData.newPlainText("rlvm-log", output.text))
            "日志已复制到剪贴板（${output.text.length} 字）"
        }.onSuccess { log(it) }.onFailure { log("复制日志失败：${it.message}") }
    }

    private fun clearLog() {
        runCatching { logFile.writeText("") }
        output.text = ""
        log("日志已清空")
    }

    private fun updateMovTestButtonLabel() {
        movTestButton.text = if (movTestEnabled) "影片自测：开" else "影片自测：关"
    }

    /**
     * 影片自测开关（v0.2.3）：打开后写 `mov_test=OP00` 到诊断文件，下次点
     * 「运行 SAF 引擎」时引擎启动就自动播 MOV/OP00.mpg（.mpg 是游戏自己的影片）。
     * 目的：游戏自己的触发点在脚本 SEEN514（OP 场景），跑不到那里时也能验证上屏。
     */
    private fun toggleMovTest() {
        movTestEnabled = !movTestEnabled
        val ok = runCatching {
            writeDiagSwitch("mov_test", if (movTestEnabled) "OP00" else null)
            true
        }.getOrDefault(false)
        updateMovTestButtonLabel()
        when {
            !ok -> log("影片自测开关写入失败（诊断文件不可写？）")
            movTestEnabled -> log("影片自测已开：下次「运行 SAF 引擎」启动时会自动播 MOV/OP00.mpg")
            else -> log("影片自测已关：影片只在游戏脚本调用 movPlayEx 时播（SEEN514）")
        }
    }

    /** 读诊断开关（rlvm-diag.txt）的值；不存在返回空串。 */
    private fun readDiagSwitch(key: String): String {
        val dir = getExternalFilesDir(null) ?: return ""
        return runCatching {
            File(dir, "rlvm-diag.txt").readLines()
                .firstOrNull { it.startsWith("$key=") }
                ?.substringAfter("=")?.trim().orEmpty()
        }.getOrDefault("")
    }

    /** 改诊断开关：只动这一行，其它行原样保留；value = null 表示删掉这一行。 */
    private fun writeDiagSwitch(key: String, value: String?) {
        val dir = getExternalFilesDir(null) ?: return
        val f = File(dir, "rlvm-diag.txt")
        val lines = if (f.exists()) f.readLines().toMutableList() else mutableListOf()
        lines.removeAll { it.startsWith("$key=") }
        if (value != null) lines.add("$key=$value")
        f.writeText(lines.joinToString("\n") + "\n")
    }
}
