-- Suzu 业务层的 Lua 入口：加载推理模块 rime_llm，取它带的业务层绑定（rime_llm.logic，C++ 实现，见 core/logic），
-- 并把本会话的能力（选项、配置、上屏记录、翻译器查询、反查库）包成 host 表交给业务层。
-- 组件脚本（ai_rerank_processor 等）只做 librime-lua 对象与普通数据之间的转换。
-- 原来的 Lua 实现在 rime/lua-legacy/，仅供测试与对照，不再打包。
local M = {}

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

-- 推理模块：鼠须管、小狼毫、Suzu 桌面客户端为进程内的 rime_llm；Android 为客户端库 librime_llm.so
local load_tried, llm_mod = false, nil
function M.llm()
    if load_tried then return llm_mod end
    load_tried = true
    local ud = user_dir()
    if ud then
        local pat = ud .. "/lua/?.so"
        if not package.cpath:find(pat, 1, true) then package.cpath = pat .. ";" .. package.cpath end
    end
    local ok, cpp = pcall(require, "rime_llm")
    local err1 = (not ok) and tostring(cpp) or nil
    if not ok or type(cpp) ~= "table" then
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
    if ud then pcall(function() cpp.log_dir = ud end) end   -- 日志只含模型路径与耗时，不含输入内容
    llm_mod = cpp
    _G.ai_rerank_llm = cpp
    return cpp
end

-- 业务层绑定；推理模块是旧版本（没有 logic）时为 nil，各组件原样透传
function M.logic()
    local llm = M.llm()
    local lg = llm and rawget(llm, "logic")
    if type(lg) ~= "table" then return nil end
    lg.set_backend(llm)
    return lg
end

-- 本会话的 host 表：业务层经它回调 librime-lua
function M.host(env)
    local engine = env.engine
    local h = {}
    local function ctx() return engine.context end
    function h.schema_id() return engine.schema.schema_id end
    function h.cfg(kind, key)
        local c = engine.schema.config
        if kind == "b" then return c:get_bool(key)
        elseif kind == "i" then return c:get_int(key)
        elseif kind == "d" then return c:get_double(key)
        else return c:get_string(key) end
    end
    function h.get_option(n) return ctx():get_option(n) end
    function h.set_option(n, v) ctx():set_option(n, v) end
    function h.set_property(n, v) ctx():set_property(n, v) end
    function h.input() return ctx().input or "" end
    function h.history()
        local out = {}
        for i, r in ipairs(ctx().commit_history:to_table()) do out[i] = { r.text, r.type } end
        return out
    end
    function h.commit_text() return ctx():get_commit_text() end
    function h.user_dir() return user_dir() or "" end
    function h.shared_dir() return shared_dir() or "" end
    function h.is_weasel()
        local ok, name = pcall(function() return rime_api:get_distribution_code_name() end)
        return ok and type(name) == "string" and name:lower():match("weasel") ~= nil
    end
    local dbs = {}
    function h.reverse(dict, ch)
        local db = dbs[dict]
        if db == nil then
            local ok, d = pcall(function() return ReverseDb("build/" .. dict .. ".reverse.bin") end)
            db = ok and d or false
            dbs[dict] = db
        end
        if not db then return nil end
        return db:lookup(ch)
    end
    -- 翻译器按引擎各自持有：缓存成模块级变量会让后来的输入框用上已销毁引擎里的翻译器（鼠须管实测段错误）
    local tr
    function h.query(input, seg, max)
        if tr == nil then
            local ok, t = pcall(function() return Component.Translator(engine, "", "script_translator@translator") end)
            tr = ok and t or false
        end
        if not tr then return nil end
        local s
        if seg == "cur" then
            s = ctx().composition:back()
            if not s then return nil end
        else
            s = Segment(0, #input)
            s.tags = Set({ "abc" })
        end
        local out = {}
        local t = tr:query(input, s)
        if not t then return out end
        for c in t:iter() do
            if #out >= max then break end
            out[#out + 1] = { text = c.text, type = c.type, comment = c.comment, preedit = c.preedit,
                              start = c.start, _end = c._end, quality = c.quality }
        end
        return out
    end
    return h
end

-- 选词通知里能取到的信息（整段上屏时取不到候选，由业务层用过滤器留下的信息补全）
function M.select_query(ctx)
    local q = { input = ctx.input or "", sel = 0 }
    local okc, c = pcall(function() return ctx:get_selected_candidate() end)
    if okc and c then
        q.text, q.type, q.comment, q.preedit, q.start, q._end = c.text, c.type, c.comment, c.preedit, c.start, c._end
    end
    local okb, seg = pcall(function() return ctx.composition:back() end)
    if okb and seg then q.sel = seg.selected_index or 0 end
    local okh, rec = pcall(function() return ctx.commit_history:back() end)
    if okh and rec then q.last_text, q.last_type = rec.text, rec.type end
    return q
end

function M.option_on(ctx, name)
    local ok, v = pcall(function() return ctx:get_option(name) end)
    return ok and v == true
end

return M
