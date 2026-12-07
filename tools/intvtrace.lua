-- Copyright (c) 2026 Magnominus
-- SPDX-License-Identifier: GPL-2.0-or-later
--
-- MAME's side of a CPU comparison with clsctrace: run MAME with -debug -debugger none and this as its
-- -autoboot_script. It traces the CPU to TRACE_OUT (every instruction, loops too, each line beginning
-- with the cycles since reset and R0 to R6, in hex), presses the hand controllers as the INPUT file
-- says (lines "frame pad disc keys": pad 0 the left, disc 0 to 16 clockwise from up, keys arqCLSC's
-- INTV_KEY_* bits in hex, as clscrun's INPUT), marking each change in the trace where MAME takes it
-- and each frame's end, and exits after FRAMES frames (600). tools/intvtrace.py reads the trace.
local dbg = manager.machine.debugger
dbg:command('trace ' .. os.getenv("TRACE_OUT") ..
	',maincpu,noloop,{tracelog "%x %04x %04x %04x %04x %04x %04x %04x ",totalcycles,r0,r1,r2,r3,r4,r5,r6}')
local ports = manager.machine.ioport.ports
local tags = { [0] = ":iopt_left_ctrl:handctrl:", [1] = ":iopt_right_ctrl:handctrl:" }
local discs = { "Up", "Up-Up-Right", "Up-Right", "Right-Up-Right", "Right", "Right-Down-Right", "Down-Right",
	"Down-Down-Right", "Down", "Down-Down-Left", "Down-Left", "Left-Down-Left", "Left", "Left-Up-Left", "Up-Left",
	"Up-Up-Left" }
local keys = { "1", "2", "3", "4", "5", "6", "7", "8", "9", "Clear", "0", "Enter", "Upper", "Lower-Left", "Lower-Right" }
for pad = 0, 1 do
	ports[tags[pad] .. "OPTIONS"].fields["Controller Disc Emulation"].user_value = 0
end
local inputs = {}
if os.getenv("INPUT") then
	for line in io.lines(os.getenv("INPUT")) do
		local f, p, d, k = line:match("(%d+) (%d+) (%d+) (%x+)")
		if f then
			inputs[#inputs + 1] = { frame = tonumber(f), pad = tonumber(p), disc = tonumber(d), keys = tonumber(k, 16) }
		end
	end
end
local frame = 0
local frames = tonumber(os.getenv("FRAMES") or "600")
-- MAME takes the inputs set here at its next frame's update, which comes before this notifier: so each
-- change is marked a frame after it's set
local marks = {}
dbg.execution_state = "run"
subscription = emu.add_machine_frame_notifier(function()
	frame = frame + 1
	-- The frame ends here, at VBLANK (where MAME raises the interrupt and finds the collisions)
	dbg:command('tracelog "FRAME\\n"')
	for _, m in ipairs(marks) do
		dbg:command(m)
	end
	marks = {}
	for _, i in ipairs(inputs) do
		if i.frame == frame then
			local disc = ports[tags[i.pad] .. "DISC_DG"].fields
			for n, name in ipairs(discs) do
				if n == i.disc then disc[name]:set_value(1) else disc[name]:clear_value() end
			end
			local keypad = ports[tags[i.pad] .. "KEYPAD"].fields
			for n, name in ipairs(keys) do
				if (i.keys >> (n - 1)) & 1 == 1 then keypad[name]:set_value(1) else keypad[name]:clear_value() end
			end
			marks[#marks + 1] = string.format('tracelog "INPUT %d %d %x\\n"', i.pad, i.disc, i.keys)
		end
	end
	if frame >= frames then
		dbg:command('trace off,maincpu')
		manager.machine:exit()
	end
end)
