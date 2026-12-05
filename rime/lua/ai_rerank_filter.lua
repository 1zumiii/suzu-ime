-- AI 重排过滤器（实现在 C++ 业务层 core/logic/rerank_filter.cpp），放在过滤链最后。
-- 本脚本只搬运候选：前段交给业务层重排，之后的候选逐个问业务层要不要输出。
local core = require("suzu_core")

local function init(env)
    local lg = core.logic()
    if lg then env.f = lg.filter(core.host(env)) end
end

local function filter(translation, env)
    local f = env.f
    if not f or not _G.ai_rerank_llm then
        for c in translation:iter() do yield(c) end
        return
    end
    local nat = {}
    local it, source = translation:iter()
    local out, tail = f:run(function()
        local c = it(source)
        if not c then return nil end
        nat[#nat + 1] = c
        return c.text, c.type, c.comment, c.preedit, c.start, c._end, c.quality
    end)
    if type(out) ~= "table" then
        for _, c in ipairs(nat) do yield(c) end
        for c in translation:iter() do yield(c) end
        return
    end
    for _, o in ipairs(out) do
        if type(o) == "number" then
            yield(nat[o])
        elseif o.i then
            local c = nat[o.i]
            yield(ShadowCandidate(c, c.type, c.text, o.comment, true))
        else
            local c = Candidate(o.type, o.start, o._end, o.text, o.comment)
            if o.preedit ~= "" then pcall(function() c.preedit = o.preedit end) end
            if o.quality ~= 0 then c.quality = o.quality end
            yield(c)
        end
    end
    for c in translation:iter() do
        if tail:keep(c.text, c.type, c.start, c._end, c.comment) then yield(c) end
    end
end

return { init = init, func = filter }
