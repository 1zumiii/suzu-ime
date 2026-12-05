-- 最近使用优先（实现在 C++ 业务层 core/logic/recent_words.cpp）：最近上屏过的词、个人词对与纠错记忆命中的词提升到靠前位置；
-- 统一排序时不改顺序，只给 AI 重排提供“最近用过”与提升前的原名次。
-- 挂载：engine/filters 里的 lua_filter@*recent_boost_filter。配置节点 recent_boost_filter：
--   window_hours（72）、idx（2）、max_boost（2）、scan（40）、min_count（1）、max_records（3000）、pairs（true）、min_pair（1.5）
-- 使用记录在用户目录的 recent_words.tsv（每行：时间戳<Tab>词），旧记录移到 recent_words.archive.tsv。
local core = require("suzu_core")

local M = {}

function M.init(env)
    local lg = core.logic()
    if not lg then return end
    env.r = lg.recent(core.host(env), (env.name_space:gsub("^%*", "")))
    if not env.r then return end
    env.commit_conn = env.engine.context.commit_notifier:connect(function(ctx)
        local ok, rec = pcall(function() return ctx.commit_history:back() end)
        if not ok or not rec then return end
        env.r:commit(rec.text, rec.type, core.option_on(ctx, "suzu_pairs_off"), core.option_on(ctx, "suzu_recent_off"))
    end)
end

function M.fini(env)
    if env.commit_conn then
        env.commit_conn:disconnect()
        env.commit_conn = nil
    end
end

function M.func(input, env)
    local r = env.r
    local code = env.engine.context.input
    if not r or not code:match("^[a-z' ]+$") then
        for c in input:iter() do yield(c) end
        return
    end
    local scan = r:scan()
    local buf, fields = {}, {}
    for c in input:iter() do
        buf[#buf + 1] = c
        fields[#fields + 1] = { c.text, c.type }
        if #buf >= scan then break end
    end
    local ctx = env.engine.context
    local order = r:filter(code, fields, core.option_on(ctx, "suzu_recent_off"), core.option_on(ctx, "suzu_pairs_off"),
        core.option_on(ctx, "suzu_corr_off"))
    if type(order) == "table" then
        for _, i in ipairs(order) do yield(buf[i]) end
    else
        for _, c in ipairs(buf) do yield(c) end
    end
    for c in input:iter() do yield(c) end
end

return M
