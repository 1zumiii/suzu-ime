-- ai_rerank_filter.lua — 本地小模型按上文重排候选（rime-llm-rerank 的 macOS 移植）
-- 原项目：zhanghaozhecn/rime-llm-rerank（署名许可，作者 zhanghaozhecn）；
--       两阶段（四字 = 两个两字词）与全拼适配取自其 Windows 侧修改版。
-- 在 engine/filters 增加 - lua_filter@*ai_rerank_filter（放在最后，uniquifier 之后）
-- 开关：方案开关 ai_rerank。关闭时直接透传，不取尽候选、不加载模型。
-- 上文：经 _G.ai_rerank_context_get 取得。默认是本会话内上屏的词（由 ai_rerank_processor 维护）；挂载了
--       ai_rerank_app_ctx 时优先用应用里光标前的文字（密码框、无痕模式不读），读不到再退回上屏的词。上文只在内存里。
-- 隐私：本文件默认不写含输入内容的文件。debug_latency: true 时只写 输入长度|毫秒|推理次数。
--       选词统计、训练语料与回放数据默认关闭，由用户在本机手动开启后才由 ai_rerank_processor 写入用户目录，见该文件的说明。
-- 配置（方案里的 llm_rerank 节点）：
--   code_pattern            触发的编码正则（全串匹配），默认 [a-z]{2,}（2 个字母起，两字母简拼如 zm 也重排；单个字母不重排，避开置顶词）
--   max_candidates          参与重排的候选数，默认 10（单字等同音词多的输入，正确的字常在词库第 6 到 8 位：5 个时约 77% 进得来，8 个约 95%）
--                           不能超过核心一次打分的上限：进程内核心由 processor 按此调大；手机守护进程由 --n-seq-max 决定，
--                           超过时第一次按键保持原顺序，之后降到核心上限，并在 llm_errors.txt 记一行
--   generate                候选生成（只在 ranker: unified 下），默认 true；核心没有生成接口或没有词典时自动不生成；gen_k 每次生成的词数，默认 10；
--                           gen_beam 核心每层展开的节点数（processor 读取），默认 20。见 add_generated
--   expected_length_weight  预期词长加成，全拼设 0（默认 0）
--   freq_beta               词频融合系数，默认 1.5
--   pair_gamma              个人词对融合系数（前一个词 → 当前词，见 personal_pairs.lua），默认 1.5，0 = 关闭
--   corr_gamma              纠错记忆融合系数（前一个词 + 输入的拼音 → 你选过的词），默认 3.0，0 = 关闭
--   gate_margin             置信度门控：模型选出的首位比 Rime 原首位的融合分高出至少这么多才换；否则保持原顺序，默认 0（关闭）。
--                           有纠错记忆命中的候选不受门控限制
--   gate_margin_short       输入只有 1~2 个字母时用的门控值（简拼的候选多，更需要谨慎），默认 0（关闭）
--   scan_limit              只在前 N 个候选里重排，其余惰性透传，默认 80
--   fuzzy_penalty           拼音贴合度：靠模糊音（平翘舌、前后鼻音等）凑出来的候选，融合分减去这个值，让拼音精确匹配的候选占优；
--                           依据候选 comment 里的标准拼音（需 translator/spelling_hints）判断；comment 为空时（用户词典来源）
--                           退回 ReverseDb 取单字读音；都取不到时不扣分。默认 3.0（实测：只输首音节时模糊音候选占首位
--                           由 5.5% 降到 2.4%，首音节全拼加声母时 4.0% 降到 1.5%，首选准确率 68.7% 升到 70.2%），0 = 关闭
--   stage2                  四字两阶段总开关，默认 true；另有方案开关 ai_stage2（方案菜单 / 手机三个点面板里的「单段/两段」）在运行时切换，两者都开才跑第二阶段
--   stage2_context_chars    第二阶段只用最后 N 个字作为上文，默认 8（现场解码，越短越快）
--   stage2_min_rest         剩余拼音至少 N 个字母才跑第二阶段，默认 4
--   badge / badge2          首选候选的注释标记：模型改了首位 / 两阶段拼出来的首选，默认 ◇ / ◈（单字符，省空间；❖ 仍表示语法模型整句）
--   badge_dim               模型参与了排序、但首位与不用模型时相同：在 badge 后加不可见的 U+FE0E 表示“暗标记”，
--                           Android 上画成半透明，Mac、Windows 的注释只能是纯文字，看起来与 badge 相同。默认 true；
--                           false 时这种情况与改了首位一样挂 badge
--   student_model / student_vocab / cpu_cores / idle_unload_minutes_student  见 ai_rerank_processor

local DEFAULTS = {
    code_pattern = '[a-z]{2,}',
    max_candidates = 10,
    sentence_max_candidates = 16,   -- 整句候选组参与重排的上限（短词仍用 max_candidates）
    expected_length_weight = 0,
    freq_beta = 1.5,
    pair_gamma = 1.5,
    corr_gamma = 3.0,
    gate_margin = 0,
    gate_margin_short = 0,
    scan_limit = 80,
    fuzzy_penalty = 3.0,
    stage2 = true,              -- 四字两阶段总开关；怀疑它有问题时设为 false
    stage2_context_chars = 8,   -- 第二阶段只用「上文+第一阶段选中词」的最后 N 个字，解码更快
    stage2_min_rest = 4,        -- 剩余拼音至少 N 个字母才跑第二阶段（输入过程中的半截拼音不值得推理）
    generate = true,            -- 候选生成（只在统一排序下）；processor 据此给核心设置词典目录与 gen_beam
    gen_k = 10,                 -- 每次生成的词数
    lattice_beam = nil,         -- 词图神经束搜索束宽（nil = 按平台默认：桌面 2、Android 1；0 = 关闭）
    lattice_min_chars = 6,      -- 首条全码候选至少这么多字才启用词图束搜索（短词沿用快速路径）
    lattice_homophones = 7,     -- 词图每个音节跨度的同音词上限
    lattice_budget_ms = 80,     -- 单键词图束搜索时限（ms）
    mixed = true,               -- 中英混输：输入含大写字母时用混合词图给出整句候选
    mixed_budget_ms = 120,      -- 混合词图搜索时限（ms，含纯拼音对照的一次）
    mixed_margin = 0,           -- 混合整句比纯拼音最好的整句高出这么多分才排第一，否则排第二
    mixed_opts = {},            -- 传给核心的先验分（字段见 MixedOptions），空表用核心默认值
    mixed_lower = true,         -- 全小写输入里也认英文词典里不能切成全拼的小写词（bug、test）
    mixed_lower_show = 5,       -- 全小写输入：混合整句比纯拼音最好的整句高出这么多分才露面（排第二）
    mixed_lower_first = 10.5,   -- 高出这么多分才排第一（调参时小写英文句最低 11.7，240 道纯拼音长句最高 9.8）
    mixed_debug = false,        -- 调试：在混合候选的注释里写分差
    lattice_abbrev = 0,         -- 词图里含简拼的词边每条保留几个词（0 = 与 lattice_homophones 相同）。调大能补上“医院”（y+y）这类词，
                                -- 但词图变慢：240 道长句逐键回放，20 时停顿 60 ms 内首选反而少 6 题，400 ms 时多 2 题，默认不开
    long_sentence_chars = 6,    -- 覆盖整串、至少这么多字的整句候选算“长句”
    long_sentence_keep = 2,     -- 长句只显示排在最前的几条（0 = 不限）。其余长句准确率低，还占候选窗
    ranker = "unified",         -- unified：统一排序（rank_unified.lua），关 AI 时也排序；legacy：旧的融合与门控
    badge = "◇",       -- 模型改了首位
    badge_dim = true,  -- 模型参与了排序、首位没变时挂暗标记（badge 后加 U+FE0E）
    badge2 = "◈",      -- 两阶段拼出来的首选（四字 = 两个两字词）
    debug_latency = false,
}

-- 配置按方案各存一份。librime-lua 的 Lua 状态由所有会话共用，本模块只加载一次；会话之间方案可以不同，
-- 同一个会话也会中途换方案，所以每次调用按 env 的方案取对应的那份（见 use_config）。cfg 指向当前这一份。
local function new_cfg()
    local t = {}
    for k, v in pairs(DEFAULTS) do t[k] = v end
    return t
end
local cfg = new_cfg()
local cfg_by_schema = {}

_G.ai_rerank_cfg = cfg   -- 供测试脚本在运行中调整配置（当前方案的那一份）

-- 结果缓存：同一 (上文, 输入) 的评分复用（翻页/候选窗重建不重复推理）。
-- 存 _G 以便 ai_rerank_processor 在编辑操作后清空。
_G.llm_filter_cache = _G.llm_filter_cache or nil

-- 个人词对：前一个词 → 候选 的衰减计数（模块不可用或没有前一个词时恒为 0）
local okpp, pp = pcall(require, "personal_pairs")
local function pair_eff(prev, w)
    if not okpp or not prev or cfg.pair_gamma <= 0 then return 0 end
    local ok, v = pcall(pp.eff, prev, w)
    return (ok and v) or 0
end

-- 纠错记忆：在“前一个词 + 输入的拼音”下你选过这个词的衰减计数
local function choice_eff(prev, input, w)
    if not okpp or not prev or cfg.corr_gamma <= 0 then return 0 end
    local ok, v = pcall(pp.choice_eff, prev, input, w)
    return (ok and v) or 0
end

-- 统一排序（llm_rerank/ranker: unified）的打分，见 rank_unified.lua
local okru, ru = pcall(require, "rank_unified")

-- 个人习惯开关：Android 设置页按输入框写入运行时选项 suzu_recent_off、suzu_pairs_off、suzu_corr_off，
-- 关掉的项系数取 0。其他平台没有这些选项，读到 false，参数不变
-- 候选生成开关：同样由 Android 设置页写入运行时选项 suzu_gen_off，每次过滤时更新
local gen_off = false

-- 读 Android 设置页写入的“关”选项（suzu_*_off）；拿不到选项时按没关处理
local function opt_off(ctx, name)
    local ok, v = pcall(function() return ctx:get_option(name) end)
    return ok and v == true
end

local function personal_params(p, ctx)
    local rec_off, pair_off, corr_off = opt_off(ctx, "suzu_recent_off"), opt_off(ctx, "suzu_pairs_off"), opt_off(ctx, "suzu_corr_off")
    if not (rec_off or pair_off or corr_off) then return p end
    local q = {}
    for k, v in pairs(p) do q[k] = v end
    if rec_off then q.mu = 0 end
    if pair_off then q.pg = 0 end
    if corr_off then q.cg = 0 end
    return q
end

-- 回放数据用：不看融合系数是否为 0，取原始计数
local function pp_raw(fn, ...)
    if not okpp or not pp[fn] or not (...) then return 0 end
    local ok, v = pcall(pp[fn], ...)
    return (ok and type(v) == "number") and v or 0
end

local function is_finite_number(v)
    return type(v) == "number" and v == v and v > -math.huge and v < math.huge
end

-- 非中文候选（emoji、英文单词、符号等，文字里没有任何汉字）不参与重排：模型只懂汉字，对它们的打分没有意义，
-- 还会把它们挤到前面。这些候选不占打分名额，原位置不动。含汉字的中英混合词（如 “iPhone手机”）照常参与。
local function has_han(text)
    if type(text) ~= "string" then return false end
    local ok, res = pcall(function()
        for _, cp in utf8.codes(text) do
            if (cp >= 0x3400 and cp <= 0x9FFF) or (cp >= 0xF900 and cp <= 0xFAFF) or (cp >= 0x20000 and cp <= 0x2FFFF) then
                return true
            end
        end
        return false
    end)
    return ok and res
end
local function is_emoji_cand(c)   -- 沿用旧名：现在表示“不含汉字的候选”
    return not has_han(c.text)
end

-- 输入本身是一个英文词：Rime 原首位是覆盖整串的非汉字候选，或前 10 个候选里有与输入相同的英文词
-- （忽略大小写和空格，如 google → Google）。这时不跑第二阶段：剩余拼音拼出的四字词（google → 狗讴歌了）
-- 必然是硬凑的，而且会顶掉英文词；标为怪词也没用，模型换个第二段又拼出一个新的。
local function english_input(orig, input)
    local key = input:gsub("[' ]", "")
    for i, c in ipairs(orig) do
        if i > 10 then break end
        if not has_han(c.text) then
            local oke, e = pcall(function() return c._end end)
            local full = oke and e == #input
            if full and i == 1 then return true end
            if (full or not oke) and type(c.text) == "string" and c.text:gsub(" ", ""):lower() == key then return true end
        end
    end
    return false
end

-- 怪词：用户在手机上长按候选选择“标记为怪词”后，词写入用户目录的 weird_words.tsv（每行一个词，后面可带制表符和时间戳）。
-- 重排时怪词的融合分记为最低，排到同一组候选的最后，不会被 AI 推到前面；取消标记即恢复。文件很小，每 3 秒最多重读一次。
local weird = { set = {}, ts = 0 }
local function weird_load()
    local now = os.time()
    if now - weird.ts < 3 then return end
    weird.ts = now
    local okud, ud = pcall(function() return rime_api.get_user_data_dir() end)
    if not okud or not ud or ud == "" then return end
    local fh = io.open(ud .. "/weird_words.tsv", "r")
    local set = {}
    if fh then
        for line in fh:lines() do
            local w = line:match("^([^\t\r\n]+)")
            if w and w ~= "" then set[w] = true end
        end
        fh:close()
    end
    weird.set = set
end
local function is_weird(text) return weird.set[text] == true end

-- 本机字体画不出的字（见 glyph_guard.lua）：含这种字的候选不显示，AI 也不会造出这种候选。
-- 本过滤器在过滤链最后，读入候选时和输出前各查一次。模块不可用或没有清单时什么都不拦。
local okgg, gg = pcall(require, "glyph_guard")
local function drawable(text) return not okgg or not gg.bad(text) end

local function cand_end(c)
    local ok, e = pcall(function() return c._end end)
    return ok and type(e) == "number" and e or nil
end

-- 新建的候选（词图整句、候选生成、两阶段拼接）没有拼音切分，Rime 会把原始输入串当预编辑显示，拼音连成一串。
-- 取同一输入下覆盖整串的原生候选的预编辑补上
-- 给了 text 时，取与它开头相同的字最多的那条（各候选的切分可能不同，如 ha ji 与 h a ji）
local function common_chars(a, b)
    local n, i = 0, 1
    while i <= #a and i <= #b do
        local ca = a:match("^[\1-\127\194-\244][\128-\191]*", i)
        if not ca or b:sub(i, i + #ca - 1) ~= ca then break end
        n, i = n + 1, i + #ca
    end
    return n
end

local function full_preedit(cands, input, text)
    local best, best_n = nil, -1
    for _, c in ipairs(cands) do
        if cand_end(c) == #input then
            local ok, pe = pcall(function() return c.preedit end)
            if ok and type(pe) == "string" and pe ~= "" then
                if not text then return pe end
                local n = common_chars(c.text or "", text)
                if n > best_n then best, best_n = pe, n end
            end
        end
    end
    return best
end

local function with_preedit(c, pe)
    if c and pe then pcall(function() c.preedit = pe end) end
    return c
end

-- 长句：覆盖整串、字数不少于 long_sentence_chars 的整句候选
local function long_sentence(c, input)
    return c.type == "sentence" and cand_end(c) == #input and (utf8.len(c.text or "") or 0) >= cfg.long_sentence_chars
end

_G.ai_rerank_weird_reload = function() weird.ts = 0; weird_load() end   -- 供测试脚本调用


local TONE_BASE = {
    ["ā"] = "a", ["á"] = "a", ["ǎ"] = "a", ["à"] = "a", ["ē"] = "e", ["é"] = "e", ["ě"] = "e", ["è"] = "e",
    ["ī"] = "i", ["í"] = "i", ["ǐ"] = "i", ["ì"] = "i", ["ō"] = "o", ["ó"] = "o", ["ǒ"] = "o", ["ò"] = "o",
    ["ū"] = "u", ["ú"] = "u", ["ǔ"] = "u", ["ù"] = "u", ["ǖ"] = "u", ["ǘ"] = "u", ["ǚ"] = "u", ["ǜ"] = "u", ["ü"] = "u",
}
-- 拼音贴合度：把输入按“每个音节取一段前缀”去对齐候选的标准拼音：能对齐 = 精确输入或简拼；
-- 对不齐 = 靠模糊音（zh/z、ang/an 等）凑出来的候选。
-- 标准拼音优先取候选的 comment（rime_ice 的 spelling_hints）。来自用户词典的候选（type=user_phrase）comment 为空，
-- 这时退回 ReverseDb（当前方案词典的 reverse.bin，只收单字）：逐字取读音，多音字的各读音都算，任一组合能对齐就不扣分。
-- 取不到读音时返回 false（不扣分）。
local reverse = { db = nil, tried = false }
local function reverse_readings(ch)
    if not reverse.tried then
        reverse.tried = true
        local ok, db = pcall(function() return ReverseDb("build/" .. (reverse.dict or "suzu") .. ".reverse.bin") end)
        if ok and db then reverse.db = db end
    end
    if not reverse.db then return nil end
    local ok, v = pcall(function() return reverse.db:lookup(ch) end)
    if not ok or type(v) ~= "string" or v == "" then return nil end
    local list = {}
    for r in v:lower():gsub("v", "u"):gmatch("[a-z]+") do list[#list + 1] = r end
    return #list > 0 and list or nil
end

_G.ai_rerank_reset_reverse = function() reverse.tried = false; reverse.db = nil end   -- 供测试脚本调用

local function comment_syllables(cm)
    if type(cm) ~= "string" or cm == "" then return nil end
    -- rime_ice 的 comment_format 给拼音加了全角方括号；corrector 纠音时还会写带声调的拼音。统一去掉括号和声调。
    cm = cm:gsub("［", ""):gsub("］", ""):gsub("[\128-\255]+", function(ch)
        return TONE_BASE[ch] or "\1"   -- 其他非拼音字符（如标记）用控制字符占位，下面会判为“不是纯拼音”
    end)
    cm = cm:lower():gsub("v", "u")
    if not cm:match("^[a-z' ]+$") then return nil end
    local sylls = {}
    for w in cm:gmatch("[a-z]+") do sylls[#sylls + 1] = { w } end
    return #sylls > 0 and sylls or nil
end

local function reverse_syllables(text)
    local sylls = {}
    for ch in text:gmatch("[\1-\127\194-\244][\128-\191]*") do
        if #sylls >= 12 then return nil end
        local rd = reverse_readings(ch)
        if not rd then return nil end
        sylls[#sylls + 1] = rd
    end
    return #sylls > 0 and sylls or nil
end

-- 前缀稳定性的锚：接着上一键往后打时，上一键首选去掉末字（末字可能随下一个音节改变）。
-- 上一键首选要覆盖整串、至少 3 个字
local function stick_anchor(input)
    local st = _G.ai_rerank_state
    local prev = st and st.top
    -- 超时补刷按同一输入重算：锚用再前一键的首选，不用本键超时时的首选
    if prev and prev.input == input then prev = st.prev end
    if not prev or not prev.full or #input <= #prev.input or input:sub(1, #prev.input) ~= prev.input then return nil end
    local n = utf8.len(prev.text or "") or 0
    if n < 3 then return nil end
    return prev.text:sub(1, utf8.offset(prev.text, n) - 1), prev.text
end

-- 两段文字逐字同音（多音字任一读音相同即可）
local function homophones(a, b)
    if utf8.len(a) ~= utf8.len(b) then return false end
    local bi = 1
    for ca in a:gmatch("[\1-\127\194-\244][\128-\191]*") do
        local cb = b:match("^[\1-\127\194-\244][\128-\191]*", bi)
        bi = bi + #cb
        if ca ~= cb then
            local ra, rb = reverse_readings(ca), reverse_readings(cb)
            if not ra or not rb then return false end
            local hit = false
            for _, x in ipairs(ra) do
                for _, y in ipairs(rb) do if x == y then hit = true end end
            end
            if not hit then return false end
        end
    end
    return true
end

-- 不看 fuzzy_penalty 开关的判断（回放数据也要记录）；融合时用下面的 is_fuzzy_cand
local function fuzzy_raw(c, input)
    local sylls = comment_syllables(c.comment) or reverse_syllables(c.text or "")
    if not sylls then return false end
    local okst, st = pcall(function() return c._start end)
    local oken, en = pcall(function() return c._end end)
    local seg = input
    if okst and oken and type(st) == "number" and type(en) == "number" and en > st then
        seg = input:sub(st + 1, en)
    end
    seg = seg:lower():gsub("[^a-z]", ""):gsub("v", "u")
    if seg == "" then return false end
    local function m(i, pos)
        if i > #sylls then return pos == #seg + 1 end
        for _, sy in ipairs(sylls[i]) do
            for len = 1, #sy do
                if seg:sub(pos, pos + len - 1) == sy:sub(1, len) and m(i + 1, pos + len) then return true end
            end
        end
        return false
    end
    return not m(1, 1)
end
local function is_fuzzy_cand(c, input)
    return cfg.fuzzy_penalty > 0 and fuzzy_raw(c, input)
end
_G.ai_rerank_is_fuzzy = is_fuzzy_cand   -- 供测试脚本调用

local function is_valid_llm_score(v)
    return is_finite_number(v) and v > -1e9
end

local function get_config_number(sc, key)
    local ok, v = pcall(function() return sc:get_double(key) end)
    if ok and is_finite_number(v) then return v end
    ok, v = pcall(function() return sc:get_string(key) end)
    if ok then
        v = tonumber(v)
        if is_finite_number(v) then return v end
    end
    return nil
end

local function init_config(env)
    local sc = env.engine.schema.config
    local dict = sc:get_string("translator/dictionary")
    if dict and dict ~= "" then cfg.dict = dict end   -- 拼音贴合度查单字读音用的词典，随方案换（见 use_config）
    local pat = sc:get_string("llm_rerank/code_pattern")
    if pat ~= nil then cfg.code_pattern = pat end
    local v = get_config_number(sc, "llm_rerank/expected_length_weight")
    if v ~= nil then cfg.expected_length_weight = math.max(0, v) end
    v = get_config_number(sc, "llm_rerank/freq_beta")
    if v ~= nil then cfg.freq_beta = math.max(0, v) end
    v = get_config_number(sc, "llm_rerank/pair_gamma")
    if v ~= nil then cfg.pair_gamma = math.max(0, v) end
    v = get_config_number(sc, "llm_rerank/corr_gamma")
    if v ~= nil then cfg.corr_gamma = math.max(0, v) end
    v = get_config_number(sc, "llm_rerank/gate_margin")
    if v ~= nil then cfg.gate_margin = math.max(0, v) end
    v = get_config_number(sc, "llm_rerank/gate_margin_short")
    if v ~= nil then cfg.gate_margin_short = math.max(0, v) end
    v = sc:get_int("llm_rerank/max_candidates")
    if v then cfg.max_candidates = v end
    v = sc:get_int("llm_rerank/sentence_max_candidates")
    if v then cfg.sentence_max_candidates = v end
    v = get_config_number(sc, "llm_rerank/fuzzy_penalty")
    if v ~= nil then cfg.fuzzy_penalty = math.max(0, v) end
    v = sc:get_int("llm_rerank/scan_limit")
    if v then cfg.scan_limit = v end
    local s2on = sc:get_bool("llm_rerank/stage2")
    if s2on ~= nil then cfg.stage2 = s2on end
    v = sc:get_int("llm_rerank/stage2_context_chars")
    if v then cfg.stage2_context_chars = v end
    v = sc:get_int("llm_rerank/stage2_min_rest")
    if v then cfg.stage2_min_rest = v end
    local b = sc:get_string("llm_rerank/badge")
    if b ~= nil then cfg.badge = b end
    b = sc:get_string("llm_rerank/badge2")
    if b ~= nil then cfg.badge2 = b end
    local bd = sc:get_bool("llm_rerank/badge_dim")
    if bd ~= nil then cfg.badge_dim = bd end
    local gv = sc:get_bool("llm_rerank/generate")
    if gv ~= nil then cfg.generate = gv end
    v = sc:get_int("llm_rerank/gen_k")
    if v then cfg.gen_k = math.max(1, v) end
    v = sc:get_int("llm_rerank/lattice_beam")
    if v ~= nil then cfg.lattice_beam = math.max(0, math.min(8, v)) end
    v = sc:get_int("llm_rerank/lattice_min_chars")
    if v then cfg.lattice_min_chars = math.max(2, v) end
    v = sc:get_int("llm_rerank/lattice_homophones")
    if v then cfg.lattice_homophones = math.max(1, math.min(15, v)) end
    v = sc:get_int("llm_rerank/lattice_abbrev")
    if v then cfg.lattice_abbrev = math.max(0, math.min(60, v)) end
    v = sc:get_int("llm_rerank/lattice_budget_ms")
    if v then cfg.lattice_budget_ms = math.max(10, v) end
    v = sc:get_int("llm_rerank/long_sentence_chars")
    if v then cfg.long_sentence_chars = math.max(2, v) end
    v = sc:get_int("llm_rerank/long_sentence_keep")
    if v then cfg.long_sentence_keep = math.max(0, v) end
    local mb = sc:get_bool("llm_rerank/mixed")
    if mb ~= nil then cfg.mixed = mb end
    v = sc:get_int("llm_rerank/mixed_budget_ms")
    if v then cfg.mixed_budget_ms = math.max(20, v) end
    local mv = sc:get_double("llm_rerank/mixed_margin")
    if mv ~= nil then cfg.mixed_margin = mv end
    cfg.mixed_opts = {}
    for _, k in ipairs({ "dict_letter", "unk_letter", "edge", "cap_pinyin", "case_variant" }) do
        local x = sc:get_double("llm_rerank/mixed_" .. k)
        if x ~= nil then cfg.mixed_opts[k] = x end
    end
    local ml = sc:get_bool("llm_rerank/mixed_lower")
    if ml ~= nil then cfg.mixed_lower = ml end
    for _, k in ipairs({ "mixed_lower_show", "mixed_lower_first" }) do
        local x = sc:get_double("llm_rerank/" .. k)
        if x ~= nil then cfg[k] = x end
    end
    local md = sc:get_bool("llm_rerank/mixed_debug")
    if md ~= nil then cfg.mixed_debug = md end
    local le = sc:get_double("llm_rerank/mixed_lower_extra")
    if le ~= nil then cfg.mixed_opts.lower_extra = le end
    v = sc:get_int("llm_rerank/mixed_ctx_mode")
    if v ~= nil then cfg.mixed_opts.ctx_mode = v end
    local rk = sc:get_string("llm_rerank/ranker")
    if rk ~= nil and rk ~= "" then cfg.ranker = rk end
    if okru then cfg.uni = ru.load(sc) end
    local dl = sc:get_bool("llm_rerank/debug_latency")
    if dl ~= nil then cfg.debug_latency = dl end
end

-- 取 env 所在方案的配置：这个方案第一次出现时读一次，之后直接用存下的那份。
-- 没有的键用默认值，不沿用上一个方案的；方案的词典变了，单字读音库跟着重开。
local function use_config(env)
    local oks, sid = pcall(function() return env.engine.schema.schema_id end)
    if not oks or type(sid) ~= "string" then sid = "" end
    local c = cfg_by_schema[sid]
    if not c then
        -- 第一个方案沿用模块加载时的那张表（测试脚本可能已经拿到它的引用）
        c = (next(cfg_by_schema) == nil) and cfg or new_cfg()
        cfg = c
        init_config(env)
        cfg_by_schema[sid] = c
    end
    if c ~= cfg then cfg = c end
    if _G.ai_rerank_cfg ~= c then _G.ai_rerank_cfg = c end
    if c.dict and c.dict ~= reverse.dict then
        reverse.dict, reverse.tried, reverse.db = c.dict, false, nil
    end
end

-- 编码匹配：优先用 .so 的 std::regex（ECMAScript），不可用时回退 Lua 模式
local function match_code_pattern(llm, code)
    local pat = cfg.code_pattern
    if not pat or pat == "" then return true end
    if llm and llm.match_code then
        local ok, r = pcall(llm.match_code, pat, code)
        if ok then return r and true or false end
    end
    local ok, s, e = pcall(string.find, code, pat)
    if not ok or not s then return false end
    return s == 1 and e == #code
end

local function get_scores(llm, cands)
    if not llm or not llm.get_scores then return nil end
    local ok, scores = pcall(function() return llm.get_scores() end)
    if not ok or type(scores) ~= "table" then return nil end
    for _, text in ipairs(cands) do
        if not is_finite_number(scores[text]) then return nil end
    end
    return scores
end

-- 打分组大小：llm_rerank/max_candidates，超过核心上限时降到核心上限（_G.llm_cand_cap 由打分时发现，processor 重读配置时清掉）
local function cand_limit(is_sentence)
    local want = cfg.max_candidates
    if is_sentence and cfg.sentence_max_candidates > want then want = cfg.sentence_max_candidates end
    local cap = _G.llm_cand_cap
    if cap and cap < want then return cap end
    return want
end

-- yield 包装：capture 非空时把候选收集起来，否则直接 yield
local capture = nil
local function Y(c)
    if capture then capture[#capture + 1] = c else yield(c) end
end

local function append_line(name, line)
    local ok, ud = pcall(function() return rime_api.get_user_data_dir() end)
    if not ok or not ud or ud == "" then return end
    local f = io.open(ud .. "/" .. name, "a")
    if f then f:write(line .. "\n"); f:close() end
end

-- 调试：只记录"为什么没有重排"的原因码，不含任何输入或候选文字（debug_latency: true 时才写）
local function dbg(msg)
    if cfg.debug_latency then
        append_line("llm_errors.txt", os.date("%H:%M:%S") .. " " .. msg)
    end
end

-- 调试标志（仅数字/原因码，不含文字）：由 inner 填写，wrapper 在 debug_latency 时写入 llm_latency.txt
local flags = {}

-- 取字符串最后 n 个 UTF-8 字符
local function tail_chars(str, n)
    local len = utf8.len(str)
    if not len or len <= n then return str end
    return str:sub(utf8.offset(str, len - n + 1))
end

-- === 第二阶段 ===
-- 用 ScriptTranslator 查剩余拼音的候选，以"上文 + 第一阶段选中词"为上文打分，返回最优词。
-- 只有 Component.Translator(engine, "", "script_translator@translator") 的 query 能返回候选。
-- 候选文字不做繁简转换（雾凇词库本身是简体）。
-- 翻译器必须按引擎各自持有（存在 env 里，随引擎销毁）。鼠须管每个输入框/应用都有独立的引擎，
-- 而 Lua 模块是共享的：缓存成模块级变量会让后来的输入框用上已被销毁的引擎里的翻译器，
-- 之后 query 会访问野指针，直接段错误（崩溃报告：ScriptTranslator::Query）。
local function s2_translator(env)
    if not env.ai_s2_tr then
        pcall(function()
            env.ai_s2_tr = Component.Translator(env.engine, "", "script_translator@translator")
        end)
    end
    return env.ai_s2_tr
end

-- 返回 w2, cands2；失败返回 nil
local function second_stage(env, llm, context, w1, rest)
    local s2_tr = s2_translator(env)
    if not s2_tr or not llm or rest == "" then return nil end
    local okseg, seg = pcall(function() return env.engine.context.composition:back() end)
    if not okseg or not seg then return nil end
    local cands2, seen = {}, {}
    local okq = pcall(function()
        local t = s2_tr:query(rest, seg)
        if not t then return end
        local n = 0
        for cand in t:iter() do
            n = n + 1
            if n > 60 then break end
            local e = cand._end
            if type(e) == "number" and e >= #rest then
                local txt = cand.text
                if txt and txt ~= "" and not seen[txt] and not is_weird(txt) and drawable(txt) then
                    seen[txt] = true
                    cands2[#cands2 + 1] = txt
                    if #cands2 >= cand_limit() then break end
                end
            end
        end
    end)
    if not okq or #cands2 == 0 then return nil end
    if #cands2 == 1 then return cands2[1], cands2 end
    _G.llm_infer_n = (_G.llm_infer_n or 0) + 1
    local ok2, result = pcall(function() return llm.score(tail_chars(context .. w1, cfg.stage2_context_chars), cands2) end)
    if not ok2 or type(result) ~= "table" or not result[1] then return cands2[1], cands2 end
    local okg, scores = pcall(function() return llm.get_scores() end)
    local best = result[1]
    if okg and type(scores) == "table" then
        local freq_eff = _G.ai_rerank_freq_eff
        local best_t = nil
        for _, w in ipairs(cands2) do
            local s = scores[w]
            if is_valid_llm_score(s) then
                local t = s + cfg.freq_beta * math.log(1 + (freq_eff and freq_eff(w) or 0))
                if not best_t or t > best_t then best_t = t; best = w end
            end
        end
    end
    return best, cands2
end

-- === 回放数据（只在选词统计或训练语料开启时整理，由 ai_rerank_processor 随语料写入本机）===
-- 记录打分组里每个候选的原始特征，离线就能换一套融合系数重新排序，不需要再跑模型。
-- group：打分组（Rime 原顺序）；pos：组内各候选在整个候选窗里的位次；n：参与打分的个数；
-- mrank：模型排序名次（同分时融合排序按它保持顺序）。
local function word_dw(w)
    local l = _G.ai_rerank_llm
    if not (l and l.word_freq) then return nil end
    local ok, v = pcall(l.word_freq, w)
    return ok and v or nil
end

local function replay_cands(group, pos, n, mrank, scores, input, prev_any)
    local freq_eff = _G.ai_rerank_freq_eff
    -- r：组内的 Rime 原名次。最近使用提升会先改顺序，这里按它记下的提升前位次还原（没有提示时按当前顺序）
    local hints = _G.rank_hints
    local ro = (hints and hints.input == input) and hints.ro or {}
    local rec = (hints and hints.input == input) and hints.rec or {}
    local idx = {}
    for i = 1, n do idx[i] = i end
    table.sort(idx, function(a, b)
        local ka, kb = ro[group[a].text] or (1000 + a), ro[group[b].text] or (1000 + b)
        if ka ~= kb then return ka < kb end
        return a < b
    end)
    local rank = {}
    for k, i in ipairs(idx) do rank[i] = k end
    local list = {}
    for i = 1, n do
        local c = group[i]
        local okq, q = pcall(function() return c.quality end)
        local s = scores[c.text]
        list[i] = {
            t = c.text, o = pos[i], ty = c.type,
            q = (okq and is_finite_number(q)) and q or nil,
            s = is_valid_llm_score(s) and s or nil,
            mr = mrank[c.text],
            fq = freq_eff and freq_eff(c.text) or 0,
            dw = word_dw(c.text),
            pr = pp_raw("eff", prev_any, c.text),
            ch = pp_raw("choice_eff", prev_any, input, c.text),
            fz = fuzzy_raw(c, input) and 1 or 0,
            wd = is_weird(c.text) and 1 or 0,
            r = rank[i], rec = rec[c.text] or 0,
        }
    end
    return list
end

-- === 候选生成（llm_rerank/generate，只在统一排序下）===
-- 简拼、混合输入（如 zm、yangs）时，由核心在词典里按上文挑出前 gen_k 个词，并入打分组（全拼由核心判定为不适用）：
--   Rime 已给出且参与了打分的：沿用 Rime 的名次，只标记 gen；
--   Rime 给出了但在打分范围之外的：提上来参与排序，名次取它在打分组里的位次，不重复显示；
--   Rime 没给的：新建候选，先验名次取 max(词频名次, 打分组大小 + 1)，不会靠先验排到 Rime 的候选前面。
-- 怪词不生成。只在打分组覆盖整个输入时进行（第二阶段只在打分组覆盖前半段时进行，两者不会同时发生）。
-- pre：合并请求已经拿到的生成结果；false 表示试过但没生成出来，nil 表示还没试。
-- 返回不必再按原位输出的组内下标（已被提上来的）。
local function add_generated(feats, cand_of, all, n, has_model, best_e, input, context, llm, rp, pre)
    local skip_tail = {}
    if not (cfg.generate and not gen_off and has_model and best_e == #input and llm.generate) then return skip_tail end
    local okg, gl = true, pre
    if pre == false then gl = nil   -- 合并请求里已经试过，没生成出来：不再请求
    elseif not gl then okg, gl = pcall(llm.generate, context, input, cfg.gen_k, false) end
    if rp then rp.gen = (okg and type(gl) == "table") and #gl or -1 end
    if not okg or type(gl) ~= "table" then return skip_tail end
    local have, pos = {}, {}
    for _, f in ipairs(feats) do have[f.t] = f end
    for i, c in ipairs(all) do if not pos[c.text] then pos[c.text] = i end end
    local hints = _G.rank_hints
    local rec = (hints and hints.input == input) and hints.rec or {}
    local freq_eff = _G.ai_rerank_freq_eff
    local prev_any = okpp and pp.prev() or nil
    local st0 = all[1] and all[1]._start
    for _, g in ipairs(gl) do
        local f = have[g.w]
        if f then
            f.gen, f.gr = 1, g.r
        elseif not is_weird(g.w) and drawable(g.w) then
            local i = pos[g.w]
            local cand
            if i then
                cand, skip_tail[i] = all[i], true
            else
                local okc, c = pcall(Candidate, "phrase", type(st0) == "number" and st0 or 0, #input, g.w, "")
                cand = okc and with_preedit(c, full_preedit(all, input, g.w)) or nil
            end
            if cand then
                f = { t = g.w, s = g.s, ty = cand.type, r = i or math.max(g.r, n + 1), gen = 1, gr = g.r,
                      inr = i and 1 or 0, dw = word_dw(g.w), fq = freq_eff and freq_eff(g.w) or 0, pr = pp_raw("eff", prev_any, g.w),
                      ch = pp_raw("choice_eff", prev_any, input, g.w), fz = 0, wd = 0, rec = rec[g.w] or 0 }
                feats[#feats + 1] = f
                cand_of[f] = cand
                have[g.w] = f
            end
        end
    end
    return skip_tail
end

-- 整句词图神经束搜索（ime-119 混合方案）：长句且模型就绪时，从词图生成 1～2 条整句候选并入打分组重排。
local function add_lattice(feats, cand_of, all, n, has_model, best_e, cc, input, context, llm, skip_tail)
    if not (has_model and best_e == #input and llm and llm.lattice) then return end
    if cc < cfg.lattice_min_chars then return end
    local beam = cfg.lattice_beam
    if beam == nil then beam = llm.set_lexicon and 1 or 2 end
    if beam <= 0 then return end
    local okl, ll = pcall(llm.lattice, context, input, beam, cfg.lattice_homophones, cfg.lattice_budget_ms, cfg.lattice_abbrev)
    if not okl or type(ll) ~= "table" or #ll == 0 then return end

    local have, pos = {}, {}
    for _, f in ipairs(feats) do have[f.t] = f end
    for i, c in ipairs(all) do if not pos[c.text] then pos[c.text] = i end end

    local novel = {}
    local novel_fallback = {}
    for _, item in ipairs(ll) do
        local w = item and item.w
        if type(w) == "string" and w ~= "" and not have[w] and not is_weird(w) and drawable(w) then
            novel[#novel + 1] = w
            novel_fallback[w] = item.s
        end
    end
    if #novel == 0 then return end

    -- 补打深度 32 模型分，与原生候选分数口径对齐；附带原生首位凑够 >=2 条避免 FewCandidates
    local novel_scores = {}
    if llm.score and all[1] then
        local req = { all[1].text }
        for _, w in ipairs(novel) do req[#req + 1] = w end
        local oks, res = pcall(llm.score, context, req, false)
        if oks and type(res) == "table" then
            novel_scores = get_scores(llm, novel) or {}
        end
    end

    local hints = _G.rank_hints
    local rec = (hints and hints.input == input) and hints.rec or {}
    local freq_eff = _G.ai_rerank_freq_eff
    local prev_any = okpp and pp.prev() or nil
    local st0 = all[1] and all[1]._start
    local extra_rank = n
    for _, w in ipairs(novel) do
        local s = novel_scores[w]
        if type(s) ~= "number" or s <= -1e9 then s = novel_fallback[w] end
        if type(s) == "number" and s > -1e9 then
            local i = pos[w]
            local cand
            if i then
                cand, skip_tail[i] = all[i], true
            else
                local okc, c = pcall(Candidate, "sentence", type(st0) == "number" and st0 or 0, #input, w, "")
                cand = okc and with_preedit(c, full_preedit(all, input, w)) or nil
            end
            if cand then
                extra_rank = extra_rank + 1
                local f = { t = w, s = s, ty = cand.type, r = i or extra_rank,
                            inr = i and 1 or 0, dw = word_dw(w), fq = freq_eff and freq_eff(w) or 0,
                            pr = pp_raw("eff", prev_any, w), ch = pp_raw("choice_eff", prev_any, input, w),
                            fz = 0, wd = 0, rec = rec[w] or 0 }
                feats[#feats + 1] = f
                cand_of[f] = cand
                have[w] = f
            end
        end
    end
end

-- 前缀稳定性的拼接：组里没有候选沿用上一键首选的前缀时（Rime 整句和词图都改写了已显示的字），
-- 把上一键首选接上组内前几条候选的后半句。两边的前半段要逐字同音，先试整条首选，再试去掉末字的锚。
-- 拼出的句子补打模型分后参与排序，靠 stick 加分与改写了前缀的候选竞争。
local function add_spliced(feats, cand_of, all, n, has_model, input, context, llm, anchor, head)
    for _, f in ipairs(feats) do
        if f.t:sub(1, #anchor) == anchor then return end
    end
    local have = {}
    for _, f in ipairs(feats) do have[f.t] = true end
    -- 取模型分最高的几条（没有模型分时按 Rime 名次）
    local pool = {}
    for _, f in ipairs(feats) do pool[#pool + 1] = f end
    table.sort(pool, function(a, b)
        if a.s and b.s and a.s ~= b.s then return a.s > b.s end
        if (a.s ~= nil) ~= (b.s ~= nil) then return a.s ~= nil end
        return a.r < b.r
    end)
    local made, src = {}, {}
    for i = 1, math.min(#pool, 4) do
        local f = pool[i]
        local nf = utf8.len(f.t) or 0
        for _, h in ipairs({ head, anchor }) do
            local k = utf8.len(h)
            if nf > k then
                local cut = utf8.offset(f.t, k + 1)
                local w = h .. f.t:sub(cut)
                if not have[w] and homophones(f.t:sub(1, cut - 1), h) and not is_weird(w) and drawable(w) then
                    have[w] = true
                    made[#made + 1] = w
                    src[w] = f
                    break
                end
            end
        end
    end
    if #made == 0 then return end
    local sc = {}
    if has_model and llm and llm.score and all[1] then
        local req = { all[1].text }
        for _, w in ipairs(made) do req[#req + 1] = w end
        local oks, res = pcall(llm.score, context, req, false)
        if oks and type(res) == "table" then sc = get_scores(llm, made) or {} end
    end
    local st0 = all[1] and all[1]._start
    local extra = #feats
    for _, w in ipairs(made) do
        local s = sc[w]
        if has_model and not is_valid_llm_score(s) then goto continue end
        local base = cand_of[src[w]]
        local okc, c = pcall(Candidate, "sentence", type(st0) == "number" and st0 or 0, #input, w, "")
        if okc and c then
            local okp, pe = pcall(function() return base and base.preedit end)
            with_preedit(c, (okp and type(pe) == "string" and pe ~= "") and pe or full_preedit(all, input, w))
            extra = extra + 1
            local f = { t = w, s = is_valid_llm_score(s) and s or nil, ty = "sentence", r = math.max(extra, n + 1),
                        inr = 0, dw = word_dw(w), fq = 0, pr = 0, ch = 0, fz = 0, wd = 0, rec = 0, spl = 1 }
            feats[#feats + 1] = f
            cand_of[f] = c
        end
        ::continue::
    end
end

-- 第一阶段合并请求（核心提供 score_gen 时）：打分与生成一次提交，共用第一阶段时限。
-- 返回 ok, result, why（与 pcall(llm.score) 相同）和生成结果（表；false = 试过但没生成出来；nil = 没试）
local function score_gen(llm, context, cands, input, mode)
    local okc, r = pcall(llm.score_gen, context, cands, input, cfg.gen_k, mode)
    if not okc or type(r) ~= "table" then return false, nil, "error", nil end
    local gen = nil
    if r.gen_ok then gen = r.gen elseif r.gen_why ~= "not_tried" then gen = false end
    if r.ok then return true, r.rank, nil, gen end
    return true, nil, r.why, gen
end

-- 中英混输（输入含大写字母，如 wolaishishiMacshurufa）：核心在词图上加英文边搜整句，英文原样保留、不进模型。
-- 最好的整句含英文且比纯拼音最好的整句高出 mixed_margin 分时排第一，否则排第二，Rime 原来的首选保留在第一。
-- 返回重排后的候选表；不适用时返回 nil，由调用方照原样输出
local function mixed_spaces(s)
    s = s:gsub("([\228-\233][\128-\191]-)([%w%p])", "%1 %2")
    s = s:gsub("([%w%p])([\228-\233][\128-\191]-)", "%1 %2")
    return s
end

-- lower_only：全小写输入（由过滤器出口调用），混合整句要比纯拼音高出 mixed_lower_show 分才露面
local function mixed_insert(all, input, env, llm, lower_only)
    if not (cfg.mixed and llm and llm.mixed and all[1]) then return nil end
    if lower_only then
        if not (cfg.mixed_lower and input:match("^[a-z']+$")) then return nil end
    elseif not input:find("%u") or not input:match("^[%a']+$") then
        return nil
    end
    local okst, st0 = pcall(function() return all[1]._start end)
    if not okst or st0 ~= 0 then return nil end
    local ctx_text = _G.ai_rerank_context_get and _G.ai_rerank_context_get() or ""
    local context = (ctx_text or ""):gsub('%s+', '')
    local beam = cfg.lattice_beam
    if beam == nil or beam <= 0 then beam = llm.set_lexicon and 1 or 2 end
    local opts = { lower = cfg.mixed_lower }
    for k, x in pairs(cfg.mixed_opts) do opts[k] = x end
    local ok, r = pcall(llm.mixed, context, input, beam, cfg.lattice_homophones, cfg.mixed_budget_ms, opts)
    if not ok or type(r) ~= "table" or type(r.paths) ~= "table" or not r.paths[1] then
        dbg("mixed: no result " .. tostring(r))
        return nil
    end
    local best = r.paths[1]
    if type(best.w) ~= "string" or best.w == "" then return nil end
    local text, pos, margin
    if lower_only then
        if not best.w:find("%a") then return nil end
        text = mixed_spaces(best.w)
        margin = type(r.plain) == "number" and (best.s - r.plain) or math.huge
        if margin == math.huge then pos = 2   -- 纯拼音搜不出整句（多是打到一半）：不抢第一
        elseif margin >= cfg.mixed_lower_first then pos = 1
        elseif margin >= cfg.mixed_lower_show then pos = 2
        else return nil end
    elseif best.w:find("%a") then
        text = mixed_spaces(best.w)
        margin = type(r.plain) == "number" and (best.s - r.plain) or math.huge
        pos = margin >= cfg.mixed_margin and 1 or 2
    else
        -- 最好的整句是纯中文（大写的是拼音，如 Woxianghuijia）：Rime 把大写字母当成了字母，首选里夹着字母时排第一
        text, margin = best.w, 0
        pos = all[1].text:find("%a") and 1 or 2
    end
    local found
    for i, c in ipairs(all) do
        if c.text == text or c.text == best.w then found = i; break end
    end
    local cand = found and all[found]
    if not cand then
        local note = cfg.mixed_debug and string.format("m%.2f", margin == math.huge and 999 or margin) or ""
        local okc, c = pcall(Candidate, "sentence", 0, #input, text, note)
        if not okc then return nil end
        cand = c
    end
    local out = {}
    for i, c in ipairs(all) do if i ~= found then out[#out + 1] = c end end
    table.insert(out, math.min(pos, #out + 1), cand)
    dbg(string.format("mixed: pos=%d margin=%.2f", pos, margin == math.huge and 999 or margin))
    return out
end

local function inner(translation, env)
    weird_load()
    use_config(env)

    local all = {}
    for cand in translation:iter() do table.insert(all, cand) end
    if #all < 2 then
        -- 大写开头的输入 Rime 可能只给一个候选（如 Jintian… 只出 J）：仍试一下中英混输词图
        local in0 = env.engine.context.input or ""
        local llm0 = _G.ai_rerank_llm
        local mixed = #all == 1 and cfg.ranker == "unified" and llm0 and env.engine.context:get_option("ai_rerank")
            and mixed_insert(all, in0, env, llm0) or nil
        if not mixed then dbg("skip: <2 candidates") end
        for _, c in ipairs(mixed or all) do Y(c) end
        return
    end


    local input = env.engine.context.input or ""
    -- 输入串变短 = 用户在退格改字：跳过第二阶段（它要现场解码，约 100 ms），改完再往后打时恢复。
    -- 同一个输入串被过滤器多次调用时保持"改字中"的判断；输入清空时由 processor 重置。
    local st = _G.ai_rerank_state
    if not st then st = { last = "", skip = nil }; _G.ai_rerank_state = st end
    local shrinking
    if st.skip == input then
        shrinking = true
    elseif #st.last > 0 and #input < #st.last then
        st.skip = input
        shrinking = true
    else
        st.skip = nil
        shrinking = false
    end
    st.last = input
    flags.shr = shrinking and "1" or "0"
    local llm = _G.ai_rerank_llm   -- 由 ai_rerank_processor 加载
    local unified = cfg.ranker == "unified" and okru
    local gen_probe, gen_pre = false, nil
    local use_model = llm ~= nil and env.engine.context:get_option("ai_rerank")
    gen_off = opt_off(env.engine.context, "suzu_gen_off")
    if unified then
        -- 统一排序：只处理普通拼音输入；不用模型（关 AI、编码不匹配、模块未加载）时 λ = 0，照样按先验与个人习惯排序
        if not input:match("^[a-z' ]+$") then
            local mixed = use_model and mixed_insert(all, input, env, llm) or nil
            for _, c in ipairs(mixed or all) do Y(c) end
            return
        end
        if use_model and not match_code_pattern(llm, input) then
            use_model = false
            -- 编码不匹配（如两个字母的简拼）：开了候选生成时先试探，能生成才用模型（全拼由核心判定为不适用，行为不变）
            gen_probe = cfg.generate and not gen_off and llm.generate ~= nil
        end
    else
        if not llm then
            dbg("skip: llm module not loaded (_G.ai_rerank_llm is nil)")
            for _, c in ipairs(all) do Y(c) end; return
        end

        -- 触发条件：编码串匹配 code_pattern
        if not match_code_pattern(llm, input) then
            dbg("skip: code_pattern mismatch, input_len=" .. #input)
            for _, c in ipairs(all) do Y(c) end; return
        end
    end

    -- 全拼适配：候选窗里混有只覆盖前几个音节的前缀词（_end < #input），模型只看每个
    -- 候选的前 3 个 token，短前缀词会系统性占优。所以只在同一覆盖长度（相同 _end）的
    -- 一组候选内重排，结果按原位次回填，其余候选位置不动。取不到 _end 时视为全部覆盖。
    -- emoji 候选不参与重排：不占打分名额，位置也不动（它们属于“其余候选”，按原位次保留）。
    local orig = all
    local full, full_pos, has_end = {}, {}, false
    local groups, best_e = {}, nil
    for i, c in ipairs(orig) do
        local okend, e = pcall(function() return c._end end)
        if okend and type(e) == "number" then
            has_end = true
        end
        if okend and type(e) == "number" and not is_emoji_cand(c) then
            local g = groups[e]
            if not g then g = {}; groups[e] = g end
            g[#g + 1] = i
        end
    end
    -- 两阶段：输入有剩余时优先选"两字词"那一组做第一阶段（四字 = 两个两字词）。
    -- (1) 整串覆盖的组有 >=2 个候选时直接用它（两音节输入，无第二阶段）；
    -- (2) 否则取 Rime 原生顺序里第一个"两字词且未覆盖整串"的候选所在的组
    --     （不能取最小 e，否则会选到 yi+yu 之类的错误切分前缀）；
    -- (3) 都没有就取覆盖最长且至少 2 个候选的组。
    if groups[#input] and #groups[#input] >= 2 then
        best_e = #input
    else
        for _, c in ipairs(orig) do
            local okend, e = pcall(function() return c._end end)
            if okend and type(e) == "number" and e < #input and not is_emoji_cand(c)
               and (utf8.len(c.text or "") or 0) == 2 and groups[e] and #groups[e] >= 2 then
                best_e = e
                break
            end
        end
    end
    if not best_e then
        for e, g in pairs(groups) do
            if #g >= 2 and (not best_e or e > best_e) then best_e = e end
        end
    end
    if best_e then
        for _, i in ipairs(groups[best_e]) do
            full[#full + 1] = orig[i]
            full_pos[#full_pos + 1] = i
        end
    end
    if not has_end then
        full, full_pos = {}, {}
        for i, c in ipairs(orig) do
            if not is_emoji_cand(c) then
                full[#full + 1] = c
                full_pos[#full_pos + 1] = i
            end
        end
    end
    if #full < 2 then
        dbg(string.format("skip: group<2 (has_end=%s, groups=%d, input_len=%d)",
            tostring(has_end), (function() local n = 0; for _ in pairs(groups) do n = n + 1 end; return n end)(), #input))
        for _, c in ipairs(orig) do Y(c) end; return
    end
    all = full
    local rp = flags.rp
    if rp then
        rp.gp1, rp.be, rp.n1, rp.n1t = full_pos[1], best_e, orig[1].text, orig[1].type
        rp.nat = {}
        for i = 1, math.min(#orig, 20) do
            local okend, e = pcall(function() return orig[i]._end end)
            rp.nat[i] = { t = orig[i].text, e = (okend and type(e) == "number") and e or -1, ty = orig[i].type }
        end
        rp.cfg = { fb = cfg.freq_beta, pg = cfg.pair_gamma, cg = cfg.corr_gamma, fp = cfg.fuzzy_penalty,
                   gm = cfg.gate_margin, gms = cfg.gate_margin_short, ew = cfg.expected_length_weight }
    end
    local out = {}
    local function emit(c) out[#out + 1] = c end
    local extra_first = nil   -- 两阶段拼接候选，置于首位
    local extra_second = nil  -- 统一排序：两阶段拼接没有胜过 Rime 整句时，放在第二位
    local function finish()
        -- 把 out（重排后的这一组）按原位次填回，其余候选（英文、emoji、只覆盖前几个音节的词）留在原位。
        -- out 与组的个数可以不等：候选生成补进了新词时更多，组内有重复文字时更少。多出来的接在最后，
        -- 少了就空出组尾的位置；两种情况下组外候选都不挪到整组之后。
        local res = {}
        if rp then
            -- 0：个数相等；2：个数不等，仍按原位次填回。旧记录里的 1 表示当时把重排结果整体排在最前（回放按旧规则处理）
            rp.cat = (#out ~= #full_pos) and 2 or 0
            local x = extra_first or extra_second
            rp.s2 = x and x.text or nil
        end
        local isfull = {}
        for _, p in ipairs(full_pos) do isfull[p] = true end
        local k = 0
        for i, c in ipairs(orig) do
            if isfull[i] then
                k = k + 1
                if out[k] then res[#res + 1] = out[k] end
            else
                res[#res + 1] = c
            end
        end
        for j = k + 1, #out do res[#res + 1] = out[j] end
        if extra_first then
            Y(extra_first)
            for _, c in ipairs(res) do
                if c.text ~= extra_first.text then Y(c) end
            end
        elseif extra_second and res[1] then
            Y(res[1]); Y(extra_second)
            for i = 2, #res do
                if res[i].text ~= extra_second.text then Y(res[i]) end
            end
        else
            for _, c in ipairs(res) do Y(c) end
        end
    end

    local ctx_text = ""
    if _G.ai_rerank_context_get then ctx_text = _G.ai_rerank_context_get() end
    local context = (ctx_text or ""):gsub('%s+', '')
    if rp then rp.c = tail_chars(context, 30) end   -- 模型实际看到的上文（核心只取最后 30 个字）
    local kmax = cand_limit(all[1] and all[1].type == "sentence")
    local cands = {}
    for i, c in ipairs(all) do
        if i > kmax then break end
        table.insert(cands, c.text)
    end

    -- 第一阶段缓存：按「上文 + 候选列表」缓存，而不是按输入串。输入第二个词的每个字母时，
    -- 第一阶段的候选其实没变，不需要重新推理。
    local key1 = context .. "\1" .. table.concat(cands, "\2")
    local cache = _G.llm_filter_cache
    local s1_hit = cache and cache.key == key1 and cache.result
    -- 合并请求：缓存没命中、且这次按键要生成时，打分与生成一次提交（Android 上少一次进程间往返）
    local merged = llm ~= nil and llm.score_gen ~= nil and not s1_hit
    local wants_gen = unified and cfg.generate and not gen_off and best_e == #input and llm ~= nil and llm.generate ~= nil
    local sg_ok, sg_result, sg_why
    if gen_probe and best_e == #input then
        if merged then
            local gl
            sg_ok, sg_result, sg_why, gl = score_gen(llm, context, cands, input, "gen_first")
            if gl then gen_pre, use_model = gl, true else sg_ok = nil end   -- 没生成出来：照旧不用模型
        else
            local okg, gl = pcall(llm.generate, context, input, cfg.gen_k, false)
            if okg and type(gl) == "table" then gen_pre, use_model = gl, true end
        end
    end
    local ok, result, scores
    if not use_model then
        flags.s1 = "off"
    elseif s1_hit then
        ok, result, scores = true, cache.result, cache.scores
        flags.s1 = "hit"
    else
        _G.llm_infer_n = (_G.llm_infer_n or 0) + 1
        local why
        -- allow_sync = false：上文没预解码好、或后台预解码占着锁时，不在主线程上等待或现场解码，
        -- 这次按键保持原顺序，下一次按键再重排（避免输入卡顿）
        if sg_ok ~= nil then
            ok, result, why = sg_ok, sg_result, sg_why
        elseif merged and wants_gen then
            ok, result, why, gen_pre = score_gen(llm, context, cands, input, "both")
        else
            ok, result, why = pcall(function() return llm.score(context, cands, false) end)
        end
        if ok and type(result) == "table" then
            -- 排名表保留词表外的候选，长度只反映核心实际接收了几个候选。
            local k = #result
            if k >= 2 and k < #cands then
                _G.llm_cand_cap = k
                flags.s1 = "cap" .. k
                append_line("llm_errors.txt", string.format("%s max_candidates=%d 核心仅返回 %d 个候选，打分组降到 %d",
                    os.date("%Y-%m-%d %H:%M:%S"), kmax, k, k))
                for _, c in ipairs(orig) do Y(c) end
                return
            end
            scores = get_scores(llm, cands)
            _G.llm_filter_cache = { key = key1, result = result, scores = scores }
            flags.s1 = "miss"
        else
            flags.s1 = "skip:" .. tostring(why or "nil")
            -- 预解码没就绪：补一次异步预解码，下一次按键就能用
            if why == "unprepared" and llm.prepare then pcall(llm.prepare, context) end
        end
    end

    dbg(string.format("scored: ok=%s result=%s ctx_len=%d cands=%d best_e=%s input_len=%d",
        tostring(ok), type(result), #context, #cands, tostring(best_e), #input))
    if unified then
        -- === 统一排序：总分 = 名次先验 + λ·模型分 + 个人习惯（rank_unified.lua）===
        local n = #cands
        local has_model = ok and type(result) == "table" and scores ~= nil
        local mrank = {}
        if has_model then for i, w in ipairs(result) do mrank[w] = mrank[w] or i end end
        local feats = replay_cands(all, full_pos, n, mrank, has_model and scores or {}, input, okpp and pp.prev() or nil)
        local p = personal_params(cfg.uni, env.engine.context)
        local hn = math.min(ru.han_count(context), 30)   -- λ 用整段上文的汉字数，rp.c 只留末 30 个字符，回放从它重算会偏少
        local cc = ru.chars(all[1] and all[1].text)   -- 组内候选的字数（取 Rime 原首位）
        local lam = ru.lam(p, hn, #input, has_model, cc)
        local cand_of = {}
        for i = 1, n do cand_of[feats[i]] = all[i] end
        local skip_tail = add_generated(feats, cand_of, all, n, has_model, best_e, input, context, llm, rp, gen_pre)
        add_lattice(feats, cand_of, all, n, has_model, best_e, cc, input, context, llm, skip_tail)
        local anchor, head = stick_anchor(input)
        if anchor then
            add_spliced(feats, cand_of, all, n, has_model, input, context, llm, anchor, head)
            for _, f in ipairs(feats) do
                if f.t:sub(1, #anchor) == anchor then f.stk = 1 end
            end
        end
        local sorted = ru.order(feats, p, lam)
        local base_top = lam > 0 and ru.order(feats, p, 0)[1] or sorted[1]
        if ru.gate_top(sorted, base_top, p, lam, ru.gate_for(p, hn, cc)) then flags.gated = 1 end
        if rp then rp.g, rp.uni, rp.lam, rp.ucfg, rp.hn, rp.cc = feats, 1, lam, p, hn, cc end

        -- 第二阶段：拼出的句子与 Rime 的整句比分（rank_unified.stage2_wins），胜了置顶，否则放第二位。
        -- Rime 原首位不是整句（是前缀词等）时没有可比的对象，沿用旧做法置顶。
        local o1 = orig[1]
        local oke, oe = pcall(function() return o1._end end)
        local o1_full = oke and oe == #input and not is_emoji_cand(o1) and not is_weird(o1.text)
        if has_model and lam > 0 and best_e and best_e < #input and context ~= "" and not (o1_full and o1.type ~= "sentence")
           and not english_input(orig, input) and cfg.stage2 and env.engine.context:get_option("ai_stage2") and not shrinking and (#input - best_e) >= cfg.stage2_min_rest then
            local w1 = sorted[1].t
            local rest = input:sub(best_e + 1)
            local fc = _G.llm_filter_cache
            local w2
            if fc and fc.s2 and fc.s2.w1 == w1 and fc.s2.rest == rest then
                w2 = fc.s2.w2 or nil
                flags.s2 = "hit"
            else
                flags.s2 = "run"
                local okc, r1 = pcall(second_stage, env, llm, context, w1, rest)
                if okc and r1 then w2 = r1 end
                if fc then fc.s2 = { w1 = w1, rest = rest, w2 = w2 or false } end
            end
            if w2 and o1.text ~= w1 .. w2 then
                local x = w1 .. w2
                local win, s_n, s_x = true, nil, nil
                if o1_full and o1.type == "sentence" then
                    win = false
                    if utf8.len(o1.text) == utf8.len(x) then
                        local key = o1.text .. "\1" .. x
                        if fc and fc.s2c and fc.s2c.key == key then
                            s_n, s_x = fc.s2c.n, fc.s2c.x
                        else
                            local okc, r = pcall(function() return llm.score(context, { o1.text, x }, false) end)
                            local sc2 = okc and type(r) == "table" and get_scores(llm, { o1.text, x })
                            if sc2 and is_valid_llm_score(sc2[o1.text]) and is_valid_llm_score(sc2[x]) then
                                s_n, s_x = sc2[o1.text], sc2[x]
                                if fc then fc.s2c = { key = key, n = s_n, x = s_x } end
                            end
                        end
                        win = ru.stage2_wins(p, lam, s_n, s_x)
                    end
                end
                local okcand, cand = pcall(function()
                    local st0 = o1._start
                    return with_preedit(Candidate("sentence", type(st0) == "number" and st0 or 0, #input, x, cfg.badge2),
                                        full_preedit(orig, input, x))
                end)
                if okcand and cand then
                    if win then extra_first = cand else extra_second = cand end
                end
                if rp then
                    rp.s2w1, rp.s2win, rp.s2n, rp.s2x = w1, win and 1 or 0, s_n, s_x
                    rp.s2cmp = (o1_full and o1.type == "sentence") and 1 or 0   -- 1：与 Rime 整句比过分
                end
            end
        end

        for i, f in ipairs(sorted) do
            local c = cand_of[f]
            -- 模型参与了这次排序（首位带模型分且上文权重 λ > 0）时标出首位：改了首位挂 ◇，
            -- 首位与不用模型时（λ = 0）相同挂暗的 ◇，用来区分“模型改了”“模型看过并同意”和“模型没参与”
            local b = ""
            if i == 1 and cfg.badge ~= "" and ((lam > 0 and f.s ~= nil) or f ~= base_top) then
                b = (f == base_top and cfg.badge_dim) and (cfg.badge .. "\u{FE0E}") or cfg.badge
            end
            if b ~= "" then
                local cm = c.comment
                emit(ShadowCandidate(c, c.type, c.text, (cm and cm ~= "") and (cm .. " " .. b) or b, true))
            else
                emit(c)
            end
        end
        for i = n + 1, #all do if not skip_tail[i] then emit(all[i]) end end
    elseif ok and result then
        local seen = {}
        local ordered = {}
        for i = 1, #result do
            for _, c in ipairs(all) do
                if c.text == result[i] and not seen[c.text] then
                    seen[c.text] = true
                    table.insert(ordered, c)
                    break
                end
            end
        end
        -- 融合：fused(w) = score(w) + β·log(1+eff(w))
        -- score = 模型分（−交叉熵）；eff = 本会话词频的时间衰减计数（processor 维护）
        -- 无效分排尾部、不参与；同分保持模型序
        local fused_scores = nil
        if #ordered > 1 and scores then
            local freq_eff = _G.ai_rerank_freq_eff
            local prev_any = okpp and pp.prev() or nil
            local prev_word = cfg.pair_gamma > 0 and prev_any or nil
            fused_scores = {}
            local arr = {}
            for i, c in ipairs(ordered) do
                local s = scores[c.text]
                if is_weird(c.text) then
                    fused_scores[c.text] = -math.huge
                    arr[i] = { c = c, t = -math.huge, idx = i }
                elseif is_valid_llm_score(s) then
                    local n = freq_eff and freq_eff(c.text) or 0
                    local t = s + cfg.freq_beta * math.log(1 + n)
                        + cfg.pair_gamma * math.log(1 + pair_eff(prev_word, c.text))
                        + cfg.corr_gamma * math.log(1 + choice_eff(prev_any, input, c.text))
                    if cfg.fuzzy_penalty > 0 and is_fuzzy_cand(c, input) then t = t - cfg.fuzzy_penalty end
                    fused_scores[c.text] = t
                    arr[i] = { c = c, t = t, idx = i }
                else
                    fused_scores[c.text] = -math.huge
                    arr[i] = { c = c, t = -math.huge, idx = i }
                end
            end
            if rp then
                local mrank = {}
                for i, c in ipairs(ordered) do mrank[c.text] = i end
                rp.g = replay_cands(all, full_pos, #cands, mrank, scores, input, prev_any)
            end
            table.sort(arr, function(a, b)
                if a.t ~= b.t then return a.t > b.t end
                return a.idx < b.idx
            end)
            for i = 1, #arr do ordered[i] = arr[i].c end
            -- 置信度门控：模型选出的首位只有比 Rime 原首位高出足够多才换，否则保持原顺序
            -- （纠错记忆命中的候选不受限制：用户明确选过的优先）。margin 和模型首位的原位次记入选词统计。
            local orig_first = full[1]
            local t0 = orig_first and fused_scores[orig_first.text]
            if orig_first and t0 and t0 > -math.huge and arr[1] then
                local margin = arr[1].t - t0
                flags.mg = margin
                local pos = {}
                for i, tx in ipairs(cands) do pos[tx] = i end
                flags.mtop = pos[arr[1].c.text] or 0
                local need = (#input <= 2) and cfg.gate_margin_short or cfg.gate_margin
                if need > 0 and arr[1].c.text ~= orig_first.text and margin < need then
                    local remembered = false
                    for _, a in ipairs(arr) do
                        if choice_eff(prev_any, input, a.c.text) >= 1.0 then remembered = true; break end
                    end
                    if not remembered then
                        table.sort(ordered, function(a, b) return (pos[a.text] or 99) < (pos[b.text] or 99) end)
                        flags.gated = 1
                    end
                end
            end
        end
        -- 预期词长加权：两码一字方案才有意义，全拼保持 0（默认）
        if cfg.expected_length_weight > 0 and #ordered > 1 and fused_scores then
            local expected_len = math.floor(#input / 2)
            local min_score, max_score
            for _, c in ipairs(ordered) do
                local s = scores[c.text]
                if is_valid_llm_score(s) then
                    if not min_score or s < min_score then min_score = s end
                    if not max_score or s > max_score then max_score = s end
                end
            end
            local span = (min_score and max_score) and (max_score - min_score) or 0
            if expected_len >= 1 and span > 0 then
                local arr, ok2 = {}, true
                for i, c in ipairs(ordered) do
                    local f = fused_scores[c.text]
                    if not f or f == -math.huge then ok2 = false; break end
                    local len = utf8.len(c.text or "") or 0
                    arr[i] = { c = c, s = f, m = (len == expected_len), idx = i }
                end
                if ok2 then
                    for _, item in ipairs(arr) do
                        if item.m then item.s = item.s + cfg.expected_length_weight * span end
                    end
                    table.sort(arr, function(a, b)
                        if a.s ~= b.s then return a.s > b.s end
                        if a.m ~= b.m then return a.m end
                        return a.idx < b.idx
                    end)
                    for i = 1, #arr do ordered[i] = arr[i].c end
                end
            end
        end

        -- 第二阶段：第一阶段选中 w1 并入上文，对剩余拼音的候选再打分，拼成 w1..w2 作为首选
        -- （每阶段结果缓存；编辑键清缓存时一并清除）。任何一步失败都退回第一阶段结果。
        -- 词典里恰好有一个覆盖整串的词（Rime 原首位不是造句）：直接信任它，不再拼接。
        -- 例：输入 boruoxiang，原首位“薄弱项”是词典词，不应被两阶段拼出的“波若想”抢走首位；
        -- 原首位是 Rime 的造句（type = sentence）时才需要二阶段纠正。
        local o1 = orig[1]
        local native_full_word = false
        if o1 then
            local oke, oe = pcall(function() return o1._end end)
            native_full_word = oke and oe == #input and o1.type ~= "sentence" and not is_emoji_cand(o1) and not is_weird(o1.text)
        end
        if english_input(orig, input) then native_full_word = true end
        flags.nfw = native_full_word and "1" or "0"
        if best_e and best_e < #input and ordered[1] and context ~= "" and not native_full_word
           and cfg.stage2 and env.engine.context:get_option("ai_stage2") and not shrinking and (#input - best_e) >= cfg.stage2_min_rest then
            local w1 = ordered[1].text
            local rest = input:sub(best_e + 1)
            local fc = _G.llm_filter_cache
            local w2 = nil
            if fc and fc.s2 and fc.s2.w1 == w1 and fc.s2.rest == rest then
                w2 = fc.s2.w2 or nil
                flags.s2 = "hit"
            else
                flags.s2 = "run"
                local okc, r1 = pcall(second_stage, env, llm, context, w1, rest)
                if okc and r1 then w2 = r1 end
                if fc then fc.s2 = { w1 = w1, rest = rest, w2 = w2 or false } end
            end
            if w2 then
                if rp then rp.s2w1 = w1 end   -- 回放：第一阶段首位变了时，第二阶段结果不能沿用
                local okcand, cand = pcall(function()
                    local st = orig[1]._start
                    return with_preedit(Candidate("sentence", type(st) == "number" and st or 0,
                                                  #input, w1 .. w2, cfg.badge2), full_preedit(orig, input, w1 .. w2))
                end)
                if okcand and cand then extra_first = cand end
            end
        end

        for i, c in ipairs(ordered) do
            if i == 1 and cfg.badge ~= "" then
                local cm = c.comment
                if cm and cm ~= "" then cm = cm .. " " .. cfg.badge else cm = cfg.badge end
                emit(ShadowCandidate(c, c.type, c.text, cm, true))
            else
                emit(c)
            end
        end
        for _, c in ipairs(all) do
            if not seen[c.text] then emit(c) end
        end
    else
        for _, c in ipairs(all) do emit(c) end
    end
    finish()
end

-- === 候选异常诊断 ===
-- 只记数字与候选类型，不记拼音和候选文字，写进用户目录的 suzu_diag.txt（与核心的诊断同一个文件）。
-- 纯拼音输入（2～12 个字母，不以 i、u、v 开头）时：进过滤器时 capture 没复位、上游送来的候选不足 3 个、或准备输出的比上游少且不足 3 个，
-- 就写一次，连同最近 16 次过滤调用的摘要。每 30 秒最多一次，进程内最多 200 次。
local diag = { ring = {}, next = 1, last = 0, dumps = 0 }

local function diag_note(rec)
    diag.ring[diag.next] = rec
    diag.next = diag.next % 16 + 1
end

local function diag_dump(why, rec)
    local now = os.time()
    if diag.dumps >= 200 or now - diag.last < 30 then return end
    diag.last = now
    diag.dumps = diag.dumps + 1
    local ok, ud = pcall(function() return rime_api.get_user_data_dir() end)
    if not ok or not ud or ud == "" then return end
    local path = ud .. "/suzu_diag.txt"
    local f = io.open(path, "a")
    if not f then return end
    f:write(string.format("=== %s lua anomaly=%s %s\n", os.date("%m-%d %H:%M:%S"), why, rec))
    f:write("recent filter calls (oldest first): time input_len native(types) cap ok stuck exhausted\n")
    for i = 0, 15 do
        local r = diag.ring[(diag.next + i - 1) % 16 + 1]
        if r then f:write("  ", r, "\n") end
    end
    f:close()
end

-- === 外层包装 ===
-- 开关关闭：原样惰性透传（不取尽候选）。
-- 开关打开：只取前 scan_limit 个候选做重排（雾凇词库大，输入单个字母时候选数以万计，
-- 取尽会卡），其余候选保持惰性透传；先收集、再 yield（Rime 只拉取窗口所需数量，之后会丢弃协程）；
-- inner 出错时退回原生顺序，不让候选窗变空。
return function(translation0, env)
    use_config(env)
    local diag_stuck = capture ~= nil   -- 上一次调用没走到 capture = nil：说明有重入或中途退出
    -- 读入候选时先跳过画不出的：不占重排名额，选词统计里的位次也与实际显示一致
    if okgg then pcall(gg.refresh) end
    local translation = translation0
    if okgg and gg.count() > 0 then
        -- librime-lua 的 iter() 返回 next 函数和 translation 本身，next 必须带 translation 调用（for-in 会自动带上）
        translation = { iter = function()
            local f, s = translation0:iter()
            return function()
                while true do
                    local c = f(s)
                    if c == nil or drawable(c.text) then return c end
                end
            end
        end }
    end
    -- 关 AI：旧模式原样透传；统一排序照常排序，只是不用模型（λ = 0）
    if not env.engine.context:get_option("ai_rerank") and cfg.ranker ~= "unified" then
        dbg("filter called: switch OFF in this session")
        -- 本次没有重排：边透传边记下各候选的位次（Rime 只拉取候选窗用到的部分，选中的候选一定在其中），
        -- 供整段上屏时补全选词记录（select_info.lua）
        local info = { input = env.engine.context.input or "", o = {}, f = {}, n = 0, s1 = "-", s2 = "-",
                       ft = "", of = "", off = true, t = os.time(), prev = okpp and pp.prev() or nil }
        _G.ai_select_info = info
        local k = 0
        for cand in translation:iter() do
            k = k + 1
            if k == 1 then info.ft, info.of = cand.text, cand.text end
            if not info.f[cand.text] then info.f[cand.text] = k; info.o[cand.text] = k end
            yield(cand)
        end
        return
    end
    dbg("filter called: switch ON")

    local t0 = os.clock()
    local n0 = _G.llm_infer_n or 0
    flags = {}
    -- 回放数据（见 replay_cands）：选词统计要用；Android 的选错修正也要用其中的 rp.nat（同页候选及其终点），
    -- 所以客户端库有 fix_note 时也整理。以前只在开了诊断记录时才有，默认配置下选错修正提示不出现
    local llm0 = _G.ai_rerank_llm
    if _G.ai_select_stats_on or (llm0 and llm0.fix_note) then flags.rp = {} end

    local native = {}
    for cand in translation:iter() do
        native[#native + 1] = cand
        if #native >= cfg.scan_limit then break end
    end
    local k = 0
    local proxy = { iter = function() return function() k = k + 1; return native[k] end end }

    -- 超时补刷：前端切换内部选项 _suzu_refresh 触发按原输入重算。这一轮模型请求只给很短的时限，
    -- 结果已在缓存里就直接用，还没算完就照原样返回，不拖住下一个按键
    local ctx0 = env.engine.context
    local rv = ctx0:get_option("_suzu_refresh")
    local refreshing = _G.ai_refresh_opt ~= nil and _G.ai_refresh_opt ~= rv
    _G.ai_refresh_opt = rv
    local saved_budget, saved_lat
    if refreshing and llm0 then
        saved_budget, saved_lat = llm0.budget_ms, cfg.lattice_budget_ms
        pcall(function() llm0.budget_ms = 10 end)
        cfg.lattice_budget_ms = 10
    end
    local to0 = llm0 and tonumber(llm0.timeouts) or nil

    capture = {}
    local ok, err = pcall(inner, proxy, env)
    local cap = capture
    capture = nil

    if saved_budget then
        pcall(function() llm0.budget_ms = saved_budget end)
        cfg.lattice_budget_ms = saved_lat
    end
    -- 这一轮有模型请求超时：留给前端判断要不要补刷（Android 读这个属性；桌面由核心的完成通知驱动）
    local to1 = llm0 and tonumber(llm0.timeouts) or nil
    ctx0:set_property("_suzu_stale", (to0 and to1 and to1 > to0) and "1" or "")
    if not ok and cfg.debug_latency then
        append_line("llm_errors.txt", os.date("%H:%M:%S") .. " " .. tostring(err))
    end
    if not ok or #cap == 0 then cap = native end
    -- 全小写输入里的英文（这个 bug 很奇怪）：排序之后再看混合词图，分差够才放进前两位
    if ok and cfg.mixed_lower and cfg.ranker == "unified" and llm0 and ctx0:get_option("ai_rerank") then
        local inp = env.engine.context.input or ""
        if #inp >= 3 and inp:match("^[a-z']+$") then
            local m = mixed_insert(cap, inp, env, llm0, true)
            if m then cap = m end
        end
    end
    -- 长句只留排在最前的 long_sentence_keep 条（惰性透传的部分在最后同样处理）
    local input_now = env.engine.context.input or ""
    local long_seen = 0
    local function keep_cand(c)
        if cfg.long_sentence_keep <= 0 or not long_sentence(c, input_now) then return true end
        long_seen = long_seen + 1
        return long_seen <= cfg.long_sentence_keep
    end
    do
        local kept = {}
        for _, c in ipairs(cap) do if keep_cand(c) then kept[#kept + 1] = c end end
        cap = kept
    end
    if okgg and gg.count() > 0 then   -- AI 造出来的候选（两阶段拼接、候选生成）没经过读入时的检查，输出前再查一次
        local kept = {}
        for _, c in ipairs(cap) do if drawable(c.text) then kept[#kept + 1] = c end end
        cap = kept
    end

    -- 选词信息：每个候选在原始顺序和最终顺序里的位次，供选词统计、语料、纠错记忆与事件流使用（只在内存里）。
    -- 整段上屏时选词通知里取不到候选，要靠它补全（select_info.lua），所以统计关闭时也保留
    do
        local o, fpos = {}, {}
        for i, c in ipairs(native) do if not o[c.text] then o[c.text] = i end end
        for i, c in ipairs(cap) do if not fpos[c.text] then fpos[c.text] = i end end
        _G.ai_select_info = { input = env.engine.context.input or "", o = o, f = fpos, n = #native,
                              s1 = flags.s1 or "-", s2 = flags.s2 or "-",
                              ft = cap[1] and cap[1].text or "", of = native[1] and native[1].text or "",
                              mg = flags.mg, gated = flags.gated or 0, mtop = flags.mtop or 0,
                              rp = ok and flags.rp or nil, t = os.time(),
                              prev = okpp and pp.prev() or nil }   -- 上屏前的“前一个词”（整段上屏时纠错记忆要用）
    end

    if cfg.debug_latency then
        local input = env.engine.context.input or ""
        append_line("llm_latency.txt", string.format("%d|%.1f|%d|s1=%s|s2=%s|shr=%s", #input,
            (os.clock() - t0) * 1000, (_G.llm_infer_n or 0) - n0,
            flags.s1 or "-", flags.s2 or "-", flags.shr or "-"))
    end

    do
        local input = env.engine.context.input or ""
        local types, tn = {}, {}
        for _, c in ipairs(native) do
            local ty = c.type or "?"
            if not types[ty] then types[ty] = 0; tn[#tn + 1] = ty end
            types[ty] = types[ty] + 1
        end
        table.sort(tn)
        local parts = {}
        for _, ty in ipairs(tn) do parts[#parts + 1] = ty .. ":" .. types[ty] end
        local rec = string.format("%s len=%d native=%d(%s) cap=%d ok=%d stuck=%d exhausted=%d",
            os.date("%H:%M:%S"), #input, #native, table.concat(parts, ","), #cap, ok and 1 or 0,
            diag_stuck and 1 or 0, #native < cfg.scan_limit and 1 or 0)
        diag_note(rec)
        if #input >= 2 and #input <= 12 and input:match("^[a-hj-tw-z][a-z']*$") then   -- 不以 i、u、v 开头
            local why = nil
            if diag_stuck then why = "stuck"
            elseif #native < 3 then why = "native"
            elseif #cap < 3 and #cap < #native then why = "cap" end
            if why then pcall(diag_dump, why, rec) end
        end
    end

    -- 记下这一键的首选，下一键做前缀稳定性（stick_anchor）
    local st = _G.ai_rerank_state
    if st then
        local c1 = cap[1]
        if not (st.top and st.top.input == input_now) then st.prev = st.top end   -- 同一输入重算（超时补刷）时保留再前一键
        st.top = c1 and { input = input_now, text = c1.text, full = cand_end(c1) == #input_now } or nil
    end

    for _, c in ipairs(cap) do yield(c) end
    -- scan_limit 之后的候选：惰性透传
    for cand in translation:iter() do
        if keep_cand(cand) then yield(cand) end
    end
end
