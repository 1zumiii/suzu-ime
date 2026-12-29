// SPDX-FileCopyrightText: 2026 1zumiii
//
// SPDX-License-Identifier: GPL-3.0-or-later

package com.osfans.trime.data.theme

import android.graphics.Bitmap
import android.graphics.BitmapFactory
import com.osfans.trime.data.prefs.AppPrefs
import com.osfans.trime.data.prefs.AppPrefs.Keyboard.BackgroundMode
import com.osfans.trime.util.appContext
import kotlinx.serialization.Serializable
import kotlinx.serialization.json.Json
import timber.log.Timber
import java.io.File
import java.util.UUID

/** 用户自己保存的预设。[style] 的 image 只用来记取景和深浅，图片在 [KeyboardPresets.picture] */
@Serializable
data class UserPreset(val id: String, val name: String, val style: KeyboardStyle)

/**
 * 用户预设的存取。样式存在偏好里，跟着设置备份走；背景原图和缩略图每个预设各存一份，不进备份。
 * 键盘用的仍是 [KeyboardImage] 那一份，使用预设时再裁过去，所以改动或删除预设不影响正在用的外观。
 */
object KeyboardPresets {
    /** 当前外观不属于任何预设（用着的预设被删掉了）。空的是还没有记过，见 [adopt] */
    const val NONE = "-"
    const val MAX_COUNT = 8
    private const val THUMB_WIDTH = 360
    private val ID = Regex("[0-9a-z]{1,40}")
    private val json = Json { ignoreUnknownKeys = true }

    private val dir get() = File(appContext.filesDir, "keyboard/presets")

    fun picture(id: String) = File(dir, "$id.jpg")

    private fun thumbFile(id: String) = File(dir, "$id.thumb.jpg")

    fun thumb(id: String): Bitmap? = thumbFile(id).takeIf { it.exists() }?.let { BitmapFactory.decodeFile(it.path) }

    /** 按保存的先后排列。备份可能来自别处，编号要能当文件名，数值要在范围内 */
    fun all(prefs: AppPrefs.Keyboard): List<UserPreset> {
        val text = prefs.userPresets.getValue()
        if (text.isEmpty()) return emptyList()
        return runCatching { json.decodeFromString<List<UserPreset>>(text) }
            .onFailure { Timber.w(it, "Cannot read keyboard presets") }
            .getOrDefault(emptyList())
            .filter { ID.matches(it.id) }
            .distinctBy { it.id }
            .map { it.copy(style = it.style.coerced()) }
    }

    private fun write(prefs: AppPrefs.Keyboard, list: List<UserPreset>) = prefs.userPresets.setValue(json.encodeToString(list))

    fun newId(): String = UUID.randomUUID().toString().replace("-", "")

    /**
     * 新增或更新一个预设。样式用图片时存下原图 [original]（[source] 是它所在的文件，有就直接复制）和取景后的缩略图。
     * 图片存不下或已满 [MAX_COUNT] 个时返回 false，原来的预设不动。
     */
    fun put(prefs: AppPrefs.Keyboard, preset: UserPreset, original: Bitmap? = null, source: File? = null, ratio: Float = 1f): Boolean {
        val list = all(prefs)
        val exists = list.any { it.id == preset.id }
        if (!exists && list.size >= MAX_COUNT) return false
        val target = picture(preset.id)
        val saved = runCatching {
            if (preset.style.background == BackgroundMode.IMAGE) {
                requireNotNull(original)
                dir.mkdirs()
                when {
                    source == null || !source.exists() -> KeyboardImage.write(original, target)
                    source != target -> copy(source, target)
                }
                KeyboardImage.write(KeyboardImage.render(original, KeyboardImage.crop(preset.style.image), ratio, THUMB_WIDTH), thumbFile(preset.id))
            } else {
                deleteImages(preset.id)
            }
        }.onFailure { Timber.w(it, "Cannot save keyboard preset") }.isSuccess
        if (!saved) return false
        write(prefs, if (exists) list.map { if (it.id == preset.id) preset else it } else list + preset)
        return true
    }

    fun rename(prefs: AppPrefs.Keyboard, id: String, name: String) = write(prefs, all(prefs).map { if (it.id == id) it.copy(name = name) else it })

    /** 正在用它时外观不变，只是不再属于哪个预设 */
    fun remove(prefs: AppPrefs.Keyboard, id: String) {
        write(prefs, all(prefs).filter { it.id != id })
        if (prefs.activePreset.getValue() == id) prefs.activePreset.setValue(NONE)
        deleteImages(id)
    }

    /** 有预设之前就调好的外观存成一个预设 */
    fun adopt(prefs: AppPrefs.Keyboard, name: String): UserPreset? {
        val preset = UserPreset(newId(), name, KeyboardStyle.from(prefs))
        val source = KeyboardImage.originalSource().takeIf { preset.style.background == BackgroundMode.IMAGE }
        val original = source?.let { BitmapFactory.decodeFile(it.path) }
        val ratio = KeyboardImage.bitmap(preset.style.copy(blur = 0))?.let { it.height.toFloat() / it.width } ?: 1f
        if (!put(prefs, preset, original, source, ratio)) return null
        prefs.activePreset.setValue(preset.id)
        return preset
    }

    /** 从 [base] 起一个没用过的名字：雾蓝 → 雾蓝 2 → 雾蓝 3 */
    fun freeName(base: String, taken: Collection<String>): String {
        if (base !in taken) return base
        val stem = base.replace(Regex("\\s+\\d+$"), "")
        return generateSequence(2) { it + 1 }.map { "$stem $it" }.first { it !in taken }
    }

    private fun copy(from: File, to: File) {
        val temp = File(to.path + ".tmp")
        from.copyTo(temp, overwrite = true)
        check(temp.renameTo(to))
    }

    private fun deleteImages(id: String) {
        picture(id).delete()
        thumbFile(id).delete()
    }
}
