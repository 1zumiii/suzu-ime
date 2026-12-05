-- 宿主上文接入层（实现在 C++ 业务层 core/logic/rerank_processor.cpp 的 AppContext）：
-- 应用里光标前的文字优先作为 AI 上文，点击、切换窗口、编辑键后作废快照。
local core = require("suzu_core")

local function init(env)
    local lg = core.logic()
    if not lg then return end
    env.a = lg.app_ctx(core.host(env))
    if not env.a then return end
    local ctx = env.engine.context
    env.conns = {
        ctx.commit_notifier:connect(function() env.a:commit() end),
        ctx.option_update_notifier:connect(function(_, name) env.a:option(name) end),
    }
end

local function fini(env)
    for _, c in ipairs(env.conns or {}) do pcall(function() c:disconnect() end) end
    env.conns = nil
end

local function processor(key, env)
    if not env.a then return 2 end
    return env.a:key(key:repr(), key:release(), key:ctrl(), key:alt(), key.keycode)
end

return { init = init, fini = fini, func = processor }
