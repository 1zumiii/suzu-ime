-- 差分用例：用原 Lua 模块算出期望结果，suzu_logic_diff 读同样的输入用 C++ 重算并逐条比较。
-- 用法：lua diff_cases.lua <仓库目录> <条数> <种子> > cases.txt
local repo, n, seed = arg[1], tonumber(arg[2]) or 2000, tonumber(arg[3]) or 1
package.path = repo .. "/rime/lua-legacy/?.lua;" .. package.path
math.randomseed(seed)
local ru = require("rank_unified")
local json = require("rerank_json")

local function hex(s) return (s:gsub(".", function(c) return string.format("%02x", c:byte()) end)) end
local function g(x) return string.format("%.17g", x) end

-- 统一排序
for _ = 1, n do
  local p = {}
  for k, v in pairs(ru.defaults) do p[k] = v end
  p.alpha = math.random() * 0.5
  p.top_gate = math.random(0, 3) * 0.5
  p.stick = math.random(0, 2) * 0.75
  p.beta = math.random() < 0.3 and math.random() or 0
  local ctx_chars, inlen, cc = math.random(0, 6), math.random(1, 12), math.random(1, 8)
  local use = math.random() < 0.85
  local k = math.random(1, 8)
  local feats, parts = {}, {}
  for i = 1, k do
    local f = { r = i, id = i }
    if math.random() < 0.9 then f.s = -math.random() * 20 end
    if math.random() < 0.05 then f.wd = 1 end
    if math.random() < 0.5 then f.dw = math.random(0, 100000) end
    f.fq = math.random() < 0.3 and math.random() * 3 or 0
    f.pr = math.random() < 0.2 and math.random() * 4 or 0
    f.ch = math.random() < 0.1 and math.random() * 4 or 0
    f.rec = math.random() < 0.2 and 1 or 0
    if math.random() < 0.1 then f.fz = 1 end
    if math.random() < 0.15 then f.stk = 1 end
    feats[i] = f
    parts[#parts + 1] = table.concat({ f.r, f.s and g(f.s) or "nil", f.wd or 0, f.dw and g(f.dw) or "nil", g(f.fq), g(f.pr), g(f.ch),
                                       f.rec, f.fz or 0, f.stk or 0 }, ",")
  end
  local lam = ru.lam(p, ctx_chars, inlen, use, cc)
  local sorted, tot = ru.order(feats, p, lam)
  local base = ru.order(feats, p, 0)[1]
  local gate = ru.gate_for(p, ctx_chars, cc)
  ru.gate_top(sorted, base, p, lam, gate)
  local ids, tt = {}, {}
  for i, f in ipairs(sorted) do ids[i] = f.id end
  for i, x in ipairs(tot) do tt[i] = x == -math.huge and "-inf" or string.format("%.9g", x) end
  print(table.concat({ "R", g(p.alpha), g(p.top_gate), g(p.stick), g(p.beta), ctx_chars, inlen, cc, use and 1 or 0,
                       table.concat(parts, ";"), g(lam), table.concat(ids, ","), table.concat(tt, ",") }, "\t"))
end

-- 上文净化：从一组片段随机拼
local frags = { "我", "们", "今天", "天气", "a", "B", "1", "abc", "hello", "/", "_", "=", "<", "\\", "|", "#", "%", "&", "+",
                "─", "│", "▒", " ", "\t", "，", "。", "x", "Z", "9", "中文", "😀", "é", "：", "、", "abcdefghijk" }
local function clean_lua(t)
  -- 取 ai_rerank_app_ctx.lua 里 clean_ctx 的原文
  local src = io.open(repo .. "/rime/lua-legacy/ai_rerank_app_ctx.lua"):read("a")
  local body = src:match("(local BAD_CTX_CHARS.-\nend)\n\nlocal NAV_KEYS")
  return load(body .. "\nreturn clean_ctx")()(t)
end
local clean = nil
for _ = 1, n do
  local parts = {}
  for _ = 1, math.random(0, 40) do parts[#parts + 1] = frags[math.random(#frags)] end
  local s = table.concat(parts)
  clean = clean or (function()
    local src = io.open(repo .. "/rime/lua-legacy/ai_rerank_app_ctx.lua"):read("a")
    local body = src:match("(local BAD_CTX_CHARS.-\nlocal function clean_ctx.-\nend)\n")
    return load(body .. "\nreturn clean_ctx")()
  end)()
  print("C\t" .. hex(s) .. "\t" .. hex(clean(s)))
end

-- JSON：随机字符串（含控制字符）与数字
for _ = 1, n do
  local b = {}
  for i = 1, math.random(0, 12) do b[i] = string.char(math.random(0, 127)) end
  local s = table.concat(b)
  local x = (math.random() - 0.5) * 10 ^ math.random(-8, 8)
  local i = math.random(-100000, 100000)
  local v = { s = s, x = x, i = i, a = { s, i } }
  print("J\t" .. hex(s) .. "\t" .. g(x) .. "\t" .. i .. "\t" .. hex(json.encode(v)))
end
