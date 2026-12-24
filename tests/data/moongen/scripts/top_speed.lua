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

-- What drone runs with MoonGen. drone fills in the marks below with numbers,
-- booleans and frames in hex, never with a text of the user
-- (server/engines/moongen.cpp). MoonGen runs this file again in each worker.

local libmoon = require "libmoon"
local device = require "device"
local memory = require "memory"
local ffi = require "ffi"

local DEVICE = 255
local INTERLEAVED = false   -- a worker and a queue for each stream
local LOOP = false                 -- the last stream goes back to the first
-- burst: packets sent together; rate: bursts per second, 0 is top speed;
-- bursts: how many, 0 is until stopped
local STREAMS = {
	{ burst = 1, rate = 0, bursts = 1000000, frame = "00112233445500aabbccddee08004500002e000000007f1127bd0a0000010a00000200000000001a36d2123456781234567812345678123456781234" },
	{ burst = 64, rate = 0, bursts = 100, frame = "00112233445500aabbccddee08004500002e000100007f1127bc0a0000010a00000200000000001a36d2123456781234567812345678123456781234" },
}

local BATCH = 63

-- Sends the streams first to last, one after the other; returns the packets
-- that the card took
local function send(queue, first, last)
	local mem = memory.createMemPool{}
	local bufs = mem:bufArray(BATCH)
	local frames = {}
	for i = first, last do
		frames[i] = STREAMS[i].frame:gsub("%x%x", function(byte)
			return string.char(tonumber(byte, 16))
		end)
	end

	local sent = 0
	local start = libmoon.getTime()
	repeat
		for i = first, last do
			local stream, frame = STREAMS[i], frames[i]
			local total = stream.bursts > 0 and stream.burst * stream.bursts
				or math.huge
			local done = 0
			-- at top speed the clock is only looked at to wait for the turn
			while stream.rate == 0 and libmoon.running()
					and libmoon.getTime() < start do
			end
			while done < total and libmoon.running() do
				local due = total
				if stream.rate > 0 then
					local turns = math.floor(
						(libmoon.getTime() - start) * stream.rate) + 1
					due = math.min(total, turns * stream.burst)
				end
				local n = math.min(due - done, BATCH)
				if n > 0 then
					bufs:resize(n)
					bufs:alloc(#frame)
					for k = 1, n do
						bufs[k]:setRawPacket(frame)
					end
					-- never send(): it spins until the card takes
					-- everything, and could not be stopped
					local out = 0
					while out < n and libmoon.running() do
						out = out + queue:trySend(bufs, out, n - out)
					end
					done = done + out
				end
			end
			sent = sent + done
			-- the next one keeps the distance of this rate, so that a list
			-- that repeats does not send its ends together
			local now = libmoon.getTime()
			start = stream.rate > 0
				and math.max(start + stream.bursts / stream.rate, now) or now
		end
	until not LOOP or not libmoon.running()
	return sent
end

-- global: startTask() finds it by its name. libmoon does not tell the master
-- why a worker failed, so the worker returns it
function ostSendTask(queue, first, last)
	return pcall(send, queue, first, last)
end

local function emit(event)
	io.stdout:write("OSTSTATS " .. event .. "\n")
	io.stdout:flush()
end

-- a JSON string of ASCII, without the colours of log:fatal()
local function quoted(text)
	text = tostring(text):gsub("\27%[[%d;]*m", ""):sub(1, 500)
	return '"' .. text:gsub("[\128-\255]", "?"):gsub('[%c"\\]', function(c)
		return string.format("\\u%04x", c:byte())
	end) .. '"'
end

local function run()
	local queues = INTERLEAVED and #STREAMS or 1
	local dev = device.config{ port = DEVICE, txQueues = queues, rxQueues = 1 }
	if not dev:wait(5) then
		error("no link on port " .. DEVICE, 0)
	end
	-- the counters of the card do not start at 0
	local packets, bytes = dev:getTxStats()
	local errors = tonumber(dev:getStats().oerrors)

	-- drone never writes: anything to read says that stdin was closed, by
	-- drone or because it died. -1 is a poll cut by a signal
	ffi.cdef[[
	struct ost_pollfd { int fd; short events; short revents; };
	int ost_poll(struct ost_pollfd *fds, unsigned long n, int timeout)
		__asm__("poll");
	]]
	local fds = ffi.new("struct ost_pollfd[1]")
	fds[0].fd, fds[0].events = 0, 1     -- stdin, POLLIN
	local function stdinClosed()
		return ffi.C.ost_poll(fds, 1, 0) > 0
	end
	if stdinClosed() then
		error("stdin was closed before the start", 0)
	end

	-- the bytes of the card have the CRC, those of drone do not
	local function counters()
		local p, b = dev:getTxStats()
		p, b = p - packets, b - bytes
		return string.format('"opackets": %.0f, "obytes": %.0f, '
			.. '"ipackets": 0, "ibytes": 0, "oerrors": %.0f, "ierrors": 0',
			p, b - 4 * p, tonumber(dev:getStats().oerrors) - errors)
	end

	local tasks = {}
	for i = 1, queues do
		tasks[i] = libmoon.startTask("ostSendTask", dev:getTxQueue(i - 1),
			INTERLEAVED and i or 1, INTERLEAVED and i or #STREAMS)
	end
	emit('{"event": "running"}')

	local began = libmoon.getTime()
	local nextStats = began + 1
	local given = 0
	while true do
		for i, task in pairs(tasks) do
			if not task:isRunning() then
				local ok, value = task:wait()
				if not ok then
					error(value or "a worker ended without saying why", 0)
				end
				given = given + value
				tasks[i] = nil
			end
		end
		if not next(tasks) then
			break
		end
		libmoon.sleepMillisIdle(10)
		if libmoon.running() and stdinClosed() then
			libmoon.stop()
		end
		if libmoon.getTime() >= nextStats then
			emit(string.format('{"event": "stats", %s, "seconds": %.3f}',
				counters(), libmoon.getTime() - began))
			nextStats = nextStats + 1
		end
	end

	-- of the sending only: the rate achieved is worked out with it
	local seconds = libmoon.getTime() - began
	local stopped = not libmoon.running()   -- by stdin or by a signal
	-- the card may count later what it was given
	local deadline = libmoon.getTime() + 1
	while dev:getTxStats() - packets < given
			and libmoon.getTime() < deadline do
		libmoon.sleepMillisIdle(10)
	end
	emit(string.format('{"event": "end", %s, "seconds": %.3f, "stopped": %s}',
		counters(), seconds, tostring(stopped)))
end

function master()
	local ok, why = pcall(run)
	if not ok then
		libmoon.stop()      -- the other workers
		emit('{"event": "error", "message": ' .. quoted(why) .. "}")
	end
end
