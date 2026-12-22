// SPDX-License-Identifier: GPL-3.0-or-later

package com.osfans.trime.receiver

import android.app.ActivityManager
import android.content.BroadcastReceiver
import android.content.ComponentName
import android.content.Context
import android.content.Intent
import android.os.Build
import android.os.Process
import android.provider.Settings
import android.util.Log
import android.view.inputmethod.InputMethodManager
import com.osfans.trime.ime.core.TrimeInputMethodService
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.delay
import kotlinx.coroutines.launch

// 覆盖安装时系统可能取消主进程的启动，却仍在等它完成输入法绑定。
// 从独立进程给正常重绑留出时间，之后只检查一次。不主动启动服务或切换输入法。
class ImeUpdateReceiver : BroadcastReceiver() {
    override fun onReceive(context: Context, intent: Intent) {
        if (intent.action != Intent.ACTION_MY_PACKAGE_REPLACED) return
        val app = context.applicationContext
        val pending = goAsync()
        CoroutineScope(Dispatchers.IO).launch {
            try {
                delay(1000)
                val ime = ComponentName(app, TrimeInputMethodService::class.java)
                val selected = if (Build.VERSION.SDK_INT >= 34) {
                    val manager = app.getSystemService(Context.INPUT_METHOD_SERVICE) as InputMethodManager
                    manager.currentInputMethodInfo?.id
                } else {
                    Settings.Secure.getString(app.contentResolver, Settings.Secure.DEFAULT_INPUT_METHOD)
                }
                val activity = app.getSystemService(Context.ACTIVITY_SERVICE) as ActivityManager
                val running = activity.runningAppProcesses.orEmpty().filter { it.uid == Process.myUid() }
                if (needsImeRecovery(selected, ime.flattenToShortString(), app.applicationInfo.processName, running.map { it.processName })) {
                    app.sendBroadcast(Intent(app, ImeProcessReceiver::class.java))
                }
            } catch (e: RuntimeException) {
                Log.w("SuzuUpdate", "Cannot check input method after update", e)
            } finally {
                pending.finish()
            }
        }
    }
}

internal fun needsImeRecovery(selected: String?, ime: String, main: String, processes: List<String>): Boolean =
    selected == ime && main !in processes

// 系统投递显式广播时会启动主进程，已有的系统绑定由 TrimeInputMethodService.onCreate 接手。
// 这里不能创建额外的引擎会话，否则会绕过输入法服务的生命周期。
class ImeProcessReceiver : BroadcastReceiver() {
    override fun onReceive(context: Context, intent: Intent) {
        Log.i("SuzuUpdate", "IME process restarted after package replacement")
    }
}
