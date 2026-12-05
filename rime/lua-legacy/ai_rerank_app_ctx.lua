-- ai_rerank_app_ctx.lua — 把应用里光标前的文字接到共用的 ai_rerank_* Lua 上（Android 与 Windows 共用的接入层）。
-- 共用的 ai_rerank_processor 只知道本会话上屏的词；客户端库还能给出应用里光标前的真文字（llm_context，读不到返回 nil）：
--   Android：改版 Trime 用 InputConnection.getTextBeforeCursor 读，经 JNI 写进 librime_llm.so（密码框、无痕模式不读）；
--   Windows：rime_llm.dll 经 UIA / COM 读，另有 kick_context、edit_reset_context、fg_changed、click_happened。
-- 没有的接口按“没发生”处理。本文件不改共用 Lua，只做三件事：
--   1) 把 _G.ai_rerank_context_get 换成“先读应用文字、读不到退回上屏历史”的版本（净化后再给 filter 与预解码）；
--   2) 点击鼠标、切换前台应用时，用 ai_rerank_processor 现成的运行时选项 ai_ctx_reset 清空它的上屏历史；
--      退格、方向键等编辑键、点击之后让快照失效并延迟重读；上屏后立刻重读（kick）。
--      Android 的光标移动由 Trime 自己置 ai_ctx_reset，快照刷新后置 ai_ctx_prepare 触发预解码。
--   3) 预解码：上屏通知里按“光标前文 + 刚上屏的字”提前预解码下一段上文；每次按键再按“filter 实际会用的上文”补一次
--      （ai_rerank_processor 也经 _G.ai_rerank_context_get 取同一段上文，两边请求相同，核心会去重）。
-- 位置：engine/processors 里放在 ai_rerank_processor 之后（预解码要以本文件的为准）。
-- 配置：llm_rerank/context_source: auto（默认）| history（只用上屏历史，排查用）。
-- 隐私：不写任何文件；读到的文字只在内存里，不记录。
-- Windows 也挂载本文件（原 Windows 专用的 ai_rerank_win_ctx.lua 与本文件代码相同，已删除）。

-- 上文净化（与旧 llm_processor 相同）：UIA/COM 读到的文字可能夹着路径、代码、网址、界面文字，
-- 字符级学生模型只在中文句子上训练，这样的上文会把重排带偏。从光标处往回取，遇到明显不是自然语言的字符
-- （路径、代码符号、终端界面的框线字符）或过长的英文串就截断；截完不足 2 个字按没有上文处理（不重排）。
-- 应用文字截完后少于 2 个汉字时也不用，退回上屏历史：终端（如 Claude Code）里读到的“光标前文字”常是界面边框、
-- 空格和英文提示，而不是正在打的那句话（Mac 2026-10-23：门控后 54% 的选词遇到这种上文）。
local BAD_CTX_CHARS = { ["\\"] = true, ["/"] = true, ["_"] = true, ["="] = true, ["<"] = true, [">"] = true,
                        ["{"] = true, ["}"] = true, ["["] = true, ["]"] = true, ["|"] = true, ["`"] = true,
                        ["@"] = true, ["#"] = true, ["^"] = true, ["~"] = true, ["$"] = true, ["%"] = true,
                        ["*"] = true, ["+"] = true, ["&"] = true }
local MAX_ASCII_RUN = 10
-- 框线与方块字符（U+2500–U+259F）：终端界面的边框，读到它说明已经出了正在编辑的文字
local function is_box(cp) return cp >= 0x2500 and cp <= 0x259F end
local function han_count(t)
    local n = 0
    for _, cp in utf8.codes(t) do
        if (cp >= 0x4E00 and cp <= 0x9FFF) or (cp >= 0x3400 and cp <= 0x4DBF) then n = n + 1 end
    end
    return n
end
local function clean_ctx(t)
    if not t or t == "" then return "" end
    local chars = {}
    for _, cp in utf8.codes(t) do chars[#chars + 1] = utf8.char(cp) end
    local out, run, hit_bad = {}, 0, false
    for i = #chars, math.max(1, #chars - 80), -1 do
        local c = chars[i]
        if BAD_CTX_CHARS[c] or is_box(utf8.codepoint(c)) then hit_bad = true; break end
        if #c == 1 and c:match("[%w]") then
            run = run + 1
            if run > MAX_ASCII_RUN then
                for _ = 1, run - 1 do table.remove(out) end
                break
            end
        else
            run = 0
        end
        out[#out + 1] = c
    end
    local res = {}
    for i = #out, 1, -1 do res[#res + 1] = out[i] end
    local str = table.concat(res)
    if hit_bad then str = str:gsub("^%w+", "") end
    if (utf8.len(str) or 0) < 2 then return "" end
    return str
end

local NAV_KEYS = { Left = true, Right = true, Up = true, Down = true,
                   Home = true, End = true, Page_Up = true, Page_Down = true }
local function is_edit_key(k)
    if k == "BackSpace" or k == "Delete" or k == "Return" or k == "KP_Enter"
       or k == "Control+BackSpace" or k == "Control+Delete"
       or k:match("^Control%+[zyvxZYVX]$") then
        return true
    end
    if NAV_KEYS[k] then return true end
    for name in pairs(NAV_KEYS) do
        if #k > #name and k:sub(-#name) == name then return true end
    end
    return false
end

local history_mode = false      -- llm_rerank/context_source = history
local base_get = nil            -- 共用 processor 原来的上文函数
local wrapped = nil             -- 本文件换上去的版本
local last_prep = nil
local last_prep_t = 0
local PREP_TTL = 30             -- 超过 30 秒允许同上文再次预解码，覆盖守护进程空闲卸载或缓存淘汰

-- extra：还没进快照与上屏历史的文字（上屏通知里刚上屏的字）。上屏后下一次按键时，
-- 快照与历史都已追加了这段文字，用同样的规则取出的上文与这里一致，预解码就能命中
local function app_context_text(extra)
    extra = extra or ""
    local llm = _G.ai_rerank_llm
    if not history_mode and llm and llm.llm_context then
        local ok, t = pcall(llm.llm_context)
        if ok and type(t) == "string" and #t + #extra > 0 then
            local c = clean_ctx(((t .. extra):gsub("%s+", "")))
            if han_count(c) >= 2 then return c end
        end
    end
end

local function ctx_text(extra)
    extra = extra or ""
    return app_context_text(extra) or clean_ctx((base_get and base_get() or "") .. extra)
end

local function prepare_text(c)
    local llm = _G.ai_rerank_llm
    c = (c or ""):gsub("%s+", "")      -- 与 filter 一致（它对取到的上文去空白）
    local now = os.time()
    if llm and llm.prepare and (c ~= last_prep or now - last_prep_t >= PREP_TTL) then
        if llm.prepare(c) then
            last_prep = c
            last_prep_t = now
        end
    end
end

-- 共用 processor 在第一次加载时才定义 _G.ai_rerank_context_get；每次按键检查一下，还没换就换上
local function ensure_wrapped()
    local cur = _G.ai_rerank_context_get
    if cur and cur ~= wrapped then
        base_get = cur
        wrapped = function() return ctx_text() end
        _G.ai_rerank_context_get = wrapped
    end
end

local function on_option(c, name)
    if name == "ai_ctx_reset" and c:get_option(name) then
        last_prep = nil
        last_prep_t = 0
        return
    end
    if name ~= "ai_ctx_prepare" or not c:get_option(name) then return end
    c:set_option(name, false)
    if c.input ~= "" or c:get_option("ascii_mode") or not c:get_option("ai_rerank") then return end
    ensure_wrapped()
    local text = app_context_text()
    if text then prepare_text(text) end
end

-- 上屏通知（每个会话在 init 里挂、fini 里断开；以前用全局标志只挂一次，挂在第一个会话上，之后新建的会话都收不到）
local function on_commit(c)
    local llm = _G.ai_rerank_llm
    if not llm or not c:get_option("ai_rerank") then return end
    ensure_wrapped()
    -- 上屏这一刻就预解码下一段上文（光标前文 + 刚上屏的字），多出一整个键间间隔来算。
    -- 要在 kick 之前取快照：kick 之后快照可能已含上屏文字，再追加一次就重复了
    if llm.prepare and wrapped and not c:get_option("ascii_mode") then
        local okt, txt = pcall(function() return c:get_commit_text() end)
        if okt and type(txt) == "string" and txt ~= "" then pcall(prepare_text, ctx_text(txt)) end
    end
    -- 上屏后立刻刷新光标前文快照（读链在后台线程，下一键即有新鲜上文）
    if llm.kick_context then pcall(llm.kick_context) end
end

local function processor(key, env)
    if key:release() then return 2 end
    local ctx = env.engine.context
    ensure_wrapped()
    local llm = _G.ai_rerank_llm
    if not llm or not wrapped or not ctx:get_option("ai_rerank") then return 2 end

    -- 点击：光标可能移动，上屏历史不再代表光标前的内容；快照同样是旧时刻的，失效后重读
    if llm.click_happened and llm.click_happened() then
        ctx:set_option("ai_ctx_reset", true)       -- ai_rerank_processor 收到后清空历史与个人词对的“前一个词”
        if llm.edit_reset_context then pcall(llm.edit_reset_context) end
    end
    -- 切换到别的应用：旧窗口的历史不能冒充新窗口的上文（DLL 内部比前台进程号）
    if llm.fg_changed and llm.fg_changed() then
        ctx:set_option("ai_ctx_reset", true)
    end
    -- 编辑位置变化的键（退格、方向键、回车、撤销粘贴等，且没有未上屏编码）：快照失效并延迟重读
    if ctx.input == "" and is_edit_key(key:repr()) and llm.edit_reset_context then
        pcall(llm.edit_reset_context)
    end
    -- 英文模式下直接打进应用的字符不经过上屏，光标前的文字变了却没有 commit 通知：让快照失效。
    -- 只作废、不重读：连续打英文时文字一直在变，每键都读会频繁打断前台应用（去掉周期读就是为了避免这一点）；
    -- 切回中文后第一个键由 llm_context 补读，那时应用里的文字已经不再变。旧核心没有 invalidate_context，退回 edit_reset。
    -- 英文模式也不做下面的预解码：没有中文要打，而预解码要取上文，会触发补读。
    -- 中文模式下打字母只是开始输入编码，应用里的文字没变，不算（Windows 不再周期读取，这类变化只能靠事件发现）
    if ctx:get_option("ascii_mode") then
        if ctx.input == "" and not key:ctrl() and not key:alt() and key.keycode >= 0x20 and key.keycode < 0x7f then
            local f = llm.invalidate_context or llm.edit_reset_context
            if f then pcall(f) end
        end
        return 2
    end

    -- 预解码以 filter 实际会用的上文为准
    if llm.prepare then
        prepare_text(ctx_text())
        if llm.is_ready and not llm.is_ready() then last_prep = nil end
    end
    return 2
end

return setmetatable({
    init = function(env)
        local ok, src = pcall(function() return env.engine.schema.config:get_string("llm_rerank/context_source") end)
        history_mode = ok and src == "history"
        env.app_ctx_conn = env.engine.context.commit_notifier:connect(on_commit)
        env.app_ctx_option_conn = env.engine.context.option_update_notifier:connect(on_option)
    end,
    fini = function(env)
        if env.app_ctx_conn then pcall(function() env.app_ctx_conn:disconnect() end) end
        env.app_ctx_conn = nil
        if env.app_ctx_option_conn then pcall(function() env.app_ctx_option_conn:disconnect() end) end
        env.app_ctx_option_conn = nil
    end,
    func = processor,
}, { __call = function(_, key, env) return processor(key, env) end })
