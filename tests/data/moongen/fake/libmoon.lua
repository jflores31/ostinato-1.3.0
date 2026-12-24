-- This file is part of "Ostinato"
--
-- This is free software: you can redistribute it and/or modify
-- it under the terms of the GNU General Public License as published by
-- the Free Software Foundation, either version 3 of the License, or
-- (at your option) any later version.
--
-- This program is distributed in the hope that it will be useful,
-- but WITHOUT ANY WARRANTY; without even the implied warranty of
-- MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
-- GNU General Public License for more details.
--
-- You should have received a copy of the GNU General Public License
-- along with this program.  If not, see <http://www.gnu.org/licenses/>

-- Runs a script of MoonGen on a libmoon that only knows what the script may
-- use, with a simulated clock:
--     tshark -X lua_script:libmoon.lua -G ftypes
-- OST_FAKE_SCRIPT is the script; what happens goes to OST_FAKE_LOG, a line per
-- event: "tx <time> <queue> <hex>", "out <time> <line of stdout>", "crash
-- <why>" (an error that nothing caught) and, last, "done", "timeout" or
-- "spinning"

local function number(name, default)
    return tonumber(os.getenv(name)) or default
end

local SCRIPT = assert(os.getenv("OST_FAKE_SCRIPT"))
local LINK = number("OST_FAKE_LINK", 1) ~= 0
local PORTS = number("OST_FAKE_PORTS", 4)
local CORES = number("OST_FAKE_CORES", 128)
local STDIN_CLOSE = number("OST_FAKE_STDIN_CLOSE", math.huge)  -- at this time
local EINTR = number("OST_FAKE_EINTR", 0) ~= 0      -- signals cut poll()
local ACCEPT = number("OST_FAKE_ACCEPT", math.huge)   -- frames per trySend()
local FAIL = number("OST_FAKE_FAIL", -1)    -- queue whose trySend() raises
local DIE = number("OST_FAKE_DIE", -1)      -- queue whose worker dies silently
local DELAY = number("OST_FAKE_COUNT_DELAY", 0)     -- the card counts late
local PACKETS = number("OST_FAKE_PACKETS", 0)       -- counters at the start
local BYTES = number("OST_FAKE_BYTES", 0)
local ERRORS = number("OST_FAKE_ERRORS", 0)
local NEW_ERRORS = number("OST_FAKE_NEW_ERRORS", 0) -- once something is sent

local STEP, LIMIT, MAX_CALLS = 0.001, 60, 1000000

local log = assert(io.open(os.getenv("OST_FAKE_LOG"), "wb"))
local now = 0

local function record(...)
    log:write(table.concat({...}, " "), "\n")
end

local function at()
    return string.format("%.6f", now)
end

local function finish(line)
    record(line)
    log:close()
    os.exit(0)
end

local function strict(name, members)
    return setmetatable(members, {__index = function(_, key)
        error("the fake has no " .. name .. "." .. tostring(key), 2)
    end})
end

-- as log:fatal() does: an error with colours
local function fatal(text)
    error("\27[1;31m[FATAL] " .. text .. "\27[0m")
end

local function pause(seconds)
    coroutine.yield(seconds)
end

local threads = {}

local function spawn(body)
    local thread = {co = coroutine.create(body), wake = now}
    threads[#threads + 1] = thread
    return thread
end

-- a uint64 of FFI: only tonumber() reads it
local U64 = {}

local load_script

---- memory

local states = setmetatable({}, {__mode = "k"})     -- of each bufArray

local function new_bufs(max)
    local state = {size = max, frames = {}, taken = 0, allocated = 0}
    local bufs = setmetatable({
        resize = function(_, size)
            assert(size >= 1 and size <= max, "resize() out of the bufArray")
            state.size = size
        end,
        alloc = function(_, length)
            assert(next(state.frames) == nil, "alloc() with frames not sent")
            assert(length >= 1 and length <= 2048, "alloc() of a bad length")
            state.allocated, state.taken = state.size, 0
        end,
    }, {__index = function(_, key)
        assert(type(key) == "number" and key >= 1 and key <= state.allocated,
               "the fake has no bufs." .. tostring(key))
        return strict("buf", {setRawPacket = function(_, frame)
            assert(type(frame) == "string")
            state.frames[key] = frame
        end})
    end})
    states[bufs] = state
    return bufs
end

local memory = strict("memory", {
    createMemPool = function(args)
        assert(next(args) == nil, "a memory pool with other settings")
        return strict("mem", {bufArray = function(_, size)
            return new_bufs(size)
        end})
    end,
})

---- device

local cards = {}        -- frames the card took: {time, bytes with the CRC}
local calls = 0
local queues = setmetatable({}, {__mode = "k"})

local function hex(frame)
    return (frame:gsub(".", function(c)
        return string.format("%02x", c:byte())
    end))
end

local function new_queue(id)
    local raised = false
    local queue = strict("queue", {
        trySend = function(_, bufs, offset, count)
            calls = calls + 1
            if calls > MAX_CALLS then finish("spinning") end
            local state = states[bufs]
            assert(offset == state.taken, "frames lost or sent twice")
            assert(count >= 1 and offset + count <= state.size,
                   "trySend() out of the bufArray")
            if id == DIE then coroutine.yield("die") end
            if id == FAIL and raised then
                error('a "quoted" \\ word\n\27[31m\195\169 in red\27[0m '
                      .. string.rep("x", 600), 0)
            end
            raised = true
            local taken = math.min(count, ACCEPT)
            for k = offset + 1, offset + taken do
                local frame = assert(state.frames[k],
                                     "a buffer that was never filled")
                state.frames[k] = nil
                record("tx", at(), id, hex(frame))
                cards[#cards + 1] = {time = now, bytes = #frame + 4}
            end
            state.taken = state.taken + taken
            return taken
        end,
    })
    queues[queue] = true
    return queue
end

local device = strict("device", {
    config = function(args)
        for key in pairs(args) do
            assert(key == "port" or key == "txQueues" or key == "rxQueues",
                   "the fake has no setting " .. key)
        end
        assert(args.rxQueues == 1 and args.txQueues >= 1)
        if args.port >= PORTS then
            fatal(string.format("there are only %d ports, tried to "
                                .. "configure port id %d", PORTS, args.port))
        end
        local made = {}
        return strict("dev", {
            wait = function(_, seconds)
                assert(seconds == 5)
                return LINK
            end,
            getTxQueue = function(_, i)
                assert(i >= 0 and i < args.txQueues, "no such queue")
                made[i] = made[i] or new_queue(i)
                return made[i]
            end,
            getTxStats = function()
                local packets, bytes = PACKETS, BYTES
                for _, frame in ipairs(cards) do
                    if frame.time + DELAY <= now then
                        packets, bytes = packets + 1, bytes + frame.bytes
                    end
                end
                return packets, bytes
            end,
            getStats = function()
                local errors = ERRORS + (#cards > 0 and NEW_ERRORS or 0)
                return strict("stats", {
                    oerrors = setmetatable({value = errors}, U64),
                })
            end,
        })
    end,
})

---- libmoon

local stopped = false
local cores = 0

local libmoon = strict("libmoon", {
    getTime = function()
        pause(STEP)
        return now
    end,
    running = function()
        pause(STEP)
        return not stopped
    end,
    stop = function()
        stopped = true
    end,
    sleepMillisIdle = function(ms)
        pause(ms / 1000)
    end,
    startTask = function(name, ...)
        local args = {...}
        for _, arg in ipairs(args) do
            assert(type(arg) == "number" or queues[arg],
                   "a task gets a queue and numbers only")
        end
        if cores >= CORES then fatal("Not enough cores to start this task") end
        cores = cores + 1
        -- a VM of its own: the script is run again
        local env = load_script()
        assert(type(rawget(env, name)) == "function", "no function " .. name)
        local thread = spawn(function()
            return env[name](table.unpack(args))
        end)
        return strict("task", {
            isRunning = function()
                return not thread.result
            end,
            wait = function()
                while not thread.result do pause(STEP) end
                return table.unpack(thread.result)
            end,
        })
    end,
})

---- ffi

local declared = false

local ffi = strict("ffi", {
    cdef = function(text)
        assert(text:find("struct%s+ost_pollfd%s*{%s*int%s+fd;%s*short%s+"
                         .. "events;%s*short%s+revents;%s*};"),
               "struct ost_pollfd is not declared")
        assert(text:find('int%s+ost_poll%s*%(%s*struct%s+ost_pollfd%s*%*%s*fds'
                         .. '%s*,%s*unsigned%s+long%s+n%s*,%s*int%s+timeout%s*'
                         .. '%)%s*__asm__%s*%(%s*"poll"%s*%)%s*;'),
               "ost_poll is not declared as poll")
        declared = true
    end,
    new = function(kind)
        assert(declared and kind == "struct ost_pollfd[1]")
        return {[0] = strict("pollfd", {fd = -1, events = 0, revents = 0})}
    end,
    C = strict("ffi.C", {
        ost_poll = function(fds, n, timeout)
            assert(declared and fds[0].fd == 0 and fds[0].events == 1
                   and n == 1 and timeout == 0, "not a poll of stdin")
            if now >= STDIN_CLOSE then return 1 end
            return EINTR and -1 or 0
        end,
    }),
})

---- the script

local pending = ""
local stdout = strict("io.stdout", {
    write = function(_, text)
        pending = pending .. text
    end,
    flush = function()
        for line in pending:gmatch("([^\n]*)\n") do
            record("out", at(), line)
        end
        pending = pending:gsub("[^\n]*\n", "")
    end,
})

for name, module in pairs({libmoon = libmoon, device = device,
                           memory = memory, ffi = ffi}) do
    package.loaded[name] = nil
    package.preload[name] = function() return module end
end

load_script = function()
    local env = setmetatable({}, {__index = _G})
    env._G = env
    env.io = strict("io", {stdout = stdout})
    env.tonumber = function(value, base)
        if getmetatable(value) == U64 then return value.value end
        return tonumber(value, base)
    end
    -- not loadfile(): that of tshark does not take the environment
    local file = assert(io.open(SCRIPT, "rb"))
    local source = file:read("*a")
    file:close()
    assert(load(source, "@script", "t", env))()
    return env
end

spawn(function()
    load_script().master()
end)

-- the thread that wakes first goes on: all of them advance together
while true do
    local thread
    for _, other in ipairs(threads) do
        if not other.result and (not thread or other.wake < thread.wake) then
            thread = other
        end
    end
    if not thread then break end
    now = math.max(now, thread.wake)
    if now > LIMIT then finish("timeout") end
    local out = {coroutine.resume(thread.co)}
    if not out[1] then
        record("crash", (tostring(out[2]):gsub("%c", " ")))
        thread.result = {}
    elseif coroutine.status(thread.co) == "dead" then
        thread.result = {table.unpack(out, 2)}
    elseif out[2] == "die" then
        thread.result = {}
    else
        thread.wake = now + out[2]
    end
end
finish("done")
