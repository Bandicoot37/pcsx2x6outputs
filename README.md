## PCSX2x6 — Lightgun outputs (Windows and Network)

This fork of PCSX2x6 adds MAMEHooker / OutputHooker / Hook of the Reaper-compatible
lightgun recoil outputs for **Time Crisis 3, Time Crisis 4, Vampire Night, and
Cobra: The Arcade**. Available output names: `P1_Recoil` and `P2_Recoil`.

### Configure the output transport

Open **Settings -> Controllers -> JVS Controls -> JVS Mode: System**.

1. Tick **Enable Outputs**.
2. Select **Outputs mode**:
   - **Windows (MAME messages)** — the original Windows registered-window-message
     output protocol, used by MAMEHooker and compatible programs.
   - **Network (TCP 8000)** — a MAME-compatible TCP output server listening on
     `127.0.0.1:8000`. Use for network-output clients such as Hook of the
     Reaper / OutputHooker configured for MAME network outputs.
3. Restart the game after changing the output transport.

Windows mode is the default for existing configurations and remains compatible
with the prior fork. If outputs are disabled, neither transport is started.
The network server is local-only; it does not expose a listening port to other
computers on the LAN.

### Network protocol

The TCP server uses MAME-style CR-delimited text messages:

```text
mame_start = NM00003
P1_Recoil = 1
P1_Recoil = 0
P2_Recoil = 1
P2_Recoil = 0
mame_stop = 1
```

The example game ID and output values are illustrative. A client connecting
after game startup receives `mame_start` plus the current known output states.
Changes are queued so brief recoil pulses are not lost. This export-only backend
does not implement incoming MAME control commands.

**Important:** TCP port 8000 must be free. Do not run MAME with network outputs
at the same time as this network backend on the same host and port.
The emulator currently exports recoil for the four supported lightgun games;
it does not add other outputs such as life, ammo, or damage.

Network output currently targets Windows (Winsock); non-Windows output behavior
is unchanged.

## Get Started (emulator itself)

Please refer to the [PCSX2x6 website](https://ps2homebrew-arcade.github.io/pcsx2x6/).

## Thanks to

- israpps, Tovarichtch, DiscoStarSlayer, Uyjulian, krHACKen, and the other
  PCSX2x6/PCSX2 contributors.

<!-- CI: validate Windows network output build -->
