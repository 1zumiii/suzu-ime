-- 统一排序的规则检查（rank_unified.lua）：无上文时按候选字数决定是否用模型，短候选用更高的首位门槛。不需要模型。
-- 用法：lua rank_rules_test.lua <仓库目录>
local repo = arg[1]
package.path = repo .. "/rime/lua-legacy/?.lua;" .. package.path
local ru = require("rank_unified")

local fails = 0
local function check(name, cond, extra)
  print((cond and "PASS " or "FAIL ") .. name .. (extra and ("  [" .. extra .. "]") or ""))
  if not cond then fails = fails + 1 end
end

local p = {}
for k, v in pairs(ru.defaults) do p[k] = v end

check("字数按码位计", ru.chars("我想知道答案") == 6 and ru.chars("") == 0)
check("有上文：λ 照旧随上文增长", ru.lam(p, 4, 6, true, 2) == p.lam_max and ru.lam(p, 2, 6, true, 2) < p.lam_max)
check("无上文、短词：不用模型", ru.lam(p, 0, 6, true, 2) == 0 and ru.lam(p, 1, 9, true, 5) == 0)
check("无上文、整句：用模型", ru.lam(p, 0, 20, true, 6) == p.lam_max and ru.lam(p, 1, 30, true, 12) == p.lam_max)
check("无上文、不给字数：按旧规则不用模型", ru.lam(p, 0, 20, true) == 0)
check("不用模型时 λ 为 0", ru.lam(p, 0, 20, false, 12) == 0 and ru.lam(p, 5, 20, false, 2) == 0)
local q = {}; for k, v in pairs(p) do q[k] = v end; q.nc_min_chars = 0
check("nc_min_chars = 0：无上文一律不用模型", ru.lam(q, 0, 20, true, 12) == 0)

check("有上文、短候选：用 short_gate", ru.gate_for(p, 5, 3) == p.short_gate and ru.gate_for(p, 5, 1) == p.short_gate)
check("有上文、长候选：用 top_gate", ru.gate_for(p, 5, 4) == p.top_gate)
check("无上文的整句：用 top_gate", ru.gate_for(p, 0, 8) == p.top_gate)

-- 门控：模型把首位换成分差 2 的词，短候选（门槛 2.5）拦下，长候选（门槛 1.5）放行
local function feats() return { { t = "甲", r = 1, s = -5 }, { t = "乙", r = 2, s = -3 } } end
local function top(cc)
  local f = feats()
  local lam = ru.lam(p, 5, 6, true, cc)
  local sorted = ru.order(f, p, lam)
  local base = ru.order(f, p, 0)[1]
  ru.gate_top(sorted, base, p, lam, ru.gate_for(p, 5, cc))
  return sorted[1].t
end
check("分差 2：短候选保留原首位", top(2) == "甲", top(2))
check("分差 2：长候选换成模型首选", top(4) == "乙", top(4))
check("gate_top 不给门槛时用 top_gate（旧调用方式）", (function()
  local f = feats(); local sorted = ru.order(f, p, 1); local base = ru.order(f, p, 0)[1]
  ru.gate_top(sorted, base, p, 1); return sorted[1].t == "乙" end)())

-- 前缀防抖：沿用上一键首选前缀的候选加 stick；模型分高出 stick 以上才改掉前缀
local function stick_top(gap)
  local f = { { t = "感觉哈基米也", r = 2, s = -10, stk = 1 }, { t = "感觉哈吉米也", r = 1, s = -10 + gap } }
  return ru.order(f, p, 1)[1].t
end
check("分差小于 stick：保留已显示的前缀", stick_top(p.stick - 0.5) == "感觉哈基米也")
check("分差大于 stick：照模型改", stick_top(p.stick + 0.5) == "感觉哈吉米也")
local q2 = {}; for k, v in pairs(p) do q2[k] = v end; q2.stick = 0
check("stick = 0：不影响排序", ru.order({ { t = "甲", r = 2, s = -5, stk = 1 }, { t = "乙", r = 1, s = -5 } }, q2, 1)[1].t == "乙")
check("模型超时（λ = 0）：沿用前缀", ru.order({ { t = "甲", r = 3, stk = 1 }, { t = "乙", r = 1 } }, p, 0)[1].t == "甲")

print(fails == 0 and "ALL PASS" or (fails .. " FAILED"))
os.exit(fails == 0 and 0 or 1)
