# AirPlay 1.3.3 • Packet repair and diagnostics

Open /diagnostics after signing in. The last 32 events are shown newest first. Times are seconds since boot with millisecond resolution. Counts reset at reboot. The log shows processing times, so buffered audio can reach the speakers later.

- gap means a gap in sequence numbers. Reordered or retransmitted packets may subsequently arrive.
- late means a packet arrived after its replacement was queued. conceal means a missing or undecodable packet was replaced using a short fade to zero. drop means its playback deadline had passed. decode signals an empty decoder result.
- empty indicates an empty PCM output ring during active playback. short, write, dma and overflow are I2S output reports. skip and pause are synchronization corrections. gain records volume transitions.

The first resend request is immediate. Further attempts check the next 64 positions, including zero across sequence rollover, with a 100 ms interval per packet and at most two ranges per pass. The receiver can also service an outstanding gap after a socket timeout. Below 180 ms of queued PCM the output reserve increases to at least 350 ms. This trades some retry time for a lower risk of draining the output queue. Concealment uses up to 64 samples per side of a gap. It cannot restore lost content.

For comparison use the same material at a steady volume. Note the approximate uptime of a click and check the log before restarting. No test tone is required.
