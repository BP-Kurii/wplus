-- Sample: tricky but valid Lua.
-- A comment with brackets ( [ { and a quote " that never closes

--[[ long comment with ) ] } and "quotes"
     spanning several lines, even with end and function inside ]]

--[==[ another long comment ]] still inside ]==]

local text = [[long string with ( [ { and "quotes" and 'single']]
local deep = [==[contains ]] and [[nested]] brackets and end]==]
local escapes = "tab\t quote\" newline\n backslash\\ \65 \x41 \u{48}"
local single = 'it\'s (fine) [ok] {yes} -- not a comment'
local joined = "a" .. "b" .. 1 .. 2

local Animal = {}
Animal.__index = Animal

function Animal.new(name, sound)
  local self = setmetatable({}, Animal)
  self.name = name
  self.sound = sound or "..."
  return self
end

function Animal:speak()
  return self.name .. " says " .. self.sound
end

local Dog = setmetatable({}, { __index = Animal })
Dog.__index = Dog

function Dog.new(name)
  local self = Animal.new(name, "woof")
  return setmetatable(self, Dog)
end

function Dog:fetch(item)
  return string.format("%s fetches the %s", self.name, item)
end

local Vec = {}
Vec.__index = Vec
Vec.__add = function(a, b) return setmetatable({ x = a.x + b.x, y = a.y + b.y }, Vec) end
Vec.__tostring = function(v) return "(" .. v.x .. ", " .. v.y .. ")" end

local config = {
  name = "demo",
  ["key with space"] = 1,
  list = { 1, 2, 3; 4 },
  nested = { a = { b = { c = "}" } } },
  [10] = "ten",
  fn = function(x) return x * 2 end,
}

local function counter()
  local n = 0
  return function()
    n = n + 1
    return n
  end
end

local function classify(n)
  if n < 0 then
    return "negative"
  elseif n == 0 then
    return "zero"
  elseif n < 10 then
    return "small"
  else
    return "large"
  end
end

local function sum(...)
  local total = 0
  for _, v in ipairs({ ... }) do
    total = total + v
  end
  return total, select("#", ...)
end

local i = 0
repeat
  i = i + 1
  local done = i >= 3
until done

while i > 0 do
  i = i - 1
  if i == 1 then goto continue end
  io.write(i, " ")
  ::continue::
end

for k = 10, 1, -3 do
  io.write(k, ",")
end

for key, value in pairs(config) do
  if type(value) == "table" then
    io.write(tostring(key), ":table ")
  end
end

local dog = Dog.new("Rex")
local v = setmetatable({ x = 1, y = 2 }, Vec) + setmetatable({ x = 3, y = 4 }, Vec)
local next_id = counter()
print(dog:speak(), dog:fetch("ball"), tostring(v), next_id(), classify(5))
print(sum(1, 2, 3), #text, #deep, escapes, single, joined, ("x"):rep(3))
print(config.nested.a.b.c, config["key with space"], 7 // 2, 2 ^ 3, 5 ~= 4)

local ok, err = pcall(function() error("boom (expected)") end)
print(ok, err)
