-- A soft knee for both the wheel's CV and the reed's upper partials.
local bend = component [[
struct Bend : Processor {
    double process(double x) {
        return tanh(1.6 * x) * .9;
    }
};]]
module("Bend", bend, {inputs={x="cv"}, output="cv"})

-- A glass reed. The wheel opens the filter over five beats.
local light = inlet("Light", 0, 1, .45)
local breath = sine(pitch * 2.01) * decay(.17)
local reed = sine(pitch) + .48 * bend(saw(pitch * 2)) + .17 * breath
local tone = lowpass(reed, 340 + light * light * 6100)
instrument("Reed", tone * velocity * adsr(.003, .14, .38, .32) * .42)
