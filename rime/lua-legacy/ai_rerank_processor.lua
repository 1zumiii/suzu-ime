-- ai_rerank_processor.lua — AI 重排的按键处理器（rime-llm-rerank 的 macOS 移植）
-- 原项目：zhanghaozhecn/rime-llm-rerank（署名许可，作者 zhanghaozhecn）；逻辑取自其 Windows 侧修改版。
-- 作用：加载 rime_llm.so；维护"上文"（本会话内上屏的词）；每次按键后异步预解码；编辑键后重置上文。
-- 开关：方案开关 ai_rerank。关闭时不加载模型、不预解码；纠错记忆等个人习惯的记录与此开关无关。
-- 隐私：本文件维护的上文只存在内存里，来自 Rime 自己的 commit_history；应用里光标前的文字由 ai_rerank_app_ctx 另行接入。
--       默认写入用户目录的只有纠错记忆（recent_choices.tsv，见 personal_pairs.lua）和不含输入内容的诊断信息；
--       选词统计、训练语料与回放数据默认关闭，须在本机手动开启，说明见下文“选词统计与训练语料”。全部只留本机。
-- 配置（llm_rerank 节点）：student_model / student_vocab 模型与词表的路径（默认用户目录里的 suzu.gguf、suzu.vocab.txt）；
--       cpu_cores 推理线程数；idle_unload_minutes_student 空闲多少分钟后卸载模型，默认 0 = 不卸载；
--       generate / gen_beam / lexicon_dir 候选生成，见 apply_config。
-- 在 engine/processors 增加 - lua_processor@*ai_rerank_processor（放在最前面）

local select_info = require("select_info")   -- 选词通知里取“这一次选了什么”（含整段上屏的补全）

-- os.rename 在 Windows 上目标已存在会失败（C 运行库的行为）；先试，失败再删掉目标重来。
local function replace_file(src, dst)
    if os.rename(src, dst) then return true end
    os.remove(dst)
    return os.rename(src, dst)
end

local history = {}       -- 当前会话上屏词序列（base 之后）
local prev_hist = {}
-- 上文基座：清空上文那一刻 commit_history 的快照，只认快照之后新增的上屏。
-- commit_history 最多 20 条，满了以后长度不变，不能按条数找新增部分（以前按条数：满 20 条后按方向键等编辑键，
-- 之后的上文一直为空，直到退格或回车让 librime 清空记录；2026-11-21 在真实 librime 上复现）。
-- 改按“快照的末尾与当前记录的开头重叠多少”找，与 input_log.flush_commits 的做法相同。
local commit_base = {}
-- 记录规整成 {text, type}：真实环境里是 CommitRecord（userdata），测试桩可能给表或别的值，都不能在回调里报错
local function snapshot(all)
    local s = {}
    for i, r in ipairs(all or {}) do
        local tr = type(r)
        if tr == "table" or tr == "userdata" then
            local ok, t, ty = pcall(function() return r.text, r.type end)
            s[i] = { text = ok and tostring(t or "") or "", type = ok and tostring(ty or "") or "" }
        else
            s[i] = { text = tostring(r), type = "" }
        end
    end
    return s
end
-- 返回 all 里属于快照的条数（快照末尾与 all 开头的最长重叠）；all[返回值 + 1] 起是新增的上屏
local function base_overlap(base, all)
    local cur = snapshot(all)
    for len = math.min(#base, #cur), 1, -1 do
        local match = true
        for j = 1, len do
            local a, b = base[#base - len + j], cur[j]
            if a.text ~= b.text or a.type ~= b.type then match = false; break end
        end
        if match then return len end
    end
    return 0
end
local llm_prep = nil
local last_prep_ctx = ""
local load_tried = false

local NAV_KEYS = { Left = true, Right = true, Up = true, Down = true,
                   Home = true, End = true, Page_Up = true, Page_Down = true }

-- 导航/换行类键（含 Control+Left、Shift+Home 等：以导航键名结尾的 repr 都算）
local function is_nav_ish_key(k)
    if NAV_KEYS[k] or k == "Return" or k == "KP_Enter" then return true end
    for name in pairs(NAV_KEYS) do
        if #k > #name and k:sub(-#name) == name then return true end
    end
    return false
end

-- 编辑位置变化键：退格/删除、导航、回车，以及撤销/重做/粘贴/剪切
-- 这些键之后，会话上屏词序列不再代表光标前的内容 → 上文重置为空
local function is_edit_key(k)
    if k == "BackSpace" or k == "Delete"
       or k == "Control+BackSpace" or k == "Control+Delete"
       or k:match("^Control%+[zyvxZYVX]$")
       or is_nav_ish_key(k) then
        return true
    end
    return false
end

local function reset_history()
    history = {}
    prev_hist = {}
    local ok, pp = pcall(require, "personal_pairs")   -- 编辑位置变了，个人词对的「前一个词」也作废
    if ok then pcall(pp.reset) end
end

local function user_dir()
    local ok, ud = pcall(function() return rime_api.get_user_data_dir() end)
    if ok and ud and ud ~= "" then return ud end
    return nil
end

local function shared_dir()
    local ok, sd = pcall(function() return rime_api.get_shared_data_dir() end)
    if ok and sd and sd ~= "" then return sd end
    return nil
end

-- 诊断日志（只写事件名与错误信息，不含任何输入和候选文字）：初始化与选词统计出问题时用来定位
local function diag_line(msg)
    local ud = user_dir()
    if not ud then return end
    local path = ud .. "/select_stats_diag.txt"
    local fh = io.open(path, "a")
    if not fh then return end
    local size = fh:seek("end")
    fh:write(os.date("%m-%d %H:%M:%S "), msg, "\n")
    fh:close()
    if size and size > 20 * 1024 then replace_file(path, path .. ".old") end
end

-- 上文：只用本会话上屏的词。去空白（与 filter 保持一致，保证预解码命中）
local function get_context()
    return table.concat(history, "")
end
_G.ai_rerank_context_get = get_context

-- 异步预解码：上文变化时提前解码，按键时直接打分。
-- 取上文与 filter 用同一个函数（_G.ai_rerank_context_get）：挂了 ai_rerank_app_ctx 时它是应用里光标前的文字，
-- 以前这里固定用上屏历史，每次上屏后工作线程先白算一遍历史上文（手机上 46～60 ms），真正要用的那段排在它后面。
-- 英文模式不预解码：没有中文要打，而取应用文字可能触发补读。
local function trigger_prepare(ctx)
    if ctx and ctx:get_option("ascii_mode") then return end
    local getter = _G.ai_rerank_context_get or get_context
    local cur_ctx = (getter() or ""):gsub('%s+', '')
    if llm_prep and llm_prep.prepare and cur_ctx ~= last_prep_ctx then
        -- prepare 返回 true 才表示预解码真的排上了。模型还没加载好（刚启动、或被空闲卸载后）时它只会触发加载并返回 false，
        -- 这种情况不能记成"已预解码"，否则模型加载完成后上文没变，就再也不会补预解码。
        if llm_prep.prepare(cur_ctx) then last_prep_ctx = cur_ctx end
    end
end

-- 通知接线：连接记在 env 里，组件销毁（会话结束、换方案）时由 fini 断开。
-- 换方案时 librime 重建全部组件，但上下文对象不变；不断开的话，旧组件的回调会留在同一个上下文上，同一件事被处理两次。
local function connect(env, notifier, fn)
    local conn = notifier:connect(fn)
    if conn then
        env.ai_conns = env.ai_conns or {}
        env.ai_conns[#env.ai_conns + 1] = conn
    end
    return conn
end

local function schema_id(env)
    local ok, sid = pcall(function() return env.engine.schema.schema_id end)
    return (ok and type(sid) == "string") and sid or ""
end

-- librime-lua 的 Lua 状态由所有会话共用，本文件只加载一次。因此分三步：
--   load_module     加载 rime_llm 模块，整个 Lua 状态只做一次；
--   apply_config    把方案里的 llm_rerank 配置交给核心，方案变了就重做（核心是单例，以当前会话的方案为准）；
--   wire_session    接上这个会话的通知（熄屏、AI 开关），每个会话各做一次。

-- 加载 rime_llm.so（放在用户目录的 lua/ 下），只尝试一次
local function load_module()
    if load_tried then return llm_prep end
    load_tried = true
    local ud = user_dir()
    if ud then
        local pat = ud .. "/lua/?.so"
        if not package.cpath:find(pat, 1, true) then
            package.cpath = pat .. ";" .. package.cpath
        end
    end
    local ok, cpp = pcall(require, "rime_llm")
    local err1 = (not ok) and tostring(cpp) or nil
    if not ok or type(cpp) ~= "table" then
        -- Android（Trime）：库在 APK 的原生库目录里，按文件名由系统加载器解析
        local f, err2 = package.loadlib("librime_llm.so", "luaopen_rime_llm")
        if f then
            ok, cpp = pcall(f)
            if not ok then err2 = tostring(cpp) end
        end
        if not (ok and type(cpp) == "table") then
            if ud then
                local fh = io.open(ud .. "/llm_load_error.txt", "w")
                if fh then fh:write(tostring(err1), "\n", tostring(err2), "\n"); fh:close() end
            end
            return nil
        end
    end
    if ud then cpp.log_dir = ud end                    -- 日志只含模型路径与耗时，不含输入内容
    llm_prep = cpp
    _G.ai_rerank_llm = cpp
    return cpp
end

local applied_schema, applied_selection

local function model_selection()
    local ud = user_dir()
    local file = ud and io.open(ud .. "/.suzu-models/selection", "r")
    if not file then return nil end
    local selection = file:read("*l")
    file:close()
    return selection or "disabled"
end

local function model_file_exists(path)
    local file = path and io.open(path, "rb")
    if not file then return false end
    file:close()
    return true
end

local function apply_config(env, cpp, selection)
    local ud = user_dir()
    local sc = env.engine.schema.config
    applied_schema = schema_id(env)
    -- 模型（桌面端，进程内加载）：用户目录里的 suzu.gguf 与 suzu.vocab.txt（macOS 即 ~/Library/Rime），
    -- 也可用 llm_rerank/student_model、llm_rerank/student_vocab 指定路径。两个文件不全时退回 llm_rerank/model_path
    -- （词表按同名规则找）；都没有时核心返回 no_model，输入不受影响。核心只支持 Suzu。
    -- 安卓不走这里：守护进程启动时自己按同名文件找模型。
    if cpp.set_model and selection and selection ~= "legacy" then
        local revision = selection:match("^[%w_%-]+%-([0-9a-f]+)$")
        local dir = ud and revision and #revision == 40 and (ud .. "/.suzu-models/" .. selection)
        local sm = dir and (dir .. "/suzu.gguf")
        local sv = dir and (dir .. "/suzu.vocab.txt")
        if model_file_exists(sm) and model_file_exists(sv) then cpp.set_model(sm, sv)
        else cpp.set_model("", "") end
    elseif not cpp.set_enabled then
        local sm = sc:get_string("llm_rerank/student_model")
        local sv = sc:get_string("llm_rerank/student_vocab")
        if (not sm or sm == "") and ud then sm = ud .. "/suzu.gguf" end
        if (not sv or sv == "") and ud then sv = ud .. "/suzu.vocab.txt" end
        if model_file_exists(sm) and model_file_exists(sv) then
            if cpp.set_model then
                cpp.set_model(sm, sv)
            else
                cpp.model_path = sm
                cpp.student_vocab = sv
            end
        else
            local mp = sc:get_string("llm_rerank/model_path")
            if not mp or mp == "" then mp = sm end
            if mp and mp ~= "" then cpp.model_path = mp end
        end
    end
    local cores = sc:get_int("llm_rerank/cpu_cores")
    if cores then cpp.n_threads = cores end
    -- 核心一次打分的候选上限（n_seq_max − 1，默认 11）要容得下过滤器的打分组（llm_rerank/max_candidates，默认 10）。
    -- 不够时核心只给前几个候选打分，过滤器拿不全分数，整次重排作废。进程内核心在这里调大，只调大不调小；
    -- 手机守护进程的上限由启动参数 --n-seq-max 决定，这里改不了，过滤器发现不够时自动降到核心上限（_G.llm_cand_cap）
    if not cpp.set_enabled then
        local mc = sc:get_int("llm_rerank/max_candidates") or 10
        local smc = sc:get_int("llm_rerank/sentence_max_candidates") or 16
        local need = math.max(mc, smc) + 1
        pcall(function()
            if (tonumber(cpp.n_seq_max) or 0) < need then cpp.n_seq_max = need end
        end)
    end
    _G.llm_cand_cap = nil
    -- 候选生成（llm_rerank/generate）：词典是用户目录里随方案部署的词库目录，默认 cn_dicts（雾凇）；
    -- 方案可用 llm_rerank/lexicon_dir 指定别的目录（如白霜 cn_dicts_frost），切换方案时词典跟着换，模型不重载。
    -- 进程内核心直接设置；手机的守护进程由启动参数决定 --gen-beam，词典目录名经 set_lexicon 下发
    local gen_on = sc:get_bool("llm_rerank/generate")
    if gen_on == nil then gen_on = true end        -- 默认开启；核心没有生成接口时下面的赋值无效，过滤器会自动跳过
    if gen_on then
        local gb = sc:get_int("llm_rerank/gen_beam") or 20
        local lex = sc:get_string("llm_rerank/lexicon_dir")
        if not lex or not lex:match("^[%w_%-]+$") then lex = "cn_dicts" end
        if cpp.set_lexicon then
            pcall(cpp.set_lexicon, lex)
        else
            local function has_lexicon(dir)
                if not dir then return false end
                for _, probe in ipairs({ "8105.dict.yaml", "base.dict.yaml" }) do
                    local fh = io.open(dir .. "/" .. probe, "rb")
                    if fh then fh:close() return true end
                end
                return false
            end
            local lex_path = nil
            if ud and has_lexicon(ud .. "/" .. lex) then
                lex_path = ud .. "/" .. lex
            else
                local sd = shared_dir()
                if sd and has_lexicon(sd .. "/" .. lex) then
                    lex_path = sd .. "/" .. lex
                elseif ud then
                    lex_path = ud .. "/" .. lex
                end
            end
            if lex_path then pcall(function() cpp.lexicon_dir = lex_path end) end
        end
        pcall(function() cpp.gen_beam = gb end)
    end
    -- 空闲多少分钟没用就卸载模型，下次打字时自动加载回来（期间不重排）。0 = 不卸载，这是默认值：Suzu 只占一百多 MB，常驻即可。
    -- 键名是 idle_unload_minutes_student；旧键 idle_unload_minutes 是给已移除的大模型用的，不再读取，
    -- 已有配置里留着它也不会让 Suzu 被卸载。
    local idle = sc:get_int("llm_rerank/idle_unload_minutes_student") or 0
    cpp.idle_unload_sec = math.max(0, idle) * 60
end

local function wire_session(env, cpp)
    if env.ai_llm_wired then return end
    env.ai_llm_wired = true
    -- Android：Trime 在亮屏/熄屏时设置 Rime 选项 screen_off；转给常驻推理进程，熄屏后它会更快卸载模型（其他平台没有这个函数）
    if cpp.screen_off then
        connect(env, env.engine.context.option_update_notifier, function(c, name)
            if name == "screen_off" then pcall(cpp.screen_off, c:get_option("screen_off")) end
        end)
    end
    -- Android：手动启停。方案开关 ai_rerank（工具栏的 AI 徽标点一下就是切它）同步给常驻推理进程：
    -- 关 = 立刻卸载模型并拒绝一切推理（进程只剩待命，不占 CPU）；开 = 允许按需加载。
    -- 守护进程把用户最后一次手动选择记在文件里，重启后恢复，所以它才是开关状态的准绳：会话启动时不向它推送开关，
    -- 而是读它的状态来对齐方案开关；启动后 3 秒内方案开关因会话重置（回到默认值）产生的变化也不推送，按守护进程的状态改回去。
    -- （此前每次 Trime 重建会话都把默认的“关”推给守护进程，模型就被卸载，要手动再开。）
    if cpp.set_enabled then
        local c = env.engine.context
        local function daemon_enabled()
            local ok, js = pcall(cpp.status)
            local v = ok and type(js) == "string" and js:match('"enabled"%s*:%s*(%a+)')
            if v == "true" then return true elseif v == "false" then return false end
            return nil     -- 守护进程没起来或是旧版本，拿不到状态
        end
        -- 徽标手动切换时，Trime 先设临时选项 _ai_manual 再改 ai_rerank：这是用户的操作，不受 3 秒窗口限制，直接推送。
        -- （键盘刚弹出时第一次点徽标会触发会话建立，点击正好落在窗口里，以前会被改回去，要点好几次才生效。）
        local settle_until = os.time() + 3
        connect(env, c.option_update_notifier, function(cc, name)
            if name ~= "ai_rerank" then return end
            local v = cc:get_option("ai_rerank")
            local manual = cc:get_option("_ai_manual")
            if manual then cc:set_option("_ai_manual", false) end
            if not manual and os.time() <= settle_until then
                local s = daemon_enabled()
                if s ~= nil then
                    if s ~= v then cc:set_option("ai_rerank", s) end
                    return
                end
            end
            pcall(cpp.set_enabled, v)
        end)
        -- 对齐：方案开关改成守护进程的状态。守护进程还没起来时先不推送，等第一批按键里再试（最多 5 次，避免守护进程长期不在时拖慢按键）
        env.switch_align = function()
            local s = daemon_enabled()
            if s == nil then return false end
            if s ~= c:get_option("ai_rerank") then c:set_option("ai_rerank", s) end
            return true
        end
        env.switch_align_pending = not env.switch_align()
        env.switch_align_tries, env.switch_align_at = 0, 0
    end
end

-- 会话初始化与按键时都走这里：模块没加载就加载，方案变了就重新下发配置，这个会话没接线就接上
local function load_llm(env)
    local cpp = load_module()
    if not cpp then return end
    local selection = cpp.set_model and model_selection() or nil
    if applied_schema ~= schema_id(env) or applied_selection ~= selection then
        local ok, err = pcall(apply_config, env, cpp, selection)
        if ok then
            applied_selection = selection
        else
            applied_schema = nil
            diag_line("apply_config error: " .. tostring(err))
        end
    end
    wire_session(env, cpp)
end

-- === 光标被点动后清空上文（安卓）===
-- 改版 Trime 发现光标位置变化不是输入法自己的编辑引起的（用户点击或拖动了光标，例如回头补充内容），
-- 就把运行时选项 ai_ctx_reset 置 true；这里收到后清空上文和个人词对的“前一个词”，避免把别处的词当成当前位置的上文。
local function setup_ctx_reset(env)
    connect(env, env.engine.context.option_update_notifier, function(c, name)
        if name == "ai_ctx_reset" and c:get_option(name) then
            c:set_option(name, false)
            reset_history()
            local ch = c.commit_history
            if ch then commit_base = snapshot(ch:to_table()) end
            _G.llm_filter_cache = nil
            local il = package.loaded["input_log"]   -- 输入事件流：记一次失步（setup 顺序在 input_log 之前，不能直接引用）
            if il and env.input_log then pcall(il.note_reset, env) end
        end
    end)
end

-- === 纠错记忆（默认开启，本机，见 personal_pairs.lua）===
-- 在“前一个词 + 输入的拼音”这个情境下，记下用户选了哪个词：选了非首位的权重 2.0（明确的纠正），选了首位的 0.5。
-- 之后同样的情境再出现，ai_rerank_filter 和 recent_boost_filter 会让用户选过的词优先。记录在 recent_choices.tsv。
local function setup_choice_memory(env)
    local okp, pp = pcall(require, "personal_pairs")
    if not okp then return end
    pcall(pp.init)
    connect(env, env.engine.context.select_notifier, function(ctx)
        pcall(function()
            if ctx:get_option("ai_no_log") then return end   -- 密码框、数字框等不记
            if select(2, pcall(function() return ctx:get_option("suzu_corr_off") end)) == true then return end   -- Android 设置页关掉了纠错记忆
            local s = select_info.resolve(ctx, "choice")
            if not s or not s.whole or not s.input:match("^[a-z]+$") then return end   -- 只选了前半截：不记
            -- 整段上屏时上屏已先发生，pp.prev() 已是刚上屏的词，要用过滤器在上屏前记下的“前一个词”
            local prev
            if s.filled then prev = s.info.prev else prev = pp.prev() end
            if not prev then return end
            pp.record_choice(prev, s.input, s.text, s.sel > 1 and 2.0 or 0.5)
        end)
    end)
end

-- === 选错修正建议（只在改版 Trime 上，客户端库有 fix_note 时）===
-- 每次整段选词都把所选词和同页候选（与它同一切分终点，按 Rime 原顺序前 8 个）登记到客户端库，并标明是否选了
-- AI 改过的首位（这类选错率高，Trime 用较低的门槛）。Trime 上屏时领取，停顿后补上右侧文字给整句打分，
-- 分差够大才在工具栏提示“A → B”；光标点回这个词时在候选栏列出这些候选供换词（见补丁 0006 的 SuzuFix）。不登记时清空，避免 Trime 领到别的词的候选。
-- 候选的终点来自过滤器的回放数据（rp.nat），没有时不登记。
local function setup_fix_note(env)
    local llm = _G.ai_rerank_llm
    if not (llm and llm.fix_note) then return end
    connect(env, env.engine.context.select_notifier, function(ctx)
        pcall(function()
            local s = select_info.resolve(ctx, "fix")
            local info = s and s.info
            local rp = info and info.rp
            if not (s and s.whole and rp and rp.nat and ctx:get_option("ai_rerank")
                    and not ctx:get_option("ai_no_log")) then
                llm.fix_note()
                return
            end
            local e = nil
            for _, x in ipairs(rp.nat) do
                if x.t == s.text then e = x.e; break end
            end
            local cands, seen = {}, { [s.text] = true }
            for _, x in ipairs(rp.nat) do
                if #cands >= 8 then break end
                if e and x.e == e and not seen[x.t] and x.t:find("[\228-\233][\128-\191][\128-\191]") then
                    seen[x.t] = true
                    cands[#cands + 1] = x.t
                end
            end
            local aichg = s.sel == 1 and info.ft ~= info.of and s.text == info.ft
            if #cands > 0 then llm.fix_note(s.text, cands, aichg) else llm.fix_note() end
        end)
    end)
end

-- === 光标换词的词库查询（只在改版 Trime 上，客户端库有 lookup_take 时）===
-- 光标点到没有选词记录的文字上（以前打的、粘贴的）时，Trime 把光标附近的文字放进客户端库，再设运行时开关
-- suzu_fix_lookup 通知这里。找从光标处开始和跨过光标的各段；
-- 光标前的词不试（句末接着打字时不该弹出来）。每段逐字用 ReverseDb（build/rime_ice.reverse.bin，只收单字）取读音，多音字的组合逐个拼成拼音交给
-- 翻译器查；结果里有原词，说明这段确实是个词、读音也对，取同样字数的前 8 个同音词写回。都不成立时写回“没找到”。
-- 词库连“了吗”“去吃”这样的组合也收，而且要改的文字本身可能就是错的，所以不判断光标处是词还是单字：
-- 光标处各种长度的段都查，其他段的候选带前缀 \1起点:终点:，由 Trime 统一打整句分，点哪个就替换哪一段。
-- 文字只在内存里，不写文件。
local FIX_LOOKUP_QUERIES = 40   -- 每次最多查这么多次翻译器
local function fix_lookup(env, text, cur)
    local chars = {}
    for _, c in utf8.codes(text) do chars[#chars + 1] = utf8.char(c) end
    if not env.fix_rev_tried then
        env.fix_rev_tried = true
        local dict = env.engine.schema.config:get_string("translator/dictionary") or "suzu"
        local ok, db = pcall(function() return ReverseDb("build/" .. dict .. ".reverse.bin") end)
        env.fix_rev = ok and db or nil
    end
    if not env.fix_tr then
        pcall(function() env.fix_tr = Component.Translator(env.engine, "", "script_translator@translator") end)
    end
    local rev, tr = env.fix_rev, env.fix_tr
    if not (rev and tr) then return nil end
    local queries = 0
    local function readings(ch)
        if not ch:find("^[\228-\233][\128-\191][\128-\191]$") then return nil end
        local ok, v = pcall(function() return rev:lookup(ch) end)
        if not ok or type(v) ~= "string" or v == "" then return nil end
        local list, seen = {}, {}
        for r in v:lower():gmatch("[a-z]+") do
            if not seen[r] then seen[r] = true; list[#list + 1] = r end
            if #list >= 3 then break end
        end
        return #list > 0 and list or nil
    end
    local function query(input, n)
        queries = queries + 1
        local out = {}
        pcall(function()
            local seg = Segment(0, #input)
            seg.tags = Set({ "abc" })
            local t = tr:query(input, seg)
            if not t then return end
            local k = 0
            for cand in t:iter() do
                k = k + 1
                if k > 80 then break end
                local txt = cand.text
                if cand._end == #input and txt and utf8.len(txt) == n then out[#out + 1] = txt end
            end
        end)
        return out
    end
    -- chars[s+1 .. e] 这一段：是词就返回 原词 + 同音词（最多 8 个）
    local function try(s, e)
        if s < 0 or e > #chars or e <= s then return nil end
        local rds = {}
        for i = s + 1, e do
            rds[#rds + 1] = readings(chars[i])
            if not rds[#rds] then return nil end
        end
        local word = table.concat(chars, "", s + 1, e)
        local pick = {}
        local function walk(i)
            if queries >= FIX_LOOKUP_QUERIES then return nil end
            if i > #rds then
                local res = query(table.concat(pick), #rds)
                local found = false
                for _, w in ipairs(res) do if w == word then found = true; break end end
                if not found then return nil end
                local list, seen = { word }, { [word] = true }
                for _, w in ipairs(res) do
                    if not seen[w] then seen[w] = true; list[#list + 1] = w end
                    if #list >= 9 then break end
                end
                return #list > 1 and list or nil
            end
            for _, r in ipairs(rds[i]) do
                pick[i] = r
                local got = walk(i + 1)
                if got then return got end
            end
            return nil
        end
        return walk(1)
    end
    -- { 起点, 终点, 最多几个同音词 }：长度越大同音词越少、也越不常要改。总数不超过客户端库的上限
    local spans = {
        { cur, cur + 1, 6 }, { cur, cur + 2, 6 }, { cur - 1, cur + 1, 6 },
        { cur, cur + 3, 3 }, { cur - 1, cur + 2, 3 }, { cur - 2, cur + 1, 3 }, { cur, cur + 4, 3 },
    }
    local fs, fe, out = nil, nil, nil
    for _, sp in ipairs(spans) do
        local list = try(sp[1], sp[2])
        if list then
            local n = math.min(#list, sp[3] + 1)
            if not out then
                fs, fe, out = sp[1], sp[2], {}
                for i = 1, n do out[i] = list[i] end
            else
                for i = 2, n do out[#out + 1] = "\1" .. sp[1] .. ":" .. sp[2] .. ":" .. list[i] end
            end
        end
        if queries >= FIX_LOOKUP_QUERIES then break end
    end
    if out then return fs, fe, out end
    return nil
end

local function setup_fix_lookup(env)
    local llm = _G.ai_rerank_llm
    if not (llm and llm.lookup_take) then return end
    connect(env, env.engine.context.option_update_notifier, function(ctx, name)
        if name ~= "suzu_fix_lookup" then return end
        pcall(function()
            local id, text, cur = llm.lookup_take()
            if not id then return end
            local s, e, list = nil, nil, nil
            if not ctx:get_option("ai_no_log") then
                local ok, a, b, c = pcall(fix_lookup, env, text, cur)
                if ok then s, e, list = a, b, c end
            end
            if s then llm.lookup_put(id, s, e, list) else llm.lookup_put(id) end
        end)
    end)
end

-- === 选词统计与训练语料（默认关闭）===
-- 一、select_stats.tsv（纯数字）：用真实输入评估重排有没有帮助。开关：用户目录里存在空文件 select_stats.enabled。
--     每次选词一行：时间戳、AI 开关、模型（s = Suzu，- = 核心没加载或拿不到状态；旧记录里的 q 是已移除的 Qwen）、输入字母数、参与重排的候选数、所选候选在原顺序和最终顺序里的位次、
--     上文长度档、候选字数、候选类型、是否命中缓存，以及置信度门控用的三列：模型首位比原首位高出的融合分（×10 取整，没有则为 -）、
--     是否被门控保持了原顺序、模型首位在原顺序里的位次。不含任何输入的文字、拼音和候选文字。
-- 二、select_corpus.tsv（明文）：为将来微调积累“模型排错”的样本。开关：用户目录里存在空文件 select_corpus.enabled（独立于上一个）。
--     只记两类：难例（所选候选不是最终顺序的第一位，即模型排错或用户有意选了别的）全记；锚点（选了第一位）按 select_anchor_rate
--     （默认 0.1）随机抽样，用来防止训练时学成“别选第一位”。每行：id、时间戳（分钟）、输入字母数、上文最后 6 个字、所选词、
--     最终顺序第一位的词、原顺序第一位的词、类型（hard|anchor）、距上一次上屏的秒数（越大，上文越可能已经不对）、模型、
--     锚点抽样率（分析时按它还原；早期的记录没有这一列）。
--     选词后 3 秒内按退格，会追加一行 revise<Tab>id，表示这条可能选错了。只记含中文的候选，不记英文和数字。
-- 三、select_replay.jsonl（明文，与 select_corpus 同一个开关、同一批样本、同一个 id）：离线回放用。每行一个 JSON：
--     拼音、模型看到的上文（最多 30 个字）、所选词、打分组里每个候选的原位次、类型、Rime quality、模型分、模型名次、
--     会话词频、个人词对与纠错记忆的原始计数、是否模糊音、是否怪词，以及当时的融合系数、门控结果、第二阶段拼出的候选、
--     候选窗前 20 个候选的文字与覆盖长度。tools/replay.py 据此换一套参数重新排序，不需要再跑模型。
-- 删除对应的 .enabled 文件即停止记录，删除 tsv 即清空。文件只在本机，不会同步，也不会进入仓库。
local revise_hook = nil

local json_encode = require("rerank_json").encode
local okilog, input_log = pcall(require, "input_log")
local function last_chars(str, n)
    local len = utf8.len(str)
    if not len or len == 0 then return "" end
    local from = math.max(1, len - n + 1)
    return str:sub(utf8.offset(str, from))
end
local function setup_select_stats(env)
    local ud = user_dir()
    if not ud then return end
    local function enabled(name)
        local probe = io.open(ud .. "/" .. name, "r")
        if probe then probe:close(); return true end
        return false
    end
    local stats_on, corpus_on = enabled("select_stats.enabled"), enabled("select_corpus.enabled")
    _G.ai_select_stats_on = stats_on or corpus_on     -- 过滤器只在需要时才整理位次信息
    if not _G.ai_select_stats_on then return end
    local spath, cpath, rpath = ud .. "/select_stats.tsv", ud .. "/select_corpus.tsv", ud .. "/select_replay.jsonl"
    local anchor_rate = env.engine.schema.config:get_double("llm_rerank/select_anchor_rate") or 0.1
    local model_cache, model_ts = "-", 0
    local function model_kind()
        local now = os.time()
        if now - model_ts > 60 then
            model_ts = now
            local llm = _G.ai_rerank_llm
            if llm and llm.status then
                local ok, st = pcall(llm.status)
                model_cache = (ok and type(st) == "string" and st:find('"student":true', 1, true)) and "s" or "-"
            end
        end
        return model_cache
    end
    local function append(path, line, limit)
        local fh = io.open(path, "a")
        if not fh then return end
        local size = fh:seek("end")
        fh:write(line)
        fh:close()
        if size and size > limit then
            if path == cpath or path == rpath then
                local ok, arc = pcall(require, "corpus_archive")
                if ok then arc.rotate(path) end            -- 训练语料不丢弃：分卷并压缩
            else
                replace_file(path, path .. ".old")
            end
        end
    end
    local last_key, last_t = "", 0
    local prev_commit_t = os.time()
    local seq, last_corpus_id, last_corpus_t = 0, nil, 0
    connect(env, env.engine.context.commit_notifier, function() prev_commit_t = os.time() end)
    -- 诊断：记录统计功能是否初始化、选词通知是否到达、回调是否出错（只写事件名与错误信息，不含任何输入和候选文字）。
    local fired = 0
    local diag = diag_line
    diag(string.format("init stats_on=%s corpus_on=%s", tostring(stats_on), tostring(corpus_on)))
    connect(env, env.engine.context.select_notifier, function(ctx)
        fired = fired + 1
        if fired <= 3 then diag("select_notifier fired #" .. fired) end
        xpcall(function()
            if ctx:get_option("ai_no_log") then return end   -- 密码框、数字框等不记
            local s = select_info.resolve(ctx, "stats")   -- 整段上屏时由过滤器信息补全
            if not s then return end
            local text, input = s.text, s.input
            local now = os.time()
            local key = input .. "\1" .. text
            if key == last_key and now - last_t <= 1 then return end   -- 同一次选择被通知两次时只记一次
            last_key, last_t = key, now
            local sel = s.sel                                         -- 最终顺序里的位次（从 1 起）
            local ai = ctx:get_option("ai_rerank") and 1 or 0
            local info = s.info
            local fresh = info ~= nil
            local o, f, n, s1 = sel, sel, 0, "-"
            local mg10, gated, mtop = "-", 0, 0
            if ai == 1 and fresh then
                o, f, n, s1 = info.o[text] or 0, info.f[text] or sel, info.n, info.s1
                if info.mg then mg10 = math.max(-99, math.min(99, math.floor(info.mg * 10 + 0.5))) end
                gated, mtop = info.gated or 0, info.mtop or 0
            end
            local ctx_all = get_context()
            local clen = utf8.len(ctx_all) or 0
            local bucket = clen == 0 and 0 or clen <= 2 and 1 or clen <= 9 and 2 or 3
            if stats_on then
                -- 最后两列是方案名与词库目录（llm_rerank/lexicon_dir，如 cn_dicts_frost；没有配置时为 -），换词库对比时按它们分开统计
                local sid = (env.engine.schema and env.engine.schema.schema_id) or "-"
                local cfg = env.engine.schema and env.engine.schema.config
                local pack = cfg and cfg:get_string("llm_rerank/lexicon_dir")
                if not pack or pack == "" then pack = "-" end
                append(spath, string.format("%d\t%d\t%s\t%d\t%d\t%d\t%d\t%d\t%d\t%s\t%s\t%s\t%d\t%d\t%s\t%s\n",
                    now, ai, model_kind(), #input, n, o, f, bucket, utf8.len(text) or 0, tostring(s.type), s1,
                    tostring(mg10), gated, mtop, sid, pack), 2 * 1024 * 1024)
            end
            if corpus_on and text:find("[\228-\233][\128-\191][\128-\191]") and (utf8.len(text) or 99) <= 12 then
                local kind = nil
                if sel > 1 then kind = "hard" elseif math.random() < anchor_rate then kind = "anchor" end
                if kind then
                    seq = seq + 1
                    local id = string.format("%d-%d", now, seq)
                    local ft = (fresh and info.ft) or text
                    local of = (fresh and info.of) or text
                    append(cpath, string.format("%s\t%d\t%d\t%s\t%s\t%s\t%s\t%s\t%d\t%s\t%g\n",
                        id, now - now % 60, #input, last_chars(ctx_all, 6), text, ft, of, kind,
                        math.min(now - prev_commit_t, 9999), model_kind(), anchor_rate), 2 * 1024 * 1024)
                    last_corpus_id, last_corpus_t = id, now
                    if fresh and info.rp and info.rp.nat then   -- 没有打分（跳过、上文不足）的也记，用来统计覆盖率
                        append(rpath, json_encode({
                            v = 1, id = id, ts = now - now % 60, kind = kind, model = model_kind(), ar = anchor_rate,
                            input = input, sel = sel, chosen = text, ft = info.ft, of = info.of,
                            s1 = info.s1, gated = info.gated, dt = math.min(now - prev_commit_t, 9999),
                            rp = info.rp,
                        }) .. "\n", 2 * 1024 * 1024)
                    end
                end
            end
        end, function(e) diag("callback error: " .. tostring(e)) end)
    end)
    -- 选词后 3 秒内按退格：给最近一条语料追加“被修改”标记
    revise_hook = function()
        if corpus_on and last_corpus_id and os.time() - last_corpus_t <= 3 then
            local fh = io.open(cpath, "a")
            if fh then fh:write("revise\t" .. last_corpus_id .. "\n"); fh:close() end
            last_corpus_id = nil
        end
    end
end

-- === 词频（仅内存，重启即清）===
-- 衰减算法 = librime user_dictionary 调频同源：
--   提交: dee = 1 + dee·exp((t_old - t_now)/200)；查询: eff = dee·exp((t_word - t_now)/200)
local FREQ_TAU = 200
local word_freq = {}
local freq_tick = 0

local function freq_bump(word)
    freq_tick = freq_tick + 1
    local e = word_freq[word]
    if not e then
        e = { d = 0, t = 0 }
        word_freq[word] = e
    end
    e.d = 1 + e.d * math.exp((e.t - freq_tick) / FREQ_TAU)
    e.t = freq_tick
end

_G.ai_rerank_freq_eff = function(w)
    local e = word_freq[w]
    if not e or e.d <= 0 then return 0 end
    return e.d * math.exp((e.t - freq_tick) / FREQ_TAU)
end

local function find_overlap(prev, curr)
    local np, nc = #prev, #curr
    for len = math.min(np, nc), 0, -1 do
        local match = true
        for j = 1, len do
            if prev[np - len + j] ~= curr[j] then
                match = false
                break
            end
        end
        if match then return len end
    end
    return 0
end

local function processor(key, env)
    if env.switch_align_pending then
        local now = os.time()
        if now ~= env.switch_align_at then
            env.switch_align_at = now
            env.switch_align_tries = env.switch_align_tries + 1
            if env.switch_align() or env.switch_align_tries >= 5 then env.switch_align_pending = false end
        end
    end
    if key:release() then return 2 end
    if okilog and env.input_log then input_log.key(env, key) end   -- 输入事件流（默认关闭，与 AI 开关无关）

    local ctx = env.engine.context
    -- 先加载模块（不加载模型）：开关处于关闭状态时，也要把"关"同步给常驻推理进程。
    -- 另一个会话用的是别的方案时，核心的配置在这里换回本会话的方案
    if not env.ai_llm_wired or applied_schema ~= schema_id(env) then load_llm(env) end

    -- 下面两件事与 AI 开关无关，开关关闭时也要做：
    -- 1) 编辑位置变化键（退格、方向键、回车等，且没有未上屏编码）：个人词对的“前一个词”作废
    -- 2) 选词后立刻退格：给刚记的那条训练语料打“被修改”标记
    if ctx.input == "" then
        local k = key:repr()
        if is_edit_key(k) then
            local okp, pp = pcall(require, "personal_pairs")
            if okp then pcall(pp.reset) end
            if k == "BackSpace" and revise_hook then pcall(revise_hook) end
        end
    end

    if not ctx:get_option("ai_rerank") then return 2 end

    -- 每次按键刷新“最近使用”时间，避免只打短输入（不触发重排）时被误判为空闲而卸载模型
    if llm_prep and llm_prep.touch then llm_prep.touch() end

    -- 输入已清空（上屏/取消）：退格检测的状态归零
    if ctx.input == "" then _G.ai_rerank_state = nil end

    -- 模型被空闲卸载（或还在加载）：清掉"已预解码"的记录，这样 prepare 会触发加载，
    -- 加载完成后的下一次按键立刻补上预解码。
    if llm_prep and llm_prep.is_ready and not llm_prep.is_ready() then last_prep_ctx = "" end

    -- 上文变化 → 立即异步预解码
    trigger_prepare(ctx)

    local ch = ctx.commit_history
    if not ch then return 2 end

    -- 退格/删除/导航键（输入框内没有未上屏编码时）：编辑位置变化，上文重置
    if ctx.input == "" and is_edit_key(key:repr()) then
        reset_history()
        commit_base = snapshot(ch:to_table())   -- 旧词永久忽略
        _G.llm_filter_cache = nil      -- 编辑后重打相同词必须重新推理
        trigger_prepare(ctx)              -- 上文已空 → 预解码空上文
        return 0                       -- kRejected：本键不再交给后面的处理器，直接还给应用（此时没有未上屏编码，Rime 没有可处理的）
    end

    -- 同步 commit_history
    local all = ch:to_table()
    if all and #all == 0 and (#history > 0 or #commit_base > 0) then
        -- 引擎清空了 commit_history：基座归零，并丢弃已记的上文（否则旧上文会一直残留）
        commit_base = {}
        reset_history()
    end
    local from = all and base_overlap(commit_base, all) or 0
    if all and #all > from then
        history = {}
        for i = from + 1, #all do
            local entry = all[i]
            if entry and entry.text and #entry.text >= 1 then
                table.insert(history, entry.text)
            end
        end
        local overlap = find_overlap(prev_hist, history)
        for i = overlap + 1, #history do
            local w = history[i]
            if w:match("[^\1-\127]") then   -- 只统计含中文的词
                freq_bump(w)
            end
        end
        prev_hist = {}
        for _, v in ipairs(history) do table.insert(prev_hist, v) end
        -- 上文刚更新：立刻异步预解码，让它在两次按键之间的空档里完成。
        -- （按键开头的那次预解码用的还是旧上文——新上文要到这里才同步进来。）
        trigger_prepare(ctx)
    end

    return 2
end

-- 会话创建时就加载并同步一次开关（之前要等第一次按键才加载：在那之前点安卓徽标切换开关，守护进程收不到，表现为第一次点击失效）
return setmetatable({
    init = function(env)
        pcall(load_llm, env); pcall(setup_ctx_reset, env); pcall(setup_choice_memory, env)
        -- 选词统计的初始化出错时记入诊断文件，不再静默失败
        xpcall(setup_select_stats, function(e) diag_line("setup_select_stats error: " .. tostring(e)) end, env)
        pcall(setup_fix_note, env); pcall(setup_fix_lookup, env)
        if okilog then xpcall(input_log.attach, function(e) diag_line("input_log error: " .. tostring(e)) end, env) end
    end,
    -- 组件销毁（会话结束、换方案）：断开这个组件接的全部通知
    fini = function(env)
        for _, conn in ipairs(env.ai_conns or {}) do pcall(function() conn:disconnect() end) end
        env.ai_conns = nil
        if okilog and input_log.detach then pcall(input_log.detach, env) end
    end,
    func = processor,
}, { __call = function(_, key, env) return processor(key, env) end })   -- 仍可当函数直接调用（测试脚本这样用）
