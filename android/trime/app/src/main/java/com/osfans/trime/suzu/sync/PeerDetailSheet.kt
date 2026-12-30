/*
 * SPDX-FileCopyrightText: 2026 1zumiii
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

package com.osfans.trime.suzu.sync

import android.content.Context
import android.graphics.Typeface
import android.util.TypedValue
import android.view.Gravity
import android.view.View
import android.view.ViewGroup.LayoutParams.MATCH_PARENT
import android.view.ViewGroup.LayoutParams.WRAP_CONTENT
import android.widget.FrameLayout
import android.widget.ImageView
import android.widget.LinearLayout
import android.widget.TextView
import androidx.core.view.ViewCompat
import androidx.core.view.isVisible
import androidx.core.widget.NestedScrollView
import com.google.android.material.bottomsheet.BottomSheetBehavior
import com.google.android.material.bottomsheet.BottomSheetDialog
import com.google.android.material.bottomsheet.BottomSheetDragHandleView
import com.google.android.material.button.MaterialButton
import com.google.android.material.materialswitch.MaterialSwitch
import com.osfans.trime.R
import com.osfans.trime.suzu.sync.webdav.SuzuOffline
import com.osfans.trime.ui.common.mdi
import com.osfans.trime.ui.common.themeColor
import com.google.android.material.R as MR

/** 已配对设备的详情底部弹窗：同步选项开关、发送 WebDAV 设置与解除配对 */
internal class PeerDetailSheet(
    ctx: Context,
    val peerId: String,
    private val onForget: (SuzuSync.Peer) -> Unit,
    private val onDismissed: () -> Unit,
) : SyncSheet(ctx) {
    private val dialog = BottomSheetDialog(ctx)
    private var binding = false

    private lateinit var userdbSwitch: MaterialSwitch
    private lateinit var coldSwitch: MaterialSwitch
    private lateinit var recentSwitch: MaterialSwitch
    private lateinit var mappingSwitch: MaterialSwitch
    private var configSwitch: MaterialSwitch? = null
    private lateinit var offerCard: LinearLayout
    private lateinit var offerBtn: MaterialButton

    private fun divider() =
        View(ctx).apply {
            setBackgroundColor(ctx.themeColor(MR.attr.colorOutlineVariant))
            layoutParams =
                LinearLayout.LayoutParams(MATCH_PARENT, maxOf(1, dp(1) / 2)).apply {
                    marginStart = dp(16)
                    marginEnd = dp(16)
                }
        }

    private fun switchRow(
        titleRes: Int,
        summaryText: CharSequence? = null,
        onToggle: (Boolean) -> Unit,
    ): Pair<LinearLayout, MaterialSwitch> {
        val sw =
            MaterialSwitch(ctx).apply {
                setOnCheckedChangeListener { _, checked -> if (!binding) onToggle(checked) }
            }
        val texts =
            LinearLayout(ctx).apply {
                orientation = LinearLayout.VERTICAL
                addView(
                    TextView(ctx).apply {
                        setText(titleRes)
                        setTextAppearance(MR.style.TextAppearance_Material3_BodyLarge)
                        setTextColor(ctx.themeColor(MR.attr.colorOnSurface))
                    },
                )
                if (!summaryText.isNullOrEmpty()) {
                    addView(
                        TextView(ctx).apply {
                            text = summaryText
                            setTextAppearance(MR.style.TextAppearance_Material3_BodySmall)
                            setTextColor(ctx.themeColor(MR.attr.colorOnSurfaceVariant))
                            setPadding(0, dp(2), 0, 0)
                        },
                    )
                }
            }
        val row =
            LinearLayout(ctx).apply {
                orientation = LinearLayout.HORIZONTAL
                gravity = Gravity.CENTER_VERTICAL
                setPadding(dp(16), dp(12), dp(16), dp(12))
                addView(texts, LinearLayout.LayoutParams(0, WRAP_CONTENT, 1f).apply { marginEnd = dp(12) })
                addView(sw)
            }
        return row to sw
    }

    fun show(state: SuzuSync.State): BottomSheetDialog? {
        val peer = state.peers.firstOrNull { it.id == peerId } ?: return null

        val primary = ctx.themeColor(androidx.appcompat.R.attr.colorPrimary)
        val header =
            LinearLayout(ctx).apply {
                orientation = LinearLayout.HORIZONTAL
                gravity = Gravity.CENTER_VERTICAL
                val iconTile =
                    FrameLayout(ctx).apply {
                        background = rounded(withAlpha(primary, if (isNight) 0x26 else 0x1A), 10)
                        addView(
                            ImageView(ctx).apply {
                                setImageDrawable(ctx.mdi(platformIcon(peer.platform), primary, 20))
                            },
                            FrameLayout.LayoutParams(dp(20), dp(20), Gravity.CENTER),
                        )
                    }
                val titleCol =
                    LinearLayout(ctx).apply {
                        orientation = LinearLayout.VERTICAL
                        addView(
                            TextView(ctx).apply {
                                text = peer.name.ifEmpty { peer.id }
                                setTextAppearance(MR.style.TextAppearance_Material3_TitleMedium)
                                setTypeface(typeface, Typeface.BOLD)
                                setTextColor(ctx.themeColor(MR.attr.colorOnSurface))
                                ViewCompat.setAccessibilityHeading(this, true)
                            },
                        )
                        addView(
                            TextView(ctx).apply {
                                setText(if (peer.host) R.string.suzu_sync_role_host_tag else R.string.suzu_sync_role_client_tag)
                                setTextAppearance(MR.style.TextAppearance_Material3_BodySmall)
                                setTextColor(ctx.themeColor(MR.attr.colorOnSurfaceVariant))
                            },
                        )
                    }
                val closeBtn =
                    ImageView(ctx).apply {
                        scaleType = ImageView.ScaleType.CENTER
                        setImageDrawable(ctx.mdi("close", withAlpha(ctx.themeColor(MR.attr.colorOnSurfaceVariant), 0xB3), 16))
                        contentDescription = ctx.getString(android.R.string.cancel)
                        val tv = TypedValue()
                        ctx.theme.resolveAttribute(android.R.attr.selectableItemBackgroundBorderless, tv, true)
                        setBackgroundResource(tv.resourceId)
                        setOnClickListener { dialog.dismiss() }
                    }
                addView(iconTile, LinearLayout.LayoutParams(dp(36), dp(36)).apply { marginEnd = dp(12) })
                addView(titleCol, LinearLayout.LayoutParams(0, WRAP_CONTENT, 1f).apply { marginEnd = dp(8) })
                addView(closeBtn, LinearLayout.LayoutParams(dp(32), dp(32)))
            }

        val optionsLabel =
            TextView(ctx).apply {
                setText(R.string.suzu_sync_options)
                setTextAppearance(MR.style.TextAppearance_Material3_LabelMedium)
                setTextColor(ctx.themeColor(MR.attr.colorOnSurfaceVariant))
                setPadding(dp(4), 0, dp(4), dp(6))
            }

        val (rUserdb, sUserdb) = switchRow(R.string.suzu_sync_userdb) { SuzuSync.setUserdb(peer.id, it) }
        val (rCold, sCold) = switchRow(R.string.suzu_sync_cold, ctx.getString(R.string.suzu_sync_cold_summary)) { SuzuSync.setCold(peer.id, it) }
        val (rRecent, sRecent) = switchRow(R.string.suzu_sync_recent) { SuzuSync.setRecent(peer.id, it) }
        val (rMapping, sMapping) = switchRow(R.string.suzu_sync_mapping, ctx.getString(R.string.suzu_sync_mapping_summary)) { SuzuSync.setMapping(peer.id, it) }
        userdbSwitch = sUserdb
        coldSwitch = sCold
        recentSwitch = sRecent
        mappingSwitch = sMapping

        val optionsCard =
            LinearLayout(ctx).apply {
                orientation = LinearLayout.VERTICAL
                background = rounded(fieldFill, 16, subtleStroke, 0.75f)
                addView(rUserdb)
                addView(divider())
                addView(rCold)
                addView(divider())
                addView(rRecent)
                addView(divider())
                addView(rMapping)
                addView(divider())
                if (peer.host) {
                    val (rCfg, sCfg) =
                        switchRow(
                            R.string.suzu_sync_config_send_to,
                            ctx.getString(R.string.suzu_sync_config_host_summary, peer.name),
                        ) { SuzuSync.setConfig(peer.id, it) }
                    configSwitch = sCfg
                    addView(rCfg)
                } else {
                    addView(
                        LinearLayout(ctx).apply {
                            orientation = LinearLayout.VERTICAL
                            setPadding(dp(16), dp(12), dp(16), dp(12))
                            addView(
                                TextView(ctx).apply {
                                    setText(R.string.suzu_sync_config)
                                    setTextAppearance(MR.style.TextAppearance_Material3_BodyLarge)
                                    setTextColor(ctx.themeColor(MR.attr.colorOnSurface))
                                },
                            )
                            addView(
                                TextView(ctx).apply {
                                    text = ctx.getString(R.string.suzu_sync_config_client_summary, peer.name)
                                    setTextAppearance(MR.style.TextAppearance_Material3_BodySmall)
                                    setTextColor(ctx.themeColor(MR.attr.colorOnSurfaceVariant))
                                    setPadding(0, dp(2), 0, 0)
                                },
                            )
                        },
                    )
                }
            }

        offerBtn =
            MaterialButton(ctx, null, MR.attr.materialButtonTonalStyle).apply {
                setText(R.string.suzu_webdav_offer_send)
                minHeight = dp(40)
                setOnClickListener { SuzuOffline.sendOffer(ctx.applicationContext, peer.id) }
            }
        offerCard =
            LinearLayout(ctx).apply {
                orientation = LinearLayout.HORIZONTAL
                gravity = Gravity.CENTER_VERTICAL
                setPadding(dp(16), dp(12), dp(12), dp(12))
                background = rounded(fieldFill, 16, subtleStroke, 0.75f)
                addView(
                    ImageView(ctx).apply { setImageDrawable(ctx.mdi("cloud_upload_outline")) },
                    LinearLayout.LayoutParams(dp(22), dp(22)).apply { marginEnd = dp(12) },
                )
                addView(
                    LinearLayout(ctx).apply {
                        orientation = LinearLayout.VERTICAL
                        addView(
                            TextView(ctx).apply {
                                setText(R.string.suzu_webdav)
                                setTextAppearance(MR.style.TextAppearance_Material3_BodyLarge)
                                setTextColor(ctx.themeColor(MR.attr.colorOnSurface))
                            },
                        )
                        addView(
                            TextView(ctx).apply {
                                setText(R.string.suzu_webdav_offer_summary)
                                setTextAppearance(MR.style.TextAppearance_Material3_BodySmall)
                                setTextColor(ctx.themeColor(MR.attr.colorOnSurfaceVariant))
                                setPadding(0, dp(2), 0, 0)
                            },
                        )
                    },
                    LinearLayout.LayoutParams(0, WRAP_CONTENT, 1f).apply { marginEnd = dp(10) },
                )
                addView(offerBtn)
            }

        val forgetBtn =
            MaterialButton(ctx, null, androidx.appcompat.R.attr.borderlessButtonStyle).apply {
                text = ctx.danger(ctx.getString(R.string.suzu_sync_forget))
                setOnClickListener {
                    dialog.dismiss()
                    SuzuSync.state.value.peers.firstOrNull { it.id == peerId }?.let(onForget)
                }
            }

        val content =
            LinearLayout(ctx).apply {
                orientation = LinearLayout.VERTICAL
                setPadding(dp(20), 0, dp(20), dp(20))
                addView(header, LinearLayout.LayoutParams(MATCH_PARENT, WRAP_CONTENT))
                addView(optionsLabel, LinearLayout.LayoutParams(MATCH_PARENT, WRAP_CONTENT).apply { topMargin = dp(16) })
                addView(optionsCard, LinearLayout.LayoutParams(MATCH_PARENT, WRAP_CONTENT))
                addView(offerCard, LinearLayout.LayoutParams(MATCH_PARENT, WRAP_CONTENT).apply { topMargin = dp(12) })
                addView(
                    forgetBtn,
                    LinearLayout.LayoutParams(WRAP_CONTENT, WRAP_CONTENT).apply {
                        topMargin = dp(12)
                        gravity = Gravity.START
                    },
                )
            }

        val root =
            LinearLayout(ctx).apply {
                orientation = LinearLayout.VERTICAL
                addView(BottomSheetDragHandleView(ctx))
                addView(
                    NestedScrollView(ctx).apply {
                        clipToPadding = false
                        addView(content)
                    },
                    LinearLayout.LayoutParams(MATCH_PARENT, WRAP_CONTENT),
                )
            }

        dialog.setContentView(root)
        dialog.behavior.state = BottomSheetBehavior.STATE_EXPANDED
        dialog.behavior.skipCollapsed = true
        dialog.setOnDismissListener { onDismissed() }
        update(state)
        dialog.show()
        return dialog
    }

    fun update(state: SuzuSync.State) {
        val peer = state.peers.firstOrNull { it.id == peerId }
        if (peer == null) {
            dialog.dismiss()
            return
        }
        binding = true
        if (userdbSwitch.isChecked != peer.userdb) userdbSwitch.isChecked = peer.userdb
        if (coldSwitch.isChecked != peer.cold) coldSwitch.isChecked = peer.cold
        if (recentSwitch.isChecked != peer.recent) recentSwitch.isChecked = peer.recent
        if (mappingSwitch.isChecked != peer.mapping) mappingSwitch.isChecked = peer.mapping
        configSwitch?.let { if (it.isChecked != peer.config) it.isChecked = peer.config }
        binding = false

        val canOffer = SuzuOffline.supported && SuzuOffline.view.value.canOffer
        offerCard.isVisible = canOffer
        if (canOffer) {
            val sending = state.busy[peer.id] == "offer"
            offerBtn.setText(if (sending) R.string.suzu_webdav_offer_sending else R.string.suzu_webdav_offer_send)
            offerBtn.isEnabled = peer.id !in state.busy && state.nearby.any { it.id == peer.id }
        }
    }

    fun dismiss() {
        dialog.setOnDismissListener(null)
        dialog.dismiss()
    }
}
