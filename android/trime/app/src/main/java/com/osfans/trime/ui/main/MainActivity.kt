/*
 * SPDX-FileCopyrightText: 2015 - 2025 Rime community
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

package com.osfans.trime.ui.main

import androidx.core.content.edit

import androidx.preference.PreferenceManager

import android.content.Intent
import android.content.res.Configuration
import android.graphics.Color
import android.graphics.drawable.GradientDrawable
import android.graphics.drawable.LayerDrawable
import android.os.Bundle
import android.view.Menu
import android.view.MenuItem
import android.view.ViewGroup
import androidx.activity.enableEdgeToEdge
import com.osfans.trime.suzu.settings.PleromaTheme
import com.osfans.trime.suzu.settings.PleromaPageDrawable
import androidx.annotation.Keep
import com.osfans.trime.data.prefs.PreferenceDelegate
import androidx.activity.viewModels
import androidx.appcompat.app.AppCompatActivity
import androidx.appcompat.app.AppCompatDelegate
import androidx.appcompat.graphics.drawable.DrawerArrowDrawable
import androidx.core.view.MenuItemCompat
import androidx.core.view.ViewCompat
import androidx.core.view.WindowCompat
import androidx.core.view.WindowInsetsAnimationCompat
import androidx.core.view.WindowInsetsCompat
import androidx.core.view.forEach
import androidx.core.view.updateLayoutParams
import androidx.lifecycle.lifecycleScope
import androidx.navigation.NavController
import androidx.navigation.NavDestination.Companion.hasRoute
import androidx.navigation.fragment.NavHostFragment
import com.google.android.material.bottomsheet.BottomSheetDialog
import com.google.android.material.color.MaterialColors
import com.hjq.permissions.Permission
import com.hjq.permissions.XXPermissions
import com.osfans.trime.BuildConfig
import com.osfans.trime.R
import com.osfans.trime.daemon.launchOnReady
import com.osfans.trime.data.prefs.AppPrefs
import com.osfans.trime.data.soundeffect.SoundEffectManager
import com.osfans.trime.databinding.ActivityMainBinding
import com.osfans.trime.suzu.AppUpdater
import com.osfans.trime.suzu.migration.LegacyPackageMigration
import com.osfans.trime.ui.common.SheetButton
import com.osfans.trime.ui.common.mdi
import com.osfans.trime.ui.common.settingsSheet
import com.osfans.trime.ui.common.themeColor
import com.osfans.trime.suzu.settings.PleromaIntro
import com.osfans.trime.ui.setup.SetupActivity
import com.osfans.trime.util.item
import com.osfans.trime.util.parcelable
import com.osfans.trime.util.startActivity
import kotlinx.coroutines.launch
import splitties.dimensions.dp
import splitties.views.topPadding

class MainActivity : AppCompatActivity() {
    private val viewModel: MainViewModel by viewModels()

    private val uiMode by AppPrefs.defaultInstance().advanced.uiMode

    private lateinit var navController: NavController
    private lateinit var updateItem: MenuItem
    private var testInputMode = 0
    private var testInputSheet: BottomSheetDialog? = null
    private val legacyMigration = LegacyPackageMigration(this) {
        viewModel.rime.launchOnReady { it.deploy() }
    }

    internal fun showLegacyMigration(replaceExisting: Boolean = false) = legacyMigration.show(replaceExisting)

    private var pleromaTheme = false

    /** 界面模式随时可能在别的页面里改（偏好设置、联合推理切换），统一在这里生效 */
    @Keep
    private val onUiModeChange = PreferenceDelegate.OnChangeListener<AppPrefs.Advanced.UiMode> { _, v ->
        if ((v == AppPrefs.Advanced.UiMode.PLEROMA) != pleromaTheme) {
            AppCompatDelegate.setDefaultNightMode(PleromaTheme.nightMode(v))
            recreate()
        } else {
            AppCompatDelegate.setDefaultNightMode(PleromaTheme.nightMode(v))
        }
    }

    override fun onCreate(savedInstanceState: Bundle?) {
        AppCompatDelegate.setDefaultNightMode(PleromaTheme.nightMode(uiMode))
        // Pleroma 主题只有深色：配色换成暮紫，页面背景画几何纹理
        pleromaTheme = uiMode == AppPrefs.Advanced.UiMode.PLEROMA
        if (pleromaTheme) setTheme(R.style.Theme_TrimeAppTheme_Pleroma)
        AppPrefs.defaultInstance().advanced.uiMode.registerOnChangeListener(onUiModeChange)
        super.onCreate(savedInstanceState)
        if (LegacyPackageMigration.shouldOffer(this)) {
            legacyMigration.show()
            return
        }
        if (SetupActivity.shouldShowUp()) {
            startActivity<SetupActivity>()
            finish()
            return
        }
        enableEdgeToEdge()
        val binding = ActivityMainBinding.inflate(layoutInflater)
        ViewCompat.setOnApplyWindowInsetsListener(binding.root) { _, windowInsets ->
            val systemBars = windowInsets.getInsets(WindowInsetsCompat.Type.systemBars())
            val ime = windowInsets.getInsets(WindowInsetsCompat.Type.ime())
            binding.root.updateLayoutParams<ViewGroup.MarginLayoutParams> {
                leftMargin = systemBars.left
                rightMargin = systemBars.right
                bottomMargin = maxOf(systemBars.bottom, ime.bottom)
            }
            binding.mainToolbar.root.topPadding = systemBars.top
            windowInsets
        }
        ViewCompat.setWindowInsetsAnimationCallback(
            binding.root,
            object : WindowInsetsAnimationCompat.Callback(DISPATCH_MODE_STOP) {
                override fun onProgress(
                    insets: WindowInsetsCompat,
                    runningAnimations: List<WindowInsetsAnimationCompat?>,
                ): WindowInsetsCompat {
                    val systemBars = insets.getInsets(WindowInsetsCompat.Type.systemBars())
                    val ime = insets.getInsets(WindowInsetsCompat.Type.ime())
                    binding.root.updateLayoutParams<ViewGroup.MarginLayoutParams> {
                        bottomMargin = maxOf(systemBars.bottom, ime.bottom)
                    }
                    return insets
                }
            },
        )
        // Material 3 的顶栏与页面同色，状态栏图标跟随深浅色
        val night = pleromaTheme ||
            (resources.configuration.uiMode and Configuration.UI_MODE_NIGHT_MASK) == Configuration.UI_MODE_NIGHT_YES
        WindowCompat.getInsetsController(window, window.decorView).apply {
            isAppearanceLightStatusBars = !night
            isAppearanceLightNavigationBars = !night
        }

        setContentView(binding.root)
        if (pleromaTheme) {
            // 层次来自背景：窗口铺几何纹理，顶栏透明，卡片在主题里是半透明的
            window.setBackgroundDrawable(PleromaPageDrawable(this))
            binding.mainToolbar.root.background = null
            binding.mainToolbar.toolbar.background = null
        }
        // 子页面显示返回箭头；主页用列表里的大标题，顶栏不显示标题和箭头
        val backIcon =
            DrawerArrowDrawable(this).apply {
                progress = 1f
                color = MaterialColors.getColor(binding.mainToolbar.toolbar, com.google.android.material.R.attr.colorOnSurface)
            }
        binding.mainToolbar.toolbar.navigationIcon = backIcon
        // show menu icon and other action icons on toolbar
        // don't use `setSupportActionBar(binding.toolbar)` here,
        // because navController would change toolbar title, we need to control it by ourselves
        setupToolbarMenu(binding.mainToolbar.toolbar.menu)
        navController = binding.navHostFragment.getFragment<NavHostFragment>().navController
        navController.graph = NavigationRoute.createGraph(navController)
        binding.mainToolbar.toolbar.setNavigationOnClickListener {
            // prevent navigate up when child fragment has enabled `OnBackPressedCallback`
            if (onBackPressedDispatcher.hasEnabledCallbacks()) {
                onBackPressedDispatcher.onBackPressed()
                return@setNavigationOnClickListener
            }
            // "minimize" the activity if we can't go back
            navController.navigateUp() || onSupportNavigateUp() || moveTaskToBack(false)
        }
        viewModel.toolbarTitle.observe(this) {
            binding.mainToolbar.toolbar.title = it
        }
        navController.addOnDestinationChangedListener { _, dest, _ ->
            val isMain = dest.hasRoute<NavigationRoute.Main>()
            viewModel.setToolbarTitle(if (isMain) "" else dest.label?.toString().orEmpty())
            binding.mainToolbar.toolbar.subtitle = ""
            binding.mainToolbar.toolbar.navigationIcon = if (isMain) null else backIcon
        }

        supportActionBar?.setDisplayHomeAsUpEnabled(true)
        processIntent(intent)
        if (savedInstanceState == null) checkNotificationPermission()
        // 升级上来的老用户不走引导，弹一次联合推理介绍
        if (savedInstanceState == null) {
            PleromaIntro.showIfNeeded(this) {
                navController.popBackStack(NavigationRoute.Main, false)
                navController.navigate(NavigationRoute.Models)
            }
        }
    }

    // 放在 onStart：从后台回到设置也会检查，上次断网失败的检查能在联网后补上。成功后 24 小时内不再请求
    override fun onStart() {
        super.onStart()
        lifecycleScope.launch {
            AppUpdater.autoCheck(this@MainActivity)
            refreshUpdateItem()
        }
    }

    override fun onNewIntent(intent: Intent) {
        super.onNewIntent(intent)
        if (::navController.isInitialized) processIntent(intent) else setIntent(intent)
    }

    private fun processIntent(intent: Intent?) {
        if (intent?.getBooleanExtra(EXTRA_PREVIEW_UPDATE, false) == true) {
            intent.removeExtra(EXTRA_PREVIEW_UPDATE)
            AppUpdater.showPreview(this, lifecycleScope)
        }
        val action = intent?.action ?: return
        when (action) {
            Intent.ACTION_MAIN -> if (SetupActivity.shouldShowUp()) {
                startActivity<SetupActivity>()
            }

            Intent.ACTION_RUN -> {
                val route = intent.parcelable<NavigationRoute>(EXTRA_SETTINGS_ROUTE) ?: return
                navController.popBackStack(NavigationRoute.Main, false)
                navController.navigate(route)
            }
        }
    }

    private fun setupToolbarMenu(menu: Menu) {
        val deploy = menu.item(R.string.deploy, showAsAction = true) {
            viewModel.rime.launchOnReady { it.deploy() }
        }.apply { icon = mdi("refresh", toolbarIconColor()) }
        updateItem = menu.item(R.string.suzu_update_check, showAsAction = true) {
            showAppUpdates(allowSkip = true)
        }
        refreshUpdateItem()
        val optionMenuItems = listOf(
            deploy,
            updateItem,
            menu.item(R.string.test_input) {
                if (testInputSheet?.isShowing != true) {
                    testInputSheet = showTestInputSheet(testInputMode) { testInputMode = it }
                        .apply { setOnDismissListener { testInputSheet = null } }
                }
            },
            menu.item(R.string.developer) {
                navController.navigate(NavigationRoute.Developer)
            },
            menu.item(R.string.about) {
                navController.navigate(NavigationRoute.About)
            },
        )
        optionMenuItems.forEach { item ->
            viewModel.topOptionsMenu.observe(this) { enabled ->
                item.isVisible = enabled
            }
        }
        menu.item(R.string.edit, showAsAction = true) {
            viewModel.toolbarEditButtonOnClickListener.value?.invoke()
        }.apply {
            icon = mdi("pencil_outline", toolbarIconColor())
            viewModel.toolbarEditButtonVisible.observe(this@MainActivity) {
                isVisible = it
            }
        }
        menu.item(R.string.delete, showAsAction = true) {
            viewModel.toolbarDeleteButtonOnClickListener.value?.invoke()
        }.apply {
            icon = mdi("delete_outline", toolbarIconColor())
            viewModel.toolbarDeleteButtonOnClickListener.observe(this@MainActivity) {
                isVisible = it != null
            }
        }
        menu.forEach { item ->
            // show menu item on demand
            item.isVisible = false
        }
    }

    private fun toolbarIconColor() = themeColor(com.google.android.material.R.attr.colorOnSurfaceVariant)

    private fun refreshUpdateItem() {
        // 先弹旧版迁移提示时 onCreate 提前返回，顶栏菜单还没建
        if (!::updateItem.isInitialized) return
        val version = AppUpdater.availableVersion(this)
        val download = mdi("download_outline", toolbarIconColor())
        updateItem.icon = if (version == null) {
            download
        } else {
            val dot = GradientDrawable().apply {
                shape = GradientDrawable.OVAL
                setColor(Color.rgb(233, 51, 62))
            }
            LayerDrawable(arrayOf(download, dot)).apply {
                setLayerInset(1, dp(17), dp(17), 0, 0)
            }
        }
        MenuItemCompat.setContentDescription(
            updateItem,
            if (version == null) getString(R.string.suzu_update_check) else getString(R.string.suzu_update_available, version),
        )
    }

    fun showAppUpdates(allowSkip: Boolean = false) {
        AppUpdater.manualCheck(this, lifecycleScope, allowSkip, ::refreshUpdateItem)
    }

    override fun onDestroy() {
        AppPrefs.defaultInstance().advanced.uiMode.unregisterOnChangeListener(onUiModeChange)
        super.onDestroy()
    }

    override fun onResume() {
        super.onResume()
        SoundEffectManager.init()
    }

    override fun onStop() {
        super.onStop()
        testInputSheet?.dismiss()
    }

    private fun checkNotificationPermission() {
        val prefs = PreferenceManager.getDefaultSharedPreferences(this)
        // 只问一次：用户点过取消或拒绝后不再每次打开设置都弹，需要时可到系统设置里开
        if (XXPermissions.isGranted(this, Permission.POST_NOTIFICATIONS) || prefs.getBoolean(NOTIFICATION_ASKED, false)) {
            return
        } else {
            prefs.edit { putBoolean(NOTIFICATION_ASKED, true) }
            settingsSheet(
                icon = "bell_outline",
                title = getString(R.string.notification_permission_title),
                message = getString(R.string.notification_permission_message),
                cancel = getString(android.R.string.cancel),
                confirm = SheetButton(getString(R.string.grant_permission)) {
                    XXPermissions
                        .with(this)
                        .permission(Permission.POST_NOTIFICATIONS)
                        .request(null)
                },
            ).show()
        }
    }

    companion object {
        private const val NOTIFICATION_ASKED = "suzu_notification_permission_asked"
        const val EXTRA_SETTINGS_ROUTE = "${BuildConfig.APPLICATION_ID}.EXTRA_SETTINGS_ROUTE"
        /** 用内置的发布说明预览更新弹窗：adb shell am start -n <包名>/com.osfans.trime.ui.main.MainActivity --ez suzu_preview_update true */
        const val EXTRA_PREVIEW_UPDATE = "suzu_preview_update"
    }
}
