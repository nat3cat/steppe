-- @music {"schema":"supple.music-source/1.0","language":"lua/1","about":"A phrase with a pedal","length":2.0,"seed":1,"controls":{"Lift":1.25},"uses_part":false,"material":false}
local lift = control("Lift", 1.5, .5, 2)
note(0, "C4", .5, 80)
note(.5, "E4", .5, 90)
note(1, "G4", 1, 100)
pedal(0, lift)
