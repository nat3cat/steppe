-- SPDX-License-Identifier: GPL-3.0-or-later
-- Copyright (c) 2026 Supple Audio


-- Mouth sings the hook, a slower answer and an octave double.
local hook = {
    {{0,73,.68,-2},{.79,76,.34,0},{1.52,78,1.14,-2},{3.27,73,.4,0}},
    {{.03,71,.42,2},{.78,68,.96,0},{2.53,64,.36,0},{3,68,.63,-1}},
    {{0,69,1.35,-1},{1.8,66,.43,0},{2.54,64,.34,2},{3.28,61,.58,0}},
    {{.49,64,.32,0},{.8,66,1.85,-2}},
    {{.52,73,.4,0},{1.29,76,.4,0},{1.8,78,.4,0},{2.53,81,1.26,-3}},
    {{0,80,.68,1},{1,76,.37,0},{1.52,73,1.65,3}},
    {{0,71,.64,0},{.78,69,.35,0},{1.5,66,.92,-2},{2.78,62,.69,0}},
    {{0,61,1,1},{1.51,65,.45,-1},{2.28,68,.36,0},{2.8,71,.53,-2}}
}
local bridge = {
    {{0,71,2.7}}, {{1,69,1.4},{2.5,66,1}}, {{0,68,3.4}}, {{.6,73,2.8}},
    {{0,69,1.45},{1.51,68,.9},{2.55,66,1}}, {{0,63,2.5}}, {{0,62,2.8}}, {{0,61,2.3}}
}
local function sing(at,key,d,level,lean,vowel,pan)
    play(mouth,at,key,d,{
        gain=.115*level,pan=pan or 0,
        turn={Scoop=lean+1,Vowel=vowel,Word=seconds(d,at)-.5}
    })
end
for bar=first,first+count-1 do
    local pos = (bar-first)*4
    if bar==3 or bar==11 or bar==39 then
        sing(pos+3.28,68,.31,.78,-3,2)
        sing(pos+3.76,71,.2,.7,0,1)
    elseif bridge[bar-27] then
        for _,h in ipairs(bridge[bar-27]) do sing(pos+h[1],h[2],h[3],.85,-1,0) end
    else
        local skip = bar==20 or bar==21 or bar==48 or bar==49
        local cut = bar==27 or bar==55
        local line = (bar==23 or bar==51) and 1 or (bar-12)%8
        for i,h in ipairs(hook[line+1]) do
            local at,n,d,lean = pos+h[1],h[2],h[3],h[4]
            if not (cut and h[1]>2 or skip and i==1) then
                sing(at,n,d,rand(.81,1.03),lean,(line+i-1)%4)
                if bar>=40 and d>.62 then sing(at+.04,n-12,d*.93,.47,lean,2,.42) end
                -- The word breaks up before the breath runs out.
                if (bar>=48 or bar>=20 and bar<28) and d>.8 then
                    for j=0,2 do sing(at+d-.33+j*.125,n,.079,.42,0,j,(-1)^j*.65) end
                end
            end
        end
    end
end
echo(seconds(.75),.4,.29)
room(3.15,.47)
