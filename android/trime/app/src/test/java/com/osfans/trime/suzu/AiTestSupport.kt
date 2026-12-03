// SPDX-FileCopyrightText: 2026 1zumiii
//
// SPDX-License-Identifier: GPL-3.0-or-later

package com.osfans.trime.suzu

import android.content.Context
import android.content.ContextWrapper
import android.content.Intent
import android.content.ServiceConnection
import com.osfans.trime.TrimeApplication
import org.robolectric.annotation.Implementation
import org.robolectric.annotation.Implements
import org.robolectric.annotation.RealObject
import org.robolectric.shadow.api.Shadow
import org.robolectric.shadows.ShadowApplication

internal class AiBindingTestContext(base: Context) : ContextWrapper(base) {
    lateinit var connection: ServiceConnection
        private set
    var bindCount = 0
        private set

    override fun getApplicationContext(): Context = this

    override fun bindService(service: Intent, conn: ServiceConnection, flags: Int): Boolean {
        connection = conn
        bindCount++
        return true
    }

    override fun unbindService(conn: ServiceConnection) = Unit
}

@Implements(TrimeApplication::class)
class TrimeApplicationStartupShadow : ShadowApplication() {
    @RealObject
    private lateinit var application: TrimeApplication

    @Implementation
    protected fun onCreate() {
        // Robolectric does not run the AndroidX Startup provider before Application.onCreate.
        Class.forName("splitties.init.AppCtxKt").getMethod("injectAsAppCtx", Context::class.java).invoke(null, application)
        Shadow.directlyOn<Any?, TrimeApplication>(application, TrimeApplication::class.java, "onCreate")
    }
}
