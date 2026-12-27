# Audio and MIDI devices

How the engine talks to a sound card, to MIDI ports and to controllers. Why it works this way is in
[ADR-0004](../decisions/0004-audio-backend.md) (backends), [ADR-0068](../decisions/0068-midi-routing.md) (MIDI) and
[ADR-0027](../decisions/0027-midi-learn.md) (learning). Notes and controllers inside the mixer, and which of them
leave through a port, are in [MIDI](midi.md); clock and timecode in [sync](sync.md). What a musician sees is in
[the manual](../guides/manual.md#audio-device).

| Part | Where |
| --- | --- |
| the interface of a driver, and its MIDI | `host/engine/include/supple/engine/backend.h`, `backend_midi.h` |
| JACK, PortAudio, the dummy | `host/engine/src/devices/jack_backend.cpp`, `portaudio_backend.cpp`, `dummy_backend.cpp` |
| CoreMIDI and WinMM | `host/engine/src/midi/midi_mac.mm`, `midi_windows.cpp`, on the shared `midi_input.cpp`, `midi_output.cpp`, `midi_ump.cpp` |
| starting, stopping, restarting | `host/engine/src/app/engine_host.cpp` |
| each port's settings | `host/engine/src/midi/midi_ports.cpp` |
| learned controllers | `host/engine/src/app/midi_learn.cpp`; actions: `daw/gui/app/settings/action_controls.cpp` |

## The promise

- **No device is opened unless someone asks.** The headless engine, tests and agents get the dummy.
- **Settings of the machine are never changed.** We ask for a rate and a block, and report what we got.
- **A device that goes away doesn't take the project along.** The engine stops, keeps what was recorded, and tries again.
- **Audio starts even if MIDI doesn't.** A port that refuses is left out, with a warning that names it.

## What a backend does

A `Backend` calls one function with the inputs and outputs of a block, in chunks no larger than the engine's block. The
device's period may be larger, uneven or change while running, and none of that needs a restart.

**After the last block and before `stop()` returns, it calls once more with zero frames, on its audio thread.** This
is where plug-ins stop, since CLAP wants that on the thread that ran them, and where the last MIDI is written. If the
device is gone or doesn't come back in time, the client is closed without that call, and the engine does the same work on
the main thread.

`status()` is cheap and never asks the driver. The monitor thread does that every 250 ms on macOS and Windows, and
JACK reports through callbacks. A changed rate or a lost device sets `restart_needed` with the reason.

**Restarting** is the main thread's. The first attempt is at once, then after 250, 500, 1000, 2000 and 4000 ms. After
30 s it gives up and emits `engine.error` with the driver's last answer. Backend, options, position and loop come back;
playback stays stopped, so nothing starts by itself. If the device hasn't taken the position within a second, that is
reported too, and the position waits.

**Opening another project** keeps the device and starts another engine on it, stopped at 0. If that one doesn't start,
the project is open all the same, and a warning says why nothing plays.

### JACK

`libjack` is opened at run time and never unloaded, because its threads outlive a client.

- **Block and rate are requests** to PipeWire, made in environment variables only while the client opens. One the user
  set wins. `force_graph` forces both for the whole graph while we run. Plain JACK ignores all three.
- **The rate counts from the first cycle on.** Before that pipewire-jack may report a default, and it reports changes that
  aren't any while the client joins. Up to a second is waited for that cycle.
- An output is registered for each physical playback port, 2 to 64, unless a number is asked for, and an input for each
  capture port, up to 64.

### PortAudio

Core Audio on macOS, WASAPI and ASIO on Windows. The wrapper also builds on Linux, against a fake driver, so its logic is
tested there (`host/engine/tests/devices/test_portaudio.cpp`); the library isn't.

- **Devices are chosen by host API and name,** never by number, since numbers change. Two of the same name are refused.
- **The interface opens every channel** a device has, up to 64 each way, and its lists say so where there are more.
- **Rates:** Core Audio switches the device when a rate is asked for, and converts what it can't run. WASAPI's shared mode
  always converts. ASIO runs what the driver runs.
- The callback stays on the driver's thread. How the helpers beside it are scheduled is in
  [realtime](realtime.md#helpers).

### When it doesn't start

The code says why, so that nobody has to read the driver's text; the message keeps that text.

| code | why |
| --- | --- |
| `backend.host_api.not_found`, `backend.device.not_found` | nothing of that name, or no default |
| `backend.device.ambiguous` | two devices share the name |
| `backend.device.no_inputs`, `backend.device.channels` | the device has none, or fewer than asked |
| `backend.device.invalid` | the device is gone, or another program has it alone (WASAPI) |
| `backend.busy` | another stream or program holds it |
| `backend.driver` | no JACK server answers, or the ASIO driver didn't start, often because it serves one program |
| `backend.rate` | the device doesn't run at the rate; with ASIO also an interface that isn't connected, which looks the same |
| `backend.unavailable`, `backend.unsupported` | the library is missing, or the backend isn't for this system |
| `backend.config`, `backend.open` | the request makes no sense; anything else |

## MIDI ports

`BackendMidi` is the same object for every driver. It holds up to 16 ports each way, named after their devices, what
arrived in a period, and what the engine writes in it. A driver opens ports and moves bytes.

**Ports are fixed while the engine runs.** A device plugged in or out sets `midi_devices_changed`, and is used after the
next start. On JACK only ports of devices count, not those of other programs. A device that is back at once counts too,
since it has lost its connection to us. A removed input is silent.

**What is held on an input that goes is let go of,** whether its device or its connection is gone or the port was switched
off: every strip it plays, a running take and what the next one begins with get the ends of its keys, pedals and wheels
(`BackendMidi::inputGone`, `HeldMidi`). Nobody else would send them.

**Input.** A message gets the frame at which it arrived. Drivers that deliver from a thread of their own (CoreMIDI and
WinMM) stamp it with the system's clock, one queue per port carries it, and it is placed one period later at the same
distance. Its spacing is kept at the cost of that period. In a period there is room for 1024 channel messages and 512
sync messages, sorted by frame, then by port.

- Channel messages go to the plan; clock, start, stop, song position and MTC go to [sync](sync.md).
- Active sensing, other system messages and long SysEx aren't used, and aren't losses.
- `midi_dropped` counts what was malformed or didn't fit.

**Output.** One period holds 1024 messages for all ports. Everything but a release stops at 512, so that note-offs, a
Stop and the resets always find room. A message is a complete MIDI 1.0 message of at most ten bytes, which is what MTC
needs. `write()` returns false when it refuses one, and a loss after that is counted for its port.

- JACK writes at the exact frame. On macOS and Windows a sender thread takes the messages from a queue: CoreMIDI
  gets them early with a time, WinMM when they are due, about a millisecond exact. A message whose time has
  passed goes at once.
- **`midiOutputLatency()` is how much earlier than the audio a port plays,** in frames, possibly negative. The backend only
  reports it; [routing](midi.md#to-a-device) makes up for it.

**Stopping leaves no note behind.** The last callback writes the releases. JACK sends them in that period. A sender
throws away what else waits in its queues; on macOS, where the system may already have later messages, the releases come
after those, and closing waits for them, at most 250 ms. Only our own ports are closed or reset.

**Two devices of one name** get a number each on macOS and Windows, "Keys (1)" and "Keys (2)" (`numberMidiPorts`); JACK's
names are unique. The numbers follow what the system knows the devices by: CoreMIDI's unique ids, or the device interface
WinMM names, which holds the serial number or the socket. So a device has the same number at every start, among its inputs
and its outputs, as long as both are connected; one alone has the plain name.

- A track or route set to "Keys" reaches both.
- One set to "Keys (2)" gets the one that is there when it is alone. If several ask for it, it goes to the one that names
  it plainly, or else to the lowest number (`midiInputPorts`), so two tracks set to two devices don't both record the one.
  By its name nobody can tell which of the two it is. Learned controllers find theirs in the same way, among each other.

## Settings of a port

Each port has a record in `<config>/<slug>/midi_ports.json` (`supple.midi_ports/1.0`), under its exact name: on or off, an
offset of up to a second either way, whether to reset notes on stop, and what [clock](sync.md#leading) it sends. They
belong to the computer, so a project moved to another one keeps no trace of them. `EngineApp` is the only writer.

- A port is set up by a part of its name while it is there, and by its recorded name when it isn't. A name that fits
  two is refused.
- One of several ports with one name is set up by the record of that name until it has its own, which begins as
  a copy. A port that is alone with its name goes by the only numbered record there is, except that it is on: which of
  the two devices was switched off, its name doesn't say.
- A record at its defaults is removed. A field a later version added stays.
- **A damaged record is skipped, not lost:** it is reported in `midi.inputs.get` or `midi.outputs.get`, and written back as
  it was until someone corrects it.
- A disabled input reaches nothing: neither monitoring, nor recording, nor learned controls, nor sync.

## Learned controllers

A binding lives on what it moves: the effect, the rack module, the track, the send or the VCA. What it moves goes
through the same command as the mouse, so groups follow, automation records it, and one movement is one undo step.

- The callback puts notes, controllers, program changes and pitch bends into a ring of 1024 and wakes the main thread.
  While a learn dialog listens (`setLearning`), nothing moves.
- **A pause of a second ends a movement,** and with it the undo step. A plug-in parameter without a described unit moves
  on the running instance at once, and reaches the project when its control has rested for 300 ms, as if moved in the
  plug-in's own window.
- A level follows the fader's travel, a parameter its own range, a button changes with each press or, in absolute
  mode, follows the value (on above 63).
- **Soft takeover** lets a knob through once it has reached or passed where the value stands, and until something else
  moves the value.
- A frozen track moves only its volume, pan, mute and solo. A controller on anything else in it, a send into it or a
  knob of its racks moves nothing and says nothing.
- Conditions (`when_selected`, `when_focused`, `when_visible`) ask the interface. Without one, the binding does nothing.

The actions an interface binds are its own business (`controls.json`), and get the same messages from
`EngineApp::onControl`.
