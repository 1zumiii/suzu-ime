-- 正反问句候选（实现在 C++ 业务层 core/logic/ab_question.cpp）：输入 haobuhao 时给出“好不好”。
-- 配置：ab_question/enabled（rime_ice、suzu、luna_pinyin 默认开）、ab_question/negated_word（否定词，默认关）。
local core = require("suzu_core")

local M = {}

function M.init(env)
    local lg = core.logic()
    if lg then env.q = lg.ab(core.host(env)) end
end

function M.func(input, segment, env)
    if not env.q or not segment:has_tag("abc") then return end
    local out = env.q:translate(input, segment.start, segment._end)
    if type(out) ~= "table" then return end
    for _, o in ipairs(out) do
        local cand = Candidate("ab_question", segment.start, segment._end, o[1], "")
        cand.quality = o[2]
        yield(cand)
    end
end

return M
