-- SPDX-License-Identifier: GPL-3.0-or-later
-- Copyright (c) 2026 Supple Audio


-- Record the first eight bars of the hook, with its room and echoes.
-- Move the head to a vowel, then let the keyboard change the speed.
local start = knob("From", .07, 0, input_seconds)
local speed = knob("Speed", 1, -3, 3)
local cut = knob("Low cut", 580, 80, 2400)
local tape = sample(start+travel(speed*pitch/440))
local shard = instrument("Shards", highpass(tape,cut,.707)*adsr(.005,0,1,.019),
                         {gain=.65, voices=8})

-- @example
local function chip(at,b,d,rate,pan,gain)
    local pos = seconds(b)
    if rate<0 then pos = pos-rate*seconds(d,at)-1/input_rate end
    play(shard,at,69,beat_at(seconds(d,at)-.019,at)-at,{
        turn={From=pos-.07, Speed=rate-1},pan=pan,gain=gain
    })
end
local rates = {-.5,1,2,1}
for m=0,3 do
    for i=0,2+m do
        chip(m*4+1.5+i*.25,1.66+.03*i,.225,rates[i%4+1],(-1)^i*.72,.36+.08*m)
    end
end
local reply = {
    {2.78,1.70,1,.19},{3.03,1.80,-1,.18},{3.54,.14,2,.24},{4.28,4.15,-1,.32},
    {6.04,4.17,2,.23},{6.31,4.17,1,.16},{7.55,7.2,-1,.35},{9.59,8.18,2,.18},
    {9.80,8.24,1,.17},{10.91,9.95,-1,.29},{11.55,9.96,2,.32},
    {14.49,12.95,1,.19},{14.76,12.99,-2,.22},{15.06,12.99,1,.21}
}
for m=1,4 do
    for i,r in ipairs(reply) do
        if not (m==1 and i%2==0 or m==2 and i<7 or m==4 and i>11) then
            chip(m*16+r[1],r[2],r[4],r[3],(-1)^(m+i-1)*.82,m<3 and .55 or .74)
        end
    end
end
echo(seconds(.375),.27,.27)
