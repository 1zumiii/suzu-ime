-- 方案工具 Lua 差分生成器：加载 rime-suzu/lua 原脚本，生成随机场景与 Lua 输出，供 addons_diff 逐条比对。
-- 用法：lua addons_diff.lua <rime-suzu目录> <工具名> [场景数=300] [种子=42]
local rime_dir = arg[1]
local tool = arg[2]
local N = tonumber(arg[3]) or 300
local seed = tonumber(arg[4]) or 42

if not rime_dir or not tool then
  io.stderr:write("Usage: lua addons_diff.lua <rime-suzu> <tool> [N=300] [seed=42]\n")
  os.exit(2)
end

package.path = rime_dir .. "/lua/?.lua;" .. rime_dir .. "/lua/?/init.lua;" .. package.path
math.randomseed(seed)

local function hex(s)
  return (tostring(s or ""):gsub(".", function(c) return string.format("%02x", c:byte()) end))
end

local function make_cand(text, ctype, comment, preedit, start_pos, end_pos)
  local c = {
    text = text or "",
    type = ctype or "phrase",
    comment = comment or "",
    preedit = preedit or "",
    start = start_pos or 0,
    _end = end_pos or #(preedit or ""),
    quality = 0,
  }
  function c:get_genuine() return self end
  return c
end

function Candidate(ctype, start_pos, end_pos, text, comment)
  return make_cand(text, ctype, comment or "", "", start_pos, end_pos)
end

local yielded = {}
function yield(c) yielded[#yielded + 1] = c end

local function make_iter(list)
  local i = 0
  return {
    iter = function()
      return function()
        i = i + 1
        return list[i]
      end
    end
  }
end

-- 为 cold_word_drop 补齐 metatable.lua 的 table.find_index
local function ensure_table_find_index()
  if not table.find_index then
    function table.find_index(t, val)
      for i, v in ipairs(t) do
        if v == val then return i end
      end
      return nil
    end
  end
end

if tool == "cold_word_drop" then
  ensure_table_find_index()
  local mod = require("cold_word_drop.filter")
  local WORDS = {
    "你好", "测试", "中国", "输入", "程序", "开发", "手机", "电脑", "苹果", "西瓜",
    "香蕉", "橘子", "开心", "快乐", "朋友", "时间", "工作", "学习", "天气", "今天"
  }
  local CODES = { "ni hao", "ce shi", "zhong guo", "shu ru", "cheng xu" }
  print(string.format("META\tcold_word_drop\t%d\t%d", N, seed))
  for tc = 1, N do
    local idx = math.random(1, 6)
    local drop_words = {}
    local hide_words = {}
    local reduce_words = {}
    for _, w in ipairs(WORDS) do
      local r = math.random(10)
      if r == 1 then
        table.insert(drop_words, w)
      elseif r == 2 then
        hide_words[w] = { CODES[math.random(#CODES)]:gsub(" ", "") }
      elseif r == 3 or r == 4 then
        reduce_words[w] = { CODES[math.random(#CODES)]:gsub(" ", "") }
      end
    end
    local env = {
      word_reduce_idx = idx,
      drop_words = drop_words,
      hide_words = hide_words,
      reduce_freq_words = reduce_words,
      engine = { context = { input = CODES[math.random(#CODES)] } },
    }
    local n_cands = math.random(1, 30)
    local cands = {}
    for i = 1, n_cands do
      local w = WORDS[math.random(#WORDS)]
      local code = CODES[math.random(#CODES)]
      cands[i] = make_cand(w, "phrase", "", code)
    end
    yielded = {}
    mod.func(make_iter(cands), env)

    print(string.format("CASE\t%d\t%s\tidx=%d", tc, hex(env.engine.context.input), idx))
    for _, w in ipairs(drop_words) do print("RULE\tdrop\t" .. hex(w)) end
    for w, cs in pairs(hide_words) do
      for _, c in ipairs(cs) do print("RULE\thide\t" .. hex(w) .. "\t" .. hex(c)) end
    end
    for w, cs in pairs(reduce_words) do
      for _, c in ipairs(cs) do print("RULE\treduce\t" .. hex(w) .. "\t" .. hex(c)) end
    end
    for _, c in ipairs(cands) do
      print(string.format("CAND\t%s\t%s\t%s\t%s", hex(c.text), hex(c.type), hex(c.comment), hex(c.preedit)))
    end
    for _, c in ipairs(yielded) do
      print(string.format("OUT\t%s\t%s", hex(c.text), hex(c.comment)))
    end
    print("END")
  end
elseif tool == "corrector" then
  local mod = require("corrector")
  local SAMPLES = {
    { "给予", "［gei yu］" }, { "给与", "［gei yu］" }, { "按耐", "［an nai］" },
    { "按捺", "［an nai］" }, { "馄饨", "［hun dun］" }, { "混沌", "［hun dun］" },
    { "主角", "［zhu jiao］" }, { "你好", "［ni hao］" }, { "普通", "normal" },
    { "油麦菜", "［you mai cai］" }, { "给予", "［gei'yu］" }, { "空注", "" },
    { "空括号", "［］" }, { "披萨", "［pi sa］" }, { "雪佛兰", "［xue fo lan］" },
  }
  local STYLES = { "{comment}", "({comment})", "[{comment}]", "固定" }
  print(string.format("META\tcorrector\t%d\t%d", N, seed))
  for tc = 1, N do
    local keep = (math.random(2) == 1)
    local use_delim = (math.random(2) == 1)
    local style = STYLES[math.random(#STYLES)]
    local cfg = {
      get_bool = function(_, k) if k == "translator/keep_comments" then return keep end return nil end,
      get_string = function(_, k)
        if k == "speller/delimiter" then return use_delim and "' " or " '" end
        if k == "corrector" then return style end
        return nil
      end,
    }
    local env = { name_space = "*corrector", engine = { schema = { config = cfg } } }
    mod.init(env)
    local n_cands = math.random(1, 20)
    local cands = {}
    for i = 1, n_cands do
      local s = SAMPLES[math.random(#SAMPLES)]
      cands[i] = make_cand(s[1], "phrase", s[2], "pin")
    end
    yielded = {}
    mod.func(make_iter(cands), env)
    print(string.format("CASE\t%d\t%s\tkeep=%d\tdelim=%s\tstyle=%s",
      tc, hex("pin"), keep and 1 or 0, hex(use_delim and "' " or " '"), hex(style)))
    for _, c in ipairs(cands) do
      print(string.format("CAND\t%s\t%s\t%s\t%s", hex(c.text), hex(c.type), hex(c.comment), hex(c.preedit)))
    end
    for _, c in ipairs(yielded) do
      print(string.format("OUT\t%s\t%s", hex(c.text), hex(c.comment)))
    end
    print("END")
  end
elseif tool == "autocap_filter" then
  local fn = require("autocap_filter")
  local INPUTS = { "a", "A", "hello", "Hello", "HEllo", "HELLO", "Ps", "PS", "Abc", "ABc", "Go-lang", "GO-lang" }
  local WORDS = {
    { "hello", "phrase" }, { "Hello", "phrase" }, { "HELLO", "phrase" },
    { "helloworld", "completion" }, { "hello world", "phrase" }, { "你好", "phrase" },
    { "photoshop", "phrase" }, { "ps", "phrase" }, { "abc", "phrase" },
    { "abcde", "completion" }, { "go-lang", "phrase" }, { "Go-lang", "phrase" },
  }
  print(string.format("META\tautocap_filter\t%d\t%d", N, seed))
  for tc = 1, N do
    local inp = INPUTS[math.random(#INPUTS)]
    local env = { engine = { context = { input = inp } } }
    local n_cands = math.random(1, 15)
    local cands = {}
    for i = 1, n_cands do
      local w = WORDS[math.random(#WORDS)]
      cands[i] = make_cand(w[1], w[2], "", inp)
    end
    yielded = {}
    fn(make_iter(cands), env)
    print(string.format("CASE\t%d\t%s", tc, hex(inp)))
    for _, c in ipairs(cands) do
      print(string.format("CAND\t%s\t%s\t%s\t%s", hex(c.text), hex(c.type), hex(c.comment), hex(c.preedit)))
    end
    for _, c in ipairs(yielded) do
      print(string.format("OUT\t%s\t%s", hex(c.text), hex(c.comment)))
    end
    print("END")
  end
elseif tool == "v_filter" then
  function Set(list)
    local s = {}
    for _, v in ipairs(list) do s[v] = true end
    return s
  end
  local fn = require("v_filter")
  local INPUTS = { "va", "vb", "v1", "v", "van", "ni", "vo" }
  local WORDS = { "van", "vain", "ā", "á", "ǎ", "à", "0️⃣", "1️⃣", "9️⃣", "Vs.", "hello", "中", "中文" }
  print(string.format("META\tv_filter\t%d\t%d", N, seed))
  for tc = 1, N do
    local inp = INPUTS[math.random(#INPUTS)]
    local env = { engine = { context = { input = inp } } }
    local n_cands = math.random(1, 20)
    local cands = {}
    for i = 1, n_cands do
      cands[i] = make_cand(WORDS[math.random(#WORDS)], "phrase", "", inp)
    end
    yielded = {}
    fn(make_iter(cands), env)
    print(string.format("CASE\t%d\t%s", tc, hex(inp)))
    for _, c in ipairs(cands) do
      print(string.format("CAND\t%s\t%s\t%s\t%s", hex(c.text), hex(c.type), hex(c.comment), hex(c.preedit)))
    end
    for _, c in ipairs(yielded) do
      print(string.format("OUT\t%s\t%s", hex(c.text), hex(c.comment)))
    end
    print("END")
  end
elseif tool == "pin_cand_filter" then
  local mod = require("pin_cand_filter")
  local RULES = {
    "ta\t他 她 它",
    "hao\t好 号",
    "ni hao\t你好 拟好",
    "da zhuan\t大专",
    "da z\t打字",
    "l\t了 > 啦 喽",
  }
  local function make_list(arr)
    return {
      size = #arr,
      get_value_at = function(_, i) return { value = arr[i + 1] } end,
    }
  end
  local SEQS = {
    { "ta", { "ta" } },
    { "hao", { "hao", "ha" } },
    { "nihao", { "ni hao", "ni h", "ni" } },
    { "daz", { "da z", "da" } },
    { "dazh", { "da zh", "da" } },
    { "l", { "l" } },
    { "wu", { "wu" } },
  }
  local WORDS = { "他", "她", "它", "塔", "好", "号", "毫", "你好", "拟好", "大专", "打字", "了", "啦 喽", "无", "其他" }
  print(string.format("META\tpin_cand_filter\t%d\t%d", N, seed))
  for tc = 1, N do
    local seq = SEQS[math.random(#SEQS)]
    local inp = seq[1]
    local pes = seq[2]
    local env = {
      name_space = "*pin_cand_filter",
      engine = {
        schema = { config = { get_list = function(_, k) if k == "pin_cand_filter" then return make_list(RULES) end return nil end } },
        context = { get_preedit = function() return { text = inp } end },
      },
    }
    mod.init(env)
    local n_cands = math.random(1, #WORDS)
    local cands = {}
    local pe_idx = 1
    local used = {}
    for i = 1, n_cands do
      if pe_idx < #pes and i > n_cands / 2 and math.random(4) == 1 then pe_idx = pe_idx + 1 end
      local pe = pes[pe_idx]
      local w = WORDS[math.random(#WORDS)]
      if not used[w] then
        used[w] = true
        cands[#cands + 1] = make_cand(w, "phrase", "", pe)
      end
    end
    yielded = {}
    mod.func(make_iter(cands), env)
    print(string.format("CASE\t%d\t%s", tc, hex(inp)))
    for _, c in ipairs(cands) do
      print(string.format("CAND\t%s\t%s\t%s\t%s", hex(c.text), hex(c.type), hex(c.comment), hex(c.preedit)))
    end
    for _, c in ipairs(yielded) do
      print(string.format("OUT\t%s\t%s", hex(c.text), hex(c.comment)))
    end
    print("END")
  end
elseif tool == "cn_en_spacer" then
  local fn = require("cn_en_spacer")
  local WORDS = {
    "VIP中P", "C++语言", "纯中文", "pureEnglish", "A1中B2文", "第100天",
    "iPhone15手机", "Go-lang开发", "你好,世界", "无数字!中", "2026年", "MacBook Pro电脑",
  }
  print(string.format("META\tcn_en_spacer\t%d\t%d", N, seed))
  for tc = 1, N do
    local n_cands = math.random(1, 15)
    local cands = {}
    for i = 1, n_cands do
      local c = make_cand(WORDS[math.random(#WORDS)], "phrase", "", "pin")
      function c:to_shadow_candidate(tp, txt, cmt) return make_cand(txt, tp, cmt, self.preedit) end
      cands[i] = c
    end
    yielded = {}
    fn(make_iter(cands), {})
    print(string.format("CASE\t%d\t%s", tc, hex("pin")))
    for _, c in ipairs(cands) do
      print(string.format("CAND\t%s\t%s\t%s\t%s", hex(c.text), hex(c.type), hex(c.comment), hex(c.preedit)))
    end
    for _, c in ipairs(yielded) do
      print(string.format("OUT\t%s\t%s", hex(c.text), hex(c.comment)))
    end
    print("END")
  end
elseif tool == "model_badge_filter" then
  local mod = require("model_badge_filter")
  local TYPES = { "sentence", "phrase", "user_phrase", "completion" }
  local CMTS = { "", "注", "abc" }
  print(string.format("META\tmodel_badge_filter\t%d\t%d", N, seed))
  for tc = 1, N do
    local enabled = (math.random(2) == 1)
    local badge = (math.random(2) == 1) and "❖" or "*"
    local env = { enabled = enabled, badge = badge }
    local n_cands = math.random(1, 15)
    local cands = {}
    for i = 1, n_cands do
      cands[i] = make_cand("词" .. i, TYPES[math.random(#TYPES)], CMTS[math.random(#CMTS)], "pin")
    end
    print(string.format("CASE\t%d\t%s\tenabled=%d\tbadge=%s", tc, hex("pin"), enabled and 1 or 0, hex(badge)))
    for _, c in ipairs(cands) do
      print(string.format("CAND\t%s\t%s\t%s\t%s", hex(c.text), hex(c.type), hex(c.comment), hex(c.preedit)))
    end
    yielded = {}
    mod.func(make_iter(cands), env)
    for _, c in ipairs(yielded) do
      print(string.format("OUT\t%s\t%s", hex(c.text), hex(c.comment)))
    end
    print("END")
  end
elseif tool == "emoji_defer_filter" then
  function ShadowCandidate(cand, ctype, text, comment)
    return make_cand(text, ctype, comment, cand.preedit, cand.start, cand._end)
  end
  -- Lua 5.5 将 for 循环变量设为 const，而原脚本按 Lua 5.4 语义在循环内对 cand 赋值；内存中按 5.4 语义加载
  local fh = assert(io.open(rime_dir .. "/lua/emoji_defer_filter.lua", "r"))
  local src = fh:read("*a"); fh:close()
  src = src:gsub("for cand in input:iter%(%) do", "for _cand in input:iter() do local cand = _cand")
  local mod = assert(load(src, "@emoji_defer_filter.lua"))()
  local ITEMS = {
    { "你好", "phrase" }, { "世界", "phrase" }, { "开心", "simplified" }, { "hello", "phrase" },
    { "😄", "simplified" }, { "❤", "simplified" }, { "☝", "simplified" }, { "1️⃣", "simplified" },
    { "🔥", "simplified" }, { "★", "simplified" }, { "測試", "simplified" }, { "测试", "phrase" },
  }
  print(string.format("META\temoji_defer_filter\t%d\t%d", N, seed))
  for tc = 1, N do
    local ps = math.random(2, 8)
    local env = {
      engine = {
        schema = { page_size = ps, config = { get_int = function() return ps end } },
        context = { input = "nihao" },
      },
    }
    mod.init(env)
    local n_cands = math.random(1, 20)
    local cands = {}
    for i = 1, n_cands do
      local it = ITEMS[math.random(#ITEMS)]
      cands[i] = make_cand(it[1], it[2], "", "ni hao")
    end
    print(string.format("CASE\t%d\t%s\tps=%d", tc, hex("nihao"), ps))
    for _, c in ipairs(cands) do
      print(string.format("CAND\t%s\t%s\t%s\t%s", hex(c.text), hex(c.type), hex(c.comment), hex(c.preedit)))
    end
    yielded = {}
    mod.func(make_iter(cands), env)
    for _, c in ipairs(yielded) do
      print(string.format("OUT\t%s\t%s", hex(c.text), hex(c.comment)))
    end
    print("END")
  end
elseif tool == "long_word_filter" then
  local mod = require("long_word_filter")
  local WORDS = { "接", "解", "姐", "结", "界", "饥饿", "极恶", "jie1", "借", "西安", "提案", "abc", "计算机" }
  print(string.format("META\tlong_word_filter\t%d\t%d", N, seed))
  for tc = 1, N do
    local cnt = math.random(1, 3)
    local idx = math.random(2, 6)
    local env = {
      name_space = "*long_word_filter",
      engine = {
        schema = {
          config = {
            get_int = function(_, k)
              if k == "long_word_filter/count" then return cnt end
              if k == "long_word_filter/idx" then return idx end
              return nil
            end,
          },
        },
      },
    }
    mod.init(env)
    local n_cands = math.random(1, 30)
    local cands = {}
    for i = 1, n_cands do cands[i] = make_cand(WORDS[math.random(#WORDS)], "phrase", "", "jie") end
    print(string.format("CASE\t%d\t%s\tcnt=%d\tidx=%d", tc, hex("jie"), cnt, idx))
    for _, c in ipairs(cands) do
      print(string.format("CAND\t%s\t%s\t%s\t%s", hex(c.text), hex(c.type), hex(c.comment), hex(c.preedit)))
    end
    yielded = {}
    mod.func(make_iter(cands))
    for _, c in ipairs(yielded) do
      print(string.format("OUT\t%s\t%s", hex(c.text), hex(c.comment)))
    end
    print("END")
  end
elseif tool == "reduce_english_filter" then
  local mod = require("reduce_english_filter")
  local INPUTS = { "and", "bug", "mac", "nihao", "foo", "ps" }
  local ITEMS = {
    { "and", "phrase", "and" }, { "And", "phrase", "and" }, { "安顿", "phrase", "an dun" },
    { "按点", "phrase", "an dian" }, { "bug", "user_table", "bug" }, { "不给", "phrase", "bu gei" },
    { "foo", "phrase", "foo" }, { "汉字", "phrase", "han" },
  }
  local MODES = { "all", "custom", "none" }
  local function make_list(arr)
    return { size = #arr, get_value_at = function(_, i) return { value = arr[i + 1] } end }
  end
  print(string.format("META\treduce_english_filter\t%d\t%d", N, seed))
  for tc = 1, N do
    local inp = INPUTS[math.random(#INPUTS)]
    local idx = math.random(2, 5)
    local mode = MODES[math.random(#MODES)]
    local env = {
      name_space = "*reduce_english_filter",
      engine = {
        context = { input = inp },
        schema = {
          config = {
            get_int = function(_, k) if k == "reduce_english_filter/idx" then return idx end return nil end,
            get_string = function(_, k) if k == "reduce_english_filter/mode" then return mode end return nil end,
            get_list = function(_, k) if k == "reduce_english_filter/words" then return make_list({ "foo" }) end return nil end,
          },
        },
      },
    }
    mod.init(env)
    local n_cands = math.random(1, 20)
    local cands = {}
    for i = 1, n_cands do
      local it = ITEMS[math.random(#ITEMS)]
      cands[i] = make_cand(it[1], it[2], "", it[3])
    end
    print(string.format("CASE\t%d\t%s\tidx=%d\tmode=%s", tc, hex(inp), idx, mode))
    for _, c in ipairs(cands) do
      print(string.format("CAND\t%s\t%s\t%s\t%s", hex(c.text), hex(c.type), hex(c.comment), hex(c.preedit)))
    end
    yielded = {}
    mod.func(make_iter(cands), env)
    for _, c in ipairs(yielded) do
      print(string.format("OUT\t%s\t%s", hex(c.text), hex(c.comment)))
    end
    print("END")
  end
elseif tool == "number_translator" then
  local fn = require("number_translator")
  local CASES = {
    "R0", "R5", "R10", "R12", "R100", "R105", "R1000", "R10000", "R100000",
    "R123456", "R100000000", "R123456789012", "R1234567890123",
    "R12.34", "R12.05", "R12.3456", "R100.00", "R100000.5", "R3355.433",
  }
  print(string.format("META\tnumber_translator\t%d\t%d", #CASES, seed))
  for tc, inp in ipairs(CASES) do
    local env = {
      engine = {
        schema = {
          config = {
            get_string = function(_, k)
              if k == "recognizer/patterns/number" then return "^R[0-9]+[.]?[0-9]*" end
              return nil
            end,
          },
        },
      },
    }
    yielded = {}
    fn(inp, { start = 0, _end = #inp }, env)
    print(string.format("CASE\t%d\t%s", tc, hex(inp)))
    for _, c in ipairs(yielded) do
      print(string.format("OUT\t%s\t%s", hex(c.text), hex(c.comment)))
    end
    print("END")
  end
else
  io.stderr:write("Unknown tool: " .. tool .. "\n")
  os.exit(2)
end
