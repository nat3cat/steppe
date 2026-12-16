-- SPDX-License-Identifier: GPL-3.0-or-later
-- Copyright (c) 2026 Supple Audio

-- The stairs throw small pieces of the last vowel across the room.
-- A live key plays from the same syllable that starts the reply.
local vowel = endword.at + .009
local start = knob("From", vowel, 0, input_seconds)
local rate = knob("Rewind", 1, -2, 2)
local blur = knob("Distance", .28, 0, 1)
local head = travel(rate*pitch/440 * (1+.003*drift(1.5)))
local tape = highpass(sample(start+head), 142)
local voice = instrument("Stairwell", lowpass(tape,5100-3960*blur,.8)*adsr(.008,.21,.63,.046),
                         {gain=.57, voices=8})

-- @example
local f = math.floor(control("Flight",3,1,4)+.5)
local function step(beat, word, span, shift, gain, pan, reverse)
    local speed = 2^(shift/12)
    local at = reverse and word.stop-.035 or word.at+.009
    local len = beat_at(math.min(seconds(span), (word.dur-.047)/speed))
    play(voice, enter+beat, 69+shift, len, {
        gain=gain, pan=pan,
        turn={From=at-vowel, Rewind=reverse and -2 or 0, Distance=beat*.17}
    })
end

local w = endword
local p = words[math.max(#words-1,1)]
step(0, w,.378,0,.8,-.45)
if f>1 then step(.49,p,.268,h-p.key-5,.61,.6,true) end
step(.76,w,.35, -12,.81,.15)
if f~=4 then step(1.43,w,.6,7,.52,-.68,true) end
step(1.77,w,.89,-5,.6,.5)
if f==2 or f==3 then
    step(2.53,w,.26,0,.41,-.84)
    step(2.79,p,.39,h-p.key-5,.47,.84)
end
if f==3 then
    step(3.25,w,.21,12,.33,-.25)
    step(3.51,w,.55,7,.39,.31,true)
end
echo(seconds(.741),.31,.19)
room(2.55,.23)
