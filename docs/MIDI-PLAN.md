# Plan: MIDI through the Midi Kit

Goal: Windows programs under Wine on RenkuOS see the system's MIDI ports through winmm
(`midiOutGetNumDevs`, `midiInOpen`, `midiOutShortMsg`, `midiOutLongMsg`, …), and, as a second
step, a General MIDI synthesizer for programs that play music through the default MIDI out.
That covers standalone instruments and effects that a controller or footswitch drives, MIDI
utilities, librarians that send and receive SysEx, and games with MIDI music.

Every claim cites the source it was read from (a path and line in Wine 11.23 with this port's
patches, or in RenkuOS/Source main at 2b9cf5a15e), or a check on a RenkuOS machine. Items
marked **check** have not been verified yet; step 0 verifies them.

---

## 1. What exists today

### 1.1 Wine

- `winemediakit.drv` is the MIDI driver already. `mmdevapi` asks the audio driver for a
  separate MIDI driver (`midi_get_driver`) and otherwise uses the audio driver itself
  (`dlls/mmdevapi/main.c:176-187`). winemediakit.drv leaves `midi_get_driver` unimplemented,
  so its own MIDI entry points are used: `midi_init`, `midi_release`, `midi_out_message`,
  `midi_in_message`, `midi_notify_wait`, `aux_message` (`dlls/winemediakit.drv/mediakit.c`,
  table at the end of the file). Today they are stubs that report no devices
  (`mediakit.c:1740-1822`), with WoW64 versions that do the same.
- The PE side is done by Wine: `mmdevapi` turns winmm's `modMessage`/`midMessage` into these
  calls and runs a notify thread that waits in `midi_notify_wait` and delivers
  `MOM_*`/`MIM_*` callbacks (`dlls/mmdevapi/main.c:359-373`, `405-455`). The parameter
  structures are in `dlls/mmdevapi/unixlib.h:266-320`.
- winmm initializes every driver type at load, MIDI included (`dlls/winmm/lolvldrv.c:460-462`
  calls `MIDM_GETNUMDEVS` and `MODM_GETNUMDEVS`), and `DRV_LOAD` calls `midi_init`
  (`main.c:385-393`). So every process that uses winmm enumerates MIDI devices once.
- The closest reference is `dlls/winecoreaudio.drv/coremidi.c` (1631 lines). It has the same
  shape as the Midi Kit: a client API with callback-driven input on a thread the library owns.
  It keeps a ring of `notify_context` entries that the input thread fills and
  `midi_notify_wait` drains (`coremidi.c:128-210`). It handles `MIDIHDR` buffers, short and
  long messages, a software synth device, and the WoW64 conversions of `MIDIHDR` and
  `notify_context` (`coremidi.c:1270-1500`). `wineoss.drv/ossmidi.c` and
  `winealsa.drv/alsamidi.c` are the other two.

### 1.2 RenkuOS

- **Midi Kit 2** (`libmidi2.so`, `headers/os/midi2/`). `BMidiRoster` lists endpoints
  (`NextProducer`, `NextConsumer`, `MidiRoster.h`). A program talks to a device's consumer
  through its own `BMidiLocalProducer` (`Connect`, then `SprayData`), and listens to a device's
  producer through its own `BMidiLocalConsumer`. The consumer has its own thread, which calls
  the virtual `Data(uchar *data, size_t length, bool atomic, bigtime_t time)` for each event
  (`MidiConsumer.h`, `src/kits/midi2/MidiLocalConsumer.cpp:324-370`).
- **midi_server** turns each `/dev/midi/*` device into a consumer and a producer
  (`src/servers/midi/DeviceWatcher.cpp`, `PortDrivers.cpp`). It is a launch_daemon service
  started on demand (`data/launch/system:34-38`): the first roster request starts it.
- **What a device sends.** The producer parses the device's bytes into whole messages with
  running status expanded. A SysEx message arrives as one event, F0 and F7 included:
  `SpraySystemExclusive` adds them (`PortDrivers.cpp:104-128`,
  `MidiLocalProducer.cpp:186-190`, `281-285`). Real-time bytes arrive as their own events, even
  inside a SysEx. The timestamp is `system_time()` when the byte was read
  (`PortDrivers.cpp:102`).
- **What a device is sent.** The consumer writes the bytes as given, after waiting until
  `time - Latency()` (`PortDrivers.cpp:31-40`), so time 0 means at once.
- **Names.** An endpoint is named after the device's `B_GET_DEVICE_NAME`, or else after its
  path (`DeviceWatcher.cpp:313-317`). usb_midi does not answer that ioctl, so a USB port shows
  as `/dev/midi/usb/0-0`. Haiku gives ports real names with a midi_server change and a new
  ioctl, `B_MIDI_GET_PORT_INFO`, which RenkuOS has not merged (RenkuOS/Source #309, #311).
  That is RenkuOS work, outside this plan; the driver shows whatever name the endpoint has.
- **Synthesizer.** Midi Kit 1 (`libmidi.so`) has `BMidiSynth`, which plays through
  `BSoftSynth`: fluidlite plus a SoundFont. It takes the file from the MIDI settings, then
  `synth/TimGM6mb.sf2` in the synth directory, then the first file in any synth directory
  (`src/kits/midi/SoftSynth.cpp:110-160`). The repositories have `timgmsoundfont` and
  `generaluser_gs`. Neither is installed by default: on nightly 105, no synth directory exists.
- **Checked on bare metal (nightly 105).** A Behringer UMC204HD's MIDI Streaming interface
  (interface 4) is found by usb_midi, which publishes `midi/usb/0-0` with a bulk IN and OUT
  endpoint (syslog). devfs shows it once the directory is first read. midi_server is not
  running until something asks for it.

## 2. Design

### 2.1 Where the code goes

In `winemediakit.drv`, beside the audio code:

- `be_midi.cpp`: the Midi Kit glue, in C++, behind a small C interface (`be_midi.h`). It
  enumerates endpoints, connects a local producer to a consumer, sprays bytes, and receives
  through a `BMidiLocalConsumer` subclass whose `Data()` hands the raw bytes and time to a C
  callback.
- `midi.c`: the winmm side, adapted from `coremidi.c`: the device tables, the `MODM_*` and
  `MIDM_*` messages, `MIDIHDR` handling, the notify ring, and the WoW64 thunks. The stubs in
  `mediakit.c` go.
- `Makefile.in`: the two new sources. configure: `-lmidi2` (and `-lmidi` for step 2) added to
  the Media Kit libraries, behind a check for `MidiRoster.h` (**check** the header's path in
  `haiku_devel`, and that the libraries come with the base system on every install).

### 2.2 Devices

- **When the list is made.** At `midi_init`, once per process: every registered consumer is
  a MIDI out device, and every registered producer a MIDI in device. Our own endpoints are
  local and never registered, so they don't appear, in this process or any other.
- **Hot-plugging is not covered.** A device plugged in later appears in programs started
  after it, as with coremidi. A device that goes away fails its next open or send.
- **Names.** `MIDIOUTCAPSW`/`MIDIINCAPSW.szPname` take the endpoint's name, cut to 31
  characters. Out devices are `MOD_MIDIPORT`, and step 2's synth is `MOD_SWSYNTH`.
- **Threads.** The roster's looper and each consumer's event thread are Be threads. They are
  started under the `spawn_guard` that `be_media.cpp` already uses, so Wine's signals never
  land on them. The consumer thread touches only the driver's own unix-side state and the
  notify ring, under the same locks as `coremidi.c`'s input thread. It never calls into Wine.

### 2.3 Output

- `MODM_OPEN` creates a `BMidiLocalProducer` (not registered) and connects it to the
  device's consumer. `MODM_CLOSE` disconnects it and releases it.
- `MODM_DATA` unpacks the short message by its status byte, using running status as
  `coremidi.c` does, and sprays it at time 0.
- `MODM_LONGDATA` sprays the buffer as one atomic event, then marks the header done and
  notifies `MOM_DONE`. It doesn't use `SpraySystemExclusive`, which would add a second F0/F7
  pair.
- `MODM_RESET` sends all notes off and reset all controllers on 16 channels.
- **check:** the largest event a port message carries, for big SysEx dumps. A larger buffer is
  sent in pieces.

### 2.4 Input

- `MIDM_OPEN` creates the consumer and connects the device's producer to it.
- **Events are delivered only between `MIDM_START` and `MIDM_STOP`.** Short events become
  `MIM_DATA`. Their time is milliseconds since `MIDM_START`, taken from the event's own
  timestamp, so the queue delay doesn't count.
- **SysEx is copied into the buffers the program queued with `MIDM_ADDBUFFER`**, across as
  many as it takes. Each full buffer, and the one holding F7, is returned with
  `MIM_LONGDATA`. What finds no buffer queued is dropped, as in coremidi
  (`coremidi.c:220-254`).
- `MIDM_RESET` returns every queued buffer. `MIDM_CLOSE` disconnects the consumer and releases
  it.

### 2.5 Step 2: a General MIDI synth

- One more out device, "RenkuOS Synth", backed by `BMidiSynth`: notes, controllers, program
  changes and pitch bend map onto its methods. Its soft synth takes SysEx but ignores it
  (`BSoftSynth::SystemExclusive`, `SoftSynth.cpp:444-450`), so the driver handles GM and GS
  reset messages by resetting the synth.
- **The device is listed only when the synth loads a SoundFont.** So the package recommends
  `timgmsoundfont` but does not require it.
- **check:** whether `BMidiSynth` needs a `BApplication`. It plays through `BSoundPlayer`,
  which the audio driver already uses without one.
- **The MIDI Mapper** (`midimap`) picks device 0 unless the registry says otherwise. So the
  synth is listed first only if no hardware port exists. **check** what midimap does with a
  port it can't open.

## 3. Order of work

0. **Probes, on RenkuOS, before any Wine code** (`docs/probes/midi2probe.cpp`, native):
   1. The roster from a plain process, with no `BApplication`: does it start midi_server on
      demand, and how long do the first `MidiRoster()` call and the endpoint listing take?
      `MidiRoster()` waits on a semaphore with no timeout until midi_server answers
      (`MidiRoster.cpp:228-250`), so the probe also has to show it can't hang a program.
   2. Endpoint names.
   3. Producer to consumer: short messages and SysEx of 3 bytes, 1 KiB and 64 KiB through a
      software loopback, a helper process that registers a consumer and a producer and echoes
      one into the other. Do the bytes come back identical, and when? (**check** that another
      process's registered endpoints show in the roster, as `BMidiEndpoint::Register` says.)
      A hardware port's output is checked with a 5-pin loopback cable where one is available,
      otherwise by ear, through a device that plays what it receives.
   4. Input from a real controller: a USB MIDI controller.
   5. `BMidiSynth` with `timgmsoundfont`, without a `BApplication`.
1. **MIDI out and in** (one patch, `winemediakit.drv: MIDI through the Midi Kit`), 64-bit
   first, then the WoW64 thunks. Test in the dev tree's build without installing (the fast
   loop).
2. **The synth** (a second patch). It can be dropped alone if it causes trouble.
3. **A Windows probe** (`docs/probes/midiprobe.c`), built 64- and 32-bit:
   - list the devices and their caps;
   - through the software loopback (step 0.3's helper, whose endpoints Wine lists as one out
     and one in device), send short messages, running status and SysEx (1 B to 64 KiB) out,
     and check they come back identical, in order, with rising timestamps;
   - `MIM_LONGDATA` across several small buffers, and `MIDM_RESET` with buffers queued;
   - opening an out device twice, and closing with buffers queued;
   - the synth: open it, play a scale, and reset.

   Gates: everything passes, three runs, on the build VM (no MIDI hardware: the software
   loopback and the synth) and on bare metal (the same, plus input from a USB MIDI controller).
4. **Package:** a clean build, `checkpkg`, then the probe again from the installed package.
   Update PATCHES.md, the README's history, and TODO §6.

## 4. Not in this plan

- **The ports' real names.** That needs Haiku's midi_server and usb_midi naming series in
  RenkuOS (§1.2).
- **Hot-plugging** inside a running program (§2.2).
- **DirectMusic.** Wine's `dmsynth` has its own synthesizer. `dmusic` lists winmm's MIDI
  devices as its ports (`dlls/dmusic/dmusic.c:505-556`), so it gets this driver's devices
  without more work.
- **MIDI 2.0 / UMP.** Neither the Midi Kit nor winmm has it.
