-- ai_rerank_app_ctx.lua（Windows、macOS、Android 共用的光标上文接入层）的离线测试（模拟 Rime 环境与 DLL）：上文来源、退回历史、点击与前台切换清历史、编辑键失效快照、预解码用的上文。
-- 用法：lua54 win_ctx_test.lua [rime/lua 目录，默认 rime/lua-legacy，在仓库根目录运行] [模块名，默认 ai_rerank_app_ctx]
local dir = arg[1] or "rime/lua-legacy"
package.path = dir .. "/?.lua;" .. package.path
local fails = 0
local function check(name, cond) if not cond then fails = fails + 1; print("FAIL " .. name) else print("ok   " .. name) end end

-- 模拟 DLL
local state = { text = "今天天气很", click = false, fg = false, resets = 0, invalidates = 0, kicks = 0, picks = 0, prepared = {}, ready = true }
local llm = {
  llm_context = function() state.picks = state.picks + 1; if state.text then return state.text, "uia" end end,
  click_happened = function() local c = state.click; state.click = false; return c end,
  fg_changed = function() local c = state.fg; state.fg = false; return c end,
  edit_reset_context = function() state.resets = state.resets + 1 end,
  invalidate_context = function() state.invalidates = state.invalidates + 1 end,
  kick_context = function() state.kicks = state.kicks + 1 end,
  prepare = function(c) state.prepared[#state.prepared + 1] = c; return true end,
  is_ready = function() return state.ready end,
}
_G.ai_rerank_llm = llm
_G.ai_rerank_context_get = function() return "上屏历史" end   -- 共用 processor 的原函数

-- 模拟 Rime 的 context 与按键
local options, notifiers = { ai_rerank = true }, {}
local option_notify
local ctx = { input = "" }
function ctx:get_option(n) return options[n] end
function ctx:set_option(n, v) options[n] = v end
ctx.commit_notifier = { connect = function(_, f) notifiers[#notifiers + 1] = f end }
ctx.option_update_notifier = { connect = function(_, f)
  option_notify = f
  return { disconnect = function() option_notify = nil end }
end }
local env = { engine = { context = ctx, schema = { config = { get_string = function() return nil end } } } }
local function key(repr, mods)
  mods = mods or {}
  local code = (#repr == 1) and repr:byte() or 0xff08   -- 单字符键用它的字符码，其余（BackSpace 等）给一个非可打印码
  return { release = function() return false end, repr = function() return repr end,
           ctrl = function() return mods.ctrl == true end, alt = function() return mods.alt == true end, keycode = code }
end

local glue = require(arg[2] or "ai_rerank_app_ctx")
glue.init(env)

-- 1) 第一次按键换上函数，UIA 优先并净化
glue.func(key("a"), env)
check("context function replaced", _G.ai_rerank_context_get() == "今天天气很")
-- 2) UIA 读不到：退回上屏历史
state.text = nil
check("falls back to history", _G.ai_rerank_context_get() == "上屏历史")
-- 3) 路径和代码符号截断：只保留靠近光标的自然语言
state.text = "C:\\Users\\a\\b 这是一段话"
check("path is cut", _G.ai_rerank_context_get() == "这是一段话")
-- 4) 不足 2 个字当没有上文，退回历史
state.text = "好"
check("too short falls to history", _G.ai_rerank_context_get() == "上屏历史")
-- 4b) 终端界面：光标前是边框、空格和英文提示，汉字不足 2 个，退回历史
state.text = "╭────╮\n│ > 你 │\n│ ? for shortcuts │"
check("terminal chrome falls to history", _G.ai_rerank_context_get() == "上屏历史")
state.text = "Thinking about it ok"
check("latin-only text falls to history", _G.ai_rerank_context_get() == "上屏历史")
-- 4c) 框线之后（离光标更近）的中文照常用
state.text = "│ > 今天我们一起"
check("text after a box char is kept", _G.ai_rerank_context_get() == "今天我们一起")
state.text = "今天天气很"
-- 5) 预解码用 filter 实际会用的上文
state.prepared = {}
state.text = "明天天气也"
glue.func(key("b"), env)
check("prepare uses the UIA text", state.prepared[1] == "明天天气也")
glue.func(key("c"), env)
check("no repeated prepare for the same text", #state.prepared == 1)
-- 6) 点击：置 ai_ctx_reset 并让快照失效
state.click = true
glue.func(key("d"), env)
check("click sets ai_ctx_reset", options.ai_ctx_reset == true)
check("click resets snapshot", state.resets == 1)
-- 7) 切换前台应用
options.ai_ctx_reset = nil
state.fg = true
glue.func(key("e"), env)
check("fg change sets ai_ctx_reset", options.ai_ctx_reset == true)
-- 8) 编辑键（没有未上屏编码时）让快照失效；有编码时不动
local before = state.resets
glue.func(key("BackSpace"), env)
check("BackSpace resets snapshot", state.resets == before + 1)
ctx.input = "ni"
glue.func(key("BackSpace"), env)
check("BackSpace with pending input leaves snapshot", state.resets == before + 1)
ctx.input = ""
-- 8b) 英文模式下直接打进应用的字符：快照只作废、不重读（不触发读取），也不取上文做预解码；中文模式打字母只是开始编码，不动快照
before = state.resets
glue.func(key("h"), env)
check("letter in Chinese mode leaves snapshot", state.resets == before and state.invalidates == 0)
options.ascii_mode = true
local picks0, prep0 = state.picks, #state.prepared
state.text = "英文模式里的上文"
glue.func(key("h"), env)
check("letter in English mode invalidates snapshot", state.invalidates == 1)
check("letter in English mode does not trigger a reread", state.resets == before)
check("English mode does not read context", state.picks == picks0)
check("English mode does not prepare", #state.prepared == prep0)
glue.func(key("1"), env)
check("digit in English mode invalidates snapshot", state.invalidates == 2 and state.resets == before)
glue.func(key("c", { ctrl = true }), env)
check("Control+c in English mode leaves snapshot", state.invalidates == 2)
ctx.input = "ni"
glue.func(key("h"), env)
check("English mode with pending input leaves snapshot", state.invalidates == 2)
ctx.input = ""
-- 编辑键在英文模式下照常失效并重读（退格等由应用处理，要等它处理完再读）
glue.func(key("BackSpace"), env)
check("BackSpace in English mode still resets", state.resets == before + 1)
-- 旧核心没有 invalidate_context：退回 edit_reset_context
local inv = llm.invalidate_context
llm.invalidate_context = nil
glue.func(key("h"), env)
check("old core falls back to edit_reset in English mode", state.resets == before + 2)
llm.invalidate_context = inv
options.ascii_mode = nil
-- 切回中文后第一个键照常取上文并预解码
glue.func(key("n"), env)
check("back in Chinese mode: context read again", state.picks > picks0)
check("back in Chinese mode: prepare uses app text", state.prepared[#state.prepared] == "英文模式里的上文")
state.text = "今天天气很"
-- 9) 上屏后 kick
check("commit hook registered", #notifiers == 1)
notifiers[1](ctx)
check("commit kicks the snapshot", state.kicks == 1)
-- Trime 更新光标快照后，下一键到来前可以请求预解码。
local function notify_prepare()
  ctx:set_option("ai_ctx_prepare", true)
  option_notify(ctx, "ai_ctx_prepare")
end
state.text = "编辑后的上文"
local nprep = #state.prepared
notify_prepare()
check("snapshot notification prepares before the next key", state.prepared[nprep + 1] == "编辑后的上文")
check("snapshot notification resets the option", options.ai_ctx_prepare == false)
notify_prepare()
glue.func(key("n"), env)
check("snapshot notification and next key share deduplication", #state.prepared == nprep + 1)
state.text = "新的光标上文"
ctx.input = "ni"
notify_prepare()
ctx.input = ""
options.ascii_mode = true
notify_prepare()
options.ascii_mode = nil
state.text = nil
notify_prepare()
check("snapshot notification skips composing, ASCII and missing app text", #state.prepared == nprep + 1)
-- 10) 关 AI 时什么都不做
options.ai_rerank = false
state.click = true
glue.func(key("f"), env)
check("AI off: click untouched", state.click == true)
state.text = "关闭时的快照"
notify_prepare()
check("AI off: no snapshot prepare", #state.prepared == nprep + 1)
glue.fini(env)
check("snapshot notification disconnects", option_notify == nil)

if fails > 0 then print(fails .. " failed"); os.exit(1) end
print("ALL OK")
