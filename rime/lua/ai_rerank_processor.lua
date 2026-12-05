-- AI 重排的按键处理器（实现在 C++ 业务层 core/logic/rerank_processor.cpp）。
-- 加载推理模块与模型配置、维护上文、选词统计与训练语料、纠错记忆、Android 的开关对齐与选错修正。
local core = require("suzu_core")

local function init(env)
    local lg = core.logic()
    if not lg then return end
    env.p = lg.processor(core.host(env))
    if not env.p then return end
    env.p:init()
    local ctx = env.engine.context
    env.conns = {
        ctx.option_update_notifier:connect(function(_, name) env.p:option(name) end),
        ctx.select_notifier:connect(function(c) env.p:select(core.select_query(c)) end),
        ctx.commit_notifier:connect(function() env.p:commit() end),
    }
end

local function fini(env)
    for _, c in ipairs(env.conns or {}) do pcall(function() c:disconnect() end) end
    env.conns = nil
    if env.p then env.p:fini() end
end

local function processor(key, env)
    if not env.p then return 2 end
    return env.p:key(key:repr(), key:release(), key:ctrl(), key:alt(), key.keycode)
end

return { init = init, fini = fini, func = processor }
