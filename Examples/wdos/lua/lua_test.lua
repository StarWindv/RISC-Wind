local failures = 0

local function check(name, condition, detail)
    if condition then
        print("OK " .. name)
    else
        failures = failures + 1
        print("FAIL " .. name .. (detail ~= nil and (" " .. tostring(detail)) or ""))
    end
end

check("version", _VERSION == "Lua 5.5", _VERSION)
check("int add", 2 + 3 == 5)
check("int div", 7 // 2 == 3 and 7 % 2 == 1)
check("float", 1.5 * 2.0 == 3.0)
check("float fmt", tostring(1.25) == "1.25", tostring(1.25))
check("hex", 0x10 == 16)
check("string", ("abc"):upper() == "ABC")
check("format", string.format("%d %.2f %s", 42, 3.5, "x") == "42 3.50 x")

local t = {10, 20, 30, x = "hi"}
check("table", #t == 3 and t[2] == 20 and t.x == "hi")
table.sort(t)
check("sort", t[1] == 10 and t[3] == 30)

local function fib(n)
    if n < 2 then
        return n
    end
    return fib(n - 1) + fib(n - 2)
end
check("fib", fib(22) == 17711, fib(22))

local co = coroutine.create(function(a, b)
    local c = coroutine.yield(a + b)
    return c * 2
end)
local ok, v = coroutine.resume(co, 3, 4)
check("coro1", ok and v == 7, v)
local ok2, v2 = coroutine.resume(co, 10)
check("coro2", ok2 and v2 == 20, v2)

local mt = {__add = function(a, b) return {v = a.v + b.v} end}
local a = setmetatable({v = 2}, mt)
local b = setmetatable({v = 5}, mt)
check("meta", (a + b).v == 7)

local pok, err = pcall(function() error("boom") end)
check("pcall", not pok and tostring(err):find("boom") ~= nil, err)
check("str find", string.find("hello world", "wor") == 7)
check("gsub", string.gsub("a,b,c", ",", ";") == "a;b;c")
check("concat", table.concat({"a", "b", "c"}, "-") == "a-b-c")
check("math", math.floor(3.7) == 3 and math.ceil(3.2) == 4 and math.abs(-5) == 5)
check("math trig", math.abs(math.sin(0)) < 1e-12 and math.abs(math.cos(0) - 1) < 1e-12)
check("math sqrt", math.abs(math.sqrt(2) * math.sqrt(2) - 2) < 1e-12)
check("math exp", math.abs(math.log(math.exp(2)) - 2) < 1e-9)
check("utf8", utf8.len("héllo") == 5)
check("load", load("return 6 * 7")() == 42)
check("string.dump", load(string.dump(function(x) return x + 1 end))(41) == 42)

local f = io.open("/lua_io_test.txt", "w")
check("io open", f ~= nil)
if f then
    f:write("line1\nline2\n")
    f:close()
end
local g = io.open("/lua_io_test.txt", "r")
check("io read", g ~= nil)
if g then
    local s = g:read("a")
    g:close()
    check("io content", s == "line1\nline2\n", string.format("%q", s))
end
check("os remove", os.remove("/lua_io_test.txt") == true)

local rf = io.open("/lua_rename_src.txt", "w")
if rf then
    rf:write("renamed content\n")
    rf:close()
end
check("os rename", os.rename("/lua_rename_src.txt", "/lua_rename_dst.txt") == true)
local rg = io.open("/lua_rename_dst.txt", "r")
local renamed = rg and rg:read("a") or nil
if rg then
    rg:close()
end
check("rename content", renamed == "renamed content\n", renamed)
check("rename old gone", io.open("/lua_rename_src.txt", "r") == nil)
os.remove("/lua_rename_dst.txt")

local tmpname = os.tmpname()
check("os tmpname", type(tmpname) == "string" and #tmpname > 0, tmpname)
if type(tmpname) == "string" and #tmpname > 0 then
    local tf = io.open(tmpname, "w")
    if tf then
        tf:write("tmp\n")
        tf:close()
        check("tmpname write", os.remove(tmpname) == true)
    else
        check("tmpname write", false, tmpname)
    end
end

local tmpfile = io.tmpfile()
if tmpfile then
    tmpfile:write("tmpfile data")
    tmpfile:seek("set", 0)
    local content = tmpfile:read("a")
    tmpfile:close()
    check("io tmpfile", content == "tmpfile data", content)
else
    check("io tmpfile", false)
end

local modf = io.open("/lua_mod_test.lua", "w")
if modf then
    modf:write("return { answer = 42 }\n")
    modf:close()
end
local rok, mod = pcall(require, "lua_mod_test")
check("require", rok and type(mod) == "table" and mod.answer == 42, rok and mod or mod)
os.remove("/lua_mod_test.lua")

local eok, ewhy = os.execute("true")
check("os execute unsupported", eok == nil and type(ewhy) == "string", tostring(ewhy))
local popok = pcall(io.popen, "true")
check("io popen unsupported", not popok)

check("os time", type(os.time()) == "number")
check("os clock", type(os.clock()) == "number")
check("os date", type(os.date("!%Y-%m-%d")) == "string")

if failures == 0 then
    print("LUA_TESTS_DONE")
else
    print("LUA_TESTS_FAILED " .. failures)
end
