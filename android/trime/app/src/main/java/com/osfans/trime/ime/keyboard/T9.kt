/*
 * SPDX-FileCopyrightText: 2026 1zumiii
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

package com.osfans.trime.ime.keyboard

/**
 * 九键拼音的按键层：数字键 2～9 发给 Rime，由方案的拼写规则（核心 logic/t9.h，设置页写入）解码。
 * 这里只做三件 Rime 不管的事：拼音栏（数字串开头能拼出的音节）、选音节后改写输入码、编码栏按首选的拼音显示。
 * 都是纯函数，不碰 Android，单测见 T9Test。
 */
object T9 {
    /** 拼音栏最多列几项（键盘左列三格） */
    const val SLOTS = 3

    /**
     * 白霜词库的全部音节（与核心 shuangpin.cpp 的 kSyllables 相同，单测核对），按雾凇 8105 字表与基础词库里各音节的词频之和从高到低排，
     * 同码的音节常用的在前：64 先列 ni 再列 mi
     */
    val SYLLABLES: List<String> = (
        "shi yi ji zhi de you li bu ren jian wei qi zhong zai zi gong wu da guo xiang xing yu fa ye di zhe " +
        "ge jing xian xi shang dao xin hui jia jie yuan fu cheng shu wo ke sheng chu fang xiao jin zhu shou " +
        "tong zheng le guan hua ying jiang dian he quan qing jiu yao chang si ta jiao qu shen yan zuo ti er " +
        "bao mei ban wen ju dong yong xue min du ming ze lai fen xia hao liang yin zhan gao huo hai bei dan " +
        "wang qian she zhang bi dui mian cai ru hu ci ding xie nian bian zhuan dai fan ni an duo tian chan " +
        "hou yang san men biao ben fei xu suo neng shuo na gu lian pin yue nei shui lu ba kai tou wan liu " +
        "dang ping gan ma mu zu tai kan ling zhen bing tu gui gai mo tiao zui huan su nan lv guang feng ran " +
        "che zhao cha gou dou chi wai shan jue bai hen zong zhou zhuang duan chuan deng yun lao kong ri qiu " +
        "liao ting ya zao luo kou qiang mi ce pai que bo lei shao rong chong xun xuan geng pei cun lun kuai " +
        "ai tan qun cong hang jun pian han pi se me chuang kao man zhei te can xiu nv tui chao qin lin lan " +
        "mao mai gang bie tao rang gei song sui la suan nong kuan zou lie e diao hong kuang ku huang a pu " +
        "zeng zhun sha gen tuo qie re po pan ceng tie nin en chen meng long tang piao tuan cao hun lou bang " +
        "dei chun eng ruan cuo shuang qiao hei xiong nao kang chou zhai ka zen sai nai pao cang peng lang " +
        "miao niu mou huai zhuo leng ruo rou kuo ning pa sun ou dun ao zan mang zha heng shun cu lve zhui ha " +
        "gua kun shai juan wa guai o za luan pang nu zun bin fou reng shei die kui sou shuai zang zhua rao " +
        "cui ken fo teng chai nuo niao sa niang chui run kua shua sao rui pen ne gun mie sang nuan qia sen " +
        "qiong diu beng tun zuan ca nang ga keng ang nie zei nen cou weng lia tei seng cuan nve chuo pou " +
        "jiong shuan pie chuai miu zhuai yo cen chua dia lo kei cei ei den nou biang fiao rua nue nun"
    ).split(' ')

    private val rank: Map<String, Int> = SYLLABLES.withIndex().associate { it.value to it.index }

    private const val MAP = "22233344455566677778889999"

    /** 字母对应的数字键；不是小写字母时返回 null */
    fun digitOf(c: Char): Char? = if (c in 'a'..'z') MAP[c - 'a'] else null

    fun isDigitKey(c: Char) = c in '2'..'9'

    /** 数字码：小写字母换成数字，数字 2～9 原样，其他字符丢掉 */
    fun code(s: String): String = buildString {
        for (c in s) {
            val d = digitOf(c)
            if (d != null) append(d) else if (isDigitKey(c)) append(c)
        }
    }

    /** 每个键上的字母，[KeySpec] 的标签用 */
    val LETTERS = mapOf('2' to "ABC", '3' to "DEF", '4' to "GHI", '5' to "JKL", '6' to "MNO", '7' to "PQRS", '8' to "TUV", '9' to "WXYZ")

    /** 部分选词：编码栏开头选好的字 [text]，它在输入码里占前 [inputLength] 个字符（核心先上屏一段时输入码只剩后面，为 0） */
    data class Partial(val text: String, val inputLength: Int)

    private fun isKeyChar(c: Char) = c in 'a'..'z' || c in 'A'..'Z' || c in '0'..'9' || c == '\'' || c == ' ' || c == 'ü'

    /**
     * 编码栏是“选好的字 + 还没确认的按键”时返回 [Partial]，否则 null。只看编码栏本身：高亮 Suzu 候选时核心把选择起点改成 0，靠不住。
     * 编码栏和输入码从末尾逐字符往前对（跳过空格和撇号），对得上的是还没确认的按键，第一个对不上的字符起往前是选好的字，
     * 所以“卡拉OK”“3D”这类以英文或数字结尾的词不会被当成按键。输入码先对完、编码栏前面却还是数字时两边对不上，返回 null
     */
    fun partial(raw: String, preedit: String): Partial? {
        var cut = preedit.length
        var i = raw.length
        while (cut > 0) {
            val c = preedit[cut - 1]
            if (c == ' ' || c == '\'') {
                cut--
                continue
            }
            var j = i
            while (j > 0 && raw[j - 1] == '\'') j--
            if (j == 0 || !isKeyChar(c) || raw[j - 1].lowercaseChar() != c.lowercaseChar()) break
            cut--
            i = j - 1
        }
        if (cut == 0 || cut == preedit.length) return null
        if (i == 0 && isDigitKey(preedit[cut - 1])) return null
        // 停在了选好的字和按键之间的空格上：空格不属于选好的字
        val text = preedit.substring(0, cut).trimEnd(' ', '\'')
        val tail = preedit.substring(cut)
        if (text.isEmpty() || tail.none { isKeyChar(it) && it != ' ' && it != '\'' }) return null
        return Partial(text, i)
    }

    /** 输入码里第一段还没定下来的数字：[start, end) */
    fun pendingRun(raw: String): IntRange? {
        val start = raw.indexOfFirst { isDigitKey(it) }
        if (start < 0) return null
        var end = start
        while (end < raw.length && isDigitKey(raw[end])) end++
        return start until end
    }

    /**
     * 拼音栏：第一段数字开头能对上的整音节，长的在前，同长按常用程度；之后是首键的几个字母（定声母或简拼用）。
     * 输入码里没有数字时为空
     */
    fun options(raw: String, limit: Int = 12): List<String> {
        val run = pendingRun(raw) ?: return emptyList()
        val digits = raw.substring(run.first, run.last + 1)
        val sylls = SYLLABLES.filter { s -> s.length <= digits.length && digits.startsWith(code(s)) && s.length > 1 }
            .sortedWith(compareBy<String>({ -it.length }, { rank[it] ?: Int.MAX_VALUE }))
        val letters = LETTERS.getValue(digits[0]).lowercase().map { it.toString() }
        return (sylls + letters).distinct().take(limit)
    }

    /**
     * 选了拼音栏的 [option]：把第一段数字开头对应的几个数字换成字母，其余原样。
     * Rime 的拼写里字母和数字不混排，字母段与后面的数字段自然断开，不需要补隔音符
     */
    fun pick(raw: String, option: String): String? {
        val run = pendingRun(raw) ?: return null
        val n = option.length
        if (n == 0 || run.first + n > run.last + 1) return null
        if (raw.substring(run.first, run.first + n) != code(option)) return null
        return raw.substring(0, run.first) + option + raw.substring(run.first + n)
    }

    /** 注释是候选的拼音（核心在九键下保留拼写提示）：只有小写字母、空格和隔音符 */
    fun isPinyin(comment: String?): Boolean =
        !comment.isNullOrEmpty() && comment.any { it in 'a'..'z' } && comment.all { it in 'a'..'z' || it == ' ' || it == '\'' }

    /** AI 标志：Suzu 模型 ◇◈、万象语法模型 ❖，后面可跟表示暗标记的 U+FE0E */
    private fun isBadge(c: Char) = c == '◇' || c == '◈' || c == '❖' || c == '\uFE0E'

    /** 注释里的拼音（去掉 AI 标志后整段是拼音时），否则 null。模型参与的候选注释是“拼音 + 标志”，如 wo❖ */
    fun pinyinOf(comment: String?): String? = comment?.filterNot(::isBadge)?.trim()?.takeIf(::isPinyin)

    /** 九键下拼音注释要隐藏：拼音注释换成只剩 AI 标志（没有标志时为 null），其他注释原样 */
    fun hidePinyin(comment: String?): String? =
        if (pinyinOf(comment) == null) comment else comment!!.filter(::isBadge).ifEmpty { null }

    /**
     * 编码栏显示：首选的拼音能对上输入码开头一段时，这一段显示成拼音，后面没对上的按键原样跟在后面（如 shu ru 88）。
     * 对不上（拼音栏选的字母和首选读音不一致、没有拼音注释）时返回 null，照常显示 Rime 的编码。
     * 开了模糊音时首选读音和按键会对不上（42 是 ha，首选“发”读 fa）：这时给了 Rime 切好音节的编码 [preedit]
     * （如 64 42），就按音节逐个对应，见 [bySyllable]
     */
    fun display(raw: String, pinyin: String?, preedit: String? = null): String? {
        if (!isPinyin(pinyin) || raw.none { isDigitKey(it) }) return null
        val py = pinyin!!.trim()
        return byKeys(raw, py) ?: preedit?.let { bySyllable(it, py) }
    }

    private fun byKeys(raw: String, py: String): String? {
        val want = py.filter { it in 'a'..'z' }
        // 逐个按键对拼音字母：数字比数字码，字母（拼音栏定下的）比字母本身；隔音符和空格跳过
        var i = 0
        var j = 0
        while (i < raw.length && j < want.length) {
            val k = raw[i]
            if (k == '\'' || k == ' ') { i++; continue }
            val ok = if (isDigitKey(k)) digitOf(want[j]) == k else k == want[j] || (k == 'v' && want[j] == 'u') || (k == 'u' && want[j] == 'v')
            if (!ok) return null
            i++
            j++
        }
        if (j < want.length) return null
        val rest = raw.substring(i).trimStart('\'', ' ')
        return if (rest.isEmpty()) py else "$py $rest"
    }

    /**
     * 模糊音时按音节对应：Rime 编码里的每段数字是一个音节，首选拼音的音节按顺序替换前几段，多出的数字段原样跟在后面。
     * 只在各段都是数字、且每段长度与对应拼音音节吻合（允许差 1 位平翘舌/前后鼻音，排除单键简拼补全）时才替换，
     * 避免没开模糊音按 644 时把未按完的 4 显示成 hao。
     */
    private fun bySyllable(preedit: String, py: String): String? {
        val segs = preedit.split(' ', '\'').filter { it.isNotEmpty() }
        val syl = py.split(' ', '\'').filter { it.isNotEmpty() }
        if (segs.isEmpty() || syl.size > segs.size || segs.any { s -> s.any { !isDigitKey(it) } }) return null
        for (i in syl.indices) {
            val dLen = segs[i].length
            val sLen = syl[i].length
            if ((dLen == 1 && sLen > 1) || dLen + 1 < sLen) return null
        }
        return (syl + segs.drop(syl.size)).joinToString(" ")
    }
}
