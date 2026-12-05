-- 过滤器差分：随机生成场景，用原 ai_rerank_filter.lua（桩核心）算出输出；suzu_filter_diff 用 C++ 过滤器重放并逐条比较。
-- 用法：lua filter_diff.lua <仓库目录> <场景数> <种子> > cases.txt
local repo, N, seed = arg[1], tonumber(arg[2]) or 300, tonumber(arg[3]) or 1
package.path = repo .. "/rime/lua-legacy/?.lua;" .. package.path
math.randomseed(seed)
local tmp = os.tmpname(); os.remove(tmp)   -- 用户目录：不存在的路径，所有记录都写不进去

local function hex(s) return (tostring(s):gsub(".", function(c) return string.format("%02x", c:byte()) end)) end
local function g(x) return string.format("%.17g", x) end
local function R(t) return t[math.random(#t)] end

-- 词与读音；同音词组成候选
local WORDS = {
  { "今天", "jin tian" }, { "金天", "jin tian" }, { "天气", "tian qi" }, { "田七", "tian qi" }, { "添气", "tian qi" },
  { "很好", "hen hao" }, { "恨好", "hen hao" }, { "我们", "wo men" }, { "握们", "wo men" }, { "一起", "yi qi" },
  { "一期", "yi qi" }, { "以期", "yi qi" }, { "去玩", "qu wan" }, { "曲婉", "qu wan" }, { "知道", "zhi dao" },
  { "自导", "zi dao" }, { "指导", "zhi dao" }, { "时间", "shi jian" }, { "事件", "shi jian" }, { "实践", "shi jian" },
  { "是", "shi" }, { "时", "shi" }, { "事", "shi" }, { "试", "shi" }, { "好", "hao" }, { "号", "hao" },
}
local READ = {}
for _, w in ipairs(WORDS) do
  local i = 0
  local sy = {}
  for s in w[2]:gmatch("%a+") do sy[#sy + 1] = s end
  for _, cp in utf8.codes(w[1]) do
    i = i + 1
    local ch = utf8.char(cp)
    READ[ch] = READ[ch] or {}
    local have = false
    for _, r in ipairs(READ[ch]) do if r == sy[i] then have = true end end
    if not have then table.insert(READ[ch], sy[i]) end
  end
end
local BY_PY = {}
for _, w in ipairs(WORDS) do BY_PY[w[2]] = BY_PY[w[2]] or {}; table.insert(BY_PY[w[2]], w[1]) end
local PYS = {}
for py in pairs(BY_PY) do PYS[#PYS + 1] = py end
table.sort(PYS)

-- 读音表输出一次（字→读音，空格分隔）
do
  local chs = {}
  for ch in pairs(READ) do chs[#chs + 1] = ch end
  table.sort(chs)
  local parts = {}
  for _, ch in ipairs(chs) do parts[#parts + 1] = hex(ch) .. "=" .. hex(table.concat(READ[ch], " ")) end
  print("R\t" .. table.concat(parts, ";"))
end

-- 确定的模型分：按文字的哈希
local function hscore(text)
  local h = 7
  for i = 1, #text do h = (h * 31 + text:byte(i)) % 1000003 end
  if h % 23 == 0 then return nil end
  return -(h % 1000) / 100 - 0.5
end

-- ---------------- 模拟 Rime 环境 ----------------
local yielded
function yield(c) yielded[#yielded + 1] = c end
rime_api = { get_user_data_dir = function() return tmp end, get_shared_data_dir = function() return tmp end }
local function mk(text, s, e, ctype, comment, preedit)
  return { text = text, _start = s, _end = e, type = ctype or "phrase", comment = comment or "", preedit = preedit or "",
           quality = 0 }
end
function Candidate(ctype, s, e, text, comment) return mk(text, s, e, ctype, comment) end
function ShadowCandidate(c, ctype, text, comment) return mk(text, c._start, c._end, ctype, comment, c.preedit) end
local TAILS = {}
Component = { Translator = function()
  return { query = function(_, rest)
    local l, i = TAILS[rest] or {}, 0
    return { iter = function() return function() i = i + 1; return l[i] end end }
  end }
end }
function ReverseDb() return { lookup = function(_, ch) return READ[ch] and table.concat(READ[ch], " ") or "" end } end

local OPTS, INPUT, CTX = {}, "", ""
local env = { engine = {
  schema = { schema_id = "suzu", config = {
    get_string = function(_, k) if k == "translator/dictionary" then return "suzu" end return nil end,
    get_int = function() return nil end, get_double = function() return nil end, get_bool = function() return nil end } },
  context = setmetatable({ composition = { back = function() return {} end },
    get_option = function(_, name) return OPTS[name] == true end,
    set_property = function() end }, { __index = function(_, k) if k == "input" then return INPUT end end }) } }

local GEN, LAT, FAIL, SG, MIX = nil, nil, nil, nil, nil
local last = {}
local llm = {
  score = function(_, cands)
    if FAIL then return nil, FAIL end
    last = {}
    local arr = {}
    for i, w in ipairs(cands) do local s = hscore(w) or -1e12; last[w] = s; arr[i] = { w = w, s = s, i = i } end
    table.sort(arr, function(a, b) if a.s ~= b.s then return a.s > b.s end return a.i < b.i end)
    local out = {}
    for i, a in ipairs(arr) do out[i] = a.w end
    return out
  end,
  get_scores = function() return last end,
  match_code = function(_, code) return #code >= 2 and code:match("^[a-z]+$") ~= nil end,
}
_G.ai_rerank_llm = llm
_G.ai_rerank_context_get = function() return CTX end
local filter = require("ai_rerank_filter")

local function syll(py) local t = {}; for s in py:gmatch("%a+") do t[#t + 1] = s end; return t end

local function cand_line(c)
  return table.concat({ hex(c.text), c._start, c._end, c.type, hex(c.comment or ""), hex(c.preedit or "") }, ",")
end

for sc = 1, N do
  _G.llm_filter_cache, _G.ai_rerank_state, _G.rank_hints, _G.llm_cand_cap = nil, nil, nil, nil
  print("B\t" .. sc)
  -- 一句话：1～3 个词的读音
  local nw = math.random(1, 3)
  local parts = {}
  for i = 1, nw do parts[i] = R(PYS) end
  local steps = math.random(1, nw)
  for step = 1, steps do
    local k = (steps == 1) and nw or step + (nw - steps)
    local abbrev = math.random() < 0.15
    local function code_of(py) local s = ""; for _, x in ipairs(syll(py)) do s = s .. (abbrev and x:sub(1, 1) or x) end; return s end
    local input = ""
    for i = 1, k do input = input .. code_of(parts[i]) end
    if math.random() < 0.1 then input = input .. R({ "Mac", "OK", "Bug" }) end
    local first_len = #code_of(parts[1])
    -- 候选：覆盖整串的组合、第一个词的同音词、英文与 emoji
    local cands = {}
    local function full_text()
      local t = ""
      for i = 1, k do t = t .. R(BY_PY[parts[i]]) end
      return t
    end
    local function pe_of(n)
      local t = {}
      for i = 1, n do for _, x in ipairs(syll(parts[i])) do t[#t + 1] = abbrev and x:sub(1, 1) or x end end
      return table.concat(t, " ")
    end
    local function cm_of(text, n)
      if math.random() < 0.5 then return "" end
      local t = {}
      for i = 1, n do t[#t + 1] = parts[i] end
      local s = table.concat(t, " ")
      if math.random() < 0.1 then s = s:gsub("zh", "z") end
      return "［" .. s .. "］"
    end
    local nfull = math.random(0, 6)
    for _ = 1, nfull do
      local t = full_text()
      local ty = k > 1 and (math.random() < 0.7 and "sentence" or "phrase") or R({ "phrase", "user_phrase", "phrase" })
      table.insert(cands, mk(t, 0, #input, ty, cm_of(t, k), math.random() < 0.8 and pe_of(k) or ""))
    end
    if k > 1 then
      for _ = 1, math.random(0, 6) do
        local t = R(BY_PY[parts[1]])
        table.insert(cands, mk(t, 0, first_len, R({ "phrase", "user_phrase" }), cm_of(t, 1), pe_of(1)))
      end
    end
    if math.random() < 0.2 then table.insert(cands, math.random(1, #cands + 1), mk("OK", 0, #input, "phrase")) end
    if math.random() < 0.1 then table.insert(cands, math.random(1, #cands + 1), mk("😀", 0, #input, "phrase")) end
    if math.random() < 0.1 then table.insert(cands, mk(full_text(), 0, #input, "completion")) end
    -- 第二阶段：剩余拼音的候选
    TAILS = {}
    local rest = input:sub(first_len + 1)
    local tail_parts = {}
    if #rest > 0 and k > 1 then
      local l = {}
      for _ = 1, math.random(0, 5) do
        local t = ""
        for i = 2, k do t = t .. R(BY_PY[parts[i]]) end
        l[#l + 1] = mk(t, 0, #rest, "phrase")
      end
      if math.random() < 0.3 then l[#l + 1] = mk(R(BY_PY[parts[2]]), 0, #code_of(parts[2]), "phrase") end
      TAILS[rest] = l
      for _, c in ipairs(l) do tail_parts[#tail_parts + 1] = cand_line(c) end
    end
    -- 选项、上文、生成、词图
    OPTS = { ai_rerank = math.random() < 0.85, ai_stage2 = math.random() < 0.6 }
    INPUT = input
    CTX = R({ "", "我觉得", "今天我们", "abc", "他说今天天气", "明天" })
    FAIL = math.random() < 0.1 and "unprepared" or nil
    GEN = nil
    if math.random() < 0.5 then
      GEN = {}
      for _ = 1, math.random(0, 4) do
        local w = math.random() < 0.5 and full_text() or (R(BY_PY[parts[1]]) .. R({ "了", "的" }))
        GEN[#GEN + 1] = { w = w, s = -math.random(1, 900) / 100, r = math.random(1, 30) }
      end
    end
    llm.generate = GEN and function() return GEN end or nil
    LAT = nil
    if math.random() < 0.4 then
      LAT = {}
      for _ = 1, math.random(0, 3) do LAT[#LAT + 1] = { w = full_text() .. (math.random() < 0.3 and "啊" or ""), s = -math.random(1, 900) / 100 } end
    end
    llm.lattice = LAT and function() return LAT end or nil
    -- 合并请求（score_gen）与中英混输（mixed）
    SG = math.random() < 0.4
    llm.score_gen = SG and function(_, cands, _, _, mode)
      local r = {}
      if mode == "gen_first" and not GEN then
        r.ok, r.why, r.gen_ok, r.gen_why = false, "not_tried", false, "none"
        return r
      end
      local rank, why = llm.score(nil, cands)
      if rank then r.ok, r.rank = true, rank else r.ok, r.why = false, why end
      if GEN then r.gen_ok, r.gen = true, GEN else r.gen_ok, r.gen_why = false, "none" end
      return r
    end or nil
    MIX = nil
    if math.random() < 0.5 then
      MIX = { paths = {} }
      for _ = 1, math.random(0, 2) do
        local w = full_text()
        if math.random() < 0.6 then w = w .. R({ "Mac", "bug", "OK" }) .. R(BY_PY[parts[1]]) end
        MIX.paths[#MIX.paths + 1] = { w = w, s = -math.random(1, 900) / 100 }
      end
      if math.random() < 0.7 then MIX.plain = -math.random(1, 2000) / 100 end
    end
    llm.mixed = MIX and function() return MIX end or nil
    -- 最近使用的提示
    local hints = nil
    if math.random() < 0.3 then
      hints = { input = input, ro = {}, rec = {} }
      local perm = {}
      for i = 1, #cands do perm[i] = i end
      for i = #perm, 2, -1 do local j = math.random(i); perm[i], perm[j] = perm[j], perm[i] end
      for i, c in ipairs(cands) do
        if not hints.ro[c.text] then hints.ro[c.text] = perm[i] end
        if math.random() < 0.2 then hints.rec[c.text] = 1 end
      end
    end
    _G.rank_hints = hints
    local stats = math.random() < 0.5
    _G.ai_select_stats_on = stats or nil

    -- 跑 Lua 过滤器
    yielded = {}
    local idx = 0
    local tr = {}
    tr.iter = function(self) return function() idx = idx + 1; return cands[idx] end, self end
    local copy = {}
    for i, c in ipairs(cands) do copy[i] = c end
    filter(tr, env)

    local cl, gl, ll, hl, ol = {}, {}, {}, {}, {}
    for _, c in ipairs(copy) do cl[#cl + 1] = cand_line(c) end
    if GEN then for _, x in ipairs(GEN) do gl[#gl + 1] = hex(x.w) .. "," .. g(x.s) .. "," .. x.r end end
    if LAT then for _, x in ipairs(LAT) do ll[#ll + 1] = hex(x.w) .. "," .. g(x.s) end end
    if hints then
      for t, p in pairs(hints.ro) do hl[#hl + 1] = hex(t) .. "," .. p .. "," .. (hints.rec[t] or 0) end
      table.sort(hl)
    end
    for _, c in ipairs(yielded) do ol[#ol + 1] = cand_line(c) end
    local info = _G.ai_select_info
    local json = require("rerank_json")
    local rp = (info and info.rp) and hex(json.encode(info.rp)) or "-"
    print(table.concat({ "K", hex(input), hex(CTX), OPTS.ai_rerank and 1 or 0, OPTS.ai_stage2 and 1 or 0,
      table.concat(cl, ";"), FAIL or "-", GEN and table.concat(gl, ";") or "-", LAT and table.concat(ll, ";") or "-",
      hex(rest) .. "=" .. table.concat(tail_parts, "|"), hints and table.concat(hl, ";") or "-", stats and 1 or 0,
      SG and 1 or 0, MIX and (function()
        local p = {}
        for _, x in ipairs(MIX.paths) do p[#p + 1] = hex(x.w) .. "," .. g(x.s) end
        return table.concat(p, ";") .. "|" .. (MIX.plain and g(MIX.plain) or "nil")
      end)() or "-",
      table.concat(ol, ";"), rp, hex(info and info.ft or ""), hex(info and info.of or "") }, "\t"))
  end
end
