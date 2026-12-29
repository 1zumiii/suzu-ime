/*
 * SPDX-FileCopyrightText: 2015 - 2026 Rime community
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

package com.osfans.trime.ui.setup

import com.osfans.trime.ui.common.themeColor
import android.widget.LinearLayout
import android.graphics.drawable.GradientDrawable
import android.app.PendingIntent
import android.content.Intent
import android.os.Bundle
import android.view.View
import android.widget.Button
import androidx.activity.enableEdgeToEdge
import com.osfans.trime.ui.common.SheetButton
import com.osfans.trime.ui.common.settingsSheet
import androidx.core.app.NotificationCompat
import androidx.core.os.bundleOf
import androidx.core.view.ViewCompat
import androidx.core.view.WindowInsetsCompat
import androidx.core.view.isGone
import androidx.fragment.app.Fragment
import androidx.appcompat.app.AppCompatActivity
import androidx.lifecycle.lifecycleScope
import androidx.viewpager2.adapter.FragmentStateAdapter
import androidx.viewpager2.widget.ViewPager2
import com.osfans.trime.R
import com.osfans.trime.databinding.ActivitySetupBinding
import com.osfans.trime.suzu.settings.PleromaPageDrawable
import com.osfans.trime.ui.main.MainActivity
import com.osfans.trime.ui.setup.SetupPage.Companion.firstUndonePage
import com.osfans.trime.ui.setup.SetupPage.Companion.isLastPage
import com.osfans.trime.util.appContext
import com.osfans.trime.util.createNotificationChannel
import com.osfans.trime.util.startActivity
import com.osfans.trime.util.toast
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.launch
import kotlinx.coroutines.withContext
import splitties.systemservices.notificationManager

class SetupActivity : AppCompatActivity() {
    private lateinit var viewPager: ViewPager2
    private lateinit var binding: ActivitySetupBinding

    private lateinit var skipButton: Button
    private lateinit var prevButton: Button
    private lateinit var nextButton: Button


    fun refreshCurrentFragment() {
        val fragment = supportFragmentManager.findFragmentByTag("f${viewPager.currentItem}")
        (fragment as? SetupFragment)?.sync()
    }

    private fun completeSetup() {
        SetupPage.markDecided()
        // 引导里已经介绍过联合推理，回到设置时不再弹介绍
        com.osfans.trime.suzu.settings.PleromaIntro.markSeen()
        com.osfans.trime.ui.main.studio.StudioIntro.markSeen()
        startActivity<MainActivity>()
        finish()
    }

    companion object {
        private var shown = false
        private const val CHANNEL_ID = "setup"
        private const val NOTIFY_ID = 87463

        fun shouldShowUp() = !shown && (SetupPage.hasUndonePage() || !SetupPage.optionalDecided())
    }

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        enableEdgeToEdge()
        window.setBackgroundDrawable(PleromaPageDrawable(this))
        binding = ActivitySetupBinding.inflate(layoutInflater)
        ViewCompat.setOnApplyWindowInsetsListener(binding.root) { _, windowInsets ->
            val sysBars = windowInsets.getInsets(WindowInsetsCompat.Type.systemBars())
            binding.root.setPadding(
                sysBars.left,
                sysBars.top,
                sysBars.right,
                sysBars.bottom,
            )
            windowInsets
        }
        setContentView(binding.root)
        skipButton = binding.skipButton.apply {
            text = getString(R.string.setup__skip)
            setOnClickListener {
                settingsSheet(
                    icon = "alert_circle_outline",
                    title = getString(R.string.setup__skip),
                    // 键盘还没启用时说明这一点，而不是提模型下载
                    message = getString(if (SetupPage.hasUndonePage()) R.string.setup__skip_hint_keyboard else R.string.setup__skip_hint),
                    confirm = SheetButton(getString(R.string.setup__skip_hint_yes), ::completeSetup),
                    cancel = getString(R.string.setup__skip_hint_no),
                ).show()
            }
        }
        prevButton =
            binding.prevButton.apply {
                text = getString(R.string.setup__prev)
                setOnClickListener { viewPager.currentItem -= 1 }
            }
        nextButton =
            binding.nextButton.apply {
                setOnClickListener {
                    if (viewPager.currentItem != SetupPage.entries.size - 1) {
                        viewPager.currentItem += 1
                    } else {
                        completeSetup()
                    }
                }
            }
        viewPager = binding.viewpager
        viewPager.adapter = Adapter()
        viewPager.registerOnPageChangeCallback(
            object : ViewPager2.OnPageChangeCallback() {
                override fun onPageSelected(position: Int) = updateButtons()
            },
        )
        // Skip to undone page（转屏重建时 ViewPager2 会恢复用户所在的页，不再跳）
        if (savedInstanceState == null) firstUndonePage()?.let { viewPager.currentItem = it.ordinal }
        updateButtons()
        shown = true
        createNotificationChannel(
            CHANNEL_ID,
            appContext.getString(R.string.setup_channel),
        )
    }

    /** 顶部的步骤进度条：已完成和当前步用主色，其余用浅色 */
    private fun renderStepBar() {
        val bar = binding.stepBar
        val d = resources.displayMetrics.density
        bar.removeAllViews()
        SetupPage.entries.forEachIndexed { i, page ->
            val on = i <= viewPager.currentItem || page.isDone()
            bar.addView(
                View(this).apply {
                    background = GradientDrawable().apply {
                        setColor(themeColor(if (on) androidx.appcompat.R.attr.colorPrimary else com.google.android.material.R.attr.colorSurfaceVariant))
                        cornerRadius = 2 * d
                    }
                },
                LinearLayout.LayoutParams(0, (4 * d).toInt(), 1f).apply {
                    if (i > 0) marginStart = (6 * d).toInt()
                },
            )
        }
    }

    fun updateButtons() {
        renderStepBar()
        val allDone = !SetupPage.hasUndonePage()
        val isFirstPage = viewPager.currentItem == 0
        val isLastPage = viewPager.currentItem.isLastPage()

        prevButton.isGone = isFirstPage
        skipButton.isGone = allDone
        nextButton.text = getString(if (isLastPage) R.string.done else R.string.setup__next)
        nextButton.isGone = isLastPage && !allDone
    }

    override fun onWindowFocusChanged(hasFocus: Boolean) {
        super.onWindowFocusChanged(hasFocus)
        if (!hasFocus) return
        for (fragment in supportFragmentManager.fragments) {
            if (fragment.isVisible) (fragment as? SetupFragment)?.sync()
        }
        updateButtons()
    }

    override fun onPause() {
        // 用户点了跳过（页面正在关闭）或只是转屏时不提醒
        if (!isFinishing && !isChangingConfigurations && SetupPage.hasUndonePage()) {
            NotificationCompat
                .Builder(this, CHANNEL_ID)
                .setSmallIcon(R.drawable.ic_trime_status)
                .setContentTitle(getText(R.string.trime_app_name))
                .setContentText(getText(R.string.setup__notify_hint))
                .setPriority(NotificationCompat.PRIORITY_HIGH)
                .setContentIntent(
                    PendingIntent.getActivity(
                        this,
                        0,
                        Intent(this, javaClass),
                        PendingIntent.FLAG_IMMUTABLE,
                    ),
                ).setAutoCancel(true)
                .build()
                .let { notificationManager.notify(NOTIFY_ID, it) }
        }
        super.onPause()
    }

    override fun onResume() {
        notificationManager.cancel(NOTIFY_ID)
        super.onResume()
    }

    private inner class Adapter : FragmentStateAdapter(this) {
        override fun getItemCount(): Int = SetupPage.entries.size

        override fun createFragment(position: Int): Fragment = SetupFragment().apply {
            arguments = bundleOf("page" to SetupPage.entries[position])
        }
    }
}
